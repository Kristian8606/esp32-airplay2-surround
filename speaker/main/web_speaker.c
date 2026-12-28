/* The speaker's own pages and APIs: EQ, loudness, its role, output latency
 * and output mute. */
#include "web_server_internal.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "aac_decoder.h"
#include "airplay_log.h"
#include "audio_eq.h"
#include "audio_loudness.h"
#include "latency_cal.h"
#include "sound_engine.h"
#include "cJSON.h"
#include "esp_http_server.h"
#include "esp_log.h"
#include "sdkconfig.h"
#include "settings.h"
#include "spk_link.h"
#if CONFIG_SPK_AMP_TAS5805M
#include "amp_backend.h"
#include "amp_tas5805m.h"
#include "web_amp.h"
#endif

static const char *TAG = "web_speaker";

extern const uint8_t web_eq_start[] asm("_binary_web_eq_html_start");
extern const uint8_t web_eq_end[] asm("_binary_web_eq_html_end");

static esp_err_t eq_page_handler(httpd_req_t *req) {
  return web_serve_page(req, web_eq_start, web_eq_end);
}

/* ---- Output latency (manual value + optional wired measurement) ---- */
/* ---- Output latency (manual value + optional wired measurement) ---- */
#ifndef CONFIG_AIRPLAY_OUTPUT_LATENCY_US
#define CONFIG_AIRPLAY_OUTPUT_LATENCY_US 0
#endif
static void add_latency_state(cJSON *r) {
  cJSON_AddNumberToObject(r, "latency_us", sound_engine_get_output_latency_us());
  cJSON_AddNumberToObject(r, "default_us", CONFIG_AIRPLAY_OUTPUT_LATENCY_US);
#if CONFIG_AIRPLAY_LATENCY_CAL
  cJSON_AddBoolToObject(r, "measure_available", true);
  cJSON_AddNumberToObject(r, "measure_gpio", CONFIG_AIRPLAY_LATENCY_CAL_GPIO);
  int32_t chirp_db = LATENCY_CAL_LEVEL_DEFAULT_DB;
  (void)settings_get_latency_chirp_db(&chirp_db, LATENCY_CAL_LEVEL_DEFAULT_DB);
  cJSON_AddNumberToObject(r, "chirp_db", chirp_db);
#else
  cJSON_AddBoolToObject(r, "measure_available", false);
#endif
}
static esp_err_t latency_get_handler(httpd_req_t *req) {
  cJSON *r = cJSON_CreateObject();
  cJSON_AddBoolToObject(r, "success", true);
  add_latency_state(r);
  web_send_json(req, r);
  return ESP_OK;
}
static esp_err_t latency_post_handler(httpd_req_t *req) {
  if (!web_admin_ok(req)) return ESP_OK;
  char b[128];
  if (web_recv_json(req, b, sizeof(b)) != ESP_OK) {
    httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST, "Invalid body");
    return ESP_FAIL;
  }
  cJSON *j = cJSON_Parse(b);
  cJSON *r = cJSON_CreateObject();
  esp_err_t e = ESP_ERR_INVALID_ARG;
  cJSON *reset = j ? cJSON_GetObjectItem(j, "reset") : NULL;
  cJSON *v = j ? cJSON_GetObjectItem(j, "latency_us") : NULL;
  cJSON *chirp = j ? cJSON_GetObjectItem(j, "chirp_db") : NULL;
  if (chirp && cJSON_IsNumber(chirp)) {
    long db;
    if (web_json_int(chirp, 1.0, LATENCY_CAL_LEVEL_MIN_DB, LATENCY_CAL_LEVEL_MAX_DB, &db))
      e = settings_set_latency_chirp_db((int32_t)db);
  } else if (reset && cJSON_IsTrue(reset)) {
    e = settings_clear_output_latency();
    if (e == ESP_OK)
      e = sound_engine_set_output_latency_us(CONFIG_AIRPLAY_OUTPUT_LATENCY_US, false);
  } else if (v && cJSON_IsNumber(v)) {
    long us;
    if (web_json_int(v, 1.0, INT32_MIN, INT32_MAX, &us))
      e = sound_engine_set_output_latency_us((int32_t)us, true);
  }
  cJSON_AddBoolToObject(r, "success", e == ESP_OK);
  if (e != ESP_OK)
    cJSON_AddStringToObject(r, "error", e == ESP_ERR_INVALID_ARG
                                            ? (chirp ? "chirp level -40..-12 dBFS"
                                                     : "value out of range (-100000..150000 us)")
                                            : esp_err_to_name(e));
  add_latency_state(r);
  if (j) cJSON_Delete(j);
  web_send_json(req, r);
  return ESP_OK;
}
/* Loudness compensation: settings plus the live state (the page polls it
 * while open and draws the curve from the filter parameters given here). */
