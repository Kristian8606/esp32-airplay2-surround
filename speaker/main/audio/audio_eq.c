#include "audio_eq.h"

#include <math.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>

#include "esp_log.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "nvs.h"
#include "airplay_log.h"

static const char *TAG = "audio_eq";
static const char *EQ_NS = "audio_eq";
static const char *EQ_KEY = "config";
static const char *WIRING_KEY = "outputs";

#ifndef M_PI
#define M_PI 3.14159265358979323846
#endif

/* Linkwitz-Riley crossover: LR2 = one 2nd-order section with Q 0.5 (two
 * 1st-order Butterworths), LR4 = 2nd-order Butterworth twice, LR8 =
 * 4th-order Butterworth (Q 0.5412 and 1.3066) twice. */
#define XOVER_MAX_SECTIONS 4U
/* Delay line per output: a power of two above 2 ms at 48 kHz (96). */
#define DELAY_LEN  128U
#define DELAY_MASK (DELAY_LEN - 1U)
/* Output layout switch: fade out, silence, fade in (see audio_eq.h). */
#define SWITCH_FADE_OUT_MS 5U
#define SWITCH_HUSH_MS     20U
#define SWITCH_FADE_IN_MS  10U

typedef struct {
  /* Standard biquad naming: b = numerator, a = denominator (a0 = 1). */
  float b0;
  float b1;
  float b2;
  float a1;
  float a2;
} biquad_coeff_t;

typedef struct {
  /* Transposed Direct Form II state. */
  float z1;
  float z2;
} biquad_state_t;

/* Everything calculated from one configuration at one sample rate: what
 * audio_eq_process() runs. Index 0 = left output, 1 = right output. */
typedef struct {
  audio_eq_config_t config;
  biquad_coeff_t coeff[2][AUDIO_EQ_MAX_FILTERS_PER_CHANNEL];
  /* Filter identity at each ACTIVE position, so a live config change can tell
   * which delay-line states are still meaningful. */
  uint8_t type[2][AUDIO_EQ_MAX_FILTERS_PER_CHANNEL];
  uint8_t slot[2][AUDIO_EQ_MAX_FILTERS_PER_CHANNEL];
  uint8_t active[2];
  float preamp_gain[2];
  /* Bi-amp: high-pass on the tweeter output, low-pass on the other. */
  biquad_coeff_t xover[2][XOVER_MAX_SECTIONS];
  uint8_t xover_sections;
  uint32_t delay_frames[2];
  int sample_rate;
} eq_plan_t;

typedef enum {
  SWITCH_NONE = 0,
  SWITCH_FADE_OUT, /* old layout, gain down to 0 */
  SWITCH_HUSH,     /* new layout installed, silent */
  SWITCH_FADE_IN,  /* new layout, gain up to 1 */
} eq_switch_phase_t;

typedef struct {
  eq_plan_t plan; /* what plays */
  bool ready;     /* plan is built for plan.sample_rate */
  biquad_state_t state[2][AUDIO_EQ_MAX_FILTERS_PER_CHANNEL];
  biquad_state_t xover_state[2][XOVER_MAX_SECTIONS];
  float delay_line[2][DELAY_LEN];
  uint32_t delay_pos;
  /* A new output layout waits here until the old one has faded out. */
  eq_plan_t next;
  bool next_pending;
  uint8_t switch_phase; /* eq_switch_phase_t */
  float switch_gain;
  uint32_t hush_left;
  /* REW mode (audio_eq_set_measure): what plays, and a change that waits
   * for the switch's silence like a new layout. */
  bool ov_eq_off;
  bool ov_invert;
  bool ov_next_eq_off;
  bool ov_next_invert;
  bool ov_pending;
} audio_eq_runtime_t;

static audio_eq_runtime_t s_eq;
static SemaphoreHandle_t s_eq_mutex;

/* What is wired to the outputs (NVS, WIRING_KEY), with all the crossover
 * needs to play a woofer and a tweeter without the EQ record. */
#define WIRING_VERSION 1U
typedef struct {
  uint8_t version;
  uint8_t wired; /* audio_eq_wired_t */
  uint8_t tweeter_output;
  uint8_t xover_slope_db;
  uint8_t invert_mask;
  uint8_t reserved[3];
  float xover_hz;
  float left_delay_ms;
  float right_delay_ms;
} wiring_t;

/* Under s_eq_mutex, like s_eq. */
static wiring_t s_wiring;
static bool s_silent;
static bool s_eq_lost;

static inline void eq_lock(void) {
  if (s_eq_mutex) xSemaphoreTake(s_eq_mutex, portMAX_DELAY);
}

static inline void eq_unlock(void) {
  if (s_eq_mutex) xSemaphoreGive(s_eq_mutex);
}

static bool eq_is_finite(float value) { return isfinite((double)value); }

static void default_outputs(audio_eq_config_t *out) {
  out->output_mode = AUDIO_EQ_OUTPUT_MONO;
  out->tweeter_output = 0U;
  out->xover_slope_db = AUDIO_EQ_XOVER_DEFAULT_DB;
  out->invert_mask = 0U;
  out->xover_hz = AUDIO_EQ_XOVER_DEFAULT_HZ;
  out->left_delay_ms = 0.0f;
  out->right_delay_ms = 0.0f;
}

void audio_eq_default_config(audio_eq_config_t *out) {
  if (!out) return;
  memset(out, 0, sizeof(*out));
  out->version = AUDIO_EQ_CONFIG_VERSION;
  out->enabled = 0;
  out->channel_mode = AUDIO_EQ_CHANNEL_STEREO;
  out->left_preamp_db = 0.0f;
  out->right_preamp_db = 0.0f;
  default_outputs(out);
}

static bool delay_valid(float ms) {
  return eq_is_finite(ms) && ms >= 0.0f && ms <= AUDIO_EQ_DELAY_MAX_MS;
}

bool audio_eq_validate_config(const audio_eq_config_t *config) {
  if (!config || config->version != AUDIO_EQ_CONFIG_VERSION ||
      config->enabled > 1 || config->channel_mode >= AUDIO_EQ_CHANNEL_COUNT ||
      !eq_is_finite(config->left_preamp_db) || config->left_preamp_db < -24.0f ||
      config->left_preamp_db > 0.0f ||
      !eq_is_finite(config->right_preamp_db) || config->right_preamp_db < -24.0f ||
      config->right_preamp_db > 0.0f ||
      config->left.filter_count > AUDIO_EQ_MAX_FILTERS_PER_CHANNEL ||
      config->right.filter_count > AUDIO_EQ_MAX_FILTERS_PER_CHANNEL ||
      config->output_mode >= AUDIO_EQ_OUTPUT_COUNT ||
      config->tweeter_output > 1U ||
      (config->xover_slope_db != 12U && config->xover_slope_db != 24U &&
       config->xover_slope_db != 48U) ||
      config->invert_mask > 3U || !eq_is_finite(config->xover_hz) ||
      config->xover_hz < AUDIO_EQ_XOVER_MIN_HZ ||
      config->xover_hz > AUDIO_EQ_XOVER_MAX_HZ ||
      !delay_valid(config->left_delay_ms) ||
      !delay_valid(config->right_delay_ms)) {
    return false;
  }

  const audio_eq_output_config_t *outputs[2] = {&config->left, &config->right};
  for (int ch = 0; ch < 2; ++ch) {
    const audio_eq_output_config_t *output = outputs[ch];
    for (uint8_t i = 0; i < output->filter_count; ++i) {
      const audio_eq_filter_config_t *f = &output->filters[i];
      if (f->enabled > 1 || f->type >= AUDIO_EQ_FILTER_COUNT ||
          !eq_is_finite(f->frequency_hz) || f->frequency_hz < 10.0f ||
          f->frequency_hz > 20000.0f || !eq_is_finite(f->gain_db) ||
          f->gain_db < -24.0f || f->gain_db > 24.0f || !eq_is_finite(f->q) ||
          f->q < 0.05f || f->q > 50.0f) {
        return false;
      }
    }
  }
  return true;
}

