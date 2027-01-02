#include "strm_calib.h"

#include <math.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdatomic.h>
#include <stdlib.h>
#include <string.h>

#include "airplay_log.h"
#include "sound_engine.h"
#include "cal_chirp.h"
#include "esp_heap_caps.h"
#include "esp_log.h"
#include "esp_random.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "freertos/task.h"
#include "esp_timer.h"
#include "strm_mic.h"
#include "strm_local_src.h"
#include "strm_local_volume.h"
#if CONFIG_STREAMER_USB_PLAYER
#include "strm_player.h"
#endif
#include "strm_radio.h"
#include "strm_rew.h"
#include "strm_speakers.h"
#include "nvs.h"
#include "rtsp_server.h"

static const char *TAG = "strm_calib";

#define CAL_TASK_STACK      6144U
#define CAL_TASK_PRIORITY   3
#define CAL_NOISE_MS        1000
#define CAL_RECORD_MAX_S    10U
/* A chirp run needs less: the speaker's start-up (~1 s), four chirps (the
 * subwoofer's 2.4 s) and their echoes. Shorter when PSRAM has no room for
 * CAL_RECORD_MAX_S in one block (strm_mic_start). */
#define CAL_CHIRP_RECORD_MIN_S 6U
#define CAL_RESULT_WAIT_MS  15000
#define CAL_APPLY_WAIT_US   1500000
#define CAL_SOUND_M_PER_MS  0.343f
/* Ending the sender's session (RTSP stop) takes up to this long. */
#define CAL_SENDER_STOP_MS  8000
/* The chirp is searched from just before it was played to this far after:
 * 60 ms is 20 m of travel; the subwoofer's low-pass adds its own delay. */
#define CAL_SEARCH_WIDE_S   0.060
#define CAL_SEARCH_LOW_S    0.120
#define CAL_SEARCH_EARLY_S  0.002
/* The subwoofer chirp is analysed at 1/8 of the microphone rate. */
#define CAL_LOW_DECIMATE    8U
/* Heard clearly: the recording matches the chirp this well, and the chirps
 * agree on the travel time within this much. */
#define CAL_MIN_MATCH       0.35f
/* A full-range speaker this far above the noise is heard clearly at a poorer
 * match too, when its chirps agree: a bi-amp centre's crossover bends its
 * chirp to 0.32 - 0.39 of a match at 22 dB, louder or not. A speaker without
 * its cable matches 0.12. */
#define CAL_MIN_MATCH_CLEAR 0.22f
#define CAL_CLEAR_SNR_DB    15.0f
#define CAL_MAX_SPREAD_WIDE_MS 0.5f
#define CAL_MAX_SPREAD_LOW_MS  3.0f
/* The direct sound: the first correlation within -12 dB of the strongest
 * (find_chirp). The chirps' own side lobes of the same sign stay below it
 * (-28 dB, the subwoofer's -15.5 dB). Simulated (a reflection 1-5 ms after the direct sound, 30 rooms
 * of 5 speakers per step): at -6 dB, 145 of 150 distances were off by more
 * than 5 cm with the reflection 6-9 dB louder; at -12 dB none up to 12 dB
 * louder, none at low signal-to-noise, and a 2-way speaker (LR4 crossover,
 * 1.5-3.5 kHz) stays within 4 cm of a full-range one either way. A
 * reflection more than 12 dB louder, or an inverted one as loud as the
 * direct sound, still wins. */
#define CAL_FIRST_ARRIVAL_RATIO 0.25f
/* A chirp's own level, only to tell a speaker that is silent from one not
 * heard clearly (the speakers' Level comes from measure_level): the RMS from
 * the chirp's arrival over its length and this much of the room after it.
 * Wide chirps are high-passed first (room rumble). */
#define CAL_LEVEL_TAIL_WIDE_S 0.010
#define CAL_LEVEL_TAIL_LOW_S  0.050
#define CAL_LEVEL_HP_HZ       200.0
/* A full-range speaker's level (measure_level): exponential sweeps, as much
 * energy per octave, compared from CAL_LVL_LO_HZ to CAL_LVL_HI_HZ, where the
 * ear compares speakers best. Below it the room's modes and a small speaker's
 * missing bass would count, above it where the speaker and the microphone
 * point: half of the wide chirp's energy is over 4 kHz. Asked for 700 -
 * 1400 Hz, cal_sweep_custom() plays 350 - 2800 Hz: the band with room for
 * its edges, no more. */
#define CAL_LVL_LO_HZ       500.0
#define CAL_LVL_HI_HZ       2000.0
/* The band's edges, this wide: with sharp ones a peak of the room just at
 * 500 Hz moved a level by 0.8 dB. */
#define CAL_LVL_EDGE_OCT    0.5
#define CAL_LVL_SWEEP_LO_HZ 700U
#define CAL_LVL_SWEEP_HI_HZ 1400U
#define CAL_LVL_SWEEP_MS    1000U
#define CAL_LVL_SWEEPS      2
/* What counts: the direct sound and this much of the room after it, as the
 * ear joins them. On two real speakers at a seat 50, 100 and 400 ms gave the
 * same difference within 0.1 dB. */
#define CAL_LVL_ROOM_S      0.100
#define CAL_LVL_EARLY_S     0.003
/* The noise is read from the same recording, this long after the direct
 * sound, when the room has died down, over CAL_LVL_NOISE_S. */
#define CAL_LVL_NOISE_AT_S  0.500
#define CAL_LVL_NOISE_S     0.100
/* Nothing of it is above 2.4 kHz: read at 1/4 of the microphone rate, and
 * the correlation at every 2nd lag. */
#define CAL_LVL_DECIMATE    4U
#define CAL_LVL_RATE_HZ     (STRM_MIC_RATE_HZ / CAL_LVL_DECIMATE)
#define CAL_LVL_LAG_STEP    2U
/* A level spread over the sweeps beyond this is not trusted. */
#define CAL_MAX_LEVEL_SPREAD_DB 2.0f
/* How far above the noise the sweeps should be, from the chirps: this much
 * more than they, at the level for all speakers (29 - 36 dB measured where
 * 30 - 33 dB were expected). Much less: a noise came in between. */
#define CAL_LVL_OVER_CHIRPS_DB 9.0f
#define CAL_LVL_DISTURBED_DB   10.0f
/* The noise is taken out of the level, and the level is used only this far
 * above it: a noise off by half (3 dB) then moves it by 0.4 dB at most. */
#define CAL_MIN_LEVEL_SNR_DB 10.0f
/* A recording peak at or above this is clipped (the INMP441's full scale is
 * 120 dB SPL): the level reads low, and louder only clips more. */
#define CAL_CLIP_DBFS (-1.0f)
/* Not heard clearly at the loudest level, the chirp's shape not found
 * (match under CAL_MIN_MATCH) and less than this above the noise: the
 * speaker made no sound (a loose cable, an amplifier off), and its note
 * says so. Simulated, a working speaker in a noisy room (-40 dBFS) still
 * matched 0.39 at under 6 dB, a speaker without its cable 0.12. */
#define CAL_SILENT_SNR_DB 6.0f
/* The Test level of the run under way (dBFS peak, tenths), read when it
 * starts. */
static int16_t s_run_test_db10 = STRM_CAL_TEST_DEFAULT_DB10;
#define CAL_AAC_SPEAKER_LFE 3 /* aac_speaker_t of the subwoofer */

static SemaphoreHandle_t s_lock;
static SemaphoreHandle_t s_result_sem;
static strm_cal_status_t s_status;
static _Atomic bool s_running;
/* The CAL_RESULT being waited for (strm_calib_on_result). */
static uint8_t s_wait_mac[6];
static uint8_t s_wait_seq;
static bool s_waiting;
static surround_cal_result_t s_result;
static uint8_t s_seq;

typedef enum {
  CAL_MODE_TEST,
  CAL_MODE_FULL,
  CAL_MODE_SWEEP,
  CAL_MODE_LEVELS,
  CAL_MODE_TOGETHER,
  CAL_MODE_TONE,
} cal_mode_t;
static struct {
  uint8_t mac[6];
  bool raw, per_way;
  strm_cal_sweep_opts_t opts;
} s_sweep_req;
static int s_sweep_readers; /* downloads of the sweep under way (s_lock) */

/* Room EQ keeps recording IDs across reboots. Leave the old 32-bit range
 * free and fit in the 15 significant digits cJSON tries first. */
static uint64_t next_sweep_id(void) {
  const uint64_t hi = esp_random();
  return (UINT64_C(1) << 48) | (hi << 16) |
         (esp_random() & UINT32_C(0xffff));
}

static void set_message(strm_cal_state_t state, const char *fmt, ...)
    __attribute__((format(printf, 2, 3)));
static void set_message(strm_cal_state_t state, const char *fmt, ...) {
  xSemaphoreTake(s_lock, portMAX_DELAY);
  s_status.state = state;
  va_list ap;
  va_start(ap, fmt);
  vsnprintf(s_status.message, sizeof(s_status.message), fmt, ap);
  va_end(ap);
  xSemaphoreGive(s_lock);
  AP_LOGI(TAG, "%s", s_status.message);
}

void strm_calib_on_result(const uint8_t mac[6], const surround_cal_result_t *r) {
  if (!s_lock) return;
  /* The speakers task holds its registry lock here. Never call into that
   * registry while holding s_lock in the calibration task. */
  xSemaphoreTake(s_lock, portMAX_DELAY);
  if (s_waiting && r->seq == s_wait_seq &&
      memcmp(mac, s_wait_mac, sizeof(s_wait_mac)) == 0) {
    s_result = *r;
    s_waiting = false;
    xSemaphoreGive(s_result_sem);
  }
  xSemaphoreGive(s_lock);
}

static float to_db(double v) { return v > 1e-12 ? (float)(20.0 * log10(v)) : -240.0f; }

/* The note when the recording could not start. */
static void mic_note(char *note, size_t size, esp_err_t err) {
  if (err == ESP_ERR_NO_MEM) {
    snprintf(note, size, "No memory for the recording (%u KiB free in one block)",
             (unsigned)(heap_caps_get_largest_free_block(MALLOC_CAP_SPIRAM) / 1024U));
  } else {
    snprintf(note, size, "The microphone could not start: %s", esp_err_to_name(err));
  }
}