static void add_loudness_state(cJSON *r) {
  audio_loudness_status_t st;
  audio_loudness_get_status(&st);
  cJSON_AddBoolToObject(r, "enabled", st.enabled);
  cJSON_AddNumberToObject(r, "reference_db", st.reference_db);
  cJSON_AddNumberToObject(r, "reference_max_db", AUDIO_LOUDNESS_REF_MAX_DB);
  if (st.output_silent) cJSON_AddNullToObject(r, "output_db");
  else cJSON_AddNumberToObject(r, "output_db", roundf(st.output_db * 10.0f) / 10.0f);
  cJSON_AddNumberToObject(r, "correction_db", roundf(st.correction_db * 100.0f) / 100.0f);
  cJSON_AddNumberToObject(r, "sample_rate", AUDIO_LOUDNESS_SAMPLE_RATE);
  cJSON *lo = cJSON_AddObjectToObject(r, "low");
  if (lo) {
    cJSON_AddNumberToObject(lo, "hz", AUDIO_LOUDNESS_LOW_HZ);
    cJSON_AddNumberToObject(lo, "slope", AUDIO_LOUDNESS_LOW_SLOPE);
    cJSON_AddNumberToObject(lo, "db_per_db", AUDIO_LOUDNESS_LOW_DB_PER_DB);
  }
  cJSON *hi = cJSON_AddObjectToObject(r, "high");
  if (hi) {
    cJSON_AddNumberToObject(hi, "hz", AUDIO_LOUDNESS_HIGH_HZ);
    cJSON_AddNumberToObject(hi, "slope", AUDIO_LOUDNESS_HIGH_SLOPE);
    cJSON_AddNumberToObject(hi, "db_per_db", AUDIO_LOUDNESS_HIGH_DB_PER_DB);
  }
}
static esp_err_t loudness_get_handler(httpd_req_t *req) {
  cJSON *r = cJSON_CreateObject();
  cJSON_AddBoolToObject(r, "success", true);
  add_loudness_state(r);
  web_send_json(req, r);
  return ESP_OK;
}
static esp_err_t loudness_post_handler(httpd_req_t *req) {
  char b[96];
  if (web_recv_json(req, b, sizeof(b)) != ESP_OK) {
    httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST, "Invalid body");
    return ESP_FAIL;
  }
  cJSON *j = cJSON_Parse(b);
  cJSON *en = j ? cJSON_GetObjectItem(j, "enabled") : NULL;
  cJSON *ref = j ? cJSON_GetObjectItem(j, "reference_db") : NULL;
  esp_err_t e = ESP_ERR_INVALID_ARG;
  long ref_db;
  if (cJSON_IsBool(en) && web_json_int(ref, 1.0, INT32_MIN, INT32_MAX, &ref_db)) {
    e = audio_loudness_set(cJSON_IsTrue(en), (int32_t)ref_db, true);
  }
  if (j) cJSON_Delete(j);
  cJSON *r = cJSON_CreateObject();
  cJSON_AddBoolToObject(r, "success", e == ESP_OK);
  if (e != ESP_OK)
    cJSON_AddStringToObject(r, "error", e == ESP_ERR_INVALID_ARG
                                            ? "reference out of range (0..20 dB)"
                                            : esp_err_to_name(e));
  add_loudness_state(r);
  web_send_json(req, r);
  return ESP_OK;
}
/* Multichannel experiment: which 5.1/7.1 speaker this receiver plays.
 * {"available", "speaker", "speakers":[{"id","name"}], "active",
 *  "channel", "channels", "label"} */