/* Exact version-2 NVS layout, before splitting the shared preamp. */
typedef struct {
  uint32_t version;
  uint8_t enabled;
  uint8_t channel_mode;
  uint16_t reserved;
  float preamp_db;
  audio_eq_output_config_t left;
  audio_eq_output_config_t right;
} audio_eq_config_v2_t;

/* Exact version-3 NVS layout, before the amplifier outputs (bi-amp). */
typedef struct {
  uint32_t version;
  uint8_t enabled;
  uint8_t channel_mode;
  uint16_t reserved;
  float left_preamp_db;
  float right_preamp_db;
  audio_eq_output_config_t left;
  audio_eq_output_config_t right;
} audio_eq_config_v3_t;

/* Bands saved before version 5 were computed as in Zolzer's DAFX (Nigel
 * Redmon's Biquad.h): a peak's Q there is the Cookbook's Q times
 * 10^(|gain|/40), and a shelf sat at its corner with a fixed 12 dB/octave
 * slope. The same curves in the Cookbook's terms: a peak's Q divided by
 * 10^(|gain|/40), exact at any rate; a shelf's
 * centre, its prewarped frequency tan(pi f / fs) moved by 10^(|gain|/80) up
 * (low shelf) or down (high shelf), at Q 0.71, exact at 48 kHz (lossless
 * AirPlay, surround and REW's measurements; at 44.1 kHz within the small
 * difference any filter has between the two rates). */
#define OLD_BANDS_RATE_HZ 48000.0
static void old_bands_to_rbj(audio_eq_output_config_t *o) {
  for (uint8_t i = 0;
       i < o->filter_count && i < AUDIO_EQ_MAX_FILTERS_PER_CHANNEL; ++i) {
    audio_eq_filter_config_t *f = &o->filters[i];
    const double g = fabs((double)f->gain_db);
    if (f->type == AUDIO_EQ_FILTER_PK) {
      const double q = (double)f->q / pow(10.0, g / 40.0);
      f->q = (float)(q < 0.05 ? 0.05 : q);
    } else if (f->type == AUDIO_EQ_FILTER_LS ||
               f->type == AUDIO_EQ_FILTER_HS) {
      const double up = f->type == AUDIO_EQ_FILTER_LS ? 1.0 : -1.0;
      const double k = tan(M_PI * (double)f->frequency_hz / OLD_BANDS_RATE_HZ) *
                       pow(10.0, up * g / 80.0);
      const double hz = OLD_BANDS_RATE_HZ / M_PI * atan(k);
      f->frequency_hz = (float)(hz < 10.0 ? 10.0 : hz > 20000.0 ? 20000.0 : hz);
      f->q = 0.70710678f; /* 1 / sqrt(2) */
    }
  }
}

static void old_config_to_rbj(audio_eq_config_t *cfg) {
  old_bands_to_rbj(&cfg->left);
  old_bands_to_rbj(&cfg->right);
}

typedef enum {
  SAVED_NONE = 0, /* never saved */
  SAVED_OK,
  SAVED_BAD, /* there, but not readable or not valid */
} saved_t;

/* The saved configuration, or the defaults: *saved says which. */
static esp_err_t load_config(audio_eq_config_t *out, saved_t *saved_as) {
  *saved_as = SAVED_BAD;
  audio_eq_default_config(out);

  nvs_handle_t h;
  esp_err_t err = nvs_open(EQ_NS, NVS_READONLY, &h);
  if (err == ESP_ERR_NVS_NOT_FOUND) {
    *saved_as = SAVED_NONE;
    return ESP_OK;
  }
  if (err != ESP_OK) return err;

  union {
    audio_eq_config_t current;
    audio_eq_config_v3_t v3;
    audio_eq_config_v2_t v2;
  } saved;
  size_t len = sizeof(saved);
  err = nvs_get_blob(h, EQ_KEY, &saved, &len);
  nvs_close(h);

  if (err == ESP_ERR_NVS_NOT_FOUND) {
    *saved_as = SAVED_NONE;
    return ESP_OK;
  }
  if (err == ESP_ERR_NVS_INVALID_LENGTH) {
    ESP_LOGW(TAG, "Ignoring unsupported EQ config size=%u", (unsigned)len);
    return ESP_OK;
  }
  if (err != ESP_OK) return err;
  if (len == sizeof(saved.current) &&
      audio_eq_validate_config(&saved.current)) {
    *out = saved.current;
    *saved_as = SAVED_OK;
  } else if (len == sizeof(saved.current) && saved.current.version == 4U) {
    /* Same layout, the bands in the earlier terms: converted in RAM on
     * every load until the next explicit Save writes version 5. */
    *out = saved.current;
    out->version = AUDIO_EQ_CONFIG_VERSION;
    old_config_to_rbj(out);
    if (!audio_eq_validate_config(out)) {
      audio_eq_default_config(out);
      ESP_LOGW(TAG, "Ignoring invalid version-4 EQ config");
    } else {
      *saved_as = SAVED_OK;
      ESP_LOGI(TAG, "Version-4 EQ config loaded: bands in Cookbook terms");
    }
  } else if (len == sizeof(saved.v3) && saved.v3.version == 3U) {
    /* Convert in RAM; the next explicit Save writes version 5. Both
     * outputs keep playing the full range (mono), as before. */
    audio_eq_default_config(out);
    out->enabled = saved.v3.enabled;
    out->channel_mode = saved.v3.channel_mode;
    out->left_preamp_db = saved.v3.left_preamp_db;
    out->right_preamp_db = saved.v3.right_preamp_db;
    out->left = saved.v3.left;
    out->right = saved.v3.right;
    old_config_to_rbj(out);
    if (!audio_eq_validate_config(out)) {
      audio_eq_default_config(out);
      ESP_LOGW(TAG, "Ignoring invalid version-3 EQ config");
    } else {
      *saved_as = SAVED_OK;
      ESP_LOGI(TAG, "Version-3 EQ config loaded: outputs mono (full range)");
    }
  } else if (len == sizeof(saved.v2) && saved.v2.version == 2U) {
    /* Convert in RAM; the next explicit Save writes version 5. */
    audio_eq_default_config(out);
    out->enabled = saved.v2.enabled;
    out->channel_mode = saved.v2.channel_mode;
    out->left_preamp_db = saved.v2.preamp_db;
    out->right_preamp_db = saved.v2.preamp_db;
    out->left = saved.v2.left;
    out->right = saved.v2.right;
    old_config_to_rbj(out);
    if (!audio_eq_validate_config(out)) {
      audio_eq_default_config(out);
      ESP_LOGW(TAG, "Ignoring invalid version-2 EQ config");
    } else {
      *saved_as = SAVED_OK;
      ESP_LOGI(TAG, "Shared preamp migrated to both output channels");
    }
  } else {
    ESP_LOGW(TAG, "Ignoring invalid/old EQ config (size=%u)",
             (unsigned)len);
  }

  return ESP_OK;
}

static esp_err_t audio_eq_load_config(audio_eq_config_t *out) {
  saved_t saved;
  return load_config(out, &saved);
}

static bool wiring_valid(const wiring_t *w) {
  if (w->version != WIRING_VERSION || w->wired >= AUDIO_EQ_WIRED_COUNT) return false;
  if (w->wired != AUDIO_EQ_WIRED_BIAMP) return true;
  return w->tweeter_output <= 1U &&
         (w->xover_slope_db == 12U || w->xover_slope_db == 24U || w->xover_slope_db == 48U) &&
         w->invert_mask <= 3U && eq_is_finite(w->xover_hz) &&
         w->xover_hz >= AUDIO_EQ_XOVER_MIN_HZ && w->xover_hz <= AUDIO_EQ_XOVER_MAX_HZ &&
         delay_valid(w->left_delay_ms) && delay_valid(w->right_delay_ms);
}

