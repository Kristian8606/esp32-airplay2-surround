#pragma once

#include "cal_chirp.h"

/* Streamer: room calibration with the microphone (strm_mic.c) at the listening
 * seat. Each speaker in turn plays test chirps (CAL_PLAY) and says when they
 * left it on the access point's TSF; the Streamer finds them in its recording
 * and gets each speaker's travel time; two sweeps give its level at the seat
 * (not the subwoofer's). From those it
 * suggests every speaker's delay (the farthest gets 0) and level trim (the
 * quietest gets 0 dB). Nothing changes on the speakers until
 * strm_calib_apply(), which sends what was measured; the rest stays. */

#include <stdbool.h>
#include <stdint.h>

#include "esp_err.h"
#include "strm_speakers.h"
#include "surround_proto.h"

typedef enum {
  STRM_CAL_IDLE = 0,
  STRM_CAL_BUSY,
  STRM_CAL_DONE,   /* results (or the microphone test) ready */
  STRM_CAL_FAILED, /* message says why */
} strm_cal_state_t;

typedef struct {
  uint8_t mac[6];     /* the speaker's id (strm_speakers.h) */
  char name[40];
  int8_t channel;     /* role, aac_speaker_t */
  bool measured;      /* heard clearly */
  bool low;           /* subwoofer chirp */
  bool inverted;      /* the chirp came back upside down: a hint only (+/-
                       * swapped, or a 2-way speaker's tweeter wired so) */
  float tof_ms;       /* travel time to the microphone */
  float distance_m;
  float level_db;     /* level at the seat relative to the level played,
                       * 500 Hz - 2 kHz with the room's first 100 ms
                       * (measure_level); the subwoofer's: its chirp */
  float level_spread_db; /* level spread over the sweeps (or chirps) */
  float snr_db;       /* above the room noise, in the level's band */
  bool level_ok;      /* the level can be trusted (full-range speakers) */
  bool silent;        /* nothing above the noise even at the loudest level
                       * (a loose cable) */
  float match;        /* how well the recording matched the chirp, 0..1 */
  float spread_ms;    /* travel time spread over the chirps */
  bool has_suggestion;
  float delay_ms;     /* suggested delay */
  bool has_trim;
  float trim_db;      /* suggested level trim */
  char note[64];
} strm_cal_speaker_t;

/* Room EQ: one speaker's sweeps (one per driver with bi-amp), recorded for
 * the Room EQ page, which deconvolves them (GET /api/calibration/sweep). */
typedef struct {
  bool valid;         /* the recording is ready */
  uint8_t mac[6];
  char name[40];
  int8_t channel;     /* role, aac_speaker_t */
  uint8_t kind;       /* cal_chirp_kind_t: a sweep */
  bool raw;           /* played without the speaker's EQ */
  float level_db;     /* sweep peak, dBFS */
  float level_rms_db; /* its RMS level, as REW states it */
  cal_sweep_def_t def; /* the sweep as played */
  uint16_t lo_hz, hi_hz; /* what it measures */
  uint8_t repeats;    /* sweeps per driver, to average */
  uint8_t n;          /* sweeps */
  uint8_t way[SURROUND_CAL_BURSTS_MAX];   /* SURROUND_CAL_WAY_* */
  double start[SURROUND_CAL_BURSTS_MAX];  /* sample of the served recording
                                           * where each sweep left the
                                           * speaker (its TSF, +- tens of us) */
  float snr_db[SURROUND_CAL_BURSTS_MAX];  /* above the room noise */
  float peak_dbfs;    /* loudest sample around the sweeps */
  uint32_t from;      /* first sample of the recording served */
  uint32_t count;     /* samples served */
  float scale;        /* served int16 = sample * scale * 32767 */
  uint64_t id;        /* a new one for every recording, exact in JSON */
  bool together;      /* the fronts and the subwoofer together, as music
                       * (start: where each sweep's first sample played) */
} strm_cal_sweep_t;

/* Room EQ's Check levels, as REW's: what the microphone heard of 3 s of
 * pink noise at the level asked. */
typedef struct {
  bool valid;
  uint8_t mac[6];
  char name[40];
  float level_rms_db; /* played, RMS */
  float rms_dbfs;     /* at the microphone */
  float peak_dbfs;
  float noise_dbfs;   /* the room without it */
  bool clipped;       /* the microphone's real recording clipped */
  /* The noise played at most at STRM_CAL_NOISE_MAX_DB10: above it, rms_dbfs
   * and peak_dbfs are scaled up from what was played (estimated). */
  bool estimated;
  float played_rms_db;
} strm_cal_levels_t;