static void add_speaker_state(cJSON *r) {
#if defined(CONFIG_AIRPLAY_MULTICHANNEL) && CONFIG_AIRPLAY_MULTICHANNEL
  cJSON_AddBoolToObject(r, "available", true);
#else
  cJSON_AddBoolToObject(r, "available", false);
#endif
  cJSON_AddNumberToObject(r, "speaker", aac_decoder_get_speaker());
  /* Two speakers on this board: the right output's (set on the Streamer). */
  if (aac_decoder_get_second() != AAC_SPEAKER_NONE)
    cJSON_AddNumberToObject(r, "second", aac_decoder_get_second());
  cJSON *list = cJSON_AddArrayToObject(r, "speakers");
  for (int s = AAC_SPEAKER_MIX; s < AAC_SPEAKER_COUNT; ++s) {
    cJSON *o = cJSON_CreateObject();
    cJSON_AddNumberToObject(o, "id", s);
    cJSON_AddStringToObject(o, "name", aac_speaker_name(s));
    cJSON_AddItemToArray(list, o);
  }
  int channel = -1, channels = 0;
  char label[16];
  const bool active =
      aac_decoder_get_mc_status(&channel, &channels, label, sizeof(label));
  cJSON_AddBoolToObject(r, "active", active);
  if (active) {
    cJSON_AddNumberToObject(r, "channel", channel);
    cJSON_AddNumberToObject(r, "channels", channels);
    cJSON_AddStringToObject(r, "label", label);
  }
}
static esp_err_t speaker_get_handler(httpd_req_t *req) {
  cJSON *r = cJSON_CreateObject();
  cJSON_AddBoolToObject(r, "success", true);
  add_speaker_state(r);
  web_send_json(req, r);
  return ESP_OK;
}
static esp_err_t speaker_post_handler(httpd_req_t *req) {
  char b[64];
  if (web_recv_json(req, b, sizeof(b)) != ESP_OK) {
    httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST, "Invalid body");
    return ESP_FAIL;
  }
  cJSON *j = cJSON_Parse(b);
  cJSON *sp = j ? cJSON_GetObjectItem(j, "speaker") : NULL;
  esp_err_t e = ESP_ERR_INVALID_ARG;
  if (cJSON_IsNumber(sp) && sp->valueint >= AAC_SPEAKER_MIX &&
      sp->valueint < AAC_SPEAKER_COUNT) {
    const int was = aac_decoder_get_speaker(), was_second = aac_decoder_get_second();
    const bool was_two = was_second != AAC_SPEAKER_NONE;
    aac_decoder_set_speaker(sp->valueint);
    spk_link_eq_follow(was, was_second);
    e = settings_set_mc_speaker(sp->valueint);
    if (was_two && e == ESP_OK)
      e = settings_set_second_speaker(AAC_SPEAKER_NONE, 0, 0);
    spk_link_config_changed();
  }
  if (j) cJSON_Delete(j);
  cJSON *r = cJSON_CreateObject();
  cJSON_AddBoolToObject(r, "success", e == ESP_OK);
  if (e != ESP_OK)
    cJSON_AddStringToObject(r, "error", e == ESP_ERR_INVALID_ARG
                                            ? "speaker out of range"
                                            : esp_err_to_name(e));
  add_speaker_state(r);
  web_send_json(req, r);
  return ESP_OK;
}
static esp_err_t latency_measure_handler(httpd_req_t *req) {
  if (!web_admin_ok(req)) return ESP_OK;
  /* optional body {"audible":false}; default: switch the amplifier on */
  bool audible = true;
  if (req->content_len > 0 && req->content_len < 64) {
    char b[64];
    if (web_recv_json(req, b, sizeof(b)) == ESP_OK) {
      cJSON *j = cJSON_Parse(b);
      cJSON *a = j ? cJSON_GetObjectItem(j, "audible") : NULL;
      if (a && cJSON_IsBool(a)) audible = cJSON_IsTrue(a);
      if (j) cJSON_Delete(j);
    }
  }
  /* Same lifecycle as the Wi-Fi scan: stop the link to the Streamer,
   * release the audio memory, measure, restore. */
  bool restore = false;
  if (web_audio_pause(req, "Latency test", &restore) != ESP_OK) {
    return ESP_FAIL;
  }
  if (restore) web_log_memory("latency-test-released");
  latency_cal_result_t res;
  /* The chirp's level from the page (NVS, read here in the HTTP task). */
  int32_t chirp_db = LATENCY_CAL_LEVEL_DEFAULT_DB;
  (void)settings_get_latency_chirp_db(&chirp_db, LATENCY_CAL_LEVEL_DEFAULT_DB);
  latency_cal_set_level_db((int)chirp_db);
  ESP_LOGI(TAG, "latency test chirps at %d dBFS peak", (int)chirp_db);
  esp_err_t e = sound_engine_measure_output_latency(&res, audible);
  if (restore && web_audio_resume(req, "Latency test") != ESP_OK) {
    return ESP_FAIL;
  }
  cJSON *r = cJSON_CreateObject();
  cJSON_AddBoolToObject(r, "success", e == ESP_OK && res.ok);
  if (e == ESP_OK && res.ok) {
    /* A successful measurement becomes the saved value. */
    esp_err_t se = sound_engine_set_output_latency_us(res.latency_us, true);
    cJSON_AddBoolToObject(r, "saved", se == ESP_OK);
  }
  cJSON_AddNumberToObject(r, "measured_us", res.latency_us);
  cJSON_AddNumberToObject(r, "spread_us", res.spread_us);
  cJSON_AddNumberToObject(r, "valid_bursts", res.valid_bursts);
  cJSON_AddNumberToObject(r, "bursts_total", LATENCY_CAL_BURSTS);
  cJSON_AddNumberToObject(r, "correlation", res.corr);
  cJSON_AddNumberToObject(r, "amplitude", res.amplitude);
  cJSON_AddBoolToObject(r, "inverted", res.inverted);
  if (!(e == ESP_OK && res.ok))
    cJSON_AddStringToObject(r, "error", res.error ? res.error : esp_err_to_name(e));
  add_latency_state(r);
  web_send_json(req, r);
  return ESP_OK;
}