static saved_t load_wiring(wiring_t *w) {
  nvs_handle_t h;
  size_t len = sizeof(*w);
  memset(w, 0, sizeof(*w));
  esp_err_t err = nvs_open(EQ_NS, NVS_READONLY, &h);
  if (err == ESP_OK) {
    err = nvs_get_blob(h, WIRING_KEY, w, &len);
    nvs_close(h);
  }
  if (err == ESP_ERR_NVS_NOT_FOUND) return SAVED_NONE;
  if (err == ESP_OK && len == sizeof(*w) && wiring_valid(w)) return SAVED_OK;
  ESP_LOGW(TAG, "What is wired to the outputs could not be read: %s", esp_err_to_name(err));
  memset(w, 0, sizeof(*w));
  return SAVED_BAD;
}

static wiring_t wiring_of(const audio_eq_config_t *c) {
  wiring_t w = {.version = WIRING_VERSION, .wired = AUDIO_EQ_WIRED_FULL};
  if (c->output_mode == AUDIO_EQ_OUTPUT_BIAMP) {
    w.wired = AUDIO_EQ_WIRED_BIAMP;
    w.tweeter_output = c->tweeter_output;
    w.xover_slope_db = c->xover_slope_db;
    w.invert_mask = c->invert_mask;
    w.xover_hz = c->xover_hz;
    w.left_delay_ms = c->left_delay_ms;
    w.right_delay_ms = c->right_delay_ms;
  }
  return w;
}

/* The caller holds s_save_mutex, or nothing else runs yet. */
static esp_err_t write_wiring(const wiring_t *w) {
  eq_lock();
  const bool same = memcmp(&s_wiring, w, sizeof(*w)) == 0;
  eq_unlock();
  if (same) return ESP_OK;
  nvs_handle_t h;
  esp_err_t err = nvs_open(EQ_NS, NVS_READWRITE, &h);
  if (err != ESP_OK) return err;
  err = nvs_set_blob(h, WIRING_KEY, w, sizeof(*w));
  if (err == ESP_OK) err = nvs_commit(h);
  nvs_close(h);
  if (err != ESP_OK) return err;
  eq_lock();
  s_wiring = *w;
  eq_unlock();
  return ESP_OK;
}

/* At the start, before any sound: what may play. The EQ (or its defaults) is
 * in s_eq.plan.config. A tweeter is taken for granted wherever something says
 * there is one, and where nothing can be trusted both outputs stay silent. */
static void start_outputs(saved_t eq, bool board_in_use) {
  audio_eq_config_t *c = &s_eq.plan.config;
  const bool biamp = eq == SAVED_OK && c->output_mode == AUDIO_EQ_OUTPUT_BIAMP;
  wiring_t w;
  const saved_t known = load_wiring(&w);
  if (known == SAVED_OK) s_wiring = w;
  const bool wired_biamp = known == SAVED_OK && w.wired == AUDIO_EQ_WIRED_BIAMP;
  bool keep = false;

  if (biamp && wired_biamp && w.tweeter_output != c->tweeter_output) {
    s_silent = true; /* a save was cut off half way: which one is right? */
    memset(&s_wiring, 0, sizeof(s_wiring));
  } else if (biamp) {
    w = wiring_of(c);
    keep = true;
  } else if (wired_biamp) {
    audio_eq_default_config(c);
    c->output_mode = AUDIO_EQ_OUTPUT_BIAMP;
    c->tweeter_output = w.tweeter_output;
    c->xover_slope_db = w.xover_slope_db;
    c->invert_mask = w.invert_mask;
    c->xover_hz = w.xover_hz;
    c->left_delay_ms = w.left_delay_ms;
    c->right_delay_ms = w.right_delay_ms;
    s_eq_lost = true;
  } else if (known == SAVED_OK && w.wired == AUDIO_EQ_WIRED_FULL) {
    s_eq_lost = eq == SAVED_BAD;
  } else if (known == SAVED_NONE &&
             (eq == SAVED_OK || (eq == SAVED_NONE && board_in_use))) {
    w = wiring_of(c); /* a speaker from before this record: as until now */
    keep = true;
  } else {
    s_silent = true;
    if (known == SAVED_NONE) {
      /* Written now: once Wi-Fi is saved the board no longer looks new. */
      w = (wiring_t){.version = WIRING_VERSION, .wired = AUDIO_EQ_WIRED_UNKNOWN};
      keep = true;
    }
  }

  if (keep) {
    const esp_err_t err = write_wiring(&w);
    if (err != ESP_OK)
      ESP_LOGW(TAG, "What is wired to the outputs is not saved: %s", esp_err_to_name(err));
  }
  if (s_silent)
    ESP_LOGW(TAG, "Both outputs are silent: choose what is connected on the EQ page");
  else if (s_eq_lost)
    ESP_LOGW(TAG, "The saved EQ could not be used: %s",
             wired_biamp ? "playing with the saved crossover only" : "playing without EQ");
}

/* Caller holds the lock. The configuration drives the outputs as the user
 * said they are wired; for an apply also as it plays now (it was confirmed
 * when it was first applied). */
static bool outputs_known(const audio_eq_config_t *config, bool save) {
  if (s_silent) return false;
  if (s_wiring.wired == AUDIO_EQ_WIRED_FULL) return true;
  const bool biamp = config->output_mode == AUDIO_EQ_OUTPUT_BIAMP;
  if (s_wiring.wired == AUDIO_EQ_WIRED_BIAMP && biamp &&
      config->tweeter_output == s_wiring.tweeter_output)
    return true;
  if (save) return false;
  const audio_eq_config_t *now = s_eq.next_pending ? &s_eq.next.config : &s_eq.plan.config;
  return config->output_mode == now->output_mode &&
         (!biamp || config->tweeter_output == now->tweeter_output);
}

void audio_eq_get_outputs(audio_eq_outputs_t *out) {
  if (!out) return;
  eq_lock();
  out->wired = (audio_eq_wired_t)s_wiring.wired;
  out->tweeter_output =
      s_wiring.wired == AUDIO_EQ_WIRED_BIAMP ? (int)s_wiring.tweeter_output : -1;
  out->biamp = (s_eq.next_pending ? s_eq.next.config : s_eq.plan.config).output_mode ==
               AUDIO_EQ_OUTPUT_BIAMP;
  out->silent = s_silent;
  out->eq_lost = s_eq_lost;
  eq_unlock();
}

bool audio_eq_silent(void) {
  eq_lock();
  const bool silent = s_silent;
  eq_unlock();
  return silent;
}

/* Output each output's saved chain must still come from (audio_eq_move_outputs),
 * and the mutex that keeps two savers apart. */
static uint8_t s_moved_from[2] = {0U, 1U};
static SemaphoreHandle_t s_save_mutex;

static void swap_bytes(void *a, void *b, size_t n) {
  uint8_t *x = a, *y = b;
  while (n--) {
    const uint8_t v = *x;
    *x++ = *y;
    *y++ = v;
  }
}

static void move_outputs(audio_eq_config_t *c, int left_from, int right_from) {
  if (left_from == 1 && right_from == 0) {
    swap_bytes(&c->left, &c->right, sizeof(c->left));
    swap_bytes(&c->left_preamp_db, &c->right_preamp_db, sizeof(c->left_preamp_db));
  } else if (left_from == 1) {
    c->left = c->right;
    c->left_preamp_db = c->right_preamp_db;
  } else if (right_from == 0) {
    c->right = c->left;
    c->right_preamp_db = c->left_preamp_db;
  }
}

static esp_err_t write_config(const audio_eq_config_t *config) {
  nvs_handle_t h;
  esp_err_t err = nvs_open(EQ_NS, NVS_READWRITE, &h);
  if (err != ESP_OK) return err;
  err = nvs_set_blob(h, EQ_KEY, config, sizeof(*config));
  if (err == ESP_OK) err = nvs_commit(h);
  nvs_close(h);
  return err;
}