/* The chirp at the analysis rate. */
static float *make_reference(cal_chirp_kind_t kind, uint32_t rate, uint32_t *len,
                             double *energy) {
  *len = (uint32_t)ceil(cal_chirp_length_s(kind) * rate);
  float *r = heap_caps_malloc(*len * sizeof(float), MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
  if (!r) return NULL;
  *energy = 0.0;
  for (uint32_t j = 0; j < *len; ++j) {
    r[j] = cal_chirp_value(kind, (double)j / rate);
    *energy += (double)r[j] * r[j];
  }
  return r;
}

typedef struct {
  bool found;
  double index;  /* fractional, at the analysis rate */
  float match;   /* normalised correlation, signed */
} chirp_hit_t;

static double correlate(const float *x, const float *ref, uint32_t len) {
  float acc = 0.0f;
  for (uint32_t j = 0; j < len; ++j) acc += x[j] * ref[j];
  return acc;
}

/* Matched filter over x[0..n): the arrival of the direct sound. The best
 * fit, used before for the time, can be a reflection: normalised by the
 * energy under it, an echo off a wall can fit the chirp's shape better than
 * the direct sound, and one louder than it wins anyway. The direct sound
 * always arrives first. So the time is the strongest correlation, then the
 * first lag of the same sign within CAL_FIRST_ARRIVAL_RATIO of it, and the
 * peak of that run. `match` stays the best fit: how clearly the chirp is
 * heard at all. */
static chirp_hit_t find_chirp(const float *x, uint32_t n, const float *ref,
                              uint32_t len, double ref_energy) {
  chirp_hit_t hit = {0};
  if (n <= len + 2U) return hit;
  const uint32_t lags = n - len;
  float *c = heap_caps_malloc((lags + 1U) * sizeof(float),
                              MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
  if (!c) return hit;
  uint32_t strongest = 0;
  double ex = 0.0; /* energy of x under the reference, sliding */
  for (uint32_t j = 0; j < len; ++j) ex += (double)x[j] * x[j];
  double best_fit = 0.0;
  for (uint32_t lag = 0; lag <= lags; ++lag) {
    if (lag > 0) {
      ex += (double)x[lag + len - 1] * x[lag + len - 1] -
            (double)x[lag - 1] * x[lag - 1];
    }
    c[lag] = (float)correlate(x + lag, ref, len);
    if (fabsf(c[lag]) > fabsf(c[strongest])) strongest = lag;
    const double fit = ex > 0.0 ? c[lag] / sqrt(ex * ref_energy) : 0.0;
    if (fabs(fit) > fabs(best_fit)) best_fit = fit;
  }
  if (c[strongest] == 0.0f) {
    heap_caps_free(c);
    return hit;
  }
  /* The same sign: the chirp's opposite half cycle next to the peak is not
   * an arrival (-10 dB for the wide chirp, -5 dB for the subwoofer's). */
  const float sign = c[strongest] > 0.0f ? 1.0f : -1.0f;
  const float floor_c = fabsf(c[strongest]) * CAL_FIRST_ARRIVAL_RATIO;
  uint32_t lag = 0;
  while (lag < strongest && sign * c[lag] < floor_c) ++lag;
  uint32_t best_lag = lag;
  for (; lag <= lags && sign * c[lag] >= floor_c; ++lag) {
    if (sign * c[lag] > sign * c[best_lag]) best_lag = lag;
  }

  hit.found = true;
  /* Signed like the arrival: a best fit of the other sign (an inverted
   * echo) does not make the speaker inverted. */
  hit.match = (float)(sign * fabs(best_fit));
  /* A parabola through the peak and its neighbours: sub-sample timing. */
  double frac = 0.0;
  if (best_lag > 0U && best_lag < lags) {
    const double a = sign * c[best_lag - 1U];
    const double b = sign * c[best_lag];
    const double d = sign * c[best_lag + 1U];
    const double den = a - 2.0 * b + d;
    if (den < 0.0) frac = 0.5 * (a - d) / den;
    if (frac < -0.5 || frac > 0.5) frac = 0.0;
  }
  hit.index = (double)best_lag + frac;
  heap_caps_free(c);
  return hit;
}

/* A microphone sample (strm_mic.h: 16 bits) at full scale 1.0. */
#define MIC_K (1.0f / STRM_MIC_FULL_SCALE)

/* Mean square of x[from, from + len) after a 2nd-order Butterworth high-pass
 * at hp_hz (0: only the mean removed). The filter runs from x[0], so it has
 * settled by `from`. x is floats (xf) or the microphone's samples (xi). */
static double band_ms(const float *xf, const int16_t *xi, uint32_t n, uint32_t from,
                      uint32_t len, uint32_t rate, double hp_hz) {
  if (from >= n) return 0.0;
  if (from + len > n) len = n - from;
  if (len == 0U) return 0.0;
  double b0 = 1, b1 = 0, b2 = 0, a1 = 0, a2 = 0;
  if (hp_hz > 0.0) {
    const double w = 2.0 * M_PI * hp_hz / (double)rate;
    const double alpha = sin(w) / (2.0 * M_SQRT1_2);
    const double c = cos(w), a0 = 1.0 + alpha;
    b0 = (1.0 + c) / 2.0 / a0;
    b1 = -(1.0 + c) / a0;
    b2 = b0;
    a1 = -2.0 * c / a0;
    a2 = (1.0 - alpha) / a0;
  }
#define BAND_X(i) (xf ? (double)xf[i] : (double)xi[i] * MIC_K)
  double mean = 0.0;
  for (uint32_t i = 0; i < from + len; ++i) mean += BAND_X(i);
  mean /= (double)(from + len);
  double x1 = 0, x2 = 0, y1 = 0, y2 = 0, sq = 0;
  for (uint32_t i = 0; i < from + len; ++i) {
    const double v = BAND_X(i) - mean;
    const double y = b0 * v + b1 * x1 + b2 * x2 - a1 * y1 - a2 * y2;
    x2 = x1;
    x1 = v;
    y2 = y1;
    y1 = y;
    if (i >= from) sq += y * y;
  }
#undef BAND_X
  return sq / (double)len;
}

static double band_mean_square(const float *x, uint32_t n, uint32_t from, uint32_t len,
                               uint32_t rate, double hp_hz) {
  return band_ms(x, NULL, n, from, len, rate, hp_hz);
}

static double band_mean_square16(const int16_t *x, uint32_t n, uint32_t from, uint32_t len,
                                 uint32_t rate, double hp_hz) {
  return band_ms(NULL, x, n, from, len, rate, hp_hz);
}

/* The quiet room's noise as each kind of chirp's level sees it. */
typedef struct {
  double wide_ms; /* mean square high-passed at CAL_LEVEL_HP_HZ */
  double low_ms;  /* mean square averaged down by CAL_LOW_DECIMATE */
  double hf_hz;   /* set by the caller: also high-passed here (0 = not) */
  double hf_ms;   /* a tweeter's band: half the drivers' crossover */
} cal_noise_t;

/* Room noise from a short recording; false when the microphone gives
 * nothing usable. */
static bool measure_noise(float *rms_dbfs, float *peak_dbfs, cal_noise_t *noise,
                          const char **why) {
  if (strm_mic_start(2U, 2U) != ESP_OK) {
    *why = "The microphone could not start";
    return false;
  }
  vTaskDelay(pdMS_TO_TICKS(CAL_NOISE_MS));
  strm_mic_stop();
  uint32_t n = 0;
  const int16_t *x = strm_mic_samples(&n);
  const uint32_t skip = STRM_MIC_RATE_HZ / 10U; /* the microphone's start-up */
  if (!x || n <= skip + STRM_MIC_RATE_HZ / 4U) {
    *why = "No data from the microphone";
    return false;
  }
  double mean = 0.0;
  for (uint32_t i = skip; i < n; ++i) mean += x[i] * MIC_K;
  mean /= (double)(n - skip);
  double sq = 0.0, peak = 0.0;
  for (uint32_t i = skip; i < n; ++i) {
    const double v = x[i] * MIC_K - mean;
    sq += v * v;
    if (fabs(v) > peak) peak = fabs(v);
  }
  *rms_dbfs = to_db(sqrt(sq / (double)(n - skip)));
  *peak_dbfs = to_db(peak);
  noise->wide_ms = band_mean_square16(x, n, skip, n - skip, STRM_MIC_RATE_HZ, CAL_LEVEL_HP_HZ);
  noise->hf_ms = noise->hf_hz > 0.0
                     ? band_mean_square16(x, n, skip, n - skip, STRM_MIC_RATE_HZ, noise->hf_hz)
                     : 0.0;
  /* The subwoofer's: blocks averaged as its recording is (measure_once). */
  const uint32_t m = (n - skip) / CAL_LOW_DECIMATE;
  double lmean = 0.0, lsq = 0.0;
  for (uint32_t i = 0; i < m; ++i) {
    double acc = 0.0;
    for (uint32_t d = 0; d < CAL_LOW_DECIMATE; ++d) acc += x[skip + i * CAL_LOW_DECIMATE + d] * MIC_K;
    acc /= CAL_LOW_DECIMATE;
    lmean += acc;
    lsq += acc * acc;
  }
  lmean /= (double)m;
  noise->low_ms = lsq / (double)m - lmean * lmean;
  if (*rms_dbfs < -110.0f) {
    *why = "No signal from the microphone: check its wiring";
    return false;
  }
  return true;
}

static int cmp_double(const void *a, const void *b) {
  const double x = *(const double *)a, y = *(const double *)b;
  return (x > y) - (x < y);
}

static double median(double *v, int n) {
  qsort(v, (size_t)n, sizeof(double), cmp_double);
  return n % 2 ? v[n / 2] : 0.5 * (v[n / 2 - 1] + v[n / 2]);
}

/* Ask one speaker for its chirps and wait until it has played them; the
 * answer is in s_result. False (with a note) when it did not play. */
/* opts: a Room EQ sweep or noise as REW plays it (NULL: the fixed chirp or
 * sweep of the kind); play_ms: how long it plays, beyond the chirps' time. */
static bool request_play(strm_cal_speaker_t *o, cal_chirp_kind_t kind,
                         int8_t level_db, uint8_t bursts, uint8_t flags,
                         const strm_cal_sweep_opts_t *opts, uint32_t play_ms) {
  if (++s_seq == 0U) ++s_seq;
  surround_cal_play_t m = {.seq = s_seq,
                           .kind = (uint8_t)kind,
                           .level_db = level_db,
                           .bursts = bursts,
                           .flags = flags};
  if (opts) {
    m.sweep_ms = opts->sweep_ms;
    m.lo_hz = opts->lo_hz;
    m.hi_hz = opts->hi_hz;
    m.level_rms_db10 = opts->level_db10;
  }
  xSemaphoreTake(s_lock, portMAX_DELAY);
  (void)xSemaphoreTake(s_result_sem, 0);
  strm_id_board(o->mac, s_wait_mac); /* the board answers, not one of its speakers */
  s_wait_seq = s_seq;
  s_waiting = true;
  xSemaphoreGive(s_lock);
  const esp_err_t send_err = strm_speakers_cal_play(o->mac, play_ms, &m);
  const bool answered =
      send_err == ESP_OK &&
      xSemaphoreTake(s_result_sem, pdMS_TO_TICKS(CAL_RESULT_WAIT_MS + play_ms)) == pdTRUE;
  xSemaphoreTake(s_lock, portMAX_DELAY);
  s_waiting = false;
  xSemaphoreGive(s_lock);
  if (!answered) {
    snprintf(o->note, sizeof(o->note), "%s",
             send_err == ESP_ERR_NOT_FOUND ? "Not connected" : "No answer from the speaker");
    return false;
  }
  if (s_result.n > SURROUND_CAL_BURSTS_MAX) {
    snprintf(o->note, sizeof(o->note), "Invalid chirp count from the speaker");
    return false;
  }
  if (s_result.err != ESP_OK || s_result.n == 0U) {
    snprintf(o->note, sizeof(o->note), "The speaker could not play: %s",
             esp_err_to_name(s_result.err));
    return false;
  }
  return true;
}

static bool request_chirps(strm_cal_speaker_t *o, cal_chirp_kind_t kind,
                           int8_t level_db) {
  return request_play(o, kind, level_db, CAL_CHIRP_BURSTS, 0U, NULL, 0U);
}

/* Without a microphone: the speaker still plays, so the chirps can be heard,
 * but nothing is measured. */
/* The Test level in whole dB, rounded down: the chirp levels are whole. */
static int8_t test_level_db(void) {
  const int t = s_run_test_db10;
  return (int8_t)(t >= 0 ? t / 10 : -((-t + 9) / 10));
}

static void play_only(strm_cal_speaker_t *o, cal_chirp_kind_t kind) {
  const int8_t level = test_level_db();
  ESP_LOGI(TAG, "%s: test chirps at %d dBFS peak (Test level %.1f)", o->name, level,
           s_run_test_db10 / 10.0);
  if (request_chirps(o, kind, level)) {
    snprintf(o->note, sizeof(o->note), "Played its test chirps; not measured");
  }
}

/* What one run at one level gave, and whether a louder one can help. */
typedef enum {
  RUN_FAILED,   /* no answer, no microphone, or the chirps could not be
                 * placed in the recording: louder changes nothing */
  RUN_CLIPPED,  /* the recording clipped: louder only clips more */
  RUN_UNCLEAR,  /* the travel time is not clear: louder may help */
  RUN_OK,
} cal_run_t;

/* One run of chirps from one speaker at one level: its travel time into *o
 * (and whether it is heard at all), its note saying what is missing. Every
 * run is logged with its verdict. */
static cal_run_t measure_once(strm_cal_speaker_t *o, cal_chirp_kind_t kind,
                              int8_t level_db, const cal_noise_t *noise) {
  const bool low = kind == CAL_CHIRP_LOW;
  const double noise_ms = low ? noise->low_ms : noise->wide_ms;
  o->low = low;
  const esp_err_t mic_err = strm_mic_start(CAL_CHIRP_RECORD_MIN_S, CAL_RECORD_MAX_S);
  if (mic_err != ESP_OK) {
    mic_note(o->note, sizeof(o->note), mic_err);
    AP_LOGI(TAG, "%s at %d dBFS: %s", o->name, level_db, o->note);
    return RUN_FAILED;
  }
  vTaskDelay(pdMS_TO_TICKS(50));
  const bool played = request_chirps(o, kind, level_db);
  vTaskDelay(pdMS_TO_TICKS(100));
  strm_mic_stop();
  if (!played) {
    AP_LOGI(TAG, "%s at %d dBFS: %s", o->name, level_db, o->note);
    return RUN_FAILED;
  }

  uint32_t n = 0;
  const int16_t *x = strm_mic_samples(&n);
  const uint32_t dec = low ? CAL_LOW_DECIMATE : 1U;
  const uint32_t rate = STRM_MIC_RATE_HZ / dec;
  uint32_t len = 0;
  double energy = 0.0;
  float *ref = make_reference(kind, rate, &len, &energy);
  const uint32_t win = (uint32_t)ceil(
      ((low ? CAL_SEARCH_LOW_S : CAL_SEARCH_WIDE_S) + CAL_SEARCH_EARLY_S) * rate) + len;
  float *seg = heap_caps_malloc(win * sizeof(float), MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
  double tof[SURROUND_CAL_BURSTS_MAX], lev[SURROUND_CAL_BURSTS_MAX],
      match[SURROUND_CAL_BURSTS_MAX];
  const uint32_t level_len =
      len + (uint32_t)((low ? CAL_LEVEL_TAIL_LOW_S : CAL_LEVEL_TAIL_WIDE_S) * rate);
  bool inv[SURROUND_CAL_BURSTS_MAX];
  int hits = 0;
  float peak = 0.0f; /* the raw recording around the chirps */
  for (int k = 0; ref && seg && x && k < s_result.n; ++k) {
    int64_t emit_local = 0;
    double emit_idx = 0.0;
    if (!strm_speakers_tsf_to_local(s_result.emit_tsf_ns[k], &emit_local) ||
        !strm_mic_sample_at(emit_local, &emit_idx))
      continue;
    const double start = emit_idx - CAL_SEARCH_EARLY_S * STRM_MIC_RATE_HZ;
    if (start < 0.0) continue;
    const uint32_t s0 = (uint32_t)start;
    if ((uint64_t)s0 + (uint64_t)win * dec >= n) continue;
    for (uint32_t i = 0; i < win * dec; ++i) {
      if (fabsf(x[s0 + i] * MIC_K) > peak) peak = fabsf(x[s0 + i] * MIC_K);
    }
    /* The analysis segment, the subwoofer's averaged down to its rate. */
    for (uint32_t i = 0; i < win; ++i) {
      float acc = 0.0f;
      for (uint32_t d = 0; d < dec; ++d) acc += x[s0 + i * dec + d] * MIC_K;
      seg[i] = acc / (float)dec;
    }
    const chirp_hit_t hit = find_chirp(seg, win, ref, len, energy);
    if (!hit.found) continue;
    int64_t arrival_local = 0;
    if (!strm_mic_sample_time_ns((double)s0 + hit.index * dec, &arrival_local)) continue;
    tof[hits] = (double)(arrival_local - emit_local) / 1e6;
    /* The chirp's own power: the room's noise in the same band taken out. */
    lev[hits] = band_mean_square(seg, win, (uint32_t)hit.index, level_len, rate,
                                 low ? 0.0 : CAL_LEVEL_HP_HZ) - noise_ms;
    match[hits] = fabs(hit.match);
    inv[hits] = hit.match < 0.0f;
    hits++;
  }
  heap_caps_free(seg);
  heap_caps_free(ref);
  /* One hit has zero spread but cannot demonstrate repeatability. Require
   * a majority of the chirps requested, as in the wired latency test.
   * find_chirp finds a peak in any segment, heard or not: a chirp is
   * missing only when its time cannot be placed in the recording (the TSF
   * or the microphone's time line) or memory ran out, never because it was
   * too quiet. */
  if (hits <= CAL_CHIRP_BURSTS / 2) {
    snprintf(o->note, sizeof(o->note), "Only %d of %d chirps placed in the recording",
             hits, CAL_CHIRP_BURSTS);
    AP_LOGI(TAG, "%s at %d dBFS: %s", o->name, level_db, o->note);
    return RUN_FAILED;
  }
  /* A chirp far off the others' travel time (a door, a cough on it) is
   * left out; a majority must agree within the allowed spread. */
  const float max_spread = low ? CAL_MAX_SPREAD_LOW_MS : CAL_MAX_SPREAD_WIDE_MS;
  double sorted[SURROUND_CAL_BURSTS_MAX];
  memcpy(sorted, match, sizeof(match[0]) * (size_t)hits);
  const double match_all = median(sorted, hits);
  memcpy(sorted, tof, sizeof(tof[0]) * (size_t)hits);
  const double tof_mid = median(sorted, hits);
  double all_min = tof[0], all_max = tof[0];
  int used = 0, inverted = 0;
  for (int i = 0; i < hits; ++i) {
    if (tof[i] < all_min) all_min = tof[i];
    if (tof[i] > all_max) all_max = tof[i];
    if (fabs(tof[i] - tof_mid) > max_spread / 2.0) continue;
    tof[used] = tof[i];
    lev[used] = 10.0 * log10(lev[i] > 1e-24 ? lev[i] : 1e-24);
    match[used] = match[i];
    inverted += inv[i];
    used++;
  }
  const bool agree = used > CAL_CHIRP_BURSTS / 2;
  if (!agree) used = 0;
  double tmin = 0, tmax = 0, lmin = 0, lmax = 0;
  for (int i = 0; i < used; ++i) {
    if (i == 0 || tof[i] < tmin) tmin = tof[i];
    if (i == 0 || tof[i] > tmax) tmax = tof[i];
    if (i == 0 || lev[i] < lmin) lmin = lev[i];
    if (i == 0 || lev[i] > lmax) lmax = lev[i];
  }
  const double lev_db = agree ? median(lev, used) : -240.0;
  o->tof_ms = (float)(agree ? median(tof, used) : tof_mid);
  o->distance_m = o->tof_ms * CAL_SOUND_M_PER_MS;
  o->level_db = (float)lev_db - (float)level_db;
  o->level_spread_db = (float)(lmax - lmin);
  o->snr_db = (float)(lev_db - 10.0 * log10(noise_ms + 1e-24));
  o->match = (float)(agree ? median(match, used) : match_all);
  o->spread_ms = (float)(agree ? tmax - tmin : all_max - all_min);
  o->inverted = !low && inverted * 2 > used;
  const float peak_dbfs = to_db(peak);
  const bool clipped = peak_dbfs >= CAL_CLIP_DBFS;
  const float min_match = !low && o->snr_db >= CAL_CLEAR_SNR_DB ? CAL_MIN_MATCH_CLEAR
                                                                : CAL_MIN_MATCH;
  o->measured = !clipped && agree && o->match >= min_match && o->tof_ms > -1.0f;
  cal_run_t run;
  if (clipped) {
    run = RUN_CLIPPED;
    snprintf(o->note, sizeof(o->note),
             "Clipped at %d dBFS: move the microphone away from it", level_db);
  } else if (!o->measured) {
    run = RUN_UNCLEAR;
    snprintf(o->note, sizeof(o->note), "Not heard clearly (match %.2f, spread %.2f ms)",
             (double)o->match, (double)o->spread_ms);
  } else {
    run = RUN_OK;
    o->note[0] = '\0';
  }
  AP_LOGI(TAG,
          "%s at %d dBFS: %d/%d chirps agree, travel %.2f ms (%.2f m) spread %.2f ms, "
          "level %.1f dB spread %.1f dB, %.1f dB above noise, peak %.1f dBFS, "
          "match %.2f%s: %s",
          o->name, level_db, used, s_result.n, (double)o->tof_ms,
          (double)o->distance_m, (double)o->spread_ms, (double)o->level_db,
          (double)o->level_spread_db, (double)o->snr_db, (double)peak_dbfs,
          (double)o->match, o->inverted ? ", inverted" : "",
          run == RUN_OK ? "measured" : o->note);
  return run;
}

/* How the speaker plays opts: the sweep's definition and the time the
 * whole run takes (all its sweeps), as the speaker computes them. */
static bool sweep_plan(const strm_cal_sweep_opts_t *opts, int sweeps, cal_sweep_def_t *def,
                       uint32_t *play_ms) {
  if (!cal_sweep_custom(opts->sweep_ms, opts->lo_hz, opts->hi_hz, def)) return false;
  *play_ms = (uint32_t)ceil(((double)sweeps * def->period_s + 1.0) * 1000.0);
  return true;
}

#if defined(SURROUND_PROTO_ROOMEQ)
/* The level a speaker's sweeps for its Level play at (RMS, tenths of a dB):
 * the level for all speakers, as Test's noise, and never above the speaker's
 * own for Room EQ. Read from NVS before the calibration task starts. */
static struct {
  uint8_t mac[6];
  int16_t db10;
} s_lvl_play[SURROUND_MAX_SPEAKERS];
static size_t s_lvl_plays;

static int16_t level_sweep_db10(const uint8_t mac[6]) {
  int16_t v = STRM_CAL_TEST_NOISE_DB10(s_run_test_db10);
  for (size_t i = 0; i < s_lvl_plays; ++i) {
    if (memcmp(s_lvl_play[i].mac, mac, 6) == 0 && s_lvl_play[i].db10 < v) v = s_lvl_play[i].db10;
  }
  return v;
}

/* The part of a sweep a level is read from: CAL_LVL_LO_HZ to CAL_LVL_HI_HZ
 * with soft edges, its amplitude rising with the square root of the
 * frequency. Correlated with it, a recorded sweep becomes the speaker's
 * response in that band, every octave counting the same. *at: where the part
 * starts in the sweep; both in samples at CAL_LVL_RATE_HZ. */
static float *level_reference(const cal_sweep_def_t *def, uint32_t *len, uint32_t *at) {
  const double octaves = log2(def->f1_hz / def->f0_hz), rate = (double)CAL_LVL_RATE_HZ;
  const double from = log2(CAL_LVL_LO_HZ / def->f0_hz), to = log2(CAL_LVL_HI_HZ / def->f0_hz);
  const double s_per_oct = def->length_s / octaves;
  *at = (uint32_t)((from - CAL_LVL_EDGE_OCT / 2.0) * s_per_oct * rate);
  *len = (uint32_t)((to - from + CAL_LVL_EDGE_OCT) * s_per_oct * rate);
  float *r = heap_caps_malloc(*len * sizeof(float), MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
  if (!r) return NULL;
  cal_sweep_fill_def(def, *at, CAL_LVL_RATE_HZ, 1.0f, r, *len, 1U);
  for (uint32_t i = 0; i < *len; ++i) {
    const float oct = (float)((double)(*at + i) / rate / s_per_oct);
    float in = (oct - (float)from) / (float)CAL_LVL_EDGE_OCT + 0.5f;
    float out = ((float)to - oct) / (float)CAL_LVL_EDGE_OCT + 0.5f;
    in = in < 0.0f ? 0.0f : in > 1.0f ? 1.0f : in;
    out = out < 0.0f ? 0.0f : out > 1.0f ? 1.0f : out;
    r[i] *= sinf((float)M_PI_2 * in) * sinf((float)M_PI_2 * out) * exp2f(oct * 0.5f);
  }
  return r;
}

/* The mean square of the correlation of x with ref over n lags from `from`
 * on, every CAL_LVL_LAG_STEP samples. The caller keeps it inside x. */
static double level_energy(const float *x, uint32_t from, uint32_t n, const float *ref,
                           uint32_t len) {
  double sq = 0.0;
  for (uint32_t l = 0; l < n; ++l) {
    const double c = correlate(x + from + l * CAL_LVL_LAG_STEP, ref, len);
    sq += c * c;
  }
  return sq / (double)n;
}

/* One run of CAL_LVL_SWEEPS sweeps through the speaker's EQ
 * (level_sweep_db10), after its chirps gave its travel time. Only the level
 * fields and the note of *o change; level_ok says the level can be used.
 * level_db is relative to the level played, on a scale of its own: the same
 * for every speaker. chirp_snr_db: how far the chirps were above the noise.
 * True when a noise spoiled it, so that another run can help. */
static bool level_once(strm_cal_speaker_t *o, float chirp_snr_db) {
  const strm_cal_sweep_opts_t opts = {.sweep_ms = CAL_LVL_SWEEP_MS,
                                      .lo_hz = CAL_LVL_SWEEP_LO_HZ,
                                      .hi_hz = CAL_LVL_SWEEP_HI_HZ,
                                      .level_db10 = level_sweep_db10(o->mac),
                                      .repeats = CAL_LVL_SWEEPS};
  const double played_db = opts.level_db10 / 10.0;
  const int16_t all_db10 = STRM_CAL_TEST_NOISE_DB10(s_run_test_db10);
  o->note[0] = '\0';
  o->level_ok = false;
  o->level_db = o->level_spread_db = o->snr_db = 0.0f;
  cal_sweep_def_t def;
  uint32_t play_ms = 0;
  if (!sweep_plan(&opts, CAL_LVL_SWEEPS, &def, &play_ms)) {
    snprintf(o->note, sizeof(o->note), "Level: that sweep is not possible");
    return false;
  }
  const uint32_t rec_s = (play_ms + 1999U) / 1000U;
  const esp_err_t mic_err = strm_mic_start(rec_s, rec_s);
  if (mic_err != ESP_OK) {
    mic_note(o->note, sizeof(o->note), mic_err);
    AP_LOGI(TAG, "%s, level: %s", o->name, o->note);
    return false;
  }
  vTaskDelay(pdMS_TO_TICKS(50));
  const bool played = request_play(o, CAL_SWEEP_WIDE, 0, CAL_LVL_SWEEPS, 0U, &opts, play_ms);
  vTaskDelay(pdMS_TO_TICKS(100));
  strm_mic_stop();
  if (!played) {
    AP_LOGI(TAG, "%s, level: %s", o->name, o->note);
    return false;
  }

  uint32_t n = 0, len = 0, at = 0;
  const int16_t *x = strm_mic_samples(&n);
  float *ref = level_reference(&def, &len, &at);
  const double rate = (double)CAL_LVL_RATE_HZ;
  const uint32_t early = (uint32_t)(CAL_LVL_EARLY_S * rate);
  const uint32_t room_n = (uint32_t)((CAL_LVL_EARLY_S + CAL_LVL_ROOM_S) * rate) / CAL_LVL_LAG_STEP;
  const uint32_t noise_at = early + (uint32_t)(CAL_LVL_NOISE_AT_S * rate);
  const uint32_t noise_n = (uint32_t)(CAL_LVL_NOISE_S * rate) / CAL_LVL_LAG_STEP;
  /* One sweep's piece of the recording: from `early` before the band's
   * direct sound to the end of the noise. */
  const uint32_t win = noise_at + noise_n * CAL_LVL_LAG_STEP + len;
  float *seg = heap_caps_malloc(win * sizeof(float), MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
  double lev[CAL_LVL_SWEEPS], noise = 0.0;
  float peak = 0.0f;
  int hits = 0;
  for (int k = 0; x && ref && seg && k < s_result.n && k < CAL_LVL_SWEEPS; ++k) {
    int64_t emit_local = 0;
    double idx = 0.0;
    if (!strm_speakers_tsf_to_local(s_result.emit_tsf_ns[k], &emit_local) ||
        !strm_mic_sample_at(emit_local, &idx))
      continue;
    /* The direct sound of the band's start, `early` before it. */
    idx += (double)o->tof_ms * STRM_MIC_RATE_HZ / 1000.0 +
           ((double)at - (double)early) * CAL_LVL_DECIMATE;
    if (idx < 0.0 || idx + (double)win * CAL_LVL_DECIMATE > (double)n) continue;
    const int16_t *p = x + (uint32_t)idx;
    for (uint32_t i = 0; i < win; ++i) {
      int32_t acc = 0;
      for (uint32_t d = 0; d < CAL_LVL_DECIMATE; ++d) {
        const int32_t v = *p++;
        acc += v;
        if (fabsf((float)v * MIC_K) > peak) peak = fabsf((float)v * MIC_K);
      }
      seg[i] = (float)acc * (MIC_K / CAL_LVL_DECIMATE);
    }
    const double quiet = level_energy(seg, noise_at, noise_n, ref, len);
    lev[hits] = level_energy(seg, 0U, room_n, ref, len) - quiet;
    noise += quiet;
    hits++;
  }
  heap_caps_free(seg);
  heap_caps_free(ref);
  if (hits < CAL_LVL_SWEEPS) {
    snprintf(o->note, sizeof(o->note), "Level: only %d of %d sweeps placed in the recording",
             hits, CAL_LVL_SWEEPS);
    AP_LOGI(TAG, "%s, level: %s", o->name, o->note);
    return false;
  }
  double sum = 0.0, lo = lev[0], hi = lev[0];
  for (int i = 0; i < hits; ++i) {
    sum += lev[i];
    if (lev[i] < lo) lo = lev[i];
    if (lev[i] > hi) hi = lev[i];
  }
  const double tiny = 1e-15;
  const float peak_dbfs = to_db(peak);
  const bool heard = lo > tiny && sum > tiny;
  o->snr_db = heard ? (float)(10.0 * log10(sum / (noise + tiny))) : 0.0f;
  o->level_spread_db = heard ? (float)(10.0 * log10(hi / lo)) : 0.0f;
  o->level_db = heard ? (float)(10.0 * log10(sum / hits) - 20.0 * log10(len) - played_db) : 0.0f;
  const float expected = chirp_snr_db + CAL_LVL_OVER_CHIRPS_DB -
                         (float)(all_db10 - opts.level_db10) / 10.0f;
  bool disturbed = false;
  if (peak_dbfs >= CAL_CLIP_DBFS) {
    snprintf(o->note, sizeof(o->note), "Level clipped: lower the level");
  } else if (!heard || o->snr_db < CAL_MIN_LEVEL_SNR_DB) {
    disturbed = expected - o->snr_db > CAL_LVL_DISTURBED_DB;
    /* Its own level, when that is what keeps it quiet: the one for all
     * speakers would not help. */
    snprintf(o->note, sizeof(o->note),
             opts.level_db10 < all_db10
                 ? "Too quiet (%.0f dB over the noise): raise its Measurement level"
                 : "Too quiet for a level (%.0f dB over the noise): raise the level",
             (double)o->snr_db);
  } else if (o->level_spread_db > CAL_MAX_LEVEL_SPREAD_DB) {
    disturbed = true;
  } else {
    o->level_ok = true;
  }
  if (disturbed)
    snprintf(o->note, sizeof(o->note), "Disturbed by a noise: Calibrate again in a quiet room");
  AP_LOGI(TAG, "%s, level %.0f-%.0f Hz: %d sweeps at %.1f dBFS RMS, %.1f dB, spread %.1f dB, "
               "%.1f dB above noise, peak %.1f dBFS: %s",
          o->name, CAL_LVL_LO_HZ, CAL_LVL_HI_HZ, hits, played_db, (double)o->level_db,
          (double)o->level_spread_db, (double)o->snr_db, (double)peak_dbfs,
          o->level_ok ? "measured" : o->note);
  return disturbed;
}

/* A full-range speaker's level at the seat; once more when a noise (a door, a
 * voice) spoiled it. */
static void measure_level(strm_cal_speaker_t *o) {
  const float chirp_snr_db = o->snr_db;
  if (level_once(o, chirp_snr_db)) (void)level_once(o, chirp_snr_db);
}
#endif

/* A subwoofer aligned in Room EQ keeps its timing to the fronts: the mean of
 * the fronts' new delays plus its offset (off_us, read by the caller before
 * it took s_lock). When that is below 0 ms the difference goes to every
 * other speaker measured, so their timing among them stays. It needs every
 * front measured (the offset is to their mean; one left as it was is on its
 * old reference) and room for that difference under the 50 ms limit; else
 * the subwoofer keeps its delay and its note says why. Caller holds s_lock. */
static void keep_sub_aligned(int32_t off_us) {
  strm_cal_speaker_t *sub = NULL;
  float sum = 0.0f;
  int fronts = 0;
  bool all_fronts = true;
  for (int i = 0; i < s_status.count; ++i) {
    strm_cal_speaker_t *o = &s_status.spk[i];
    if (o->channel == CAL_AAC_SPEAKER_LFE) {
      sub = o;
    } else if (o->channel == 0 || o->channel == 1 || o->channel == -1) {
      if (o->has_suggestion) {
        sum += o->delay_ms;
        fronts++;
      } else {
        all_fronts = false;
      }
    }
  }
  if (!sub) return;
  if (fronts == 0 || !all_fronts) {
    sub->has_suggestion = false;
    snprintf(sub->note, sizeof(sub->note), "Subwoofer: aligned, kept (%s)",
             fronts ? "not every front measured" : "no front measured");
    return;
  }
  const float max_ms = SURROUND_DELAY_MAX_US / 1000.0f;
  float t = sum / (float)fronts + off_us / 1000.0f;
  if (t < 0.0f) {
    float most = 0.0f;
    for (int i = 0; i < s_status.count; ++i) {
      const strm_cal_speaker_t *o = &s_status.spk[i];
      if (o != sub && o->has_suggestion && o->delay_ms > most) most = o->delay_ms;
    }
    if (most - t > max_ms) {
      sub->has_suggestion = false;
      snprintf(sub->note, sizeof(sub->note),
               "Subwoofer: aligned, kept (needs %.1f ms, over 50)", (double)(most - t));
      return;
    }
    for (int i = 0; i < s_status.count; ++i) {
      strm_cal_speaker_t *o = &s_status.spk[i];
      if (o == sub || !o->has_suggestion) continue;
      o->delay_ms = roundf((o->delay_ms - t) * 100.0f) / 100.0f;
    }
    t = 0.0f;
  }
  if (t > max_ms) {
    sub->has_suggestion = false;
    snprintf(sub->note, sizeof(sub->note), "Subwoofer: aligned, kept (needs %.1f ms, over 50)",
             (double)t);
    return;
  }
  sub->delay_ms = roundf(t * 100.0f) / 100.0f;
  sub->has_suggestion = true;
  snprintf(sub->note, sizeof(sub->note), "Subwoofer: kept aligned with the fronts");
  AP_LOGI(TAG, "subwoofer aligned: %.2f ms (fronts %.2f ms on average %+.2f ms)",
          (double)sub->delay_ms, (double)(sum / (float)fronts), off_us / 1000.0);
}

/* Delays: the farthest speaker 0 ms, the others as much later as they are
 * closer. Levels: the quietest 0 dB, the others turned down to it. Both
 * compare speakers: delays need two speakers measured, one of them
 * full-range (the reference), levels two full-range speakers. The
 * subwoofer's chirp is low and its travel time less exact, so it gets a
 * delay but no level, and a note to check it by ear; one aligned in Room EQ
 * keeps its timing to the fronts instead (keep_sub_aligned). */
static void suggest(bool sub_aligned, int32_t sub_off_us) {
  float tof_max = -1e9f, level_min = 1e9f;
  int times = 0, levels = 0;
  for (int i = 0; i < s_status.count; ++i) {
    const strm_cal_speaker_t *o = &s_status.spk[i];
    if (!o->measured) continue;
    times++;
    if (o->low) continue;
    if (o->tof_ms > tof_max) tof_max = o->tof_ms;
    if (o->level_ok) {
      levels++;
      if (o->level_db < level_min) level_min = o->level_db;
    }
  }
  if (times < 2 || tof_max < -1e8f) return;
  for (int i = 0; i < s_status.count; ++i) {
    strm_cal_speaker_t *o = &s_status.spk[i];
    if (!o->measured) continue;
    float d = tof_max - o->tof_ms;
    if (d < 0.0f) d = 0.0f;
    if (d > SURROUND_DELAY_MAX_US / 1000.0f) d = SURROUND_DELAY_MAX_US / 1000.0f;
    o->delay_ms = roundf(d * 10.0f) / 10.0f;
    o->has_suggestion = true;
    if (o->low) {
      snprintf(o->note, sizeof(o->note), "Subwoofer: level and delay by ear");
    } else if (o->level_ok && levels < 2) {
      snprintf(o->note, sizeof(o->note), "No other level to compare with: level unchanged");
    } else if (o->level_ok) {
      float t = level_min - o->level_db;
      if (t < SURROUND_TRIM_MIN_DB10 / 10.0f) t = SURROUND_TRIM_MIN_DB10 / 10.0f;
      o->trim_db = roundf(t * 2.0f) / 2.0f;
      o->has_trim = true;
    }
  }
  if (sub_aligned) keep_sub_aligned(sub_off_us);
}

/* A sender keeps its session while it is paused, and the speakers can only
 * play chirps between streams: end the session. The RTSP listener stays
 * closed until the calibration is over, so the sender cannot come back in
 * the middle of it; afterwards it is picked again as the audio output. */
static bool stop_sender(void) {
  set_message(STRM_CAL_BUSY, "Disconnecting the AirPlay sender");
  rtsp_server_stop();
  for (int i = 0; i < CAL_SENDER_STOP_MS / 100; ++i) {
    if (rtsp_server_is_idle() && sound_engine_is_idle()) return true;
    vTaskDelay(pdMS_TO_TICKS(100));
  }
  return rtsp_server_is_idle() && sound_engine_is_idle();
}

static void store_noise(bool valid, float rms, float peak) {
  xSemaphoreTake(s_lock, portMAX_DELAY);
  s_status.noise_valid = valid;
  s_status.noise_dbfs = rms;
  s_status.peak_dbfs = peak;
  xSemaphoreGive(s_lock);
}

/* Every speaker in turn: measured with the microphone, or only played. */
/* The speaker list for the calibration task or Apply, reserved by s_running. */
static strm_speaker_info_t s_list[SURROUND_MAX_SPEAKERS];

static void run_speakers(bool mic_ok, const char *mic_why, const cal_noise_t *noise) {
  strm_speaker_info_t *list = s_list;
  const size_t n = strm_speakers_list_each(s_list);
  strm_cal_speaker_t spk[SURROUND_MAX_SPEAKERS];
  uint8_t count = 0;
  for (size_t i = 0; i < n; ++i) {
    if (!list[i].config_valid) continue;
    strm_cal_speaker_t *o = &spk[count++];
    memset(o, 0, sizeof(*o));
    memcpy(o->mac, list[i].mac, sizeof(o->mac));
    strlcpy(o->name, list[i].name[0] ? list[i].name : list[i].ip, sizeof(o->name));
    o->channel = list[i].config.channel;
  }
  xSemaphoreTake(s_lock, portMAX_DELAY);
  s_status.count = count;
  s_status.steps = count;
  memcpy(s_status.spk, spk, sizeof(spk[0]) * count);
  xSemaphoreGive(s_lock);
  if (count == 0) {
    set_message(STRM_CAL_FAILED, "No speaker connected");
    return;
  }
  for (uint8_t i = 0; i < count; ++i) {
    strm_cal_speaker_t o = spk[i];
    xSemaphoreTake(s_lock, portMAX_DELAY);
    s_status.step = (uint8_t)(i + 1U);
    xSemaphoreGive(s_lock);
    set_message(STRM_CAL_BUSY, "%s %u of %u: %s", mic_ok ? "Measuring" : "Playing",
                (unsigned)(i + 1U), (unsigned)count, o.name);
    const cal_chirp_kind_t kind =
        o.channel == CAL_AAC_SPEAKER_LFE ? CAL_CHIRP_LOW : CAL_CHIRP_WIDE;
    if (!mic_ok) {
      play_only(&o, kind);
    } else {
      /* The chirps at the level set (the Test level), never louder by
       * themselves: what is not clear at it says so. */
      const int8_t level = test_level_db();
      ESP_LOGI(TAG, "%s: test chirps at %d dBFS peak (Test level %.1f)", o.name, level,
               s_run_test_db10 / 10.0);
      const cal_run_t run = measure_once(&o, kind, level, noise);
#if defined(SURROUND_PROTO_ROOMEQ)
      if (o.measured && !o.low) measure_level(&o);
#else
      /* No sweeps in this protocol: the chirps' level. */
      o.level_ok = o.measured && !o.low && o.snr_db >= CAL_MIN_LEVEL_SNR_DB &&
                   o.level_spread_db <= CAL_MAX_LEVEL_SPREAD_DB;
#endif
      if (run == RUN_UNCLEAR && o.match < CAL_MIN_MATCH && o.snr_db < CAL_SILENT_SNR_DB) {
        o.silent = true;
        snprintf(o.note, sizeof(o.note),
                 "No sound at %d dBFS: check its cable, or raise the level", level);
        AP_LOGI(TAG, "%s: no sound, left unchanged", o.name);
      } else if (run == RUN_UNCLEAR) {
        /* Well above the noise, louder would not help: its note stays. */
        if (o.low || o.snr_db < CAL_CLEAR_SNR_DB)
          snprintf(o.note, sizeof(o.note), "Too quiet at %d dBFS: raise the level", level);
        AP_LOGI(TAG, "%s: not clear at the level set", o.name);
      }
    }
    xSemaphoreTake(s_lock, portMAX_DELAY);
    s_status.spk[i] = o;
    xSemaphoreGive(s_lock);
  }
  if (!mic_ok) {
    set_message(STRM_CAL_FAILED,
                "%s. The speakers played their test chirps, but nothing was measured.",
                mic_why ? mic_why : "No microphone");
    return;
  }
  /* What was measured is applied; the rest stays as it is, named here and
   * in each speaker's note. */
  char no_delay[128] = "", no_level[128] = "";
  int delays = 0;
  /* Read before s_lock: the speakers registry must not be called under it. */
  int32_t sub_off_us = 0;
  const bool sub_aligned = strm_speakers_sub_align(&sub_off_us);
  xSemaphoreTake(s_lock, portMAX_DELAY);
  suggest(sub_aligned, sub_off_us);
  for (int i = 0; i < s_status.count; ++i) {
    const strm_cal_speaker_t *o = &s_status.spk[i];
    char *list = NULL;
    if (!o->has_suggestion) list = no_delay;
    else if (!o->low && !o->has_trim) list = no_level;
    if (o->has_suggestion) delays++;
    if (!list) continue;
    if (list[0]) strlcat(list, ", ", sizeof(no_delay));
    strlcat(list, o->name, sizeof(no_delay));
  }
  xSemaphoreGive(s_lock);
  if (delays == 0) {
    set_message(STRM_CAL_FAILED,
                "Nothing to apply: fewer than two speakers measured (see the notes)");
  } else if (!no_delay[0] && !no_level[0]) {
    set_message(STRM_CAL_DONE,
                "Done: all %u speakers measured. Nothing changes until you apply.",
                (unsigned)count);
  } else {
    set_message(STRM_CAL_DONE,
                "Done. Unchanged: %s%s%s%s%s. Nothing changes until you apply.",
                no_delay, no_delay[0] ? " (not measured)" : "",
                no_delay[0] && no_level[0] ? "; " : "",
                no_level[0] ? "level of " : "", no_level);
  }
}

/* ---- Room EQ: one speaker's sweeps ---- */
#define CAL_SWEEP_MIN_SNR_DB 20.0f  /* broadband, before the sweep's own gain */
#define CAL_SWEEP_PRE_S      0.1    /* served before the first sweep */

typedef enum { SWEEP_OK, SWEEP_QUIET, SWEEP_CLIPPED, SWEEP_FAILED } sweep_run_t;

/* The sweeps of one run into *sw at the level asked, as REW: no level steps.
 * The recording stays in strm_mic. */
static sweep_run_t sweep_once(strm_cal_speaker_t *o, cal_chirp_kind_t kind,
                              const strm_cal_sweep_opts_t *opts, int sweeps,
                              uint8_t flags, double noise_ms, double hf_ms,
                              strm_cal_sweep_t *sw) {
  const bool low = cal_chirp_is_low(kind);
  cal_sweep_def_t def;
  uint32_t play_ms = 0;
  if (!sweep_plan(opts, sweeps, &def, &play_ms)) {
    snprintf(o->note, sizeof(o->note), "That sweep is not possible");
    return SWEEP_FAILED;
  }
  const uint32_t rec_s = (play_ms + 1999U) / 1000U;
  const esp_err_t mic_err = strm_mic_start(rec_s, rec_s);
  if (mic_err != ESP_OK) {
    mic_note(o->note, sizeof(o->note), mic_err);
    return SWEEP_FAILED;
  }
  vTaskDelay(pdMS_TO_TICKS(50));
  const bool played = request_play(o, kind, 0, opts->repeats, flags, opts, play_ms);
  vTaskDelay(pdMS_TO_TICKS(100));
  strm_mic_stop();
  if (!played) return SWEEP_FAILED;

  uint32_t n = 0;
  const int16_t *x = strm_mic_samples(&n);
  const uint32_t rate = STRM_MIC_RATE_HZ;
  const uint32_t len = (uint32_t)ceil(def.length_s * rate);
  const uint32_t period = (uint32_t)ceil(def.period_s * rate);
  const uint32_t pre = (uint32_t)(CAL_SWEEP_PRE_S * rate);
  memset(sw, 0, sizeof(*sw));
  sw->n = s_result.n;
  double first = 0.0, last = 0.0;
  for (int k = 0; x && k < s_result.n; ++k) {
    int64_t emit_local = 0;
    double idx = 0.0;
    if (!strm_speakers_tsf_to_local(s_result.emit_tsf_ns[k], &emit_local) ||
        !strm_mic_sample_at(emit_local, &idx) || idx < (double)pre ||
        idx + (double)period > (double)n) {
      snprintf(o->note, sizeof(o->note), "Sweep %d of %d not placed in the recording",
               k + 1, s_result.n);
      AP_LOGI(TAG, "%s: %s", o->name, o->note);
      return SWEEP_FAILED;
    }
    if (k == 0) first = idx;
    last = idx;
    sw->start[k] = idx;
    sw->way[k] = s_result.way[k];
    const uint32_t from = (uint32_t)idx - pre;
    /* One driver of a bi-amp speaker alone (its crossover given): its level
     * in its own band and over the part of the sweep in that band. The room
     * noise is mostly low, and a tweeter is silent for most of a
     * 20 Hz - 20 kHz sweep: over the whole of it, it reads quiet. The sweep
     * is exponential, so a frequency's place in it is logarithmic. */
    double hp = low ? 0.0 : CAL_LEVEL_HP_HZ, nms = noise_ms;
    uint32_t at = pre, cnt = len;
    const uint8_t w = s_result.way[k];
    const bool tw = (w & SURROUND_CAL_WAY_TWEETER) && !(w & SURROUND_CAL_WAY_WOOFER);
    const bool wf = (w & SURROUND_CAL_WAY_WOOFER) && !(w & SURROUND_CAL_WAY_TWEETER);
    if (!low && opts->xo_hz && opts->hi_hz > opts->lo_hz && opts->lo_hz && (tw || wf)) {
      const double edge = tw ? opts->xo_hz / 2.0 : opts->xo_hz * 2.0;
      double frac = log(edge / opts->lo_hz) / log((double)opts->hi_hz / opts->lo_hz);
      frac = frac < 0.0 ? 0.0 : frac > 1.0 ? 1.0 : frac;
      const uint32_t cut = (uint32_t)(frac * (double)len);
      if (tw && hf_ms > 0.0 && cut + rate / 10U < len) {
        at = pre + cut;
        cnt = len - cut;
        hp = edge;
        nms = hf_ms;
      } else if (wf && cut > rate / 10U) {
        cnt = cut;
      }
    }
    const double ms = band_mean_square16(x + from, n - from, at, cnt, rate, hp) - nms;
    sw->snr_db[k] = (float)(10.0 * log10((ms > 1e-24 ? ms : 1e-24) / (nms + 1e-24)));
  }
  if (!x || s_result.n == 0U) return SWEEP_FAILED;
  sw->from = (uint32_t)(first - (double)pre);
  const uint32_t to = (uint32_t)ceil(last) + period;
  sw->count = (to < n ? to : n) - sw->from;
  float peak = 0.0f;
  for (uint32_t i = sw->from; i < sw->from + sw->count; ++i) {
    if (fabsf(x[i] * MIC_K) > peak) peak = fabsf(x[i] * MIC_K);
  }
  for (int k = 0; k < sw->n; ++k) sw->start[k] -= (double)sw->from;
  sw->peak_dbfs = to_db(peak);
  sw->scale = peak > 1e-7f ? 0.98f / peak : 1.0f;
  sw->level_rms_db = (float)opts->level_db10 / 10.0f;
  sw->level_db = sw->level_rms_db + 3.01f; /* a sine sweep's peak */
  sw->def = def;
  sw->lo_hz = opts->lo_hz;
  sw->hi_hz = opts->hi_hz;
  sw->repeats = opts->repeats;
  float snr = sw->snr_db[0];
  for (int k = 1; k < sw->n; ++k) {
    if (sw->snr_db[k] < snr) snr = sw->snr_db[k];
  }
  sweep_run_t run = SWEEP_OK;
  if (sw->peak_dbfs >= CAL_CLIP_DBFS) {
    run = SWEEP_CLIPPED;
  } else if (snr < CAL_SWEEP_MIN_SNR_DB) {
    run = SWEEP_QUIET;
  }
  AP_LOGI(TAG, "%s %s %.1f s %u-%u Hz at %.1f dBFS RMS: %d sweeps (way 0x%02x 0x%02x), "
               "%.1f dB above noise, peak %.1f dBFS: %s",
          o->name, cal_chirp_name(kind), def.length_s, (unsigned)opts->lo_hz,
          (unsigned)opts->hi_hz, (double)sw->level_rms_db, sw->n, (unsigned)sw->way[0],
          (unsigned)(sw->n > 1 ? sw->way[1] : 0U), (double)snr, (double)sw->peak_dbfs,
          run == SWEEP_OK ? "measured" : run == SWEEP_CLIPPED ? "clipped" : "quiet");
  return run;
}

static void way_names(const strm_cal_sweep_t *sw, char *out, size_t size) {
  out[0] = '\0';
  for (int k = 0; k < sw->n; ++k) {
    const uint8_t w = sw->way[k];
    if (k) strlcat(out, ", ", size);
    strlcat(out, (w & SURROUND_CAL_WAY_TWEETER) && !(w & SURROUND_CAL_WAY_WOOFER) ? "tweeter"
                 : (w & SURROUND_CAL_WAY_WOOFER) && !(w & SURROUND_CAL_WAY_TWEETER) ? "woofer"
                 : (w & SURROUND_CAL_WAY_LEFT) && (w & SURROUND_CAL_WAY_RIGHT)      ? "both outputs"
                 : (w & SURROUND_CAL_WAY_LEFT)                                      ? "left output"
                                                                                    : "right output",
            size);
  }
}

/* The speaker the request names, from the list: false if not connected. */
static bool find_request_speaker(strm_cal_speaker_t *o, int16_t *trim_db10) {
  strm_speaker_info_t *list = s_list;
  const size_t count = strm_speakers_list_each(s_list);
  memset(o, 0, sizeof(*o));
  for (size_t i = 0; i < count; ++i) {
    if (!list[i].config_valid || memcmp(list[i].mac, s_sweep_req.mac, 6) != 0) continue;
    memcpy(o->mac, list[i].mac, sizeof(o->mac));
    strlcpy(o->name, list[i].name[0] ? list[i].name : list[i].ip, sizeof(o->name));
    o->channel = list[i].config.channel;
    if (trim_db10) *trim_db10 = list[i].config.trim_db10;
    return true;
  }
  return false;
}

static void run_sweep(bool mic_ok, const char *mic_why, const cal_noise_t *noise,
                      float noise_dbfs) {
  if (!mic_ok) {
    set_message(STRM_CAL_FAILED, "%s", mic_why ? mic_why : "No microphone");
    return;
  }
  strm_cal_speaker_t o;
  if (!find_request_speaker(&o, NULL)) {
    set_message(STRM_CAL_FAILED, "The speaker is not connected");
    return;
  }
  /* The subwoofer's sweep is low and never per driver; the kind still
   * tells the speaker which (its fixed sweeps stay for older pages). */
  const cal_chirp_kind_t kind =
      o.channel == CAL_AAC_SPEAKER_LFE ? CAL_SWEEP_LOW : CAL_SWEEP_WIDE;
  const bool per_way = s_sweep_req.per_way && kind == CAL_SWEEP_WIDE;
  const strm_cal_sweep_opts_t *opts = &s_sweep_req.opts;
  const bool all = per_way && opts->all_ways;
  const uint8_t flags = (s_sweep_req.raw ? SURROUND_CAL_RAW : 0U) |
                        (per_way ? SURROUND_CAL_PER_WAY : 0U) | (all ? SURROUND_CAL_ALL_WAYS : 0U);
  const double noise_ms = cal_chirp_is_low(kind)
                              ? pow(10.0, (double)noise_dbfs / 10.0)
                              : noise->wide_ms;
  /* Per driver: each driver plays every repeat (the speaker alternates). */
  const int sweeps = (all ? 3 : per_way ? 2 : 1) * (int)opts->repeats;
  xSemaphoreTake(s_lock, portMAX_DELAY);
  s_status.steps = 1;
  s_status.step = 1;
  xSemaphoreGive(s_lock);
  set_message(STRM_CAL_BUSY, "Measuring %s: %d sweep%s of %.1f s at %.1f dBFS RMS", o.name,
              sweeps, sweeps > 1 ? "s" : "", opts->sweep_ms / 1000.0, opts->level_db10 / 10.0);
  ESP_LOGI(TAG, "%s: sweep at %.1f dBFS RMS, peak %.1f", o.name,
           opts->level_db10 / 10.0, opts->level_db10 / 10.0 + 3.01);
  strm_cal_sweep_t sw = {0};
  const sweep_run_t run = sweep_once(&o, kind, opts, sweeps, flags, noise_ms,
                                     per_way ? noise->hf_ms : 0.0, &sw);
  if (run == SWEEP_CLIPPED) {
    set_message(STRM_CAL_FAILED, "Clipped (%.1f dBFS at the microphone): turn the level down "
                "or move the microphone away from %s", (double)sw.peak_dbfs, o.name);
    return;
  }
  if (run == SWEEP_FAILED) {
    set_message(STRM_CAL_FAILED, "%s: %s", o.name, o.note[0] ? o.note : "not measured");
    return;
  }
  memcpy(sw.mac, o.mac, sizeof(sw.mac));
  strlcpy(sw.name, o.name, sizeof(sw.name));
  sw.channel = o.channel;
  sw.kind = (uint8_t)kind;
  sw.raw = s_sweep_req.raw;
  sw.id = next_sweep_id();
  sw.valid = true;
  float snr = sw.snr_db[0];
  for (int k = 1; k < sw.n; ++k) {
    if (sw.snr_db[k] < snr) snr = sw.snr_db[k];
  }
  char ways[48];
  way_names(&sw, ways, sizeof(ways));
  xSemaphoreTake(s_lock, portMAX_DELAY);
  s_status.sweep = sw;
  xSemaphoreGive(s_lock);
  set_message(STRM_CAL_DONE, "Measured %s (%s) at %.1f dBFS RMS, %.0f dB above the room noise.%s",
              o.name, ways, (double)sw.level_rms_db, (double)snr,
              run == SWEEP_QUIET ? " Quiet: raise its level or sweep longer." : "");
}

#if CONFIG_STREAMER_USB_PLAYER
/* ---- Room EQ: the fronts and the subwoofer together, as music ----
 * The Streamer's player plays the sweep on L and R of a stereo WAV
 * (strm_player_play_test): the stereo route gives it to the fronts and the
 * subwoofer, each with its Delay, Level, EQ and filters, at the shared
 * volume's 0 dB. Its first sample plays at the anchor the player sets, on
 * the Streamer's clock: each sweep's start in the recording follows. */
#define CAL_TOG_PRE_S    0.3   /* silence in the WAV before the first sweep */
#define CAL_TOG_TAIL_S   0.5   /* and after the last */
#define CAL_TOG_START_MS 4000  /* the player starts and anchors (1-2 s ahead) */
#define CAL_TOG_RATE     48000.0

static double together_wav_s(const cal_sweep_def_t *def, uint8_t repeats) {
  return CAL_TOG_PRE_S + def->period_s * repeats + CAL_TOG_TAIL_S;
}

static void run_together(bool mic_ok, const char *mic_why, const cal_noise_t *noise) {
  if (!mic_ok) {
    set_message(STRM_CAL_FAILED, "%s", mic_why ? mic_why : "No microphone");
    return;
  }
  const strm_cal_sweep_opts_t *opts = &s_sweep_req.opts;
  cal_sweep_def_t def;
  uint32_t play_ms = 0;
  if (!sweep_plan(opts, opts->repeats, &def, &play_ms)) {
    set_message(STRM_CAL_FAILED, "That sweep is not possible");
    return;
  }
  xSemaphoreTake(s_lock, portMAX_DELAY);
  s_status.steps = 1;
  s_status.step = 1;
  xSemaphoreGive(s_lock);
  set_message(STRM_CAL_BUSY, "Measuring the fronts and the subwoofer together: %d sweep%s of "
              "%.1f s at %.1f dBFS RMS", opts->repeats, opts->repeats > 1 ? "s" : "",
              opts->sweep_ms / 1000.0, opts->level_db10 / 10.0);
  const strm_player_test_t t = {
      .def = def,
      .gain = powf(10.0f, (float)opts->level_db10 / 200.0f) * (float)M_SQRT2, /* as a speaker's */
      .repeats = opts->repeats,
      .pre_s = CAL_TOG_PRE_S,
      .tail_s = CAL_TOG_TAIL_S,
  };
  const double wav_s = together_wav_s(&def, opts->repeats);
  const uint32_t rec_s = (uint32_t)ceil(wav_s + CAL_TOG_START_MS / 1000.0 + 1.0);
  esp_err_t err = strm_mic_start(rec_s, rec_s);
  if (err != ESP_OK) {
    char why[sizeof(((strm_cal_speaker_t *)0)->note)];
    mic_note(why, sizeof(why), err);
    set_message(STRM_CAL_FAILED, "%s", why);
    return;
  }
  /* The shared volume at 0 dB, not saved, as the speakers' own sweeps;
   * back as it was afterwards. */
  const int32_t volume = strm_local_volume_get();
  (void)strm_local_volume_set(strm_local_volume_from_db(0), false);
  vTaskDelay(pdMS_TO_TICKS(50));
  err = strm_player_play_test(&t);
  int64_t anchor = 0;
  uint32_t gen = 0;
  bool anchored = false;
  for (int i = 0; err == ESP_OK && !anchored && i < CAL_TOG_START_MS / 50; ++i) {
    vTaskDelay(pdMS_TO_TICKS(50));
    anchored = strm_player_test_anchor(&anchor, &gen);
    if (!anchored && !strm_player_running()) break;
  }
  bool cut = false;
  if (anchored) { /* until it has played, and the room's decay */
    const int64_t end_us = anchor / 1000 + (int64_t)(wav_s * 1e6) + 300000;
    while (esp_timer_get_time() < end_us && strm_player_running()) vTaskDelay(pdMS_TO_TICKS(50));
    /* The player ends by itself just after its last sample; before the
     * last sweep is over it failed. */
    cut = !strm_player_running() &&
          esp_timer_get_time() < anchor / 1000 + (int64_t)((wav_s - CAL_TOG_TAIL_S) * 1e6);
    (void)strm_player_test_anchor(&anchor, &gen);
  }
  strm_player_stop();
  (void)strm_local_volume_set(volume, false);
  vTaskDelay(pdMS_TO_TICKS(100));
  strm_mic_stop();
  if (err != ESP_OK || !anchored) {
    set_message(STRM_CAL_FAILED, "The Streamer's player did not play the sweep (%s)",
                err != ESP_OK ? esp_err_to_name(err) : "it did not start");
    return;
  }
  if (gen != 1U || cut) {
    set_message(STRM_CAL_FAILED, "%s: measure again", cut ? "The Streamer's player stopped before the sweep ended"
                                                          : "The stream paused during the sweep (buffering)");
    return;
  }
  uint32_t n = 0;
  const int16_t *x = strm_mic_samples(&n);
  const uint32_t rate = STRM_MIC_RATE_HZ;
  const uint32_t len = (uint32_t)ceil(def.length_s * rate);
  const uint32_t period = (uint32_t)ceil(def.period_s * rate);
  const uint32_t pre = (uint32_t)(CAL_SWEEP_PRE_S * rate);
  /* In the WAV: sweep k starts at frame pre + k * period (as the player's
   * source makes it). */
  const double wpre = (double)lround(CAL_TOG_PRE_S * CAL_TOG_RATE);
  const double wper = (double)lround(def.period_s * CAL_TOG_RATE);
  strm_cal_sweep_t sw;
  memset(&sw, 0, sizeof(sw));
  sw.n = opts->repeats;
  double first = 0.0, last = 0.0;
  for (int k = 0; k < sw.n; ++k) {
    const int64_t emit = anchor + (int64_t)llround((wpre + k * wper) * 1e9 / CAL_TOG_RATE);
    double idx = 0.0;
    if (!x || !strm_mic_sample_at(emit, &idx) || idx < (double)pre ||
        idx + (double)period > (double)n) {
      set_message(STRM_CAL_FAILED, "Sweep %d of %d not placed in the recording", k + 1, sw.n);
      return;
    }
    if (k == 0) first = idx;
    last = idx;
    sw.start[k] = idx;
    sw.way[k] = SURROUND_CAL_WAY_LEFT | SURROUND_CAL_WAY_RIGHT;
    const uint32_t from = (uint32_t)idx - pre;
    const double ms = band_mean_square16(x + from, n - from, pre, len, rate, CAL_LEVEL_HP_HZ) -
                      noise->wide_ms;
    sw.snr_db[k] = (float)(10.0 * log10((ms > 1e-24 ? ms : 1e-24) / (noise->wide_ms + 1e-24)));
  }
  sw.from = (uint32_t)(first - (double)pre);
  const uint32_t to = (uint32_t)ceil(last) + period;
  sw.count = (to < n ? to : n) - sw.from;
  float peak = 0.0f;
  for (uint32_t i = sw.from; i < sw.from + sw.count; ++i) {
    if (fabsf(x[i] * MIC_K) > peak) peak = fabsf(x[i] * MIC_K);
  }
  for (int k = 0; k < sw.n; ++k) sw.start[k] -= (double)sw.from;
  sw.peak_dbfs = to_db(peak);
  sw.scale = peak > 1e-7f ? 0.98f / peak : 1.0f;
  sw.level_rms_db = (float)opts->level_db10 / 10.0f;
  sw.level_db = sw.level_rms_db + 3.01f;
  sw.def = def;
  sw.lo_hz = opts->lo_hz;
  sw.hi_hz = opts->hi_hz;
  sw.repeats = opts->repeats;
  float snr = sw.snr_db[0];
  for (int k = 1; k < sw.n; ++k) {
    if (sw.snr_db[k] < snr) snr = sw.snr_db[k];
  }
  AP_LOGI(TAG, "fronts and subwoofer together %.1f s %u-%u Hz at %.1f dBFS RMS: %d sweeps, "
               "%.1f dB above noise, peak %.1f dBFS",
          def.length_s, (unsigned)opts->lo_hz, (unsigned)opts->hi_hz, (double)sw.level_rms_db,
          sw.n, (double)snr, (double)sw.peak_dbfs);
  if (sw.peak_dbfs >= CAL_CLIP_DBFS) {
    set_message(STRM_CAL_FAILED, "Clipped (%.1f dBFS at the microphone): turn the level down "
                "or move the microphone away", (double)sw.peak_dbfs);
    return;
  }
  strlcpy(sw.name, "Fronts and subwoofer", sizeof(sw.name));
  sw.channel = -2;
  sw.kind = (uint8_t)CAL_SWEEP_WIDE;
  sw.together = true;
  sw.id = next_sweep_id();
  sw.valid = true;
  xSemaphoreTake(s_lock, portMAX_DELAY);
  s_status.sweep = sw;
  xSemaphoreGive(s_lock);
  set_message(STRM_CAL_DONE, "Measured the fronts and the subwoofer together at %.1f dBFS RMS, "
              "%.0f dB above the room noise.%s", (double)sw.level_rms_db, (double)snr,
              snr < CAL_SWEEP_MIN_SNR_DB ? " Quiet: a longer sweep, more repeats or a higher "
                                           "level help." : "");
}
#endif

/* Check levels, as REW's: pink noise for CAL_NOISE_S at the level of the
 * next measurement; the microphone's RMS and peak over its middle. */
static void run_levels(bool mic_ok, const char *mic_why, float noise_dbfs) {
  if (!mic_ok) {
    set_message(STRM_CAL_FAILED, "%s", mic_why ? mic_why : "No microphone");
    return;
  }
  strm_cal_speaker_t o;
  if (!find_request_speaker(&o, NULL)) {
    set_message(STRM_CAL_FAILED, "The speaker is not connected");
    return;
  }
  /* The noise never above STRM_CAL_NOISE_MAX_DB10, where its 4x peaks reach
   * full scale: louder, the speaker would clip it. The result is scaled up
   * by the difference. */
  strm_cal_sweep_opts_t play_opts = s_sweep_req.opts;
  const int16_t asked_db10 = play_opts.level_db10;
  if (play_opts.level_db10 > STRM_CAL_NOISE_MAX_DB10) play_opts.level_db10 = STRM_CAL_NOISE_MAX_DB10;
  ESP_LOGI(TAG, "%s: Check levels noise at %.1f dBFS RMS, peaks %.1f (its level %.1f)",
           o.name, play_opts.level_db10 / 10.0, play_opts.level_db10 / 10.0 + 12.04,
           asked_db10 / 10.0);
  const strm_cal_sweep_opts_t *opts = &play_opts;
  const float delta_db = (float)(asked_db10 - play_opts.level_db10) / 10.0f;
  set_message(STRM_CAL_BUSY, "Check levels: pink noise from %s at %.1f dBFS RMS%s", o.name,
              opts->level_db10 / 10.0, delta_db > 0.0f ? " (scaled up to the level asked)" : "");
  const uint32_t play_ms = (uint32_t)(CAL_NOISE_S * 1000.0) + 1000U;
  const uint32_t rec_s = (play_ms + 1999U) / 1000U;
  const esp_err_t mic_err = strm_mic_start(rec_s, rec_s);
  if (mic_err != ESP_OK) {
    mic_note(o.note, sizeof(o.note), mic_err);
    set_message(STRM_CAL_FAILED, "%s", o.note);
    return;
  }
  vTaskDelay(pdMS_TO_TICKS(50));
  const bool played = request_play(&o, CAL_NOISE_PINK, 0, 1U, SURROUND_CAL_RAW, opts, play_ms);
  vTaskDelay(pdMS_TO_TICKS(100));
  strm_mic_stop();
  uint32_t n = 0;
  const int16_t *x = strm_mic_samples(&n);
  int64_t emit_local = 0;
  double idx = 0.0;
  const uint32_t rate = STRM_MIC_RATE_HZ;
  if (!played || !x || s_result.n == 0U ||
      !strm_speakers_tsf_to_local(s_result.emit_tsf_ns[0], &emit_local) ||
      !strm_mic_sample_at(emit_local, &idx) || idx < 0.0 ||
      idx + CAL_NOISE_S * rate > (double)n) {
    strm_mic_release();
    set_message(STRM_CAL_FAILED, "%s: %s", o.name, o.note[0] ? o.note : "the noise was not heard");
    return;
  }
  /* The middle of it: past the room's build-up, before the end. */
  const uint32_t from = (uint32_t)idx + rate / 2U, to = (uint32_t)idx + (uint32_t)(CAL_NOISE_S * rate) - rate / 4U;
  double mean = 0.0;
  for (uint32_t i = from; i < to; ++i) mean += x[i] * MIC_K;
  mean /= (double)(to - from);
  double sq = 0.0, peak = 0.0;
  for (uint32_t i = from; i < to; ++i) {
    const double v = x[i] * MIC_K - mean;
    sq += v * v;
    if (fabs(v) > peak) peak = fabs(v);
  }
  strm_mic_release();
  const float real_peak_dbfs = to_db(peak);
  strm_cal_levels_t lv = {.valid = true,
                        .level_rms_db = (float)asked_db10 / 10.0f,
                        .rms_dbfs = to_db(sqrt(sq / (double)(to - from))) + delta_db,
                        .peak_dbfs = real_peak_dbfs + delta_db,
                        .noise_dbfs = noise_dbfs,
                        .estimated = delta_db > 0.0f,
                        .played_rms_db = (float)opts->level_db10 / 10.0f};
  /* Clipping is what the microphone really recorded, not the estimate. */
  lv.clipped = real_peak_dbfs >= CAL_CLIP_DBFS;
  memcpy(lv.mac, o.mac, sizeof(lv.mac));
  strlcpy(lv.name, o.name, sizeof(lv.name));
  xSemaphoreTake(s_lock, portMAX_DELAY);
  s_status.levels = lv;
  xSemaphoreGive(s_lock);
  AP_LOGI(TAG, "Check levels %s, asked %.1f, played %.1f dBFS RMS: microphone %.1f dBFS RMS, "
               "peak %.1f%s, room noise %.1f dBFS%s",
          o.name, (double)lv.level_rms_db, (double)lv.played_rms_db, (double)lv.rms_dbfs,
          (double)lv.peak_dbfs, lv.estimated ? " (scaled)" : "", (double)noise_dbfs,
          lv.clipped ? ", clipped" : "");
  set_message(lv.clipped ? STRM_CAL_FAILED : STRM_CAL_DONE,
              "%s: %.1f dBFS RMS at the microphone, %.0f dB above the room noise%s", o.name,
              (double)lv.rms_dbfs, (double)(lv.rms_dbfs - noise_dbfs),
              lv.clipped ? "; clipped: turn the level down" : "");
}

/* Test tone (Room EQ, Step 2): the pink noise of Check levels from one
 * speaker through its EQ, as it plays, for CAL_NOISE_S; nothing recorded.
 * The level asked (strm_calib_tone_start keeps it within Check levels'
 * limits) plus the speaker's own Level, so speakers compare by ear as they
 * play. */
static void run_tone(void) {
  strm_cal_speaker_t o;
  int16_t trim = 0;
  if (!find_request_speaker(&o, &trim)) {
    set_message(STRM_CAL_FAILED, "The speaker is not connected");
    return;
  }
  int32_t lvl = (int32_t)s_sweep_req.opts.level_db10 + trim;
  if (lvl < STRM_CAL_LEVEL_MIN_DB10) lvl = STRM_CAL_LEVEL_MIN_DB10;
  strm_cal_sweep_opts_t opts = {.level_db10 = (int16_t)lvl, .repeats = 1};
  set_message(STRM_CAL_BUSY, "Test tone: pink noise from %s for %.0f s at %.1f dBFS RMS "
              "(its Level %+.1f dB)", o.name, CAL_NOISE_S, lvl / 10.0, trim / 10.0);
  const uint32_t play_ms = (uint32_t)(CAL_NOISE_S * 1000.0) + 1000U;
  /* No SURROUND_CAL_RAW: through the speaker's EQ. */
  const bool played = request_play(&o, CAL_NOISE_PINK, 0, 1U, 0U, &opts, play_ms);
  if (played) {
    set_message(STRM_CAL_DONE, "Test tone from %s: %.0f s at %.1f dBFS RMS", o.name, CAL_NOISE_S,
                lvl / 10.0);
  } else {
    set_message(STRM_CAL_FAILED, "%s did not play the test tone", o.name);
  }
}

static void calib_task(void *arg) {
  const cal_mode_t mode = (cal_mode_t)(uintptr_t)arg;
  const bool mic_test = mode == CAL_MODE_TEST;
  const bool tone = mode == CAL_MODE_TONE; /* plays, records nothing */
  bool stopped_airplay = false;
  float rms = 0.0f, peak = 0.0f;
  cal_noise_t noise = {0};
  /* A bi-amp speaker's drivers one by one: the room noise also in the
   * tweeter's band (sweep_once). */
  if (mode == CAL_MODE_SWEEP && s_sweep_req.per_way && s_sweep_req.opts.xo_hz)
    noise.hf_hz = s_sweep_req.opts.xo_hz / 2.0;
  const char *why = NULL;
  /* 1. Is there a microphone at all? This works while music plays, so the
   *    result is known before the sender is disconnected. */
  bool mic_ok = false;
  if (!tone) {
    set_message(STRM_CAL_BUSY, "Checking the microphone");
    mic_ok = measure_noise(&rms, &peak, &noise, &why);
  }
  if (mic_test) {
    store_noise(mic_ok, rms, peak);
    if (mic_ok) {
      set_message(STRM_CAL_DONE, "Microphone works; room noise %.0f dBFS", (double)rms);
    } else {
      set_message(STRM_CAL_FAILED, "%s", why);
    }
  } else {
    /* Reserve the listener even without an active stream: a new sender must
     * not enter during the quiet-room recording or the chirps. */
    const bool had_sender = !sound_engine_is_idle();
    const bool quiet = stop_sender();
    stopped_airplay = had_sender;
    if (!quiet) {
      set_message(STRM_CAL_FAILED, "The AirPlay sender did not let go; try again");
    } else if (tone) {
      run_tone();
    } else {
      /* 3. The noise of the quiet room, then the speakers. Without a
       *    microphone they still play, so the procedure can be heard. */
      if (mic_ok) {
        set_message(STRM_CAL_BUSY, "Listening to the room");
        mic_ok = measure_noise(&rms, &peak, &noise, &why);
      }
      store_noise(mic_ok, rms, peak);
      if (mode == CAL_MODE_SWEEP) {
        run_sweep(mic_ok, why, &noise, rms);
#if CONFIG_STREAMER_USB_PLAYER
      } else if (mode == CAL_MODE_TOGETHER) {
        run_together(mic_ok, why, &noise);
#endif
      } else if (mode == CAL_MODE_LEVELS) {
        run_levels(mic_ok, why, rms);
      } else {
        run_speakers(mic_ok, why, &noise);
      }
    }
  }
  /* The recording is no longer needed, except a sweep's: the Room EQ page
   * fetches it (strm_calib_sweep_samples), and it goes when the USB player or
   * the radio starts (strm_calib_release_recording). Kept, ~2 MiB of PSRAM
   * would be missing for them. */
  if (mode != CAL_MODE_SWEEP && mode != CAL_MODE_TOGETHER) strm_mic_release();
  if (!mic_test) {
    /* AirPlay again; also after a stop that timed out. */
    if (rtsp_server_is_idle()) {
      const esp_err_t err = rtsp_server_start();
      if (err != ESP_OK) {
        ESP_LOGE(TAG, "AirPlay restart failed: %s", esp_err_to_name(err));
        set_message(STRM_CAL_FAILED, "AirPlay could not restart: %s", esp_err_to_name(err));
      }
    }
  }
  xSemaphoreTake(s_lock, portMAX_DELAY);
  s_status.sender_stopped = stopped_airplay;
  s_running = false;
  xSemaphoreGive(s_lock);
  vTaskDelete(NULL);
}

static bool init_once(void) {
  /* Initialised by the HTTP task; retry either allocation after low memory. */
  if (!s_lock) s_lock = xSemaphoreCreateMutex();
  if (!s_result_sem) s_result_sem = xSemaphoreCreateBinary();
  return s_lock && s_result_sem;
}

static esp_err_t start_mode(cal_mode_t mode) {
#if !(defined(CONFIG_AIRPLAY_SURROUND_CAL_MIC) && CONFIG_AIRPLAY_SURROUND_CAL_MIC)
  (void)mode;
  return ESP_ERR_NOT_SUPPORTED;
#else
  const bool mic_test_only = mode == CAL_MODE_TEST;
  if (strm_rew_active()) return ESP_ERR_INVALID_STATE; /* the REW mode has the speakers */
  if (!init_once()) return ESP_ERR_NO_MEM;
  strm_local_src_stop(); /* the chirps need the speakers free */
  xSemaphoreTake(s_lock, portMAX_DELAY);
  if (s_running) {
    xSemaphoreGive(s_lock);
    return ESP_ERR_INVALID_STATE;
  }
  s_running = true;
  s_run_test_db10 = strm_calib_test_get(); /* NVS, here in the HTTP task */
  memset(&s_status, 0, sizeof(s_status));
  s_status.mic_built = true;
  s_status.mic_test = mic_test_only;
  s_status.sweep_run = mode == CAL_MODE_SWEEP || mode == CAL_MODE_TOGETHER;
  s_status.levels_run = mode == CAL_MODE_LEVELS;
  s_status.state = STRM_CAL_BUSY;
  xSemaphoreGive(s_lock);
  if (xTaskCreatePinnedToCore(calib_task, "strm_calib", CAL_TASK_STACK,
                              (void *)(uintptr_t)mode, CAL_TASK_PRIORITY,
                              NULL, 1) != pdPASS) {
    xSemaphoreTake(s_lock, portMAX_DELAY);
    s_running = false;
    s_status.state = STRM_CAL_IDLE;
    xSemaphoreGive(s_lock);
    return ESP_ERR_NO_MEM;
  }
  return ESP_OK;
#endif
}

esp_err_t strm_calib_start(bool mic_test_only) {
#if defined(SURROUND_PROTO_ROOMEQ)
  if (!mic_test_only && !strm_calib_running()) {
    strm_speaker_info_t *list = malloc(sizeof(strm_speaker_info_t) * SURROUND_MAX_SPEAKERS);
    if (!list) return ESP_ERR_NO_MEM;
    s_lvl_plays = strm_speakers_list_each(list);
    for (size_t i = 0; i < s_lvl_plays; ++i) {
      memcpy(s_lvl_play[i].mac, list[i].mac, sizeof(s_lvl_play[i].mac));
      s_lvl_play[i].db10 = strm_calib_cap_get(list[i].mac);
    }
    free(list);
  }
#endif
  return start_mode(mic_test_only ? CAL_MODE_TEST : CAL_MODE_FULL);
}

/* A connected speaker's role, false if it is not connected. */
static bool connected_role(const uint8_t mac[6], int8_t *channel) {
  strm_speaker_info_t *list = malloc(sizeof(strm_speaker_info_t) * SURROUND_MAX_SPEAKERS);
  if (!list) return false;
  const size_t n = strm_speakers_list_each(list);
  bool found = false;
  for (size_t i = 0; i < n && !found; ++i) {
    found = list[i].config_valid && memcmp(list[i].mac, mac, 6) == 0;
    if (found && channel) *channel = list[i].config.channel;
  }
  free(list);
  return found;
}

/* ---- The level limit of each speaker, in the Streamer's NVS ---- */
#define CAL_CAP_NS "strm_calib"

static void cap_key(const uint8_t mac[6], char key[16]) {
  snprintf(key, 16, "c%02x%02x%02x%02x%02x%02x", mac[0], mac[1], mac[2], mac[3], mac[4], mac[5]);
}

int16_t strm_calib_cap_get(const uint8_t mac[6]) {
  int16_t v = STRM_CAL_TEST_NOISE_DB10(strm_calib_test_get());
  if (v < STRM_CAL_LEVEL_MIN_DB10) v = STRM_CAL_LEVEL_MIN_DB10;
  if (v > STRM_CAL_LEVEL_MAX_DB10) v = STRM_CAL_LEVEL_MAX_DB10;
  nvs_handle_t h;
  if (mac && nvs_open(CAL_CAP_NS, NVS_READONLY, &h) == ESP_OK) {
    char key[16];
    cap_key(mac, key);
    int16_t got = 0;
    if (nvs_get_i16(h, key, &got) == ESP_OK && got >= STRM_CAL_LEVEL_MIN_DB10 &&
        got <= STRM_CAL_LEVEL_MAX_DB10)
      v = got;
    nvs_close(h);
  }
  return v;
}

esp_err_t strm_calib_cap_set(const uint8_t mac[6], int16_t cap_db10) {
  if (!mac || cap_db10 < STRM_CAL_LEVEL_MIN_DB10 || cap_db10 > STRM_CAL_LEVEL_MAX_DB10)
    return ESP_ERR_INVALID_ARG;
  nvs_handle_t h;
  esp_err_t err = nvs_open(CAL_CAP_NS, NVS_READWRITE, &h);
  if (err != ESP_OK) return err;
  char key[16];
  cap_key(mac, key);
  err = nvs_set_i16(h, key, cap_db10);
  if (err == ESP_OK) err = nvs_commit(h);
  nvs_close(h);
  AP_LOGI(TAG, "Room EQ level limit of %02x:%02x:%02x:%02x:%02x:%02x: %.1f dBFS RMS (%s)",
          mac[0], mac[1], mac[2], mac[3], mac[4], mac[5], cap_db10 / 10.0, esp_err_to_name(err));
  return err;
}

/* ---- When Calibrate was last applied, and what changed since ----
 * In the same namespace: cal_t (ms since 1970, from the page: the Streamer
 * may have no clock), and per speaker d<mac> (its distance, cm) and e<mac>
 * (1: its EQ was saved since). */
#define CAL_T_KEY "cal_t"

static void spk_key(char prefix, const uint8_t mac[6], char key[16]) {
  snprintf(key, 16, "%c%02x%02x%02x%02x%02x%02x", prefix, mac[0], mac[1], mac[2], mac[3], mac[4],
           mac[5]);
}

int64_t strm_calib_applied_t(void) {
  int64_t t = 0;
  nvs_handle_t h;
  if (nvs_open(CAL_CAP_NS, NVS_READONLY, &h) == ESP_OK) {
    (void)nvs_get_i64(h, CAL_T_KEY, &t);
    nvs_close(h);
  }
  return t;
}

/* The speakers page reads these every second: kept in RAM after the first
 * read, forgotten when they change. HTTP task only. */
#define CAL_REC_MAX 16
typedef struct {
  uint8_t mac[6];
  bool found;
  uint8_t e;
  uint16_t cm;
  uint8_t src; /* where its EQ came from (o<mac>), STRM_EQ_SRC_NONE unknown */
  int64_t src_t; /* and when (w<mac>) */
} cal_rec_t;
static cal_rec_t s_rec[CAL_REC_MAX];
static int s_nrec, s_rec_next;

static void rec_forget(void) {
  s_nrec = 0;
  s_rec_next = 0;
}

/* A speaker's record from NVS, kept in s_rec (the oldest goes). */
static const cal_rec_t *rec_load(const uint8_t mac[6]) {
  cal_rec_t r = {.found = false};
  memcpy(r.mac, mac, 6);
  nvs_handle_t h;
  if (nvs_open(CAL_CAP_NS, NVS_READONLY, &h) == ESP_OK) {
    char key[16];
    spk_key('d', mac, key);
    r.found = nvs_get_u16(h, key, &r.cm) == ESP_OK;
    spk_key('e', mac, key);
    (void)nvs_get_u8(h, key, &r.e);
    spk_key('o', mac, key);
    (void)nvs_get_u8(h, key, &r.src);
    spk_key('w', mac, key);
    (void)nvs_get_i64(h, key, &r.src_t);
    nvs_close(h);
  }
  const int k = s_nrec < CAL_REC_MAX ? s_nrec++ : (s_rec_next++ % CAL_REC_MAX);
  s_rec[k] = r;
  return &s_rec[k];
}

bool strm_calib_speaker_cal(const uint8_t mac[6], float *distance_m, bool *eq_after) {
  if (!mac) return false;
  const cal_rec_t *c = NULL;
  for (int i = 0; i < s_nrec && !c; ++i) {
    if (memcmp(s_rec[i].mac, mac, 6) == 0) c = &s_rec[i];
  }
  if (!c) c = rec_load(mac);
  if (distance_m) *distance_m = c->cm / 100.0f;
  if (eq_after) *eq_after = c->found && c->e != 0;
  return c->found;
}

bool strm_calib_eq_source(const uint8_t mac[6], uint8_t *src, int64_t *t) {
  if (!mac) return false;
  const cal_rec_t *c = NULL;
  for (int i = 0; i < s_nrec && !c; ++i) {
    if (memcmp(s_rec[i].mac, mac, 6) == 0) c = &s_rec[i];
  }
  if (!c) c = rec_load(mac);
  if (src) *src = c->src;
  if (t) *t = c->src_t;
  return c->src != STRM_EQ_SRC_NONE;
}

void strm_calib_note_eq_source(const uint8_t mac[6], uint8_t src, int64_t t) {
  nvs_handle_t h;
  if (!mac || src > STRM_EQ_SRC_CLEARED || nvs_open(CAL_CAP_NS, NVS_READWRITE, &h) != ESP_OK)
    return;
  char key[16];
  spk_key('o', mac, key);
  esp_err_t err = nvs_set_u8(h, key, src);
  spk_key('w', mac, key);
  if (err == ESP_OK) err = nvs_set_i64(h, key, t > 0 ? t : 0);
  if (err == ESP_OK) (void)nvs_commit(h);
  nvs_close(h);
  rec_forget();
}

void strm_calib_note_eq_saved(const uint8_t mac[6]) {
  nvs_handle_t h;
  if (!mac || nvs_open(CAL_CAP_NS, NVS_READWRITE, &h) != ESP_OK) return;
  char key[16];
  uint8_t e = 0;
  spk_key('e', mac, key);
  if (nvs_get_u8(h, key, &e) != ESP_OK || e != 1) {
    if (nvs_set_u8(h, key, 1) == ESP_OK) (void)nvs_commit(h);
  }
  nvs_close(h);
  rec_forget();
}

/* After Apply: the time, and each speaker that took it (its distance, EQ not
 * changed since). */
static void note_applied(const strm_cal_status_t *st, const bool *took, int64_t t) {
  nvs_handle_t h;
  if (nvs_open(CAL_CAP_NS, NVS_READWRITE, &h) != ESP_OK) return;
  if (t > 0) (void)nvs_set_i64(h, CAL_T_KEY, t);
  for (int i = 0; i < st->count; ++i) {
    const strm_cal_speaker_t *o = &st->spk[i];
    if (!took[i]) continue;
    char key[16];
    if (o->measured && o->distance_m > 0.0f && o->distance_m < 600.0f) {
      spk_key('d', o->mac, key);
      (void)nvs_set_u16(h, key, (uint16_t)lroundf(o->distance_m * 100.0f));
    }
    spk_key('e', o->mac, key);
    (void)nvs_set_u8(h, key, 0);
  }
  (void)nvs_commit(h);
  nvs_close(h);
  rec_forget();
}

#define CAL_TEST_KEY "test_db10"

int16_t strm_calib_test_get(void) {
  int16_t v = STRM_CAL_TEST_DEFAULT_DB10;
  nvs_handle_t h;
  if (nvs_open(CAL_CAP_NS, NVS_READONLY, &h) == ESP_OK) {
    int16_t got = 0;
    if (nvs_get_i16(h, CAL_TEST_KEY, &got) == ESP_OK && got >= STRM_CAL_TEST_MIN_DB10 &&
        got <= STRM_CAL_TEST_MAX_DB10)
      v = got;
    nvs_close(h);
  }
  return v;
}

/* What is kept of one speaker by its id: its own level, distance, whether
 * its EQ changed after Calibrate, and where that EQ came from. */
typedef struct {
  bool c, d, e, o, w;
  int16_t cap;
  uint16_t cm;
  uint8_t after, src;
  int64_t t;
} kept_t;

static void kept_read(nvs_handle_t h, const uint8_t id[6], kept_t *k) {
  char key[16];
  memset(k, 0, sizeof(*k));
  spk_key('c', id, key);
  k->c = nvs_get_i16(h, key, &k->cap) == ESP_OK;
  spk_key('d', id, key);
  k->d = nvs_get_u16(h, key, &k->cm) == ESP_OK;
  spk_key('e', id, key);
  k->e = nvs_get_u8(h, key, &k->after) == ESP_OK;
  spk_key('o', id, key);
  k->o = nvs_get_u8(h, key, &k->src) == ESP_OK;
  spk_key('w', id, key);
  k->w = nvs_get_i64(h, key, &k->t) == ESP_OK;
}

static void kept_write(nvs_handle_t h, const uint8_t id[6], const kept_t *k) {
  char key[16];
  spk_key('c', id, key);
  (void)(k->c ? nvs_set_i16(h, key, k->cap) : nvs_erase_key(h, key));
  spk_key('d', id, key);
  (void)(k->d ? nvs_set_u16(h, key, k->cm) : nvs_erase_key(h, key));
  spk_key('e', id, key);
  (void)(k->e ? nvs_set_u8(h, key, k->after) : nvs_erase_key(h, key));
  spk_key('o', id, key);
  (void)(k->o ? nvs_set_u8(h, key, k->src) : nvs_erase_key(h, key));
  spk_key('w', id, key);
  (void)(k->w ? nvs_set_i64(h, key, k->t) : nvs_erase_key(h, key));
}

/* The id slot (0 the board's MAC, 1 the second speaker's) whose record the
 * speaker with this role had before, -1 for a role that was not here. */
static int kept_slot(int role, int channel, int second) {
  if (second == SURROUND_ROLE_NONE) return role == channel ? 0 : -1;
  if (role != channel && role != second) return -1;
  return role == (channel < second ? channel : second) ? 0 : 1;
}

void strm_calib_follow_roles(const strm_speaker_info_t *s) {
  static struct {
    uint8_t mac[6];
    int8_t channel, second;
  } seen[SURROUND_MAX_SPEAKERS];
  static uint8_t used, next;
  if (!s->config_valid || !s->outputs_valid) return;
  const int8_t ch = s->config.channel, second = s->outputs.second;
  int i = 0;
  while (i < used && memcmp(seen[i].mac, s->mac, 6) != 0) ++i;
  if (i == used) { /* first seen since the start */
    i = used < SURROUND_MAX_SPEAKERS ? used++ : next++ % SURROUND_MAX_SPEAKERS;
    memcpy(seen[i].mac, s->mac, 6);
    seen[i].channel = ch;
    seen[i].second = second;
    return;
  }
  const int was = seen[i].channel, was2 = seen[i].second;
  if (was == ch && was2 == second) return;
  seen[i].channel = ch;
  seen[i].second = second;
  /* One speaker given another role is the same speaker, as before. */
  if (was2 == SURROUND_ROLE_NONE && second == SURROUND_ROLE_NONE) return;
  int from[2] = {-1, -1};
  if (second == SURROUND_ROLE_NONE) {
    from[0] = kept_slot(ch, was, was2);
  } else {
    from[0] = kept_slot(ch < second ? ch : second, was, was2);
    from[1] = kept_slot(ch < second ? second : ch, was, was2);
  }
  if (from[0] == 0 && from[1] == 1) return; /* only the outputs changed places */
  nvs_handle_t h;
  if (nvs_open(CAL_CAP_NS, NVS_READWRITE, &h) != ESP_OK) return;
  uint8_t id[2][6];
  strm_id_board(s->mac, id[0]);
  memcpy(id[1], id[0], 6);
  id[1][0] |= STRM_ID_SECOND;
  kept_t old[2];
  kept_read(h, id[0], &old[0]);
  kept_read(h, id[1], &old[1]);
  static const kept_t none = {0};
  for (int k = 0; k < 2; ++k) kept_write(h, id[k], from[k] < 0 ? &none : &old[from[k]]);
  (void)nvs_commit(h);
  nvs_close(h);
  rec_forget();
  AP_LOGI(TAG, "%s: roles %d + %d now, its calibration goes with them", s->name, (int)ch,
          (int)second);
}

esp_err_t strm_calib_test_set(int16_t db10) {
  if (db10 < STRM_CAL_TEST_MIN_DB10 || db10 > STRM_CAL_TEST_MAX_DB10) return ESP_ERR_INVALID_ARG;
  nvs_handle_t h;
  esp_err_t err = nvs_open(CAL_CAP_NS, NVS_READWRITE, &h);
  if (err != ESP_OK) return err;
  err = nvs_set_i16(h, CAL_TEST_KEY, db10);
  if (err == ESP_OK) err = nvs_commit(h);
  nvs_close(h);
  ESP_LOGI(TAG, "Test level: %.1f dBFS peak (%s)", db10 / 10.0, esp_err_to_name(err));
  return err;
}

/* The level asked (RMS) against the range and the speaker's own level for
 * Room EQ, the most it plays for a measurement. */
static esp_err_t level_allowed(const uint8_t mac[6], int16_t level_db10) {
  if (level_db10 < STRM_CAL_LEVEL_MIN_DB10 || level_db10 > STRM_CAL_LEVEL_MAX_DB10)
    return ESP_ERR_INVALID_ARG;
  return level_db10 > strm_calib_cap_get(mac) ? ESP_ERR_INVALID_SIZE : ESP_OK;
}

esp_err_t strm_calib_sweep_start(const uint8_t mac[6], bool raw, bool per_way,
                               const strm_cal_sweep_opts_t *opts) {
  if (!mac || !opts || opts->repeats < 1U || opts->repeats > STRM_CAL_REPEATS_MAX)
    return ESP_ERR_INVALID_ARG;
  int8_t channel = -1;
  if (!connected_role(mac, &channel)) return ESP_ERR_NOT_FOUND;
  const esp_err_t lv = level_allowed(mac, opts->level_db10);
  if (lv != ESP_OK) return lv;
  const bool ways = per_way && channel != CAL_AAC_SPEAKER_LFE;
  const int sweeps = (ways ? (opts->all_ways ? 3 : 2) : 1) * (int)opts->repeats;
  cal_sweep_def_t def;
  uint32_t play_ms = 0;
  if (sweeps > SURROUND_CAL_BURSTS_MAX || !sweep_plan(opts, sweeps, &def, &play_ms))
    return ESP_ERR_INVALID_ARG;
  if (play_ms + 2000U > STRM_CAL_RECORD_MAX_S * 1000U) return ESP_ERR_INVALID_SIZE;
  if (strm_calib_running()) return ESP_ERR_INVALID_STATE;
  /* Read by the task this start creates, after it. */
  memcpy(s_sweep_req.mac, mac, sizeof(s_sweep_req.mac));
  s_sweep_req.raw = raw;
  s_sweep_req.per_way = per_way;
  s_sweep_req.opts = *opts;
  return start_mode(CAL_MODE_SWEEP);
}

esp_err_t strm_calib_together_start(const strm_cal_sweep_opts_t *opts) {
#if !CONFIG_STREAMER_USB_PLAYER
  (void)opts;
  return ESP_ERR_NOT_SUPPORTED;
#else
  if (!opts || opts->repeats < 1U || opts->repeats > STRM_CAL_REPEATS_MAX)
    return ESP_ERR_INVALID_ARG;
  cal_sweep_def_t def;
  uint32_t play_ms = 0;
  if (!sweep_plan(opts, opts->repeats, &def, &play_ms)) return ESP_ERR_INVALID_ARG;
  if (together_wav_s(&def, opts->repeats) + CAL_TOG_START_MS / 1000.0 + 1.0 >
      (double)STRM_CAL_RECORD_MAX_S)
    return ESP_ERR_INVALID_SIZE;
  /* Who plays: the fronts (L, R, a Mono mix) and the subwoofer; the level
   * within each one's limit. */
  strm_speaker_info_t *list = malloc(sizeof(strm_speaker_info_t) * SURROUND_MAX_SPEAKERS);
  if (!list) return ESP_ERR_NO_MEM;
  const size_t count = strm_speakers_list(list);
  bool front = false, sub = false;
  esp_err_t lv = ESP_OK;
  for (size_t i = 0; i < count && lv == ESP_OK; ++i) {
    if (!list[i].config_valid) continue;
    const int8_t ch = list[i].config.channel;
    const bool f = ch == 0 || ch == 1 || ch == -1, s = ch == CAL_AAC_SPEAKER_LFE;
    if (!f && !s) continue;
    front |= f;
    sub |= s;
    lv = level_allowed(list[i].mac, opts->level_db10);
  }
  free(list);
  if (lv != ESP_OK) return lv;
  if (!front || !sub) return ESP_ERR_NOT_FOUND;
  if (strm_calib_running()) return ESP_ERR_INVALID_STATE;
  memset(s_sweep_req.mac, 0, sizeof(s_sweep_req.mac));
  s_sweep_req.raw = false;
  s_sweep_req.per_way = false;
  s_sweep_req.opts = *opts;
  return start_mode(CAL_MODE_TOGETHER);
#endif
}

esp_err_t strm_calib_tone_start(const uint8_t mac[6], int16_t level_db10) {
  if (!mac) return ESP_ERR_INVALID_ARG;
  if (!connected_role(mac, NULL)) return ESP_ERR_NOT_FOUND;
  /* At the level of Calibrate, for all speakers: the noise's peaks (4x RMS)
   * at the Test level, and at full scale at most. */
  int16_t lim = STRM_CAL_NOISE_MAX_DB10;
  const int16_t test_rms = (int16_t)(strm_calib_test_get() - 121);
  if (test_rms < lim) lim = test_rms;
  int16_t lvl = level_db10 == INT16_MIN ? lim : level_db10;
  if (lvl > lim) lvl = lim;
  if (lvl < STRM_CAL_LEVEL_MIN_DB10) return ESP_ERR_INVALID_ARG;
  if (strm_calib_running()) return ESP_ERR_INVALID_STATE;
  memcpy(s_sweep_req.mac, mac, sizeof(s_sweep_req.mac));
  memset(&s_sweep_req.opts, 0, sizeof(s_sweep_req.opts));
  s_sweep_req.opts.level_db10 = lvl;
  return start_mode(CAL_MODE_TONE);
}

esp_err_t strm_calib_levels_start(const uint8_t mac[6], int16_t level_db10) {
  if (!mac) return ESP_ERR_INVALID_ARG;
  if (!connected_role(mac, NULL)) return ESP_ERR_NOT_FOUND;
  const esp_err_t lv = level_allowed(mac, level_db10);
  if (lv != ESP_OK) return lv;
  if (strm_calib_running()) return ESP_ERR_INVALID_STATE;
  memcpy(s_sweep_req.mac, mac, sizeof(s_sweep_req.mac));
  memset(&s_sweep_req.opts, 0, sizeof(s_sweep_req.opts));
  s_sweep_req.opts.level_db10 = level_db10;
  return start_mode(CAL_MODE_LEVELS);
}

bool strm_calib_sweep_samples(uint64_t id, const int16_t **samples, strm_cal_sweep_t *info) {
  if (!init_once() || !samples || !info) return false;
  xSemaphoreTake(s_lock, portMAX_DELAY);
  const bool ok = !s_running && s_status.sweep_run && s_status.sweep.valid &&
                  s_status.sweep.id == id;
  if (ok) {
    *info = s_status.sweep;
    s_sweep_readers++;
  }
  xSemaphoreGive(s_lock);
  if (!ok) return false;
  uint32_t n = 0;
  const int16_t *x = strm_mic_samples(&n);
  if (!x || info->from + info->count > n) { /* released for the player or the radio */
    strm_calib_sweep_done();
    return false;
  }
  *samples = x + info->from;
  return true;
}

void strm_calib_sweep_done(void) {
  if (!init_once()) return;
  xSemaphoreTake(s_lock, portMAX_DELAY);
  if (s_sweep_readers > 0) s_sweep_readers--;
  xSemaphoreGive(s_lock);
}

void strm_calib_release_recording(void) {
  if (!init_once()) return;
  xSemaphoreTake(s_lock, portMAX_DELAY);
  if (!s_running && s_sweep_readers == 0) strm_mic_release();
  xSemaphoreGive(s_lock);
}

bool strm_calib_running(void) { return atomic_load_explicit(&s_running, memory_order_relaxed); }

void strm_calib_get(strm_cal_status_t *out) {
  if (!init_once()) {
    memset(out, 0, sizeof(*out));
    return;
  }
  xSemaphoreTake(s_lock, portMAX_DELAY);
  *out = s_status;
  /* Completion includes restoring AirPlay, not just the last DSP result. */
  if (s_running) out->state = STRM_CAL_BUSY;
  xSemaphoreGive(s_lock);
#if defined(CONFIG_AIRPLAY_SURROUND_CAL_MIC) && CONFIG_AIRPLAY_SURROUND_CAL_MIC
  out->mic_built = true;
#endif
}

static const surround_config_t *calibration_speaker(const strm_cal_speaker_t *o,
                                                    size_t count) {
  for (size_t i = 0; i < count; ++i) {
    if (s_list[i].config_valid && s_list[i].config.channel == o->channel &&
        memcmp(s_list[i].mac, o->mac, sizeof(o->mac)) == 0) {
      return &s_list[i].config;
    }
  }
  return NULL;
}

/* Why a speaker cannot take its result now, as its note says; NULL: it can.
 * Only "another role" is not helped by Apply again. */
static const char *apply_obstacle(const strm_cal_speaker_t *o, size_t count) {
  for (size_t i = 0; i < count; ++i) {
    if (memcmp(s_list[i].mac, o->mac, sizeof(o->mac)) != 0) continue;
    if (!s_list[i].config_valid) return "Not ready yet. Apply again in a moment.";
    if (s_list[i].config.channel != o->channel) return "Plays another role now. Calibrate again.";
    return NULL;
  }
  return "Not connected. Apply again once it is back.";
}

esp_err_t strm_calib_apply(int *applied, int *remaining, int64_t t) {
  if (applied) *applied = 0;
  if (remaining) *remaining = 0;
  if (!init_once()) return ESP_ERR_NO_MEM;
  xSemaphoreTake(s_lock, portMAX_DELAY);
  if (s_running || s_status.state != STRM_CAL_DONE || s_status.mic_test ||
      s_status.sweep_run) {
    xSemaphoreGive(s_lock);
    return ESP_ERR_INVALID_STATE;
  }
  s_running = true;
  const strm_cal_status_t st = s_status;
  xSemaphoreGive(s_lock);
  int wanted = 0, n = 0, waiting = 0;
  bool took[SURROUND_MAX_SPEAKERS] = {false};
  bool sent[SURROUND_MAX_SPEAKERS] = {false};
  const char *why[SURROUND_MAX_SPEAKERS] = {NULL};
  surround_set_config_t request[SURROUND_MAX_SPEAKERS] = {0};
  size_t count = strm_speakers_list_each(s_list);
  for (int i = 0; i < st.count; ++i) {
    const strm_cal_speaker_t *o = &st.spk[i];
    if (!o->has_suggestion) continue;
    wanted++;
    why[i] = apply_obstacle(o, count);
    if (why[i]) continue;
    request[i] = (surround_set_config_t){
        .fields = SURROUND_SET_DELAY,
        .delay_us = (int32_t)lroundf(o->delay_ms * 1000.0f),
    };
    if (o->has_trim) {
      request[i].fields |= SURROUND_SET_TRIM;
      request[i].trim_db10 = (int16_t)lroundf(o->trim_db * 10.0f);
    }
    if (strm_speakers_set_speaker(o->mac, o->channel, &request[i]) == ESP_OK) {
      sent[i] = true;
      waiting++;
    } else {
      why[i] = "Not reached. Apply again.";
    }
  }
  /* The control link publishes the speaker's CONFIG reply independently
   * of this HTTP request. Confirm the effective delay and trim together. */
  const int64_t deadline = esp_timer_get_time() + CAL_APPLY_WAIT_US;
  while (waiting > 0) {
    count = strm_speakers_list_each(s_list);
    for (int i = 0; i < st.count; ++i) {
      if (!sent[i] || took[i]) continue;
      const surround_config_t *cfg = calibration_speaker(&st.spk[i], count);
      if (cfg && cfg->delay_us == request[i].delay_us &&
          (!st.spk[i].has_trim || cfg->trim_db10 == request[i].trim_db10)) {
        took[i] = true;
        n++;
        waiting--;
      }
    }
    if (!waiting || esp_timer_get_time() >= deadline) break;
    vTaskDelay(pdMS_TO_TICKS(50));
  }
  if (n > 0) note_applied(&st, took, t);
  xSemaphoreTake(s_lock, portMAX_DELAY);
  if (n == wanted) {
    memset(&s_status, 0, sizeof(s_status));
  } else {
    /* The rest stays for another Apply (or Discard), each with why. */
    for (int i = 0; i < st.count; ++i) {
      if (took[i]) {
        s_status.spk[i].has_suggestion = false;
        s_status.spk[i].has_trim = false;
        strlcpy(s_status.spk[i].note, "Settings confirmed", sizeof(s_status.spk[i].note));
      } else if (st.spk[i].has_suggestion) {
        strlcpy(s_status.spk[i].note,
                why[i] ? why[i] : "Did not confirm the settings. Apply again.",
                sizeof(s_status.spk[i].note));
      }
    }
  }
  s_running = false;
  xSemaphoreGive(s_lock);
  AP_LOGI(TAG, "calibration confirmed by %d speakers, %d pending", n, wanted - n);
  if (applied) *applied = n;
  if (remaining) *remaining = wanted - n;
  return n > 0 ? ESP_OK : ESP_ERR_NOT_FOUND;
}

void strm_calib_discard(void) {
  if (!init_once()) return;
  xSemaphoreTake(s_lock, portMAX_DELAY);
  if (!s_running) {
    memset(&s_status, 0, sizeof(s_status));
  }
  xSemaphoreGive(s_lock);
}