static void eq_output_to_json(const audio_eq_output_config_t *output,
                              cJSON *array) {
  for (uint8_t i = 0; i < output->filter_count; ++i) {
    const audio_eq_filter_config_t *f = &output->filters[i];
    cJSON *item = cJSON_CreateObject();
    cJSON_AddBoolToObject(item, "enabled", f->enabled != 0);
    cJSON_AddStringToObject(
        item, "type",
        audio_eq_filter_type_name((audio_eq_filter_type_t)f->type));
    cJSON_AddNumberToObject(item, "frequency_hz", f->frequency_hz);
    cJSON_AddNumberToObject(item, "gain_db", f->gain_db);
    cJSON_AddNumberToObject(item, "q", f->q);
    cJSON_AddItemToArray(array, item);
  }
}

static void eq_config_to_json(const audio_eq_config_t *cfg, cJSON *root) {
  /* What the bands mean (audio_eq.h): the RBJ Cookbook's, as in REW. A
   * Streamer page that computes filters checks this before it sends any. */
  cJSON_AddStringToObject(root, "biquads", "rbj");
  cJSON_AddBoolToObject(root, "enabled", cfg->enabled != 0);
  cJSON_AddStringToObject(
      root, "channel_mode",
      audio_eq_channel_mode_name((audio_eq_channel_mode_t)cfg->channel_mode));
  cJSON_AddNumberToObject(root, "left_preamp_db", cfg->left_preamp_db);
  cJSON_AddNumberToObject(root, "right_preamp_db", cfg->right_preamp_db);
  cJSON *left = cJSON_AddArrayToObject(root, "left_filters");
  cJSON *right = cJSON_AddArrayToObject(root, "right_filters");
  eq_output_to_json(&cfg->left, left);
  eq_output_to_json(&cfg->right, right);
  /* The amplifier outputs (used in bi-amp only, always reported). */
  cJSON_AddStringToObject(
      root, "output_mode",
      audio_eq_output_mode_name((audio_eq_output_mode_t)cfg->output_mode));
  cJSON_AddStringToObject(root, "tweeter_output",
                          cfg->tweeter_output ? "right" : "left");
  cJSON_AddNumberToObject(root, "crossover_hz", cfg->xover_hz);
  cJSON_AddNumberToObject(root, "crossover_slope_db", cfg->xover_slope_db);
  cJSON_AddBoolToObject(root, "left_invert", (cfg->invert_mask & 1U) != 0U);
  cJSON_AddBoolToObject(root, "right_invert", (cfg->invert_mask & 2U) != 0U);
  cJSON_AddNumberToObject(root, "left_delay_ms", cfg->left_delay_ms);
  cJSON_AddNumberToObject(root, "right_delay_ms", cfg->right_delay_ms);
}

/* What is wired to the outputs (audio_eq.h), for the page's questions. */
static void eq_wiring_to_json(cJSON *root) {
  static const char *const names[] = {"unknown", "full", "biamp"};
  audio_eq_outputs_t o;
  audio_eq_get_outputs(&o);
  cJSON_AddStringToObject(root, "wired", names[o.wired]);
  if (o.tweeter_output >= 0)
    cJSON_AddStringToObject(root, "wired_tweeter", o.tweeter_output ? "right" : "left");
  cJSON_AddBoolToObject(root, "silent", o.silent);
  cJSON_AddBoolToObject(root, "eq_lost", o.eq_lost);
#if CONFIG_SPK_AMP_TAS5805M
  /* Its terminals are marked A (left) and B (right). */
  cJSON_AddBoolToObject(root, "outputs_ab", amp_tas5805m_selected());
#endif
}

static void output_mute_to_json(cJSON *root) {
  const uint32_t mask = sound_engine_get_output_mute_mask();
  cJSON_AddBoolToObject(root, "left_muted", (mask & 1U) != 0U);
  cJSON_AddBoolToObject(root, "right_muted", (mask & 2U) != 0U);
}