esp_err_t audio_eq_save_config(const audio_eq_config_t *config, bool confirmed) {
  if (!audio_eq_validate_config(config)) return ESP_ERR_INVALID_ARG;
  xSemaphoreTake(s_save_mutex, portMAX_DELAY);
  eq_lock();
  const bool allowed = confirmed || outputs_known(config, true);
  eq_unlock();
  /* The EQ first: power lost between the two leaves a pair of records that
   * start_outputs() plays as bi-amp or keeps silent, never as full range. */
  esp_err_t err = allowed ? write_config(config) : ESP_ERR_NOT_ALLOWED;
  if (err == ESP_OK) {
    eq_lock();
    s_moved_from[0] = 0U;
    s_moved_from[1] = 1U;
    s_eq_lost = false;
    eq_unlock();
    const wiring_t w = wiring_of(config);
    err = write_wiring(&w);
  }
  xSemaphoreGive(s_save_mutex);
  return err;
}

static esp_err_t apply_config(const audio_eq_config_t *config, bool confirmed);

esp_err_t audio_eq_move_outputs(int left_from, int right_from) {
  if (left_from < 0 || left_from > 1 || right_from < 0 || right_from > 1)
    return ESP_ERR_INVALID_ARG;
  if (left_from == 0 && right_from == 1) return ESP_OK;
  audio_eq_config_t *c = malloc(sizeof(*c));
  if (!c) return ESP_ERR_NO_MEM;
  esp_err_t err = audio_eq_get_active_config(c);
  if (err == ESP_OK) {
    move_outputs(c, left_from, right_from);
    err = apply_config(c, false);
  }
  free(c);
  if (err != ESP_OK) return err;
  eq_lock();
  const uint8_t was[2] = {s_moved_from[0], s_moved_from[1]};
  s_moved_from[0] = was[left_from];
  s_moved_from[1] = was[right_from];
  eq_unlock();
  return ESP_OK;
}

/* Caller holds s_save_mutex. */
static esp_err_t save_moved_locked(void) {
  eq_lock();
  const uint8_t from[2] = {s_moved_from[0], s_moved_from[1]};
  s_moved_from[0] = 0U;
  s_moved_from[1] = 1U;
  eq_unlock();
  esp_err_t err = ESP_OK;
  if (from[0] != 0U || from[1] != 1U) {
    audio_eq_config_t *c = malloc(sizeof(*c));
    err = c ? audio_eq_load_config(c) : ESP_ERR_NO_MEM;
    if (err == ESP_OK) {
      move_outputs(c, from[0], from[1]);
      err = write_config(c);
    }
    free(c);
  }
  return err;
}

esp_err_t audio_eq_save_moved(void) {
  xSemaphoreTake(s_save_mutex, portMAX_DELAY);
  const esp_err_t err = save_moved_locked();
  xSemaphoreGive(s_save_mutex);
  return err;
}

static void take_output(audio_eq_config_t *to, int output, const audio_eq_config_t *from) {
  to->enabled = from->enabled;
  if (output == 0) {
    to->left = from->left;
    to->left_preamp_db = from->left_preamp_db;
  } else {
    to->right = from->right;
    to->right_preamp_db = from->right_preamp_db;
  }
}

esp_err_t audio_eq_apply_output(int output, const audio_eq_config_t *config) {
  if (output < 0 || output > 1 || !audio_eq_validate_config(config)) return ESP_ERR_INVALID_ARG;
  if (audio_eq_silent()) return ESP_ERR_NOT_ALLOWED;
  audio_eq_config_t *c = malloc(sizeof(*c));
  if (!c) return ESP_ERR_NO_MEM;
  esp_err_t err = audio_eq_get_active_config(c);
  if (err == ESP_OK) {
    take_output(c, output, config);
    err = apply_config(c, false);
  }
  free(c);
  return err;
}

esp_err_t audio_eq_save_output(int output, const audio_eq_config_t *config) {
  if (output < 0 || output > 1 || !audio_eq_validate_config(config)) return ESP_ERR_INVALID_ARG;
  if (audio_eq_silent()) return ESP_ERR_NOT_ALLOWED;
  audio_eq_config_t *c = malloc(sizeof(*c));
  if (!c) return ESP_ERR_NO_MEM;
  xSemaphoreTake(s_save_mutex, portMAX_DELAY);
  /* First what a changed role still has to move in the saved one. */
  esp_err_t err = save_moved_locked();
  if (err == ESP_OK) err = audio_eq_load_config(c);
  if (err == ESP_OK) {
    take_output(c, output, config);
    err = write_config(c);
  }
  if (err == ESP_OK) {
    eq_lock();
    s_eq_lost = false;
    eq_unlock();
  }
  xSemaphoreGive(s_save_mutex);
  free(c);
  return err;
}

static bool calc_biquad(audio_eq_filter_type_t type, float frequency_hz,
                        float peak_gain_db, float q, int sample_rate,
                        biquad_coeff_t *out) {
  if (!out || sample_rate <= 0 || frequency_hz <= 0.0f ||
      frequency_hz >= ((float)sample_rate * 0.5f) || q <= 0.0f) {
    return false;
  }

  /* Robert Bristow-Johnson's Audio EQ Cookbook, as REW's Generic equaliser
   * computes its filters: the same frequency, gain and Q give the same curve
   * at the same sample rate. Normalised with the stream rate (44.1 or
   * 48 kHz), in double; a0 is divided out. */
  const double w0 = 2.0 * M_PI * (double)frequency_hz / (double)sample_rate;
  const double cs = cos(w0);
  const double alpha = sin(w0) / (2.0 * (double)q);
  const double A = pow(10.0, (double)peak_gain_db / 40.0);
  double b0, b1, b2, a0, a1, a2;

  switch (type) {
    case AUDIO_EQ_FILTER_LP:
      b0 = (1.0 - cs) / 2.0;
      b1 = 1.0 - cs;
      b2 = b0;
      a0 = 1.0 + alpha;
      a1 = -2.0 * cs;
      a2 = 1.0 - alpha;
      break;

    case AUDIO_EQ_FILTER_HP:
      b0 = (1.0 + cs) / 2.0;
      b1 = -(1.0 + cs);
      b2 = b0;
      a0 = 1.0 + alpha;
      a1 = -2.0 * cs;
      a2 = 1.0 - alpha;
      break;

    case AUDIO_EQ_FILTER_BP: /* 0 dB at the centre */
      b0 = alpha;
      b1 = 0.0;
      b2 = -alpha;
      a0 = 1.0 + alpha;
      a1 = -2.0 * cs;
      a2 = 1.0 - alpha;
      break;

    case AUDIO_EQ_FILTER_NOTCH:
      b0 = 1.0;
      b1 = -2.0 * cs;
      b2 = 1.0;
      a0 = 1.0 + alpha;
      a1 = -2.0 * cs;
      a2 = 1.0 - alpha;
      break;

    case AUDIO_EQ_FILTER_PK:
      b0 = 1.0 + alpha * A;
      b1 = -2.0 * cs;
      b2 = 1.0 - alpha * A;
      a0 = 1.0 + alpha / A;
      a1 = -2.0 * cs;
      a2 = 1.0 - alpha / A;
      break;

    case AUDIO_EQ_FILTER_LS: {
      const double s = 2.0 * sqrt(A) * alpha;
      b0 = A * ((A + 1.0) - (A - 1.0) * cs + s);
      b1 = 2.0 * A * ((A - 1.0) - (A + 1.0) * cs);
      b2 = A * ((A + 1.0) - (A - 1.0) * cs - s);
      a0 = (A + 1.0) + (A - 1.0) * cs + s;
      a1 = -2.0 * ((A - 1.0) + (A + 1.0) * cs);
      a2 = (A + 1.0) + (A - 1.0) * cs - s;
      break;
    }

    case AUDIO_EQ_FILTER_HS: {
      const double s = 2.0 * sqrt(A) * alpha;
      b0 = A * ((A + 1.0) + (A - 1.0) * cs + s);
      b1 = -2.0 * A * ((A - 1.0) + (A + 1.0) * cs);
      b2 = A * ((A + 1.0) + (A - 1.0) * cs - s);
      a0 = (A + 1.0) - (A - 1.0) * cs + s;
      a1 = 2.0 * ((A - 1.0) - (A + 1.0) * cs);
      a2 = (A + 1.0) - (A - 1.0) * cs - s;
      break;
    }

    default:
      return false;
  }

  if (!isfinite(a0) || a0 == 0.0) return false;
  b0 /= a0;
  b1 /= a0;
  b2 /= a0;
  a1 /= a0;
  a2 /= a0;
  if (!isfinite(b0) || !isfinite(b1) || !isfinite(b2) || !isfinite(a1) ||
      !isfinite(a2)) {
    return false;
  }
  out->b0 = (float)b0;
  out->b1 = (float)b1;
  out->b2 = (float)b2;
  out->a1 = (float)a1;
  out->a2 = (float)a2;
  return true;
}