typedef struct {
  strm_cal_state_t state;
  bool mic_built;     /* built with the microphone */
  bool mic_test;      /* the last run was only the microphone test */
  char message[256];
  uint8_t step, steps;
  bool sender_stopped; /* the run ended the sender's session */
  bool noise_valid;
  float noise_dbfs;   /* room noise, RMS */
  float peak_dbfs;    /* loudest sample of the noise recording */
  uint8_t count;
  strm_cal_speaker_t spk[SURROUND_MAX_SPEAKERS];
  bool sweep_run;     /* the last run was a Room EQ sweep */
  strm_cal_sweep_t sweep;
  bool levels_run;    /* the last run was Room EQ's Check levels */
  strm_cal_levels_t levels;
} strm_cal_status_t;

/* Start in the background: the microphone test alone, or the full run.
 * The full run ends a sender's session first (the speakers can only play
 * chirps between streams); AirPlay is back when it ends. ESP_ERR_INVALID_STATE
 * while one runs. */
esp_err_t strm_calib_start(bool mic_test_only);
/* Room EQ: sweeps from one speaker (by MAC), the same way: the sender's
 * session ends for it, the level goes up from -30 dBFS until the sweep is
 * clear of the room noise. raw: without the speaker's EQ; per_way: one sweep
 * per driver of a bi-amp speaker. ESP_ERR_NOT_FOUND for no such speaker. */
/* Room EQ's measurement as REW's (protocol 14): the sweep's length, range,
 * RMS level and repeats. The level never goes above the speaker's cap. */
typedef struct {
  uint16_t sweep_ms; /* CAL_SWEEP_MIN_MS .. CAL_SWEEP_MAX_MS */
  uint16_t lo_hz, hi_hz;
  int16_t level_db10; /* RMS, tenths of a dB below full scale */
  uint8_t repeats;    /* 1 .. STRM_CAL_REPEATS_MAX */
  bool all_ways;      /* per way: also both drivers together (ALL_WAYS) */
  uint16_t xo_hz;     /* per way: the drivers' crossover, for each one's
                         quiet check in its own band; 0 = not given */
} strm_cal_sweep_opts_t;
#define STRM_CAL_LEVEL_MIN_DB10 (-400)
#define STRM_CAL_LEVEL_MAX_DB10 (-30)  /* REW: -3 dBFS RMS at most */
#define STRM_CAL_LEVEL_DEFAULT_DB10 (-180) /* 6 dB below it: quieter to start */
#define STRM_CAL_REPEATS_MAX 4U
/* The loudest RMS level the pink noise of Check levels is played at: its
 * peaks are held to 4x RMS (cal_pink_next), so at -12 dBFS RMS they reach
 * full scale and no further. A higher level asked is measured at this one
 * and scaled (the chain is linear at these levels). */
#define STRM_CAL_NOISE_MAX_DB10 (-120)
#define STRM_CAL_RECORD_MAX_S 30U
/* ESP_ERR_INVALID_SIZE: the level is above the speaker's cap, or the
 * recording would be longer than STRM_CAL_RECORD_MAX_S. */
esp_err_t strm_calib_sweep_start(const uint8_t mac[6], bool raw, bool per_way,
                               const strm_cal_sweep_opts_t *opts);
/* Room EQ: the fronts and the subwoofer together through the stream, as
 * music (each with its Delay, Level, EQ and filters): the sweep of opts on
 * L and R of the Streamer's player, recorded as a sweep (status.sweep,
 * together set). ESP_ERR_NOT_FOUND without a front or a subwoofer,
 * ESP_ERR_INVALID_SIZE over a speaker's limit or the recording's length,
 * ESP_ERR_NOT_SUPPORTED without the player. */
esp_err_t strm_calib_together_start(const strm_cal_sweep_opts_t *opts);
/* Check levels: 3 s of pink noise from the speaker at level_db10 (RMS, not
 * above its level for Room EQ), what the microphone hears in status.levels. */
esp_err_t strm_calib_levels_start(const uint8_t mac[6], int16_t level_db10);
/* The Test level, for all speakers (docs/calibration.md, Levels and delays):
 * the peak, in tenths of a dBFS, Calibrate's chirps play at (fixed, never
 * raised by the run) and the test tone's noise peaks reach. Kept in the
 * Streamer's NVS. Relative to each speaker's full scale, so a speaker's own
 * level (a TAS5805M's level setting) scales them too. */