static esp_err_t output_mute_post_handler(httpd_req_t *req) {
  char body[128];
  if (web_recv_json(req, body, sizeof(body)) != ESP_OK) {
    httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST, "Invalid mute body");
    return ESP_ERR_INVALID_ARG;
  }
  cJSON *root = cJSON_Parse(body);
  const cJSON *channel = cJSON_GetObjectItemCaseSensitive(root, "channel");
  const cJSON *muted = cJSON_GetObjectItemCaseSensitive(root, "muted");
  const bool valid = cJSON_IsObject(root) && cJSON_IsString(channel) &&
      cJSON_IsBool(muted) &&
      (strcmp(channel->valuestring, "left") == 0 ||
       strcmp(channel->valuestring, "right") == 0);
  if (!valid) {
    cJSON_Delete(root);
    httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST, "Invalid mute settings");
    return ESP_ERR_INVALID_ARG;
  }
  const uint32_t ch = strcmp(channel->valuestring, "left") == 0 ? 0U : 1U;
  const bool mute = cJSON_IsTrue(muted);
  cJSON_Delete(root);
  root = cJSON_CreateObject();
  if (!root) {
    httpd_resp_send_err(req, HTTPD_500_INTERNAL_SERVER_ERROR, "Out of memory");
    return ESP_ERR_NO_MEM;
  }
  sound_engine_set_output_muted(ch, mute);
  cJSON_AddBoolToObject(root, "success", true);
  output_mute_to_json(root);
  web_send_json(req, root);
  return ESP_OK;
}

/* ?role=: one of the two speakers on this board, by its role. The output it is
 * on (0 = left, 1 = right), -1 without role=, -2 when no output plays it. */
static int eq_role_output(httpd_req_t *req) {
  char query[48], v[8];
  if (httpd_req_get_url_query_str(req, query, sizeof(query)) != ESP_OK ||
      httpd_query_key_value(query, "role", v, sizeof(v)) != ESP_OK)
    return -1;
  const int role = atoi(v), second = aac_decoder_get_second();
  if (second == AAC_SPEAKER_NONE) return -2;
  return role == aac_decoder_get_speaker() ? 0 : role == second ? 1 : -2;
}

static esp_err_t eq_role_gone(httpd_req_t *req) {
  httpd_resp_set_status(req, "409 Conflict");
  return httpd_resp_sendstr(req, "The board does not play that role now: reload the page");
}

static esp_err_t eq_get_handler(httpd_req_t *req) {
  const int output = eq_role_output(req);
  if (output == -2) return eq_role_gone(req);
  audio_eq_config_t cfg;
  esp_err_t err = audio_eq_get_active_config(&cfg);
  if (err != ESP_OK) {
    httpd_resp_send_err(req, HTTPD_500_INTERNAL_SERVER_ERROR,
                        esp_err_to_name(err));
    return err;
  }

  /* One speaker of two: its EQ alone, as of a speaker on both outputs. */
  if (output == 0) {
    cfg.right = cfg.left;
    cfg.right_preamp_db = cfg.left_preamp_db;
  } else if (output == 1) {
    cfg.left = cfg.right;
    cfg.left_preamp_db = cfg.right_preamp_db;
  }
  cJSON *root = cJSON_CreateObject();
  cJSON_AddBoolToObject(root, "success", true);
  eq_config_to_json(&cfg, root);
  /* A speaker on each output: left and right are two EQs, not one. */
  cJSON_AddBoolToObject(root, "two_speakers", aac_decoder_get_second() != AAC_SPEAKER_NONE);
  eq_wiring_to_json(root);
  output_mute_to_json(root);
  char *out = cJSON_PrintUnformatted(root);
  httpd_resp_set_type(req, "application/json");
  httpd_resp_set_hdr(req, "Cache-Control", "no-store");
  esp_err_t send_err = httpd_resp_sendstr(req, out ? out : "{}");
  free(out);
  cJSON_Delete(root);
  return send_err;
}

static bool json_number(const cJSON *obj, const char *name, float *out) {
  const cJSON *v = cJSON_GetObjectItemCaseSensitive((cJSON *)obj, name);
  if (!cJSON_IsNumber(v) || !out) return false;
  *out = (float)v->valuedouble;
  return true;
}

/* Optional fields of the amplifier outputs: absent = keep the active value,
 * present with a wrong type or value = the whole request is refused (the
 * ranges are checked by audio_eq_validate_config). */
static bool opt_number(const cJSON *obj, const char *name, float *out) {
  const cJSON *v = cJSON_GetObjectItemCaseSensitive((cJSON *)obj, name);
  if (!v) return true;
  if (!cJSON_IsNumber(v)) return false;
  *out = (float)v->valuedouble;
  return true;
}