static void reset_eq_state_unlocked(void) {
  memset(s_eq.state, 0, sizeof(s_eq.state));
}

/* Every filter and delay line back to silence (the switch envelope is not
 * touched). */
static void reset_state_unlocked(void) {
  reset_eq_state_unlocked();
  memset(s_eq.xover_state, 0, sizeof(s_eq.xover_state));
  memset(s_eq.delay_line, 0, sizeof(s_eq.delay_line));
  s_eq.delay_pos = 0U;
}

/* The waiting output layout becomes the one that plays, from silence. */
static void install_next_unlocked(void) {
  s_eq.plan = s_eq.next;
  s_eq.next_pending = false;
  s_eq.ready = true;
  reset_state_unlocked();
}

/* The waiting REW overlay becomes the one that plays. The filters start from
 * silence when they are switched on or off. */
static void install_overlay_unlocked(void) {
  if (s_eq.ov_eq_off != s_eq.ov_next_eq_off) reset_eq_state_unlocked();
  s_eq.ov_eq_off = s_eq.ov_next_eq_off;
  s_eq.ov_invert = s_eq.ov_next_invert;
  s_eq.ov_pending = false;
}

void audio_eq_reset_state(void) {
  eq_lock();
  /* A real stop: nothing is playing, so a waiting layout needs no fade. */
  if (s_eq.next_pending) install_next_unlocked();
  if (s_eq.ov_pending) install_overlay_unlocked();
  s_eq.switch_phase = SWITCH_NONE;
  s_eq.switch_gain = 1.0f;
  reset_state_unlocked();
  eq_unlock();
}

static bool prepare_output(const audio_eq_output_config_t *cfg,
                           biquad_coeff_t *coeff, uint8_t *types,
                           uint8_t *slots,
                           uint8_t *active_count, int sample_rate,
                           const char *name) {
  uint8_t active = 0;
  for (uint8_t i = 0; i < cfg->filter_count; ++i) {
    const audio_eq_filter_config_t *f = &cfg->filters[i];
    if (!f->enabled) continue;

    if (f->frequency_hz >= ((float)sample_rate * 0.5f) ||
        !calc_biquad((audio_eq_filter_type_t)f->type, f->frequency_hz,
                     f->gain_db, f->q, sample_rate, &coeff[active])) {
      ESP_LOGE(TAG, "Invalid %s filter %u for %d Hz stream", name,
               (unsigned)(i + 1), sample_rate);
      return false;
    }
    types[active] = f->type;
    slots[active] = i;
    ++active;
  }
  *active_count = active;
  return true;
}

static uint32_t delay_frames(float ms, int sample_rate) {
  if (ms <= 0.0f || sample_rate <= 0) return 0U;
  const double n = floor((double)ms * (double)sample_rate / 1000.0 + 0.5);
  return n >= (double)DELAY_LEN ? DELAY_MASK : (uint32_t)n;
}

/* Calculate everything for one configuration at one sample rate. False (and
 * nothing to play) when a filter is not possible at this rate. */
static bool build_plan(const audio_eq_config_t *config, int sample_rate,
                       eq_plan_t *plan) {
  memset(plan, 0, sizeof(*plan));
  plan->config = *config;
  if (sample_rate <= 0) return false;
  if (!prepare_output(&config->left, plan->coeff[0], plan->type[0],
                      plan->slot[0], &plan->active[0], sample_rate, "left") ||
      !prepare_output(&config->right, plan->coeff[1], plan->type[1],
                      plan->slot[1], &plan->active[1], sample_rate, "right")) {
    return false;
  }
  plan->preamp_gain[0] = powf(10.0f, config->left_preamp_db / 20.0f);
  plan->preamp_gain[1] = powf(10.0f, config->right_preamp_db / 20.0f);

  if (config->output_mode == AUDIO_EQ_OUTPUT_BIAMP) {
    static const float lr2[] = {0.5f};
    static const float lr4[] = {0.70710678f, 0.70710678f};
    static const float lr8[] = {0.54119610f, 1.30656296f, 0.54119610f,
                                1.30656296f};
    const float *q = config->xover_slope_db == 12U   ? lr2
                     : config->xover_slope_db == 48U ? lr8
                                                     : lr4;
    const uint8_t n = config->xover_slope_db == 12U   ? 1U
                      : config->xover_slope_db == 48U ? 4U
                                                      : 2U;
    for (int ch = 0; ch < 2; ++ch) {
      const audio_eq_filter_type_t type = ch == (int)config->tweeter_output
                                              ? AUDIO_EQ_FILTER_HP
                                              : AUDIO_EQ_FILTER_LP;
      for (uint8_t k = 0; k < n; ++k) {
        if (!calc_biquad(type, config->xover_hz, 0.0f, q[k], sample_rate,
                         &plan->xover[ch][k])) {
          ESP_LOGE(TAG, "Invalid crossover for %d Hz stream", sample_rate);
          return false;
        }
      }
    }
    plan->xover_sections = n;
    plan->delay_frames[0] = delay_frames(config->left_delay_ms, sample_rate);
    plan->delay_frames[1] = delay_frames(config->right_delay_ms, sample_rate);
  }
  plan->sample_rate = sample_rate;
  return true;
}

/* A change that cannot be made under running audio without a step: it goes
 * through the fade out / silence / fade in switch. A new crossover frequency
 * alone does not (the filters keep their state, as EQ tweaks do). */
static bool layout_differs(const audio_eq_config_t *a,
                           const audio_eq_config_t *b) {
  if (a->output_mode != b->output_mode) return true;
  if (a->output_mode != AUDIO_EQ_OUTPUT_BIAMP) return false;
  return a->tweeter_output != b->tweeter_output ||
         a->xover_slope_db != b->xover_slope_db ||
         a->invert_mask != b->invert_mask ||
         a->left_delay_ms != b->left_delay_ms ||
         a->right_delay_ms != b->right_delay_ms;
}

static void log_layout(const char *what, const audio_eq_config_t *c) {
  if (c->output_mode != AUDIO_EQ_OUTPUT_BIAMP) {
    AP_LOGI(TAG, "%s: outputs mono (full range on both)", what);
    return;
  }
  AP_LOGI(TAG,
          "%s: outputs bi-amp, tweeter on %s, crossover %.0f Hz LR%u, "
          "invert L=%u R=%u, delay L=%.2f R=%.2f ms",
          what, c->tweeter_output ? "right" : "left", (double)c->xover_hz,
          (unsigned)(c->xover_slope_db / 6U), (unsigned)(c->invert_mask & 1U),
          (unsigned)((c->invert_mask >> 1) & 1U), (double)c->left_delay_ms,
          (double)c->right_delay_ms);
}