#define STRM_CAL_TEST_MIN_DB10 (-400)
#define STRM_CAL_TEST_MAX_DB10 (-60)
#define STRM_CAL_TEST_DEFAULT_DB10 (-180)
int16_t strm_calib_test_get(void);
esp_err_t strm_calib_test_set(int16_t db10);
/* The pink noise's RMS whose peaks (4x RMS, +12 dB) reach the Test level t:
 * the level for all speakers as the page shows it, in the same terms as a
 * speaker's own level. */
#define STRM_CAL_TEST_NOISE_DB10(t) ((int16_t)((t) - 120))
/* A speaker's own level for Room EQ (RMS, tenths of a dB), set on its card
 * and kept in the Streamer's NVS; until set, the level for all speakers
 * (STRM_CAL_TEST_NOISE_DB10 of the Test level). Its sweeps and Check levels
 * play at it, never louder. */
int16_t strm_calib_cap_get(const uint8_t mac[6]);
esp_err_t strm_calib_cap_set(const uint8_t mac[6], int16_t cap_db10);
/* The sweep recording with that id while no run is under way: the
 * microphone's samples (strm_mic.h: full scale STRM_MIC_FULL_SCALE) from
 * sweep.from on, sweep.count of them. Only for the HTTP task, which also
 * starts the runs. */
bool strm_calib_sweep_samples(uint64_t id, const int16_t **samples, strm_cal_sweep_t *info);
/* After a strm_calib_sweep_samples() that gave true: the samples are sent. */
void strm_calib_sweep_done(void);
/* A sweep's recording (~2 MiB of PSRAM) stays for the Room EQ page until the
 * USB player or the radio starts, which need that memory: they call this.
 * Nothing while a run or a download of it is under way. */
void strm_calib_release_recording(void);
void strm_calib_get(strm_cal_status_t *out);
/* Send suggestions and check each speaker's reported settings. Unconfirmed
 * suggestions remain pending for a retry, each with why in its note (not
 * connected, not ready, another role, no answer). t: page time in ms since
 * 1970. */
esp_err_t strm_calib_apply(int *applied, int *remaining, int64_t t);
/* When Calibrate was last applied (ms since 1970, from the page; 0 never). */
int64_t strm_calib_applied_t(void);
/* What the last applied Calibrate measured of mac: its distance (m), and
 * whether its EQ was saved since (eq_after: its level may be out of date).
 * false: never calibrated. */
bool strm_calib_speaker_cal(const uint8_t mac[6], float *distance_m, bool *eq_after);
/* A speaker's EQ was saved (Room EQ's Apply & Save, a REW import). */
void strm_calib_note_eq_saved(const uint8_t mac[6]);
/* HTTP task, with every board of strm_speakers_list(): when a board starts,
 * changes or stops driving two speakers, what is kept by id (level, distance,
 * EQ source) goes with the roles. */
void strm_calib_follow_roles(const strm_speaker_info_t *s);
/* Where a speaker's saved EQ came from, as the page that saved it says
 * (docs/calibration.md, The EQ on the speaker): kept in NVS with the
 * page's time (ms since 1970). An EQ saved on the speaker's own page is not
 * seen. */
#define STRM_EQ_SRC_NONE    0U /* unknown */
#define STRM_EQ_SRC_ROOMEQ  1U /* Room EQ's correction */
#define STRM_EQ_SRC_REW     2U /* filters imported from REW */
#define STRM_EQ_SRC_CLEARED 3U /* Room EQ's Delete: its own high- and low-pass only */
void strm_calib_note_eq_source(const uint8_t mac[6], uint8_t src, int64_t t);
/* false: never noted. */
bool strm_calib_eq_source(const uint8_t mac[6], uint8_t *src, int64_t *t);
/* Test tone (Room EQ, Step 2): CAL_NOISE_S of Check levels' pink noise from
 * mac through its EQ and with its Level, nothing recorded. level_db10: RMS,
 * INT16_MIN for the loudest Check levels allows (also the most). The sender's
 * session ends for it, as for Calibrate. */
esp_err_t strm_calib_tone_start(const uint8_t mac[6], int16_t level_db10);
void strm_calib_discard(void);
/* A run (test or measurement) is under way: speakers must not be disturbed. */
bool strm_calib_running(void);

/* strm_speakers.c: a speaker's CAL_RESULT (called with its lock held). */
void strm_calib_on_result(const uint8_t mac[6], const surround_cal_result_t *r);