static bool opt_invert(const cJSON *obj, const char *name, uint8_t bit,
                       uint8_t *mask) {
  const cJSON *v = cJSON_GetObjectItemCaseSensitive((cJSON *)obj, name);
  if (!v) return true;
  if (!cJSON_IsBool(v)) return false;
  if (cJSON_IsTrue(v)) *mask |= bit;
  else *mask &= (uint8_t)~bit;
  return true;
}

static bool parse_eq_outputs(const cJSON *root, audio_eq_config_t *cfg) {
  const cJSON *mode = cJSON_GetObjectItemCaseSensitive((cJSON *)root, "output_mode");
  if (mode) {
    audio_eq_output_mode_t m;
    if (!cJSON_IsString(mode) ||
        !audio_eq_output_mode_from_name(mode->valuestring, &m))
      return false;
    cfg->output_mode = (uint8_t)m;
  }
  const cJSON *tw = cJSON_GetObjectItemCaseSensitive((cJSON *)root, "tweeter_output");
  if (tw) {
    if (!cJSON_IsString(tw)) return false;
    if (strcmp(tw->valuestring, "left") == 0) cfg->tweeter_output = 0U;
    else if (strcmp(tw->valuestring, "right") == 0) cfg->tweeter_output = 1U;
    else return false;
  }
  const cJSON *slope =
      cJSON_GetObjectItemCaseSensitive((cJSON *)root, "crossover_slope_db");
  if (slope) {
    if (!cJSON_IsNumber(slope)) return false;
    const double s = slope->valuedouble;
    if (s != 12.0 && s != 24.0 && s != 48.0) return false;
    cfg->xover_slope_db = (uint8_t)s;
  }
  return opt_number(root, "crossover_hz", &cfg->xover_hz) &&
         opt_invert(root, "left_invert", 1U, &cfg->invert_mask) &&
         opt_invert(root, "right_invert", 2U, &cfg->invert_mask) &&
         opt_number(root, "left_delay_ms", &cfg->left_delay_ms) &&
         opt_number(root, "right_delay_ms", &cfg->right_delay_ms);
}

static bool parse_eq_output(cJSON *array, audio_eq_output_config_t *output) {
  if (!cJSON_IsArray(array) || !output) return false;
  const int count = cJSON_GetArraySize(array);
  if (count < 0 || count > (int)AUDIO_EQ_MAX_FILTERS_PER_CHANNEL) return false;
  output->filter_count = (uint8_t)count;

  for (int i = 0; i < count; ++i) {
    cJSON *item = cJSON_GetArrayItem(array, i);
    if (!cJSON_IsObject(item)) return false;
    cJSON *f_enabled = cJSON_GetObjectItemCaseSensitive(item, "enabled");
    cJSON *type = cJSON_GetObjectItemCaseSensitive(item, "type");
    audio_eq_filter_type_t parsed_type;
    audio_eq_filter_config_t *f = &output->filters[i];
    if (!cJSON_IsBool(f_enabled) || !cJSON_IsString(type) ||
        !audio_eq_filter_type_from_name(type->valuestring, &parsed_type) ||
        !json_number(item, "frequency_hz", &f->frequency_hz) ||
        !json_number(item, "gain_db", &f->gain_db) ||
        !json_number(item, "q", &f->q)) {
      return false;
    }
    f->enabled = cJSON_IsTrue(f_enabled) ? 1U : 0U;
    f->type = (uint8_t)parsed_type;
  }
  return true;
}

/* The outputs' state the Streamer shows (spk_link.c send_config). */
static uint32_t eq_outputs_state(void) {
  audio_eq_outputs_t o;
  audio_eq_get_outputs(&o);
  return (o.biamp ? 1U : 0U) | (o.silent ? 2U : 0U) | (o.eq_lost ? 4U : 0U);
}

static esp_err_t eq_not_confirmed(httpd_req_t *req) {
  httpd_resp_set_status(req, "409 Conflict");
  return httpd_resp_sendstr(
      req, audio_eq_silent()
               ? "This board is silent until you choose what is connected to its outputs, "
                 "on the speaker's EQ page"
               : "The saved Bi-amp drives a tweeter directly: another use of the outputs "
                 "must be confirmed on the speaker's EQ page");
}