static bool prepare_for_rate_unlocked(int sample_rate) {
  if (sample_rate <= 0) return false;
  if (s_eq.ready && s_eq.plan.sample_rate == sample_rate) return true;

  /* A new rate means a new stream (it starts with a fade-in of its own): a
   * waiting layout is simply taken now. */
  if (s_eq.next_pending) {
    s_eq.plan.config = s_eq.next.config;
    s_eq.next_pending = false;
  }
  if (s_eq.ov_pending) install_overlay_unlocked();
  s_eq.switch_phase = SWITCH_NONE;
  s_eq.switch_gain = 1.0f;

  const audio_eq_config_t config = s_eq.plan.config;
  if (!build_plan(&config, sample_rate, &s_eq.plan)) {
    s_eq.ready = false;
    return false;
  }
  s_eq.ready = true;
  reset_state_unlocked();
  AP_LOGI(TAG,
           "Ready: enabled=%u mode=%s left=%u/%u right=%u/%u preamp L=%.2fdB R=%.2fdB sr=%d",
           (unsigned)config.enabled,
           audio_eq_channel_mode_name(
               (audio_eq_channel_mode_t)config.channel_mode),
           (unsigned)s_eq.plan.active[0],
           (unsigned)config.left.filter_count,
           (unsigned)s_eq.plan.active[1],
           (unsigned)config.right.filter_count, config.left_preamp_db,
           config.right_preamp_db, sample_rate);
  log_layout("Ready", &config);
  return true;
}

esp_err_t audio_eq_get_active_config(audio_eq_config_t *out) {
  if (!out) return ESP_ERR_INVALID_ARG;
  eq_lock();
  *out = s_eq.next_pending ? s_eq.next.config : s_eq.plan.config;
  eq_unlock();
  return ESP_OK;
}

void audio_eq_set_measure(bool eq_off, bool invert_tweeter) {
  eq_lock();
  const bool cur_eq_off = s_eq.ov_pending ? s_eq.ov_next_eq_off : s_eq.ov_eq_off;
  const bool cur_invert = s_eq.ov_pending ? s_eq.ov_next_invert : s_eq.ov_invert;
  if (cur_eq_off == eq_off && cur_invert == invert_tweeter) {
    eq_unlock();
    return;
  }
  s_eq.ov_next_eq_off = eq_off;
  s_eq.ov_next_invert = invert_tweeter;
  s_eq.ov_pending = true;
  if (!s_eq.ready) {
    install_overlay_unlocked(); /* nothing is built to play: at once */
  } else if (s_eq.switch_phase == SWITCH_NONE || s_eq.switch_phase == SWITCH_FADE_IN) {
    s_eq.switch_phase = SWITCH_FADE_OUT; /* at the next silence */
  }
  eq_unlock();
  AP_LOGI(TAG, "REW mode: EQ %s, tweeter polarity %s", eq_off ? "off" : "as set",
          invert_tweeter ? "flipped" : "as set");
}

int audio_eq_tweeter_output(void) {
  eq_lock();
  int out = -1;
  if (s_eq.plan.config.output_mode == AUDIO_EQ_OUTPUT_BIAMP)
    out = s_eq.plan.config.tweeter_output;
  else if (s_eq.next_pending &&
           s_eq.next.config.output_mode == AUDIO_EQ_OUTPUT_BIAMP)
    out = s_eq.next.config.tweeter_output;
  eq_unlock();
  return out;
}

esp_err_t audio_eq_apply_config(const audio_eq_config_t *config, bool confirmed) {
  if (!audio_eq_validate_config(config)) return ESP_ERR_INVALID_ARG;
  eq_lock();
  const bool allowed = confirmed || outputs_known(config, false);
  eq_unlock();
  return allowed ? apply_config(config, confirmed) : ESP_ERR_NOT_ALLOWED;
}

/* confirmed: a silent board plays from now on. */
static esp_err_t apply_config(const audio_eq_config_t *config, bool confirmed) {
  if (!audio_eq_validate_config(config)) return ESP_ERR_INVALID_ARG;

  int sample_rate = 0;
  eq_lock();
  sample_rate = s_eq.plan.sample_rate;
  eq_unlock();

  /* Calculated outside the lock (the playout task keeps running) and on the
   * heap (a plan is ~2 KB, too much for the HTTP task's stack). */
  eq_plan_t *built = NULL;
  if (sample_rate > 0) {
    built = malloc(sizeof(*built));
    if (!built) return ESP_ERR_NO_MEM;
    if (!build_plan(config, sample_rate, built)) {
      free(built);
      return ESP_ERR_INVALID_ARG;
    }
  }

  const char *how = "";
  eq_lock();
  const bool opens = s_silent && confirmed;
  if (opens) s_silent = false;
  if (opens && s_eq.ov_pending) install_overlay_unlocked();
  if (!built || s_eq.plan.sample_rate != sample_rate) {
    /* A stream-rate transition raced the HTTP request, or no stream has run
     * yet. Rebuild from the new config on the next decoded PCM block. */
    s_eq.plan.config = *config;
    s_eq.ready = false;
    s_eq.next_pending = false;
    s_eq.switch_phase = SWITCH_NONE;
    s_eq.switch_gain = 1.0f;
    reset_state_unlocked();
    how = " (coefficients deferred until audio)";
  } else if (opens) {
    /* Out of the silence: nothing of the layout before is ever heard. */
    s_eq.next = *built;
    install_next_unlocked();
    s_eq.switch_phase = SWITCH_FADE_IN;
    s_eq.switch_gain = 0.0f;
    how = " (the outputs play now)";
  } else if (s_eq.next_pending ||
             (s_eq.ready && layout_differs(&s_eq.plan.config, config))) {
    /* New output layout under running audio: it waits until the old one
     * has faded out (audio_eq_process). A config sent while one waits
     * replaces it: it is the complete new state. */
    s_eq.next = *built;
    s_eq.next_pending = true;
    if (s_eq.switch_phase == SWITCH_NONE || s_eq.switch_phase == SWITCH_FADE_IN)
      s_eq.switch_phase = SWITCH_FADE_OUT;
    how = " (output layout: switching with a short mute)";
  } else {
    const bool was_ready = s_eq.ready;
    const bool was_enabled = s_eq.plan.config.enabled != 0U;
    const bool mode_changed =
        s_eq.plan.config.channel_mode != config->channel_mode;
    uint8_t old_active[2];
    uint8_t old_type[2][AUDIO_EQ_MAX_FILTERS_PER_CHANNEL];
    uint8_t old_slot[2][AUDIO_EQ_MAX_FILTERS_PER_CHANNEL];
    memcpy(old_active, s_eq.plan.active, sizeof(old_active));
    memcpy(old_type, s_eq.plan.type, sizeof(old_type));
    memcpy(old_slot, s_eq.plan.slot, sizeof(old_slot));

    s_eq.plan = *built;
    s_eq.ready = true;

    if (!was_ready) {
      reset_state_unlocked();
    } else if (!was_enabled || !config->enabled || mode_changed) {
      /* The filters were not running (or the input routing changed), so the
       * old delay lines are stale: start from silence. The crossover runs
       * whether the EQ is on or not: it keeps its state. */
      reset_eq_state_unlocked();
    } else {
      /* Live tweak while audio is playing. Zeroing the delay lines here would
       * inject a step into the signal (an audible click on every slider
       * move). A biquad in transposed direct form II tolerates coefficient
       * changes, so retain a state only when its configured slot and type
       * still occupy the same active position. Enabling/disabling an earlier
       * filter shifts this position and changes its cascade input. The
       * crossover (same layout, maybe a new frequency) keeps its state. */
      for (int ch = 0; ch < 2; ++ch) {
        for (uint8_t i = 0; i < AUDIO_EQ_MAX_FILTERS_PER_CHANNEL; ++i) {
          if (i >= s_eq.plan.active[ch] || i >= old_active[ch] ||
              s_eq.plan.type[ch][i] != old_type[ch][i] ||
              s_eq.plan.slot[ch][i] != old_slot[ch][i])
            memset(&s_eq.state[ch][i], 0, sizeof(s_eq.state[ch][i]));
        }
      }
    }
  }
  eq_unlock();
  free(built);

  AP_LOGI(TAG,
           "Live apply: enabled=%u mode=%s left=%u right=%u preamp L=%.2fdB R=%.2fdB%s",
           (unsigned)config->enabled,
           audio_eq_channel_mode_name(
               (audio_eq_channel_mode_t)config->channel_mode),
           (unsigned)config->left.filter_count,
           (unsigned)config->right.filter_count, config->left_preamp_db,
           config->right_preamp_db, how);
  log_layout("Live apply", config);
  return ESP_OK;
}

esp_err_t audio_eq_init(bool board_in_use) {
  if (!s_eq_mutex) {
    s_eq_mutex = xSemaphoreCreateMutex();
    if (!s_eq_mutex) return ESP_ERR_NO_MEM;
  }
  if (!s_save_mutex) {
    s_save_mutex = xSemaphoreCreateMutex();
    if (!s_save_mutex) return ESP_ERR_NO_MEM;
  }
  memset(&s_eq, 0, sizeof(s_eq));
  s_eq.switch_gain = 1.0f;
  memset(&s_wiring, 0, sizeof(s_wiring));
  s_silent = false;
  s_eq_lost = false;
  saved_t saved;
  esp_err_t err = load_config(&s_eq.plan.config, &saved);
  if (err != ESP_OK) {
    audio_eq_default_config(&s_eq.plan.config);
    ESP_LOGW(TAG, "EQ config load failed: %s; using defaults",
             esp_err_to_name(err));
  }
  start_outputs(saved, board_in_use);
  const audio_eq_config_t *c = &s_eq.plan.config;
  ESP_LOGI(TAG,
           "Config loaded: enabled=%u mode=%s left=%u right=%u preamp L=%.2fdB R=%.2fdB",
           (unsigned)c->enabled,
           audio_eq_channel_mode_name((audio_eq_channel_mode_t)c->channel_mode),
           (unsigned)c->left.filter_count, (unsigned)c->right.filter_count,
           c->left_preamp_db, c->right_preamp_db);
  log_layout("Config loaded", c);
  return ESP_OK;
}

static inline float biquad_process(float x, const biquad_coeff_t *c,
                                   biquad_state_t *state) {
  const float y = c->b0 * x + state->z1;
  state->z1 = c->b1 * x - c->a1 * y + state->z2;
  state->z2 = c->b2 * x - c->a2 * y;
  return y;
}

static inline float process_chain_hot(float x, const biquad_coeff_t *coeff,
                                      biquad_state_t *states,
                                      uint8_t active_count, float preamp_gain) {
  x *= preamp_gain;
  for (uint8_t i = 0; i < active_count; ++i) {
    x = biquad_process(x, &coeff[i], &states[i]);
  }
  return x;
}

/* The EQ works on float PCM (1.0 = full scale, see audio_out_sample.h) and
 * writes float back: nothing is clipped or requantised here. A boost above
 * full scale simply stays above 1.0 until the single saturation right before
 * DMA, so lowering the volume brings it back without distortion. */

/* After digital silence the delay lines decay toward denormal floats, which
 * the FPU handles slowly. Clear values far below the 32-bit LSB (2^-31 of full
 * scale ~ 5e-10) once per block. */
static void flush_tiny_state(biquad_state_t *states, uint8_t count) {
  for (uint8_t i = 0; i < count; ++i) {
    if (fabsf(states[i].z1) < 1e-20f) states[i].z1 = 0.0f;
    if (fabsf(states[i].z2) < 1e-20f) states[i].z2 = 0.0f;
  }
}

static inline void process_stereo_eq(float *pcm, size_t frames) {
  const eq_plan_t *p = &s_eq.plan;
  for (size_t i = 0; i < frames; ++i) {
    const size_t k = i * 2;
    pcm[k] = process_chain_hot(pcm[k], p->coeff[0], s_eq.state[0],
                               p->active[0], p->preamp_gain[0]);
    pcm[k + 1] = process_chain_hot(pcm[k + 1], p->coeff[1], s_eq.state[1],
                                   p->active[1], p->preamp_gain[1]);
  }
}

static inline float source_of(const float *frame,
                              audio_eq_channel_mode_t mode) {
  return mode == AUDIO_EQ_CHANNEL_MONO   ? 0.5f * (frame[0] + frame[1])
         : mode == AUDIO_EQ_CHANNEL_LEFT ? frame[0]
                                         : frame[1];
}

/* One source feeds both independent chains (mono mix, left or right). */
static inline void process_source_eq(float *pcm, size_t frames,
                                     audio_eq_channel_mode_t mode) {
  const eq_plan_t *p = &s_eq.plan;
  for (size_t i = 0; i < frames; ++i) {
    const size_t k = i * 2;
    const float source = source_of(&pcm[k], mode);
    pcm[k] = process_chain_hot(source, p->coeff[0], s_eq.state[0],
                               p->active[0], p->preamp_gain[0]);
    pcm[k + 1] = process_chain_hot(source, p->coeff[1], s_eq.state[1],
                                   p->active[1], p->preamp_gain[1]);
  }
}

/* EQ disabled: only the source selection. The mono mix of two float samples
 * is exact (no rounding back to 16 bits any more). */
static inline void process_source_bypass(float *pcm, size_t frames,
                                         audio_eq_channel_mode_t mode) {
  for (size_t i = 0; i < frames; ++i) {
    const size_t k = i * 2;
    const float source = source_of(&pcm[k], mode);
    pcm[k] = source;
    pcm[k + 1] = source;
  }
}

/* Bi-amp, on each output after its EQ: crossover, polarity, delay. One
 * output at a time, so its sections and state stay in registers. */
static void process_biamp(float *pcm, size_t frames) {
  const eq_plan_t *p = &s_eq.plan;
  const uint8_t n = p->xover_sections;
  for (int ch = 0; ch < 2; ++ch) {
    const biquad_coeff_t *c = p->xover[ch];
    biquad_state_t *st = s_eq.xover_state[ch];
    bool invert = ((p->config.invert_mask >> ch) & 1U) != 0U;
    if (s_eq.ov_invert && ch == (int)p->config.tweeter_output) invert = !invert;
    float *line = s_eq.delay_line[ch];
    const uint32_t d = p->delay_frames[ch];
    uint32_t w = s_eq.delay_pos;
    for (size_t i = 0; i < frames; ++i) {
      float x = pcm[i * 2 + (size_t)ch];
      for (uint8_t k = 0; k < n; ++k) x = biquad_process(x, &c[k], &st[k]);
      if (invert) x = -x;
      line[w] = x;
      pcm[i * 2 + (size_t)ch] = line[(w - d) & DELAY_MASK];
      w = (w + 1U) & DELAY_MASK;
    }
    flush_tiny_state(st, n);
  }
  s_eq.delay_pos = (s_eq.delay_pos + (uint32_t)frames) & DELAY_MASK;
}

/* The output layout switch envelope over this block; at the end of the
 * block that reached silence the waiting layout is installed, from silence:
 * the old one never plays with the new filters and the tweeter output never
 * plays anything that missed its high-pass. */
static void process_switch(float *pcm, size_t frames, int sample_rate) {
  const float out_step = 1000.0f / ((float)SWITCH_FADE_OUT_MS * (float)sample_rate);
  const float in_step = 1000.0f / ((float)SWITCH_FADE_IN_MS * (float)sample_rate);
  uint8_t phase = s_eq.switch_phase;
  float g = s_eq.switch_gain;
  for (size_t i = 0; i < frames; ++i) {
    switch (phase) {
      case SWITCH_FADE_OUT:
        g -= out_step;
        if (g < 0.0f) g = 0.0f;
        break;
      case SWITCH_HUSH:
        g = 0.0f;
        if (s_eq.hush_left > 0U) --s_eq.hush_left;
        else phase = SWITCH_FADE_IN;
        break;
      case SWITCH_FADE_IN:
        g += in_step;
        if (g >= 1.0f) {
          g = 1.0f;
          phase = SWITCH_NONE;
        }
        break;
      default:
        g = 1.0f;
        break;
    }
    pcm[i * 2] *= g;
    pcm[i * 2 + 1] *= g;
  }
  if ((phase == SWITCH_FADE_OUT && g == 0.0f) ||
      (phase == SWITCH_HUSH && (s_eq.next_pending || s_eq.ov_pending))) {
    if (s_eq.next_pending) install_next_unlocked();
    if (s_eq.ov_pending) install_overlay_unlocked();
    phase = SWITCH_HUSH;
    s_eq.hush_left = (uint32_t)((uint64_t)SWITCH_HUSH_MS * (uint32_t)sample_rate / 1000U);
  }
  s_eq.switch_phase = phase;
  s_eq.switch_gain = g;
}