static esp_err_t eq_post_handler(httpd_req_t *req) {
  if (req->content_len <= 0 || req->content_len > 16384) {
    httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST, "Invalid EQ body");
    return ESP_FAIL;
  }

  char *body = malloc((size_t)req->content_len + 1U);
  if (!body) {
    httpd_resp_send_err(req, HTTPD_500_INTERNAL_SERVER_ERROR, "Out of memory");
    return ESP_ERR_NO_MEM;
  }
  esp_err_t recv_err = web_recv_json(req, body, (size_t)req->content_len + 1U);
  if (recv_err != ESP_OK) {
    free(body);
    httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST, "Invalid EQ body");
    return recv_err;
  }

  cJSON *root = cJSON_Parse(body);
  free(body);
  if (!root) {
    httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST, "Invalid JSON");
    return ESP_FAIL;
  }

  /* Start from the active config: what the body leaves out is kept (a page
   * that does not know the bi-amp fields must not turn the crossover off). */
  audio_eq_config_t cfg;
  if (audio_eq_get_active_config(&cfg) != ESP_OK ||
      cfg.version != AUDIO_EQ_CONFIG_VERSION)
    audio_eq_default_config(&cfg);
  cJSON *enabled = cJSON_GetObjectItemCaseSensitive(root, "enabled");
  cJSON *mode = cJSON_GetObjectItemCaseSensitive(root, "channel_mode");
  cJSON *left = cJSON_GetObjectItemCaseSensitive(root, "left_filters");
  cJSON *right = cJSON_GetObjectItemCaseSensitive(root, "right_filters");
  audio_eq_channel_mode_t parsed_mode;

  bool valid = cJSON_IsBool(enabled) && cJSON_IsString(mode) &&
               audio_eq_channel_mode_from_name(mode->valuestring, &parsed_mode) &&
               json_number(root, "left_preamp_db", &cfg.left_preamp_db) &&
               json_number(root, "right_preamp_db", &cfg.right_preamp_db) &&
               parse_eq_output(left, &cfg.left) &&
               parse_eq_output(right, &cfg.right) &&
               parse_eq_outputs(root, &cfg);

  if (valid) {
    cfg.enabled = cJSON_IsTrue(enabled) ? 1U : 0U;
    cfg.channel_mode = (uint8_t)parsed_mode;
    valid = audio_eq_validate_config(&cfg);
  }
  /* The user has just said what is wired to the outputs (audio_eq.h). */
  const bool confirmed =
      cJSON_IsTrue(cJSON_GetObjectItemCaseSensitive(root, "outputs_confirmed"));
  cJSON_Delete(root);

  if (!valid) {
    httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST, "Invalid EQ settings");
    return ESP_ERR_INVALID_ARG;
  }
  if (cfg.output_mode == AUDIO_EQ_OUTPUT_BIAMP &&
      aac_decoder_get_second() != AAC_SPEAKER_NONE) {
    httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST,
                        "Two speakers are connected to this board, one per output. "
                        "Set one speaker on the Streamer's page before Bi-amp");
    return ESP_ERR_INVALID_ARG;
  }
#if CONFIG_SPK_AMP_TAS5805M
  if (cfg.output_mode == AUDIO_EQ_OUTPUT_BIAMP && amp_tas5805m_pbtl()) {
    httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST,
                        "The amplifier is set to PBTL (one channel). "
                        "Set it to BTL on the speaker's page before Bi-amp");
    return ESP_ERR_INVALID_ARG;
  }
#endif

  const int output = eq_role_output(req);
  if (output == -2) return eq_role_gone(req);
  char action[12] = "both";
  char query[48];
  if (httpd_req_get_url_query_str(req, query, sizeof(query)) == ESP_OK) {
    (void)httpd_query_key_value(query, "action", action, sizeof(action));
  }

  const bool do_apply = strcmp(action, "save") != 0;
  const bool do_save = strcmp(action, "apply") != 0;
  esp_err_t err = ESP_OK;
  const uint32_t was = eq_outputs_state();
  if (do_apply)
    err = output >= 0 ? audio_eq_apply_output(output, &cfg)
                      : audio_eq_apply_config(&cfg, confirmed);
  if (err == ESP_OK && do_save)
    err = output >= 0 ? audio_eq_save_output(output, &cfg)
                      : audio_eq_save_config(&cfg, confirmed);
  /* The Streamer's page offers two speakers only without bi-amp, and warns
   * about a silent board and a lost EQ. */
  if (eq_outputs_state() != was) spk_link_config_changed();
  if (err == ESP_ERR_NOT_ALLOWED) {
    AP_LOGW(TAG, "EQ refused: the use of the outputs is not confirmed");
    return eq_not_confirmed(req);
  }
  if (err != ESP_OK) {
    httpd_resp_send_err(req, HTTPD_500_INTERNAL_SERVER_ERROR,
                        esp_err_to_name(err));
    return err;
  }

  AP_LOGI(TAG, "EQ%s %s%s", output == 0 ? " of the left output" : output == 1 ? " of the right output" : "",
          do_apply ? "applied" : "", do_save ? (do_apply ? " + saved" : "saved") : "");
  httpd_resp_set_type(req, "application/json");
  char response[96];
  snprintf(response, sizeof(response),
           "{\"success\":true,\"applied\":%s,\"saved\":%s,\"restarting\":false}",
           do_apply ? "true" : "false", do_save ? "true" : "false");
  return httpd_resp_sendstr(req, response);
}