/* Nothing could be prepared for this rate: with bi-amp the tweeter output
 * (of the layout playing or the one waiting) gets silence, never the
 * unfiltered full range. */
static void guard_tweeter(float *pcm, size_t frames) {
  int mask = 0;
  if (s_eq.plan.config.output_mode == AUDIO_EQ_OUTPUT_BIAMP)
    mask |= 1 << s_eq.plan.config.tweeter_output;
  if (s_eq.next_pending &&
      s_eq.next.config.output_mode == AUDIO_EQ_OUTPUT_BIAMP)
    mask |= 1 << s_eq.next.config.tweeter_output;
  if (!mask) return;
  for (size_t i = 0; i < frames; ++i) {
    if (mask & 1) pcm[i * 2] = 0.0f;
    if (mask & 2) pcm[i * 2 + 1] = 0.0f;
  }
}

void audio_eq_prepare(int sample_rate) {
  eq_lock();
  (void)prepare_for_rate_unlocked(sample_rate);
  eq_unlock();
}

static bool s_two_speakers;

void audio_eq_set_two_speakers(bool on) {
  __atomic_store_n(&s_two_speakers, on, __ATOMIC_RELEASE);
}

void audio_eq_process(float *pcm, size_t frames, int channels,
                      int sample_rate) {
  if (!pcm || frames == 0 || channels != 2) return;

  eq_lock();
  const bool prepared = prepare_for_rate_unlocked(sample_rate);
  if (s_silent) {
    memset(pcm, 0, frames * 2U * sizeof(*pcm));
    eq_unlock();
    return;
  }
  if (!prepared) {
    guard_tweeter(pcm, frames);
    eq_unlock();
    return;
  }

  const eq_plan_t *p = &s_eq.plan;
  const audio_eq_channel_mode_t mode =
      __atomic_load_n(&s_two_speakers, __ATOMIC_ACQUIRE)
          ? AUDIO_EQ_CHANNEL_STEREO
          : (audio_eq_channel_mode_t)p->config.channel_mode;

  if (!p->config.enabled || s_eq.ov_eq_off) {
    if (mode != AUDIO_EQ_CHANNEL_STEREO) process_source_bypass(pcm, frames, mode);
  } else if (mode != AUDIO_EQ_CHANNEL_STEREO || p->active[0] != 0U ||
             p->active[1] != 0U || p->preamp_gain[0] != 1.0f ||
             p->preamp_gain[1] != 1.0f) {
    /* (A neutral chain is an exact pass-through, filter state untouched.) */
    if (mode == AUDIO_EQ_CHANNEL_STEREO) {
      process_stereo_eq(pcm, frames);
    } else {
      process_source_eq(pcm, frames, mode);
    }
    flush_tiny_state(s_eq.state[0], p->active[0]);
    flush_tiny_state(s_eq.state[1], p->active[1]);
  }
  /* The crossover is the speaker's only one: it runs with the EQ off too. */
  if (p->config.output_mode == AUDIO_EQ_OUTPUT_BIAMP) process_biamp(pcm, frames);
  if (s_eq.switch_phase != SWITCH_NONE) process_switch(pcm, frames, sample_rate);
  eq_unlock();
}

/* Bi-amp crossover alone: no polarity, no delay. */
static void process_xover_only(float *pcm, size_t frames) {
  const eq_plan_t *p = &s_eq.plan;
  const uint8_t n = p->xover_sections;
  for (int ch = 0; ch < 2; ++ch) {
    const biquad_coeff_t *c = p->xover[ch];
    biquad_state_t *st = s_eq.xover_state[ch];
    for (size_t i = 0; i < frames; ++i) {
      float x = pcm[i * 2 + (size_t)ch];
      for (uint8_t k = 0; k < n; ++k) x = biquad_process(x, &c[k], &st[k]);
      pcm[i * 2 + (size_t)ch] = x;
    }
    flush_tiny_state(st, n);
  }
}

void audio_eq_process_raw(float *pcm, size_t frames, int channels,
                          int sample_rate) {
  if (!pcm || frames == 0 || channels != 2) return;
  eq_lock();
  const bool prepared = prepare_for_rate_unlocked(sample_rate);
  if (s_silent) {
    memset(pcm, 0, frames * 2U * sizeof(*pcm));
  } else if (!prepared) {
    guard_tweeter(pcm, frames);
  } else {
    if (s_eq.plan.config.output_mode == AUDIO_EQ_OUTPUT_BIAMP)
      process_xover_only(pcm, frames);
    /* A layout change waiting: the same switch as for music. */
    if (s_eq.switch_phase != SWITCH_NONE) process_switch(pcm, frames, sample_rate);
  }
  eq_unlock();
}

const char *audio_eq_filter_type_name(audio_eq_filter_type_t type) {
  switch (type) {
    case AUDIO_EQ_FILTER_PK: return "PK";
    case AUDIO_EQ_FILTER_LP: return "LP";
    case AUDIO_EQ_FILTER_HP: return "HP";
    case AUDIO_EQ_FILTER_BP: return "BP";
    case AUDIO_EQ_FILTER_NOTCH: return "NOTCH";
    case AUDIO_EQ_FILTER_LS: return "LS";
    case AUDIO_EQ_FILTER_HS: return "HS";
    default: return "PK";
  }
}

bool audio_eq_filter_type_from_name(const char *name,
                                    audio_eq_filter_type_t *out) {
  if (!name || !out) return false;
  for (int i = 0; i < AUDIO_EQ_FILTER_COUNT; ++i) {
    if (strcasecmp(name, audio_eq_filter_type_name((audio_eq_filter_type_t)i)) == 0) {
      *out = (audio_eq_filter_type_t)i;
      return true;
    }
  }
  return false;
}

const char *audio_eq_channel_mode_name(audio_eq_channel_mode_t mode) {
  switch (mode) {
    case AUDIO_EQ_CHANNEL_STEREO: return "stereo";
    case AUDIO_EQ_CHANNEL_MONO: return "mono";
    case AUDIO_EQ_CHANNEL_LEFT: return "left";
    case AUDIO_EQ_CHANNEL_RIGHT: return "right";
    default: return "stereo";
  }
}

bool audio_eq_channel_mode_from_name(const char *name,
                                     audio_eq_channel_mode_t *out) {
  if (!name || !out) return false;
  for (int i = 0; i < AUDIO_EQ_CHANNEL_COUNT; ++i) {
    if (strcasecmp(name, audio_eq_channel_mode_name((audio_eq_channel_mode_t)i)) == 0) {
      *out = (audio_eq_channel_mode_t)i;
      return true;
    }
  }
  return false;
}

const char *audio_eq_output_mode_name(audio_eq_output_mode_t mode) {
  switch (mode) {
    case AUDIO_EQ_OUTPUT_MONO: return "mono";
    case AUDIO_EQ_OUTPUT_BIAMP: return "biamp";
    default: return "mono";
  }
}

bool audio_eq_output_mode_from_name(const char *name,
                                    audio_eq_output_mode_t *out) {
  if (!name || !out) return false;
  for (int i = 0; i < AUDIO_EQ_OUTPUT_COUNT; ++i) {
    if (strcasecmp(name, audio_eq_output_mode_name((audio_eq_output_mode_t)i)) == 0) {
      *out = (audio_eq_output_mode_t)i;
      return true;
    }
  }
  return false;
}