const char *web_role_name(void) { return "speaker"; }

/* "Front Left", without the channel's short name after it. */
static void role_title(int role, char out[24]) {
  strlcpy(out, aac_speaker_name(role), 24);
  char *p = strstr(out, " (");
  if (p) *p = '\0';
}

void web_role_board(cJSON *root) {
  const int second = aac_decoder_get_second();
  char left[24], right[24], role[56], detail[96];
  const char *l = "Left output", *r = "Right output", *outputs;
#if CONFIG_SPK_AMP_TAS5805M
  if (amp_tas5805m_selected()) l = "L (A)", r = "R (B)"; /* as on its terminals */
#endif
  role_title(aac_decoder_get_speaker(), left);
  strlcpy(role, left, sizeof(role));
  audio_eq_outputs_t o;
  audio_eq_get_outputs(&o);
  if (o.silent) {
    outputs = "Outputs not chosen yet";
    strlcpy(detail, "Both are silent", sizeof(detail));
  } else if (o.biamp) {
    audio_eq_config_t cfg;
    const bool swapped = audio_eq_get_active_config(&cfg) == ESP_OK && cfg.tweeter_output != 0U;
    outputs = "Bi-amp";
    snprintf(detail, sizeof(detail), "%s %s · %s %s", l, swapped ? "woofer" : "tweeter", r,
             swapped ? "tweeter" : "woofer");
  } else if (second != AAC_SPEAKER_NONE) {
    role_title(second, right);
    snprintf(role, sizeof(role), "%s + %s", left, right);
    outputs = "Two speakers";
    snprintf(detail, sizeof(detail), "%s %s · %s %s", l, left, r, right);
  } else {
    outputs = "One speaker";
    snprintf(detail, sizeof(detail), "The same sound on %s and %s", l, r);
#if CONFIG_SPK_AMP_TAS5805M
    if (amp_tas5805m_pbtl()) strlcpy(detail, "PBTL: one channel", sizeof(detail));
#endif
  }
  cJSON_AddStringToObject(root, "role", role);
  cJSON_AddStringToObject(root, "outputs", outputs);
  cJSON_AddStringToObject(root, "detail", detail);
}

/* A speaker only looks for the Streamer on mDNS: no name of its own. */
bool web_role_local_name(char *out, size_t len) {
  (void)out;
  (void)len;
  return false;
}

/* A speaker's home page is its settings page. */
esp_err_t web_role_home(httpd_req_t *req) { return web_serve_settings(req); }

/* Before the audio engine is released, the link to the Streamer drops, so no
 * forwarded call reaches the released engine; it reconnects afterwards. */
esp_err_t web_role_source_stop(void) { return spk_link_suspend(); }

bool web_role_source_idle(void) { return spk_link_idle(); }

esp_err_t web_role_source_start(void) {
  spk_link_resume();
  return ESP_OK;
}

void web_role_register(httpd_handle_t server) {
#define REG(U, M, H)                                                     \
  do {                                                                   \
    httpd_uri_t x = {.uri = U, .method = M, .handler = H};               \
    ESP_ERROR_CHECK(httpd_register_uri_handler(server, &x));             \
  } while (0)
  REG("/eq", HTTP_GET, eq_page_handler);
  REG("/api/eq", HTTP_GET, eq_get_handler);
  REG("/api/eq", HTTP_POST, eq_post_handler);
  REG("/api/audio/mute", HTTP_POST, output_mute_post_handler);
  REG("/api/audio/latency", HTTP_GET, latency_get_handler);
  REG("/api/audio/latency", HTTP_POST, latency_post_handler);
  REG("/api/audio/latency/measure", HTTP_POST, latency_measure_handler);
  REG("/api/audio/loudness", HTTP_GET, loudness_get_handler);
  REG("/api/audio/loudness", HTTP_POST, loudness_post_handler);
  REG("/api/audio/speaker", HTTP_GET, speaker_get_handler);
  REG("/api/audio/speaker", HTTP_POST, speaker_post_handler);
#undef REG
#if CONFIG_SPK_AMP_TAS5805M
  web_amp_register(server);
#endif
}
