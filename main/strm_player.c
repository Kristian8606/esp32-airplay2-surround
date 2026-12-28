/* The Streamer's own player. See strm_player.h.
 *
 * One task (Core 1, away from Wi-Fi and lwIP on Core 0) does it all, as the
 * web radio does: it hands the speakers over from AirPlay, reads the file,
 * splits it into one lane per speaker role (common/surround/surround_route.h),
 * encodes each lane as one-channel ALAC with the light encoder, seals every
 * sub-frame like an AirPlay buffered packet (one key, one nonce counter
 * over all lanes) and writes it to the Streamer's relay over a loopback TCP
 * connection in the relay's lane mode (lane = role + 2 in the RTP header).
 *
 * Timing as the radio: the Streamer's clock is the line, the anchor goes
 * START_DELAY ahead, and the file is read as fast as the lead allows
 * (MAX_LEAD ahead of the play position). At the end of the file the task
 * waits until the speakers have played what they hold, then stops. */

#include "strm_player.h"
#include "strm_nas.h"

#include <dirent.h>
#include <errno.h>
#include <strings.h>
#include <sys/stat.h>
#include <unistd.h>
#include <inttypes.h>
#include <math.h>
#include <stdarg.h>
#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "ap2_port.h"
#include "cJSON.h"
#include "esp_audio_simple_dec_default.h"
#include "esp_heap_caps.h"
#include "esp_log.h"
#include "esp_random.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/idf_additions.h"
#include "freertos/message_buffer.h"
#include "freertos/queue.h"
#include "freertos/semphr.h"
#include "freertos/task.h"
#include "strm_bench_alac_lite.h"
#include "strm_calib.h"
#include "strm_rew.h"
#include "strm_local_volume.h"
#include "strm_player_decim.h"
#include "strm_player_m4a.h"
#include "strm_player_tags.h"
#include "strm_cover_cache.h"
#if CONFIG_STREAMER_USB_PLAYER_USB
#include "strm_usb.h"
#if CONFIG_STREAMER_USB_AUDIO
#include "strm_uac.h"
#include "strm_uac_src.h"
#endif
#endif
#include "strm_player_src.h"
#include "strm_radio.h"
#include "strm_relay.h"
#include "strm_speakers.h"
#include "lwip/sockets.h"
#include "rtp_time.h"
#include "rtsp_server.h"
#include "sodium.h"
#include "sound_engine.h"
#include "surround_player_formats.h"
#include "surround_route.h"
#include "web_server_internal.h"

static const char *TAG = "strm_player";

#define PL_TASK_STACK    12288
#define PL_TASK_PRIORITY 3
#define PL_TASK_CORE     1 /* filters, encoders, the relay socket: next to lwIP; the decoder task has core 0 */
#define PL_FRAME         352U   /* samples per ALAC frame, like AirPlay */
#define PL_READ_CHUNK    8192U
#define PL_HEADER_MAX    65536U /* the WAV data chunk / the M4A codec must come before this */
#if CONFIG_IDF_TARGET_ESP32P4
#define PL_START_DELAY_NS 1000000000LL
#else
#define PL_START_DELAY_NS 2000000000LL
#endif
#define PL_MAX_LEAD_NS    20000000000LL
#define PL_MAX_LEAD_BUSY_NS 8000000000LL /* lanes over PL_BUSY_KBPS in all */
#define PL_BUSY_KBPS      4000
#define PL_MIN_LEAD_NS    250000000LL
#define PL_RESUME_DELAY_NS 1000000000LL /* resume: the speakers start again after this */
#define PL_RESEEK_DELAY_US 1000000LL    /* a new lane: wait for more speakers first */
#define PL_SENDER_STOP_MS 8000
#define PL_STOP_WAIT_MS   6000
#define PL_STATUS_LOG_MS  10000
#define PL_SEQ_MASK       0x007fffffU
#define PL_TAG_LEN        16U
#define PL_NONCE_TAIL     8U
#define PL_ENC_ORDER      4
/* One per role and one per pair on one board: index = surround_lane() - 1. */
#define PL_LANES          (SURROUND_ROLES + SURROUND_PAIRS)
/* Sub-frames go to the relay in batches: one send() per ~600-byte
 * sub-frame kept the relay's loop busy waking for each small segment, and
 * 60 % of the player's time went into send() (2026-11-18). */
#define PL_WBUF           16384U
#define PL_OUT            (PL_FRAME * 2U * 3U + 64U) /* the largest ALAC frame: a pair, 24 bit */
#define PL_WBUF_FLUSH     8192U

typedef enum { P_IDLE = 0, P_STARTING, P_PLAYING, P_BUFFERING, P_FINISHING,
               P_STOPPING, P_FAILED, P_PAUSED } player_state_t;

static const char *state_name(player_state_t s) {
  switch (s) {
    case P_STARTING: return "starting";
    case P_PLAYING: return "playing";
    case P_BUFFERING: return "buffering";
    case P_FINISHING: return "finishing";
    case P_STOPPING: return "stopping";
    case P_FAILED: return "failed";
    case P_PAUSED: return "paused";
    default: return "idle";
  }
}

/* A track's address (usb:/... or http://...), whole: long names, in
 * Cyrillic two bytes a letter, fit. */
#define PL_URL_MAX 512
/* A query string as the web server takes it (percent-encoded paths). */
#define PL_QUERY_MAX (CONFIG_HTTPD_MAX_URI_LEN + 1)

typedef struct {
  char url[PL_URL_MAX], mime[24];
  strm_cover_thumb_t thumb;
  int64_t offset;
  time_t modified;
  uint32_t length, id, media_id;
} cover_ref_t;

typedef struct {
  player_state_t state;
  char message[96];
  char url[PL_URL_MAX];
  char format[64];  /* "WAV 48000 Hz / 24 bit / 5.1" */
  char warning[96]; /* a file heavier than the USB port reads */
  /* tags and the cover */
  char title[96], artist[96], album[96], track[12], year[12];
  cover_ref_t cover;
  uint32_t track_id;
  bool metadata_pending;
  int rate, bits, channels, layout;
  int lead_ms;
  uint32_t lane_bytes[PL_LANES]; /* sent per lane, for the status kbit/s */
  uint8_t lane_bits[PL_LANES];   /* 0 = no lane */
  uint8_t lane_has[PL_LANES];    /* bit 0, 1: the file has the slot's channel */
  double position_s, duration_s;
  /* the last status window (PL_STATUS_LOG_MS): where the time went */
  uint32_t pcm_crc10;  /* CRC-32 of the first 10 s of decoded PCM (0 = not yet) */
  double perf_speed;   /* frames sent / real time */
  int perf_read_ms, perf_enc_ms, perf_send_ms, perf_read_kib, perf_dec_ms;
  bool duration_estimated;
  int index;           /* the queue's track the speakers play */
} player_status_t;

static portMUX_TYPE s_mux = portMUX_INITIALIZER_UNLOCKED;
static player_status_t s_st;
static SemaphoreHandle_t s_ctl;
static SemaphoreHandle_t s_done;
static TaskHandle_t s_task;
static atomic_bool s_running;
static atomic_bool s_stop;
static atomic_bool s_owns;
static apple_clock_line_t s_line;
static int64_t s_owns_since_us;
static uint16_t s_epoch = 0x5000;
/* the queue: URLs in PSRAM under s_qlock */
#define PL_QUEUE_MAX 500 /* also the longest playlist */
static char (*s_queue)[PL_URL_MAX];
static strm_player_meta_t *s_qmeta; /* one for each entry of s_queue */
static int s_queue_n;
static int s_queue_start;
static SemaphoreHandle_t s_qlock;
/* Moves on with every change of the queue: GET /api/player?qgen=<it> leaves
 * the queue out while the page has it (the status comes every second). */
static uint32_t s_queue_gen;
#define PL_COVER_MAX (2U * 1024U * 1024U)
static uint32_t s_cover_id;
static uint32_t s_track_id;
static cover_ref_t s_last_usb_cover;
static QueueHandle_t s_metadata_jobs;
#define PL_GOTO_NONE (-100)
#define PL_GOTO_NEXT (-1)
#define PL_GOTO_PREV (-2)
static atomic_int s_goto = PL_GOTO_NONE; /* next, previous, or a queue index */
/* the queue track the decoder reads (in_ix), for Play next */
static atomic_int s_in_ix;
static atomic_int s_pause_req;   /* 1 pause, 2 resume */
static atomic_llong s_seek_ms = -1;
/* Room EQ's test (strm_player_play_test): its sweep, and when the first
 * sample of its WAV plays. */
#define PL_TEST_URL  "test:sweep"
#define PL_TEST_RATE 48000U
static strm_player_test_t s_test;
static atomic_bool s_test_on;
static uint32_t s_test_gen;      /* anchors since it started, under s_mux */
static int64_t s_test_anchor_ns; /* its first sample's play time, under s_mux */

static void st_set(player_state_t state, const char *fmt, ...) __attribute__((format(printf, 2, 3)));
static void st_set(player_state_t state, const char *fmt, ...) {
  char m[sizeof(s_st.message)] = "";
  if (fmt) {
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(m, sizeof(m), fmt, ap);
    va_end(ap);
  }
  taskENTER_CRITICAL(&s_mux);
  s_st.state = state;
  strlcpy(s_st.message, m, sizeof(s_st.message));
  taskEXIT_CRITICAL(&s_mux);
  if (m[0]) ESP_LOGI(TAG, "%s: %s", state_name(state), m);
}

static int64_t now_ns(void) { return esp_timer_get_time() * 1000LL; }

/* ---- the player's clock line (as the radio's, "PL" instead of "RD") ---- */

static uint64_t player_clock_id(void) {
  uint8_t mac[6];
  if (ap2_port_device_mac(mac) != ESP_OK) return 0;
  return ((uint64_t)mac[0] << 56) | ((uint64_t)mac[1] << 48) |
         ((uint64_t)mac[2] << 40) | (0x50ULL << 32) | (0x4CULL << 24) |
         ((uint64_t)mac[3] << 16) | ((uint64_t)mac[4] << 8) | mac[5];
}

bool strm_player_clock_line(apple_clock_line_t *out) {
  if (!atomic_load(&s_owns)) return false;
  taskENTER_CRITICAL(&s_mux);
  *out = s_line;
  taskEXIT_CRITICAL(&s_mux);
  return true;
}

bool strm_player_active(void) { return atomic_load(&s_owns); }

void strm_player_yield(void) {
  if (!atomic_load(&s_owns)) return;
  if (s_task && xTaskGetCurrentTaskHandle() == s_task) return;
  ESP_LOGI(TAG, "another sender takes the speakers: the player stops");
  strm_player_stop();
}

static void take_speakers(uint64_t clock_id) {
  const apple_clock_line_t l = {
      .ready = true,
      .realtime = false,
      .source_clock_id = clock_id,
      .grandmaster_clock_id = clock_id,
      .epoch = s_epoch++,
      .base_local_ns = 0,
      .base_apple_ns = 0,
      .rate_ppb = 0,
      .ready_since_ns = 0,
      .samples = 1000,
      .points = 100,
  };
  taskENTER_CRITICAL(&s_mux);
  s_line = l;
  taskEXIT_CRITICAL(&s_mux);
  s_owns_since_us = esp_timer_get_time();
  atomic_store(&s_owns, true);
  ESP_LOGI(TAG, "the speakers follow the Streamer's clock %016" PRIx64 " (epoch %u)",
           l.grandmaster_clock_id, (unsigned)l.epoch);
}

/* As the radio: AirPlay lets go, and listens again at once. */
static bool airplay_release(void) {
  st_set(P_STARTING, "Disconnecting the AirPlay sender");
  rtsp_server_stop();
  for (int i = 0; i < PL_SENDER_STOP_MS / 100; ++i) {
    if (rtsp_server_is_idle() && sound_engine_is_idle()) return true;
    if (atomic_load(&s_stop)) return false;
    vTaskDelay(pdMS_TO_TICKS(100));
  }
  return rtsp_server_is_idle() && sound_engine_is_idle();
}

/* rtsp_server_start() reads NVS (the device name): a flash read needs a
 * stack in internal RAM, and the player's task has its stack in PSRAM, so a
 * short task with an internal stack starts the listener and the player
 * waits for it. */
#define PL_LISTEN_STACK 4096

typedef struct {
  SemaphoreHandle_t done;
  esp_err_t err;
} listen_job_t;

static void listen_task(void *arg) {
  listen_job_t *j = arg;
  j->err = rtsp_server_start();
  xSemaphoreGive(j->done);
  vTaskDelete(NULL);
}

static bool airplay_listen(void) {
  static StaticSemaphore_t done_buf;
  static SemaphoreHandle_t done;
  if (!done) done = xSemaphoreCreateBinaryStatic(&done_buf);
  listen_job_t j = {.done = done, .err = ESP_ERR_NO_MEM};
  if (xTaskCreatePinnedToCore(listen_task, "strm_pl_listen", PL_LISTEN_STACK, &j, PL_TASK_PRIORITY,
                              NULL, PL_TASK_CORE) == pdPASS)
    (void)xSemaphoreTake(done, portMAX_DELAY);
  const esp_err_t err = j.err;
  if (err != ESP_OK)
    ESP_LOGE(TAG, "AirPlay listener did not start again: %s", esp_err_to_name(err));
  return err == ESP_OK;
}

/* ---- lanes ---- */

/* One channel for a role, or the two of a pair on one board. */
typedef struct {
  bool on;
  int channels;
  surround_sig_t sig[2];
  int bits;
  uint32_t ssrc;
  alac_lite_t enc[2];
  uint32_t bytes;
} lane_t;

enum { KIND_WAV = 0, KIND_FLAC, KIND_MP3, KIND_AAC, KIND_M4A };

typedef struct {
  uint64_t sample, offset;
} flac_seekpt_t;

/* What the status shows of a track: the input's, published when the
 * speakers get to it. */
typedef struct {
  int ix;
  char url[PL_URL_MAX];
  char format[64];
  char warning[96];
  player_tags_t container_tags;
  int64_t id3_bytes, flac_start, source_size;
  uint32_t media_id;
  int rate, bits, channels, layout;
  double duration_s;
} track_info_t;

typedef struct {
  track_info_t track;
  uint32_t id;
} metadata_job_t;

/* Gapless: where the next track starts in the stream (RTP time). */
typedef struct {
  uint32_t rtp;
  track_info_t ti;
} boundary_t;
#define PL_BOUNDARIES 4

typedef struct {
  /* source */
  player_source_t src;
  int kind;
  wav_info_t wav;     /* the format, for every kind (from the decoder for MP3, AAC, M4A) */
  uint64_t total_frames;
  char m4a_codec[5];  /* M4A: "alac", "mp4a", ".mp3" */
  double m4a_duration_s;
  /* M4A: its own index; each sample to esp_audio_dec */
  m4a_track_t m4a;
  m4a_iter_t m4a_it;
  esp_audio_dec_handle_t adec;
  uint8_t *afr;       /* an AAC sample behind its ADTS header */
  bool m4a_warned;
  /* MP3: the first frame (Xing TOC) for seeking */
  mp3_info_t mp3;
  bool mp3_ok;
  /* FLAC, MP3, AAC, M4A: esp_audio_simple_dec (the file from its start,
   * eos at the end) */
  esp_audio_simple_dec_handle_t dec;
  uint8_t *dpcm;
  uint32_t dpcm_cap;
  uint32_t dpcm_pending; /* the probe's first output, not sent yet */
  bool dec_done;
  bool force_eos;     /* the decoder takes no more of the last bytes: eos with them */
  uint32_t eos_empty, eos_calls;
  uint64_t eos_frames;
  bool probing;       /* open_input: decoding only to learn the format */
  int pcm_bytes, pcm_shift; /* decoded sample layout, found on the first frame */
  /* CRC-32 (zlib) of the first 10 s, file channel order, int32 LE samples:
   * compared with Apple's decoder on the Mac (bit for bit) */
  uint32_t crc;
  uint64_t crc_frames;
  bool crc_logged;
  double crc_from_s;  /* where the 10 s start: 0, or the place of the last seek */
  uint8_t *buf;
  size_t buf_len, buf_pos, buf_cap;
  int64_t buf_abs;    /* the file's byte at buf[0] */
  uint64_t frames_read;
  bool eof;
  /* frame being filled: internal slots */
  int32_t pcm[8][PL_FRAME];
  uint32_t fill;
  /* lanes */
  lane_t lane[PL_LANES];
  uint32_t speakers_gen;
  /* the lanes last seen, by speaker name: a speaker that changes its lane
   * holds the old one for the lead, so the player seeks to where it is */
  char spk_name[SURROUND_MAX_SPEAKERS][24];
  uint8_t spk_lane[SURROUND_MAX_SPEAKERS];
  uint8_t *out;
  uint8_t *pkt;
  uint8_t *wbuf;
  size_t wlen;
  /* stream */
  int rate;
  uint8_t key[32];
  uint64_t nonce;
  uint32_t seq, rtp, rtp0;
  int sock;
  bool session, playing, need_anchor;
  uint64_t clock_id;
  int64_t anchor_ns;
  uint32_t anchor_rtp;
  int64_t max_lead_ns;
  int64_t log_us;
  /* where the time goes, per status window */
  int64_t t_read_us, t_enc_us, t_send_us, t_dec_us, t_hr_us;
  int64_t t_start_us, t_input_us, t_session_us;
  int64_t t_put_wait_us, t_get_wait_us; /* the queue full (decoder task) / empty (player) */
  /* MP3 / AAC length, estimated from what the decoder took so far */
  uint64_t dec_bytes, dec_frames;
  size_t id3_bytes;
  /* the queue and gapless */
  int in_ix, play_ix;     /* the track being read; the one the speakers play */
  track_info_t ti;        /* the input's */
  boundary_t bnd[PL_BOUNDARIES];
  int n_bnd;
  int sess_rate, sess_bits, sess_layout;
  uint8_t sess_present;
  uint64_t out_left;      /* frames of music left in the input (UINT64_MAX: all) */
  uint64_t trim_start, trim_total; /* encoder delay to drop; music frames (0 = all) */
  uint64_t track_frames;  /* frames of the input that went out (the log: gapless) */
  bool src_usb;           /* the input is on the USB drive */
  /* hi-res: 88.2/96 kHz by 2, 176.4/192 by 4; pcm[] then holds
   * the filters' 24-bit output at the stream's rate */
  decim_t hr;
  int hr_in_rate, hr_bits;
  /* the decoder task: input, decoders and push_pcm run there;
   * the queue rb carries their PCM to this task */
  MessageBufferHandle_t rb;
  uint8_t *w_msg, *r_msg;  /* a record to send (decoder task), one received (player) */
  TaskHandle_t w_task;
  SemaphoreHandle_t w_resume, w_exit;
  atomic_bool park_req, w_parked;
  atomic_bool w_gone;     /* the decoder task left its loop: it parks no more */
  bool w_alive;
  volatile bool w_quit;
  volatile bool in_done;  /* the input is read to its end (or closed): the worker waits */
  int park_depth;
  int pcm_bits;           /* the depth of what pcm[] holds: the lanes' */
  bool hr_worker;         /* the filters run in the decoder task (not for ALAC: its decoder is heavy) */
  int32_t *w_pack;        /* the decoder task's filtered block, packed by slot */
  /* pause and seek */
  bool paused, finishing;
  uint32_t paused_rtp;
  uint32_t burst_rtp;     /* the first second from here goes out at once */
  uint64_t skip_frames;   /* decoded frames to drop: a seek lands before its place */
  int64_t reseek_at_us;   /* a lane was added: seek to where the speakers are */
  flac_stream_t flac;
  bool flac_scanned;
  int64_t flac_audio_start;
  int64_t flac_walk_at;   /* the next metadata block header (0 = not started) */
  size_t flac_scan;       /* where the search for the frame's end goes on (from buf_pos) */
  flac_seekpt_t *seekpts;
  size_t n_seekpts;
  uint64_t read_bytes;
  uint32_t frames_sent;
} player_t;

static int64_t lead_ns(const player_t *p) {
  if (!p->playing) return PL_START_DELAY_NS;
  const int64_t since_ns = now_ns() - p->anchor_ns;
  return rtp_time_ns(rtp_time_from_anchor(p->rtp, p->anchor_rtp, since_ns, p->rate),
                     p->rate) - since_ns;
}

static void anchor_now(player_t *p) {
  const int64_t now = esp_timer_get_time();
  p->anchor_ns = now * 1000LL + PL_START_DELAY_NS;
  p->anchor_rtp = p->rtp;
  if (p->t_start_us) {
    ESP_LOGI(TAG, "PLAYER start: input ready +%lld ms, session ready +%lld ms, first frame +%lld ms, scheduled play +%lld ms",
             (long long)((p->t_input_us - p->t_start_us) / 1000),
             (long long)((p->t_session_us - p->t_start_us) / 1000),
             (long long)((now - p->t_start_us) / 1000),
             (long long)((p->anchor_ns / 1000 - p->t_start_us) / 1000));
    p->t_start_us = 0;
  }
  sound_engine_set_anchor_time(p->clock_id, (uint64_t)p->anchor_ns, p->anchor_rtp);
  sound_engine_set_playing(true);
  p->playing = true;
  p->need_anchor = false;
  if (atomic_load(&s_test_on)) {
    /* rtp0: the WAV's first sample (the test never seeks). Another anchor
     * (buffering) splits the sweep: the count tells Calibrate. */
    taskENTER_CRITICAL(&s_mux);
    s_test_gen++;
    s_test_anchor_ns = p->anchor_ns - (int64_t)(uint32_t)(p->anchor_rtp - p->rtp0) *
                                          1000000000LL / p->rate;
    taskEXIT_CRITICAL(&s_mux);
  }
}

/* "L", or "L + R" for a pair's lane. */
static const char *lane_name(int k, char out[12]) {
  if (k < SURROUND_ROLES) {
    strlcpy(out, surround_role_name(k - 1), 12);
  } else {
    const int8_t *r = surround_pair_roles[k - SURROUND_ROLES];
    snprintf(out, 12, "%s + %s", surround_role_name(r[0]), surround_role_name(r[1]));
  }
  return out;
}

/* The roles of the speakers connected now: their lanes. */
static void lanes_refresh(player_t *p) {
  const uint32_t gen = strm_speakers_audio_generation();
  if (gen == p->speakers_gen) return;
  p->speakers_gen = gen;
  strm_audio_target_t t[SURROUND_MAX_SPEAKERS];
  strm_speakers_audio_targets(t);
  bool want[PL_LANES] = {false};
  char was[12], is[12];
  for (size_t i = 0; i < SURROUND_MAX_SPEAKERS; ++i) {
    if (!t[i].name[0] || t[i].lane < 1U || t[i].lane > PL_LANES) continue;
    want[t[i].lane - 1U] = true;
    for (size_t j = 0; j < SURROUND_MAX_SPEAKERS; ++j) {
      if (strcmp(p->spk_name[j], t[i].name) != 0 || p->spk_lane[j] == t[i].lane) continue;
      ESP_LOGI(TAG, "speaker %s: role %s -> %s", t[i].name, lane_name(p->spk_lane[j] - 1, was),
               lane_name(t[i].lane - 1, is));
      if (p->playing) p->reseek_at_us = esp_timer_get_time() + PL_RESEEK_DELAY_US;
    }
  }
  memset(p->spk_name, 0, sizeof(p->spk_name));
  for (size_t i = 0; i < SURROUND_MAX_SPEAKERS; ++i) {
    if (t[i].lane < 1U || t[i].lane > PL_LANES) continue;
    strlcpy(p->spk_name[i], t[i].name, sizeof(p->spk_name[i]));
    p->spk_lane[i] = t[i].lane;
  }
  const bool mc = p->wav.layout >= 6;
  int kbps = 0;
  for (int k = 0; k < PL_LANES; ++k) {
    lane_t *l = &p->lane[k];
    const int pair = k - SURROUND_ROLES; /* >= 0: the two channels of a pair */
    const surround_sig_t sig[2] = {
        surround_role_signal(pair >= 0 ? surround_pair_roles[pair][0] : k - 1, p->wav.layout,
                             p->wav.present),
        surround_role_signal(pair >= 0 ? surround_pair_roles[pair][1] : SURROUND_ROLE_NONE,
                             p->wav.layout, p->wav.present)};
    /* a pair of which the file has one (5.1 has no Top): the other is silent */
    const bool on = want[k] && (sig[0].kind != SURROUND_SIG_NONE ||
                                sig[1].kind != SURROUND_SIG_NONE);
    if (on && !l->on) {
      memset(l, 0, sizeof(*l));
      l->channels = pair >= 0 ? 2 : 1;
      l->sig[0] = sig[0];
      l->sig[1] = sig[1];
      l->bits = pair >= 0 || sig[0].kind == SURROUND_SIG_CHANNEL ? p->pcm_bits : 24;
      const airplay_audio_format_t *f =
          surround_player_format_of(l->channels, p->rate, l->bits, mc);
      if (!f) continue;
      l->ssrc = f->ssrc;
      if (pair >= 0) l->ssrc |= (uint32_t)pair << SURROUND_PLAYER_SSRC_PAIR_SHIFT;
      alac_lite_init(&l->enc[0], l->bits, PL_ENC_ORDER);
      alac_lite_init(&l->enc[1], l->bits, PL_ENC_ORDER);
      l->on = true;
      /* it would be heard only after the lead: start again from where the
       * speakers are, once the speakers settle */
      if (p->playing) p->reseek_at_us = esp_timer_get_time() + PL_RESEEK_DELAY_US;
      ESP_LOGI(TAG, "lane %s (%s): %s", lane_name(k, is),
               pair >= 0 ? (sig[1].kind == SURROUND_SIG_NONE   ? "the first one's channel"
                            : sig[0].kind == SURROUND_SIG_NONE ? "the second one's channel"
                                                               : "its channels")
               : sig[0].kind == SURROUND_SIG_CHANNEL ? "its channel"
               : sig[0].kind == SURROUND_SIG_HALF_LR ? "0.5 (L + R)" : "mean without LFE",
               f->name);
    } else if (!on && l->on) {
      l->on = false;
      ESP_LOGI(TAG, "lane %s: no speaker with this role now", lane_name(k, is));
    }
    if (l->on) kbps += (int)((int64_t)p->rate * l->channels * l->bits * 3 / 4 / 1000);
  }
  p->max_lead_ns = kbps > PL_BUSY_KBPS ? PL_MAX_LEAD_BUSY_NS : PL_MAX_LEAD_NS;
  taskENTER_CRITICAL(&s_mux);
  for (int k = 0; k < PL_LANES; ++k) {
    const lane_t *l = &p->lane[k];
    s_st.lane_bits[k] = l->on ? (uint8_t)l->bits : 0;
    s_st.lane_has[k] = (l->sig[0].kind != SURROUND_SIG_NONE ? 1U : 0U) |
                       (l->sig[1].kind != SURROUND_SIG_NONE ? 2U : 0U);
  }
  taskEXIT_CRITICAL(&s_mux);
}

static void put_be32(uint8_t *b, uint32_t v) {
  b[0] = (uint8_t)(v >> 24);
  b[1] = (uint8_t)(v >> 16);
  b[2] = (uint8_t)(v >> 8);
  b[3] = (uint8_t)v;
}

static bool send_all(int sock, const uint8_t *b, size_t n) {
  while (n > 0) {
    const int w = send(sock, b, n, 0);
    if (w > 0) {
      b += w;
      n -= (size_t)w;
      continue;
    }
    if (w < 0 && (errno == EAGAIN || errno == EWOULDBLOCK || errno == EINTR)) {
      if (atomic_load(&s_stop)) return false;
      continue;
    }
    ESP_LOGW(TAG, "relay connection lost (errno %d)", errno);
    return false;
  }
  return true;
}

/* The batch so far to the relay. */
static bool flush_wbuf(player_t *p) {
  if (!p->wlen) return true;
  const int64_t t1 = esp_timer_get_time();
  const bool ok = send_all(p->sock, p->wbuf, p->wlen);
  p->t_send_us += esp_timer_get_time() - t1;
  p->wlen = 0;
  return ok;
}

/* A lane's samples of the frame in p->pcm, sign-extended to its bits. */
static void lane_samples(const player_t *p, const surround_sig_t *sig, int32_t *x) {
  switch (sig->kind) {
    case SURROUND_SIG_CHANNEL:
      memcpy(x, p->pcm[sig->channel], sizeof(int32_t) * PL_FRAME);
      break;
    case SURROUND_SIG_HALF_LR: {
      const int32_t *a = p->pcm[0], *b = p->pcm[1];
      if (p->pcm_bits == 16) {
        for (size_t i = 0; i < PL_FRAME; ++i) x[i] = (a[i] + b[i]) * 128; /* exact */
      } else {
        for (size_t i = 0; i < PL_FRAME; ++i) x[i] = (a[i] + b[i]) >> 1;
      }
      break;
    }
    case SURROUND_SIG_MEAN_NO_LFE: {
      int n = 0;
      for (int c = 0; c < 8; ++c)
        if (c != SURROUND_ROLE_LFE && (p->wav.present & (1U << c))) n++;
      const int up = p->pcm_bits == 16 ? 256 : 1;
      for (size_t i = 0; i < PL_FRAME; ++i) {
        int64_t s = 0;
        for (int c = 0; c < 8; ++c)
          if (c != SURROUND_ROLE_LFE && (p->wav.present & (1U << c))) s += p->pcm[c][i];
        s *= up;
        x[i] = (int32_t)((s >= 0 ? s + n / 2 : s - n / 2) / (n ? n : 1));
      }
      break;
    }
    default:
      memset(x, 0, sizeof(int32_t) * PL_FRAME);
  }
}

/* A pair's lane: always the file's own channels, or silence for one it does
 * not have. */
static size_t lane_encode_pair(player_t *p, lane_t *l) {
  static const int32_t silence[PL_FRAME];
  const int32_t *x[2];
  for (int c = 0; c < 2; ++c)
    x[c] = l->sig[c].kind == SURROUND_SIG_CHANNEL ? p->pcm[l->sig[c].channel] : silence;
  return alac_lite_encode_pair(l->enc, x[0], x[1], PL_FRAME, p->out, PL_OUT, NULL);
}

/* One RTP frame: a sub-frame per lane, same seq and RTP time. */
static bool send_frame(player_t *p) {
  lanes_refresh(p);
  if (p->need_anchor) anchor_now(p);
  int32_t x[PL_FRAME];
  for (int k = 0; k < PL_LANES; ++k) {
    lane_t *l = &p->lane[k];
    if (!l->on) continue;
    const int64_t t0 = esp_timer_get_time();
    size_t n;
    if (l->channels == 2) {
      n = lane_encode_pair(p, l);
    } else {
      lane_samples(p, &l->sig[0], x);
      n = alac_lite_encode(&l->enc[0], x, PL_FRAME, p->out, PL_OUT, NULL);
    }
    p->t_enc_us += esp_timer_get_time() - t0;
    if (!n) continue;
    const size_t wire = 2U + 12U + n + PL_TAG_LEN + PL_NONCE_TAIL;
    if (p->wlen + wire > PL_WBUF && !flush_wbuf(p)) return false;
    uint8_t *b = p->wbuf + p->wlen;
    b[0] = (uint8_t)(wire >> 8);
    b[1] = (uint8_t)wire;
    uint8_t *h = b + 2;
    put_be32(h, 0x80000000U | ((uint32_t)(k + 1) << 24) | (p->seq & PL_SEQ_MASK));
    put_be32(h + 4, p->rtp);
    put_be32(h + 8, l->ssrc);
    uint8_t nonce[12] = {0};
    memcpy(nonce + 4, &p->nonce, 8);
    p->nonce++;
    unsigned long long clen = 0;
    crypto_aead_chacha20poly1305_ietf_encrypt(h + 12, &clen, p->out, n, h + 4, 8, NULL, nonce,
                                              p->key);
    memcpy(h + 12 + clen, nonce + 4, PL_NONCE_TAIL);
    p->wlen += wire;
    l->bytes += (uint32_t)wire;
  }
  p->seq = (p->seq + 1U) & PL_SEQ_MASK;
  p->rtp += PL_FRAME;
  p->frames_sent++;
  /* the first second goes out at once: the speakers start sooner */
  if (p->wlen >= PL_WBUF_FLUSH || (uint32_t)(p->rtp - p->burst_rtp) < (uint32_t)p->rate)
    return flush_wbuf(p);
  return true;
}

/* Sets the speakers up as the radio does; the announced format is the
 * radio's stereo one for the rate (the lanes' SSRCs tell the speakers the
 * rest, per block). */
static bool session_open(player_t *p) {
  p->rate = p->hr.factor > 1 ? p->hr.out_rate : p->wav.rate;
  const int ann_bits = p->rate == 48000 ? 24 : 16;
  esp_fill_random(p->key, sizeof(p->key));
  p->seq = esp_random() & PL_SEQ_MASK;
  p->rtp = esp_random();
  p->rtp0 = p->rtp;
  p->burst_rtp = p->rtp;
  p->clock_id = s_line.grandmaster_clock_id;
  while (esp_timer_get_time() - s_owns_since_us < 1000000LL && !atomic_load(&s_stop))
    vTaskDelay(pdMS_TO_TICKS(50));

  sound_format_t fmt = {.sample_rate = p->rate, .channels = 2,
                        .bits_per_sample = ann_bits, .frame_size = PL_FRAME};
  strlcpy(fmt.codec, "ALAC", sizeof(fmt.codec));
  sound_cipher_t ciph = {.type = SOUND_CIPHER_CHACHA20_POLY1305, .key_len = sizeof(p->key)};
  memcpy(ciph.key, p->key, sizeof(p->key));
  sound_engine_set_stream_type(SOUND_STREAM_BUFFERED);
  sound_engine_set_format(&fmt);
  sound_engine_set_encryption(&ciph);
  memset(&ciph, 0, sizeof(ciph));
  if (sound_engine_start_buffered(0) != ESP_OK) {
    st_set(P_FAILED, "The relay did not start");
    return false;
  }
  p->session = true;
  p->sess_rate = p->rate;
  p->sess_bits = p->pcm_bits;
  p->sess_layout = p->wav.layout;
  p->sess_present = p->wav.present;
  sound_engine_set_playout_latency_samples(0);
  strm_relay_set_lanes(true);
  const uint16_t port = sound_engine_get_buffered_port();
  p->sock = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
  struct sockaddr_in a = {.sin_family = AF_INET, .sin_port = htons(port),
                          .sin_addr.s_addr = htonl(INADDR_LOOPBACK)};
  if (p->sock < 0 || connect(p->sock, (struct sockaddr *)&a, sizeof(a)) != 0) {
    st_set(P_FAILED, "No connection to the relay (errno %d)", errno);
    return false;
  }
  const int one = 1;
  setsockopt(p->sock, IPPROTO_TCP, TCP_NODELAY, &one, sizeof(one));
  const struct timeval tv = {.tv_sec = 1, .tv_usec = 0};
  setsockopt(p->sock, SOL_SOCKET, SO_SNDTIMEO, &tv, sizeof(tv));
  const int volume_percent = strm_local_volume_percent(strm_local_volume_apply());
  p->need_anchor = true;
  p->speakers_gen = strm_speakers_audio_generation() - 1U;
  lanes_refresh(p);
  ESP_LOGI(TAG, "stream to the speakers: %d Hz lanes, relay port %u, volume %d%%", p->rate,
           (unsigned)port, volume_percent);
  return true;
}

static void session_close(player_t *p) {
  if (p->sock >= 0) {
    shutdown(p->sock, SHUT_RDWR);
    close(p->sock);
    p->sock = -1;
  }
  if (p->session) {
    sound_engine_stop();
    p->session = false;
  }
}

/* ---- the file ---- */

static int fill_buf(player_t *p) {
  if (p->buf_pos > 0 && p->buf_pos < p->buf_len)
    memmove(p->buf, p->buf + p->buf_pos, p->buf_len - p->buf_pos);
  p->buf_abs += (int64_t)p->buf_pos;
  p->buf_len -= p->buf_pos;
  p->buf_pos = 0;
  if (p->eof || p->buf_len >= PL_READ_CHUNK * 2U) return 0;
  const int64_t t0 = esp_timer_get_time();
  const int n = p->src.read(&p->src, p->buf + p->buf_len, PL_READ_CHUNK * 2U - p->buf_len);
  p->t_read_us += esp_timer_get_time() - t0;
  if (n > 0) {
    p->buf_len += (size_t)n;
    p->read_bytes += (uint64_t)n;
  }
  else if (n != PLAYER_SRC_INTERRUPTED) p->eof = true;
  return n;
}

static const char *layout_name(int layout) {
  return layout == 1 ? "mono" : layout == 2 ? "stereo" : layout == 6 ? "5.1" : "7.1";
}

static const char *kind_name(const player_t *p) {
  switch (p->kind) {
    case KIND_FLAC: return "FLAC";
    case KIND_MP3: return "MP3";
    case KIND_AAC: return "AAC";
    case KIND_M4A:
      return strcmp(p->m4a_codec, "alac") == 0   ? "ALAC (M4A)"
             : strcmp(p->m4a_codec, ".mp3") == 0 ? "MP3 (M4A)"
                                                 : "AAC (M4A)";
    default: return "WAV";
  }
}

/* What the first bytes (after an ID3v2 tag) are. */
static int sniff_kind(const uint8_t *h, size_t n) {
  if (n >= 4 && memcmp(h, "fLaC", 4) == 0) return KIND_FLAC;
  if (n >= 8 && memcmp(h + 4, "ftyp", 4) == 0) return KIND_M4A;
  if (n >= 2 && h[0] == 0xFF && (h[1] & 0xF6) == 0xF0) return KIND_AAC; /* ADTS, layer 0 */
  if (n >= 2 && h[0] == 0xFF && (h[1] & 0xE0) == 0xE0 && (h[1] & 0x06) != 0) return KIND_MP3;
  return KIND_WAV;
}

static bool decode_stream(player_t *p);
static bool goto_track(player_t *p, int k, double pos_s);
static void status_update(player_t *p);
static bool controls(player_t *p);
static bool decode_any(player_t *p);
static bool decoder_open(player_t *p);
static bool flac_walk(player_t *p, const uint8_t *buf, int64_t base, size_t have, bool may_read);
static bool flac_scan(player_t *p);
static bool decode_flac(player_t *p);
static bool m4a_need(player_t *p, uint32_t need);

/* Reads the start of the file: skips an ID3v2 tag, finds what it is and
 * its format. What was read after the header (WAV) or all of it (the
 * decoders want the file whole) waits in p->buf. MP3, AAC and M4A tell
 * their format only through the decoder's first output (the probe). */
static bool open_input(player_t *p) {
  uint8_t *hdr = heap_caps_malloc(PL_HEADER_MAX, MALLOC_CAP_SPIRAM);
  if (!hdr) return false;
  size_t have = 0;
  bool ok = false;
  while (have < 10) {
    const int n = p->src.read(&p->src, hdr + have, 4096);
    if (n <= 0) break;
    have += (size_t)n;
  }
  size_t skip = id3v2_size(hdr, have);
  p->id3_bytes = skip;
  if (skip) {
    ESP_LOGI(TAG, "ID3v2 tag of %u bytes skipped", (unsigned)skip);
    while (skip >= have && !atomic_load(&s_stop)) { /* the tag goes on past what we have */
      skip -= have;
      const int n = p->src.read(&p->src, hdr, skip > PL_HEADER_MAX ? PL_HEADER_MAX : (skip ? skip : 4096));
      if (n <= 0) { have = 0; break; }
      have = (size_t)n;
    }
    memmove(hdr, hdr + skip, have - skip);
    have -= skip;
  }
  esp_err_t err = ESP_ERR_INVALID_SIZE;
  p->kind = sniff_kind(hdr, have);
  while (!atomic_load(&s_stop)) {
    switch (p->kind) {
      case KIND_FLAC: err = flac_parse(hdr, have, &p->wav, &p->total_frames); break;
      case KIND_M4A:
        err = m4a_open(&p->src, (int64_t)p->id3_bytes, &p->m4a, p->wav.why, sizeof(p->wav.why));
        if (err == ESP_ERR_NO_MEM) err = ESP_ERR_NOT_SUPPORTED; /* why says it */
        break;
      case KIND_MP3:
      case KIND_AAC: err = ESP_OK; break; /* the decoder finds the format */
      default: err = wav_parse(hdr, have, &p->wav); break;
    }
    if (err != ESP_ERR_INVALID_SIZE || have >= PL_HEADER_MAX) break;
    const int n = p->src.read(&p->src, hdr + have,
                              PL_HEADER_MAX - have > 4096 ? 4096 : PL_HEADER_MAX - have);
    if (n <= 0) break;
    have += (size_t)n;
  }
  if (err != ESP_OK) {
    st_set(P_FAILED, "%s", err == ESP_ERR_NOT_SUPPORTED ? p->wav.why
                           : "Not a WAV, FLAC, MP3, AAC or M4A file");
    goto done;
  }
  if (p->kind == KIND_FLAC) /* the metadata: what the header read shows */
    (void)flac_walk(p, hdr, (int64_t)p->id3_bytes, have, false);
  if (p->kind == KIND_MP3) {
    p->mp3_ok = mp3_parse_first(hdr, have, &p->mp3);
    if (p->mp3_ok && p->mp3.xing_frames)
      ESP_LOGI(TAG, "MP3 Xing/Info tag: %" PRIu32 " frames, %" PRIu32 " bytes, TOC %s",
               p->mp3.xing_frames, p->mp3.xing_bytes,
               p->mp3.has_toc ? "yes" : "no");
  }
  /* WAV: from the data chunk on; the decoders: the file from its start */
  p->buf_len = have - p->wav.data_offset;
  memcpy(p->buf, hdr + p->wav.data_offset, p->buf_len);
  p->buf_pos = 0;
  p->buf_abs = (int64_t)p->id3_bytes + (int64_t)p->wav.data_offset;
  if (p->kind == KIND_M4A) {
    const m4a_track_t *t = &p->m4a;
    strlcpy(p->m4a_codec, t->codec == M4A_ALAC ? "alac" : t->codec == M4A_AAC ? "mp4a" : ".mp3",
            sizeof(p->m4a_codec));
    p->m4a_duration_s = (double)t->duration_ts / t->timescale;
    /* room for the largest sample, and its ADTS header */
    const size_t cap = (size_t)t->max_size + PL_READ_CHUNK * 2U + 64U;
    if (cap > p->buf_cap) {
      uint8_t *nb = heap_caps_realloc(p->buf, cap + 16U, MALLOC_CAP_SPIRAM);
      if (!nb) {
        st_set(P_FAILED, "Out of memory for an M4A sample of %u bytes", (unsigned)t->max_size);
        goto done;
      }
      p->buf = nb;
      p->buf_cap = cap;
    }
    if (t->codec == M4A_AAC && !(p->afr = heap_caps_malloc(t->max_size + 16U, MALLOC_CAP_SPIRAM))) {
      st_set(P_FAILED, "Out of memory");
      goto done;
    }
    m4a_iter_seek(t, &p->m4a_it, 0);
  }
  if (p->kind == KIND_FLAC) {
    /* the decoder takes the frames one by one: from where they start */
    if (!flac_scan(p)) {
      st_set(P_FAILED, "FLAC: the start of the audio frames is not found");
      goto done;
    }
    const size_t cap = (p->flac.max_frame ? (size_t)p->flac.max_frame * 2U : 262144U) + 16384U;
    if (cap > p->buf_cap) {
      uint8_t *nb = heap_caps_realloc(p->buf, cap + 16U, MALLOC_CAP_SPIRAM);
      if (!nb) {
        st_set(P_FAILED, "Out of memory");
        goto done;
      }
      p->buf = nb;
      p->buf_cap = cap;
    }
    const int64_t a0 = p->flac_audio_start;
    if (a0 >= p->buf_abs && a0 < p->buf_abs + (int64_t)p->buf_len) {
      p->buf_pos = (size_t)(a0 - p->buf_abs);
    } else if (p->src.seek && p->src.seek(&p->src, a0) == ESP_OK) {
      p->buf_len = p->buf_pos = 0;
      p->buf_abs = a0;
    } else {
      st_set(P_FAILED, "FLAC: the audio frames cannot be reached");
      goto done;
    }
  }
  double dur = 0;
  if (p->kind == KIND_WAV) {
    const size_t fb = (size_t)p->wav.channels * (size_t)p->wav.container_bits / 8U;
    if (p->wav.data_size && p->wav.data_size != 0xFFFFFFFFU && fb)
      p->total_frames = p->wav.data_size / fb;
  } else {
    static bool registered;
    if (!registered) {
      (void)esp_flac_dec_register();
      (void)esp_mp3_dec_register();
      (void)esp_aac_dec_register();
      (void)esp_alac_dec_register();
      (void)esp_audio_simple_dec_register_default();
      registered = true;
    }
    if (!decoder_open(p)) {
      st_set(P_FAILED, "No %s decoder", kind_name(p));
      goto done;
    }
    if (!p->dpcm) { /* kept from track to track */
      p->dpcm_cap = 4608U * 8U * 4U;
      p->dpcm = heap_caps_malloc(p->dpcm_cap, MALLOC_CAP_SPIRAM);
    }
    if (!p->dpcm) {
      st_set(P_FAILED, "Out of memory");
      goto done;
    }
    if (p->kind != KIND_FLAC) {
      /* the format comes with the decoder's first output, which waits in
       * dpcm until the stream is open */
      p->probing = true;
      int idle = 0;
      while (!p->pcm_bytes && !atomic_load(&s_stop)) {
        const size_t pos0 = p->buf_pos, len0 = p->buf_len;
        const int n = fill_buf(p);
        if (!decode_any(p)) goto done;
        if (p->pcm_bytes) break;
        if (p->dec_done || (p->eof && p->buf_pos >= p->buf_len)) {
          st_set(P_FAILED, "No audio found in the %s file", kind_name(p));
          goto done;
        }
        const bool moved = n > 0 || p->buf_pos != pos0 || p->buf_len != len0;
        if (!moved && ++idle > 50) {
          st_set(P_FAILED, "The %s decoder takes nothing of this file", kind_name(p));
          goto done;
        }
      }
      p->probing = false;
      if (!p->pcm_bytes) goto done;
    }
  }
  /* gapless: the encoder's delay at the start and its padding
   * at the end are not music */
  p->out_left = UINT64_MAX;
  p->trim_start = p->trim_total = 0;
  if (p->kind == KIND_MP3 && p->mp3_ok && p->mp3.xing_frames && p->mp3.rate == p->wav.rate) {
    const uint64_t all = (uint64_t)p->mp3.xing_frames * (uint64_t)p->mp3.spf;
    p->total_frames = all;
    if (p->mp3.lame_ok && all > (uint64_t)(p->mp3.enc_delay + p->mp3.enc_padding)) {
      /* esp_mp3_dec drops the tag's frame, the delay and the padding itself
       * when it reads the file from its start (seen on the board: exactly
       * the music's frames); the length still caps a track after a seek,
       * where the decoder does not see the tag */
      p->trim_start = 0;
      p->trim_total = all - (uint64_t)p->mp3.enc_delay - (uint64_t)p->mp3.enc_padding;
    }
  }
  if (p->kind == KIND_M4A && p->m4a.timescale) {
    const m4a_track_t *t = &p->m4a;
    const uint64_t r = (uint64_t)p->wav.rate;
    p->total_frames = t->duration_ts * r / t->timescale;
    if (t->valid_ts) {
      p->trim_start = t->priming_ts * r / t->timescale;
      p->trim_total = t->valid_ts * r / t->timescale;
    }
  }
  if (p->trim_total) {
    p->total_frames = p->trim_total;
    p->skip_frames = p->trim_start;
    p->out_left = p->trim_total;
    ESP_LOGI(TAG, "gapless: %llu frames of encoder delay dropped, %llu frames of music",
             (unsigned long long)p->trim_start, (unsigned long long)p->trim_total);
  }
  if (p->total_frames) dur = (double)p->total_frames / p->wav.rate;
  else if (p->kind == KIND_M4A) dur = p->m4a_duration_s;
  /* MP3 and AAC: status_update estimates it once a few seconds are decoded */
  /* hi-res: the filters for this rate, kept over a gapless change */
  {
    const int f = decim_factor(p->wav.rate);
    if (f != p->hr.factor || p->hr_in_rate != p->wav.rate || p->hr_bits != p->wav.bits ||
        p->hr.present != p->wav.present) {
      decim_free(&p->hr);
      if (!decim_init(&p->hr, p->wav.rate, p->wav.bits, p->wav.present)) {
        st_set(P_FAILED, "Out of memory for the hi-res filters");
        goto done;
      }
      p->hr_in_rate = p->wav.rate;
      p->hr_bits = p->wav.bits;
    }
    p->pcm_bits = p->hr.factor > 1 ? 24 : p->wav.bits;
    /* where the filters run: next to a light decoder (FLAC, WAV, MP3,
     * AAC), or in the player task next to the encoders (ALAC) */
    p->hr_worker = p->hr.factor > 1 &&
                   !(p->kind == KIND_M4A && p->m4a.codec == M4A_ALAC);
  }
  const char *kind = kind_name(p);
  track_info_t *ti = &p->ti;
  if (p->hr.factor > 1)
    snprintf(ti->format, sizeof(ti->format), "%s %d Hz / %d bit / %s, /%d to %d", kind,
             p->wav.rate, p->wav.bits, layout_name(p->wav.layout), p->hr.factor, p->hr.out_rate);
  else
    snprintf(ti->format, sizeof(ti->format), "%s %d Hz / %d bit / %s", kind, p->wav.rate,
             p->wav.bits, layout_name(p->wav.layout));
  ti->rate = p->wav.rate;
  ti->bits = p->wav.bits;
  ti->channels = p->wav.channels;
  ti->layout = p->wav.layout;
  ti->duration_s = dur;
  /* the S3's full-speed USB port reads about 8 Mbit/s (measured
   * 8.4); a heavier file has to stop and buffer now and then */
  ti->warning[0] = '\0';
#if !CONFIG_IDF_TARGET_ESP32P4
  if (p->src_usb && dur > 1.0 && p->src.size > 0) {
    const double mbps = (double)p->src.size * 8.0 / dur / 1e6;
    if (mbps > 8.0)
      snprintf(ti->warning, sizeof(ti->warning),
               "%.1f Mbit/s: more than the USB port reads (about 8), it will stop to buffer", mbps);
    else if (mbps > 6.0)
      snprintf(ti->warning, sizeof(ti->warning),
               "%.1f Mbit/s: close to what the USB port reads (about 8)", mbps);
    if (ti->warning[0]) ESP_LOGW(TAG, "%s", ti->warning);
  }
#endif
  ESP_LOGI(TAG, "file: %s %d Hz, %d bit, %d channels (%s), %.1f s%s", kind, p->wav.rate,
           p->wav.bits, p->wav.channels, layout_name(p->wav.layout), dur,
           p->hr.factor > 1 ? " (hi-res: down to the stream's rate, 24-bit lanes)" : "");
  ok = true;
done:
  free(hdr);
  return ok;
}

/* ---- PCM into frames ---- */

static uint32_t crc32_update(uint32_t crc, const uint8_t *b, size_t n) {
  static uint32_t table[256];
  if (!table[1]) {
    for (uint32_t i = 0; i < 256; ++i) {
      uint32_t c = i;
      for (int k = 0; k < 8; ++k) c = (c & 1U) ? 0xEDB88320U ^ (c >> 1) : c >> 1;
      table[i] = c;
    }
  }
  crc = ~crc;
  while (n--) crc = table[(crc ^ *b++) & 0xFFU] ^ (crc >> 8);
  return ~crc;
}

/* n frames of interleaved PCM, bytes per sample 2/3/4 little-endian, a
 * 4-byte sample shifted right by shift (8 = left-justified 24 bit): into
 * the internal slots; every full 352-sample frame goes out. */
/* ---- the decoder task's side (the decoder runs on core 1) ----
 * The decoders give their PCM to push_pcm, which drops what a seek or the
 * encoder's delay says, and puts the rest in the queue to the player task
 * (pcm_out). A park request (a seek, another track) drops it instead: the
 * player throws the queue away then anyway. */

typedef struct {
  uint8_t type; /* REC_PCM, REC_END (the input's end), REC_ERR */
  uint8_t bytes, shift, ch;
  uint32_t n;   /* frames that follow (REC_PCM) */
} pcm_rec_t;
enum { REC_PCM = 1, REC_END, REC_ERR, REC_SLOTS };
/* REC_SLOTS: filtered frames (hi-res), int32, the present slots in order */
#define PL_PIPE_BYTES (512U * 1024U)
#define PL_PIPE_ITEM  8192U
/* at least one tick (FreeRTOS runs at 100 Hz on the Streamer) */
#define PL_TICKS(ms) (pdMS_TO_TICKS(ms) ? pdMS_TO_TICKS(ms) : 1)

/* One record into the queue; waits while it is full, unless the player
 * wants the decoder parked or stopped (then the record is dropped). */
static void pipe_put(player_t *p, const pcm_rec_t *h, const uint8_t *d, size_t len) {
  memcpy(p->w_msg, h, sizeof(*h));
  if (len) memcpy(p->w_msg + sizeof(*h), d, len);
  const int64_t t0 = esp_timer_get_time();
  for (;;) {
    if (atomic_load(&p->park_req) || p->w_quit || atomic_load(&s_stop)) break;
    if (xMessageBufferSend(p->rb, p->w_msg, sizeof(*h) + len, pdMS_TO_TICKS(20)) > 0) break;
  }
  p->t_put_wait_us += esp_timer_get_time() - t0;
}

static void pipe_mark(player_t *p, uint8_t type) {
  const pcm_rec_t h = {.type = type};
  pipe_put(p, &h, NULL, 0);
}

static inline int32_t sample_at(const uint8_t *d, int bytes, int shift) {
  if (bytes == 3) return (int32_t)(((uint32_t)d[0] << 8) | ((uint32_t)d[1] << 16) | ((uint32_t)d[2] << 24)) >> 8;
  if (bytes == 2) return (int16_t)(d[0] | (d[1] << 8));
  return (int32_t)((uint32_t)d[0] | ((uint32_t)d[1] << 8) | ((uint32_t)d[2] << 16) | ((uint32_t)d[3] << 24)) >> shift;
}

/* The CRC of the first 10 s from the start or a seek (a pass of its own,
 * only while it runs). */
static void pcm_crc(player_t *p, const uint8_t *d, size_t n, int bytes, int shift) {
  const int ch = p->wav.channels;
  const uint64_t crc_end = (uint64_t)p->wav.rate * 10U;
  if (p->crc_frames >= crc_end) return;
  const size_t k = crc_end - p->crc_frames < n ? (size_t)(crc_end - p->crc_frames) : n;
  for (size_t i = 0; i < k * (size_t)ch; ++i, d += bytes) {
    const int32_t v = sample_at(d, bytes, shift);
    const uint8_t le[4] = {(uint8_t)v, (uint8_t)(v >> 8), (uint8_t)(v >> 16), (uint8_t)(v >> 24)};
    p->crc = crc32_update(p->crc, le, 4);
  }
  p->crc_frames += k;
  if (p->crc_frames == crc_end && !p->crc_logged) {
    p->crc_logged = true;
    ESP_LOGI(TAG, "PCM CRC-32 of 10 s from %.3f s (%u ch, int32 LE, file order): 0x%08" PRIx32,
             p->crc_from_s, (unsigned)ch, p->crc);
    taskENTER_CRITICAL(&s_mux);
    s_st.pcm_crc10 = p->crc;
    taskEXIT_CRITICAL(&s_mux);
  }
}

static bool push_pcm(player_t *p, const uint8_t *d, size_t n, int bytes, int shift) {
  const int ch = p->wav.channels;
  p->dec_frames += n;
  if (p->skip_frames) { /* a seek landed before its place; an encoder's delay */
    const size_t k = p->skip_frames < n ? (size_t)p->skip_frames : n;
    d += k * (size_t)ch * (size_t)bytes;
    n -= k;
    p->skip_frames -= k;
  }
  if (p->out_left != UINT64_MAX) { /* past the music: the encoder's padding */
    if (n > p->out_left) n = (size_t)p->out_left;
    p->out_left -= n;
  }
  p->track_frames += n;
  pcm_crc(p, d, n, bytes, shift); /* here: core 0 has the time */
  const size_t fb = (size_t)ch * (size_t)bytes;
  if (p->hr_worker) { /* hi-res next to a light decoder: the filters here */
    decim_t *dm = &p->hr;
    const float scale = dm->in_scale;
    const uint8_t present = p->wav.present;
    int nsl = 0;
    for (int sl = 0; sl < DECIM_SLOTS; ++sl) nsl += (present >> sl) & 1;
    while (n) {
      const size_t blk = n < DECIM_CHUNK ? n : DECIM_CHUNK;
      const int64_t t0 = esp_timer_get_time();
      for (int c = 0; c < ch; ++c) {
        const int8_t sl = p->wav.slot[c];
        if (sl < 0) continue;
        float *x = dm->in[sl];
        const uint8_t *q = d + (size_t)c * (size_t)bytes;
        if (bytes == 3) {
          for (size_t f = 0; f < blk; ++f, q += fb)
            x[f] = (float)((int32_t)(((uint32_t)q[0] << 8) | ((uint32_t)q[1] << 16) | ((uint32_t)q[2] << 24)) >> 8);
        } else {
          for (size_t f = 0; f < blk; ++f, q += fb) x[f] = (float)sample_at(q, bytes, shift) * scale;
        }
      }
      const int m = decim_run(dm, (int)blk);
      int32_t *o = p->w_pack;
      for (int j = 0; j < m; ++j)
        for (int sl = 0; sl < DECIM_SLOTS; ++sl)
          if (present & (1U << sl)) *o++ = dm->out[sl][j];
      p->t_hr_us += esp_timer_get_time() - t0;
      if (m) {
        const pcm_rec_t h = {.type = REC_SLOTS, .ch = (uint8_t)nsl, .n = (uint32_t)m};
        pipe_put(p, &h, (const uint8_t *)p->w_pack, (size_t)m * (size_t)nsl * sizeof(int32_t));
      }
      d += blk * fb;
      n -= blk;
    }
    return true;
  }
  const size_t per = PL_PIPE_ITEM / fb;
  while (n) {
    const size_t k = n < per ? n : per;
    const pcm_rec_t h = {.type = REC_PCM, .bytes = (uint8_t)bytes, .shift = (uint8_t)shift,
                         .ch = (uint8_t)ch, .n = (uint32_t)k};
    pipe_put(p, &h, d, k * fb);
    d += k * fb;
    n -= k;
  }
  return true;
}

/* ---- the player task's side: PCM from the queue into frames ---- */

/* Frames the decoder task filtered already (hi-res): into the frames. */
static bool slots_in(player_t *p, const int32_t *v, size_t n) {
  const uint8_t present = p->wav.present;
  for (size_t f = 0; f < n; ++f) {
    for (int sl = 0; sl < DECIM_SLOTS; ++sl)
      if (present & (1U << sl)) p->pcm[sl][p->fill] = *v++;
    if (++p->fill == PL_FRAME) {
      p->fill = 0;
      if (!send_frame(p)) return false;
    }
  }
  return true;
}

static bool pcm_in(player_t *p, const uint8_t *d, size_t n, int bytes, int shift) {
  const int ch = p->wav.channels;
  const size_t fb = (size_t)ch * (size_t)bytes;
  int8_t slot[8];
  memcpy(slot, p->wav.slot, sizeof(slot));
  if (p->hr.factor <= 1) {
    for (size_t f = 0; f < n; ++f, d += fb) {
      for (int c = 0; c < ch; ++c)
        if (slot[c] >= 0) p->pcm[slot[c]][p->fill] = sample_at(d + (size_t)c * (size_t)bytes, bytes, shift);
      if (++p->fill == PL_FRAME) {
        p->fill = 0;
        if (!send_frame(p)) return false;
      }
    }
    return true;
  }
  /* hi-res: a block at a time, each channel into its float array in
   * internal RAM, then the filters */
  decim_t *dm = &p->hr;
  const float scale = dm->in_scale;
  while (n) {
    const size_t blk = n < DECIM_CHUNK ? n : DECIM_CHUNK;
    const int64_t t0 = esp_timer_get_time();
    for (int c = 0; c < ch; ++c) {
      if (slot[c] < 0) continue;
      float *x = dm->in[slot[c]];
      const uint8_t *q = d + (size_t)c * (size_t)bytes;
      if (bytes == 3) {
        for (size_t f = 0; f < blk; ++f, q += fb)
          x[f] = (float)((int32_t)(((uint32_t)q[0] << 8) | ((uint32_t)q[1] << 16) | ((uint32_t)q[2] << 24)) >> 8);
      } else {
        for (size_t f = 0; f < blk; ++f, q += fb) x[f] = (float)sample_at(q, bytes, shift) * scale;
      }
    }
    const int m = decim_run(dm, (int)blk);
    p->t_hr_us += esp_timer_get_time() - t0;
    for (int j = 0; j < m;) {
      int run = m - j;
      if (run > (int)(PL_FRAME - p->fill)) run = (int)(PL_FRAME - p->fill);
      for (int sl = 0; sl < DECIM_SLOTS; ++sl)
        if (p->wav.present & (1U << sl))
          memcpy(&p->pcm[sl][p->fill], &dm->out[sl][j], (size_t)run * sizeof(int32_t));
      p->fill += (uint32_t)run;
      j += run;
      if (p->fill == PL_FRAME) {
        p->fill = 0;
        if (!send_frame(p)) return false;
      }
    }
    d += blk * fb;
    n -= blk;
  }
  return true;
}

/* WAV: PCM bytes into frames; a full frame goes out. */
static bool take_pcm(player_t *p) {
  const size_t cb = (size_t)p->wav.container_bits / 8U;
  const size_t fb = (size_t)p->wav.channels * cb;
  const uint32_t data_end_frames =
      p->wav.data_size && p->wav.data_size != 0xFFFFFFFFU ? p->wav.data_size / (uint32_t)fb : 0;
  size_t n = (p->buf_len - p->buf_pos) / fb;
  if (data_end_frames) {
    const uint64_t left = p->frames_read < data_end_frames ? data_end_frames - p->frames_read : 0;
    if (n > left) n = (size_t)left;
    if (!left) {
      p->eof = true; /* chunks after the data chunk are not audio */
      p->buf_pos = p->buf_len;
      return true;
    }
  }
  if (!n) return true;
  const uint8_t *d = p->buf + p->buf_pos;
  p->buf_pos += n * fb;
  p->frames_read += n;
  return push_pcm(p, d, n, (int)cb, 8);
}

/* The decoder's sample layout from its first output: packed little-endian
 * samples of the file's depth (16 bit in 2 bytes, 24 bit in 3; seen on the
 * board 2026-11-18 for FLAC stereo, 5.1 and 7.1). A guess from the data
 * alone failed on files that start with silence. FLAC knows its format from
 * STREAMINFO; MP3, AAC and M4A get it here, from the decoder. */
static bool dec_layout(player_t *p, const esp_audio_simple_dec_info_t *info, uint32_t size) {
  wav_info_t *w = &p->wav;
  const char *kind = kind_name(p);
  if (p->kind == KIND_FLAC) {
    if (info->sample_rate != (uint32_t)w->rate || info->channel != w->channels) {
      st_set(P_FAILED, "FLAC decoder gives %" PRIu32 " Hz / %u ch, the file says %d / %d",
             info->sample_rate, (unsigned)info->channel, w->rate, w->channels);
      return false;
    }
  } else {
    w->rate = (int)info->sample_rate;
    w->channels = info->channel;
    w->bits = info->bits_per_sample;
    w->container_bits = 0;
    memset(w->slot, -1, sizeof(w->slot));
    w->present = 0;
    if (!decim_factor(w->rate)) {
      st_set(P_FAILED, "%s at %d Hz (44.1/48 kHz and their 2x and 4x)", kind, w->rate);
      return false;
    }
    if (w->bits != 16 && w->bits != 24) {
      st_set(P_FAILED, "%s gives %d-bit samples (16 and 24 only)", kind, w->bits);
      return false;
    }
    /* ALAC's own channel order (Apple's ALAC channel layouts): 5.1 = C L R
     * Ls Rs LFE; 8 channels = C Lc Rc L R Ls Rs LFE, where Lc/Rc carry
     * 7.1's rear pair: Apple's afconvert leaves 7.1's rears out of ALAC
     * altogether, so an 8-channel ALAC file comes from other tools that put
     * them there (ffmpeg's 7.1 wide). As an Apple TV plays 7.1, the rears
     * go to Surround (Ls/Rs) and the sides to Top (Lrs/Rrs). */
    static const int8_t alac6[6] = {2, 0, 1, 4, 5, 3};
    static const int8_t alac8[8] = {2, 4, 5, 0, 1, 6, 7, 3};
    const bool alac = p->kind == KIND_M4A && strcmp(p->m4a_codec, "alac") == 0;
    switch (w->channels) {
      case 1: w->slot[0] = 0; w->layout = 1; break;
      case 2: w->slot[0] = 0; w->slot[1] = 1; w->layout = 2; break;
      case 6:
      case 8:
        if (alac) {
          memcpy(w->slot, w->channels == 6 ? alac6 : alac8, (size_t)w->channels);
          w->layout = w->channels;
          break;
        }
        st_set(P_FAILED, "%d-channel %s: not yet (mono and stereo; 5.1 and 7.1 as WAV, FLAC or ALAC)",
               w->channels, kind);
        return false;
      default:
        st_set(P_FAILED, "%s with %d channels (mono, stereo, 5.1, 7.1)", kind, w->channels);
        return false;
    }
    for (int c = 0; c < w->channels; ++c)
      if (w->slot[c] >= 0) w->present |= (uint8_t)(1U << w->slot[c]);
  }
  p->pcm_bytes = w->bits / 8;
  p->pcm_shift = 0;
  if (info->bits_per_sample != w->bits || size % (uint32_t)(w->channels * p->pcm_bytes) != 0) {
    st_set(P_FAILED, "%s decoder output not as expected: %u bit, %" PRIu32 " bytes", kind,
           (unsigned)info->bits_per_sample, size);
    return false;
  }
  ESP_LOGI(TAG, "%s decoder output: %" PRIu32 " Hz, %u ch, %u bit, %d bytes per sample "
           "(first block %" PRIu32 " B)", kind, info->sample_rate, (unsigned)info->channel,
           (unsigned)info->bits_per_sample, p->pcm_bytes, size);
  return true;
}

/* FLAC, MP3, AAC, M4A: what is in p->buf through the decoder; PCM goes on
 * to push_pcm. While probing it stops at the first output, which waits in
 * dpcm (dpcm_pending) and goes out first on the next call. */
static bool decode_stream(player_t *p) {
  if (p->dpcm_pending && !p->probing) {
    const size_t fb = (size_t)p->wav.channels * (size_t)p->pcm_bytes;
    const uint32_t n = p->dpcm_pending;
    p->dpcm_pending = 0;
    if (!push_pcm(p, p->dpcm, n / fb, p->pcm_bytes, p->pcm_shift)) return false;
  }
  while (!atomic_load(&s_stop)) {
    /* eos only once every byte went in: with bytes still to come the FLAC
     * parser takes eos as the last chunk and drops the rest */
    esp_audio_simple_dec_raw_t raw = {.buffer = p->buf + p->buf_pos,
                                      .len = (uint32_t)(p->buf_len - p->buf_pos),
                                      .eos = p->eof && (p->buf_pos >= p->buf_len || p->force_eos)};
    if (!raw.len && !p->eof) return true; /* more of the file first */
    esp_audio_simple_dec_out_t out = {.buffer = p->dpcm, .len = p->dpcm_cap};
    const int64_t t0 = esp_timer_get_time();
    const esp_audio_err_t r = esp_audio_simple_dec_process(p->dec, &raw, &out);
    p->t_dec_us += esp_timer_get_time() - t0;
    if (r == ESP_AUDIO_ERR_BUFF_NOT_ENOUGH) {
      uint8_t *n = heap_caps_realloc(p->dpcm, out.needed_size, MALLOC_CAP_SPIRAM);
      if (!n) {
        st_set(P_FAILED, "Out of memory");
        return false;
      }
      p->dpcm = n;
      p->dpcm_cap = out.needed_size;
      continue;
    }
    p->buf_pos += raw.consumed;
    p->dec_bytes += raw.consumed;
    if (out.decoded_size > 0) {
      if (!p->pcm_bytes) {
        esp_audio_simple_dec_info_t info = {0};
        esp_audio_simple_dec_get_info(p->dec, &info);
        if (!dec_layout(p, &info, out.decoded_size)) return false;
      }
      const size_t fb = (size_t)p->wav.channels * (size_t)p->pcm_bytes;
      if (out.decoded_size % fb) {
        st_set(P_FAILED, "%s decoder output of %" PRIu32 " bytes", kind_name(p), out.decoded_size);
        return false;
      }
      if (p->probing) {
        p->dpcm_pending = out.decoded_size;
        return true;
      }
      if (!push_pcm(p, p->dpcm, out.decoded_size / fb, p->pcm_bytes, p->pcm_shift)) return false;
    }
    if (raw.consumed == 0 && out.decoded_size == 0 && p->eof && !raw.eos) {
      p->force_eos = true; /* it waits for more: there is none */
      continue;
    }
    if (raw.eos) {
      /* the end: the decoder gives what it holds a frame at a time, with
       * empty answers between; done after several empty ones in a row */
      if (out.decoded_size) {
        p->eos_frames += out.decoded_size / ((size_t)p->wav.channels * (size_t)p->pcm_bytes);
        p->eos_empty = 0;
      } else if (++p->eos_empty >= 16) {
        ESP_LOGI(TAG, "%s decoder emptied at the end: %llu frames after eos (last result %d)",
                 kind_name(p), (unsigned long long)p->eos_frames, (int)r);
        p->dec_done = true;
        return true;
      }
      p->eos_calls++;
      if (p->eos_calls > 100000) {
        p->dec_done = true;
        return true;
      }
      continue;
    }
    if (r != ESP_AUDIO_ERR_OK && r != ESP_AUDIO_ERR_DATA_LACK && raw.consumed == 0 &&
        out.decoded_size == 0) {
      if (p->eof) {
        p->dec_done = true;
        return true;
      }
      ESP_LOGW(TAG, "%s decode error %d", kind_name(p), (int)r);
      return true; /* more data may help */
    }
    if (raw.consumed == 0 && out.decoded_size == 0) {
      if (p->eof) p->dec_done = true;
      return true;
    }
  }
  return true;
}

/* The decoder for the file's kind: esp_audio_simple_dec for FLAC, MP3 and
 * AAC (ADTS), esp_audio_dec fed one M4A sample at a time. A seek opens it
 * again (or resets it). */
static bool decoder_open(player_t *p) {
  if (p->dec) esp_audio_simple_dec_close(p->dec);
  p->dec = NULL;
  if (p->adec) esp_audio_dec_close(p->adec);
  p->adec = NULL;
  if (p->kind == KIND_FLAC) {
    esp_audio_dec_cfg_t c = {.type = ESP_AUDIO_TYPE_FLAC};
    if (esp_audio_dec_open(&c, &p->adec) != ESP_AUDIO_ERR_OK) return false;
    /* fLaC and STREAMINFO first, as a file starts */
    uint8_t h[42] = {'f', 'L', 'a', 'C', 0x80, 0, 0, 34};
    memcpy(h + 8, p->flac.streaminfo, 34);
    uint8_t pcm[64];
    esp_audio_dec_in_raw_t raw = {.buffer = h, .len = sizeof(h)};
    esp_audio_dec_out_frame_t out = {.buffer = pcm, .len = sizeof(pcm)};
    const esp_audio_err_t r = esp_audio_dec_process(p->adec, &raw, &out);
    ESP_LOGD(TAG, "FLAC header to the decoder: %d, %u taken", (int)r, (unsigned)raw.consumed);
    return true;
  }
  if (p->kind == KIND_M4A) {
    esp_audio_dec_cfg_t c = {0};
    esp_alac_dec_cfg_t alac = ESP_ALAC_DEC_CONFIG_DEFAULT();
    esp_aac_dec_cfg_t aac = ESP_AAC_DEC_CONFIG_DEFAULT();
    if (p->m4a.codec == M4A_ALAC) {
      alac.codec_spec_info = p->m4a.config;
      alac.spec_info_len = (uint32_t)p->m4a.config_len;
      c = (esp_audio_dec_cfg_t){.type = ESP_AUDIO_TYPE_ALAC, .cfg = &alac, .cfg_sz = sizeof(alac)};
    } else if (p->m4a.codec == M4A_AAC) {
      aac.aac_plus_enable = true; /* HE-AAC at its full rate */
      c = (esp_audio_dec_cfg_t){.type = ESP_AUDIO_TYPE_AAC, .cfg = &aac, .cfg_sz = sizeof(aac)};
    } else {
      c = (esp_audio_dec_cfg_t){.type = ESP_AUDIO_TYPE_MP3};
    }
    return esp_audio_dec_open(&c, &p->adec) == ESP_AUDIO_ERR_OK;
  }
  esp_audio_simple_dec_cfg_t dc = {
      .dec_type = p->kind == KIND_FLAC ? ESP_AUDIO_SIMPLE_DEC_TYPE_FLAC
                : p->kind == KIND_MP3  ? ESP_AUDIO_SIMPLE_DEC_TYPE_MP3
                                       : ESP_AUDIO_SIMPLE_DEC_TYPE_AAC};
  esp_aac_dec_cfg_t ac = ESP_AAC_DEC_CONFIG_DEFAULT();
  ac.aac_plus_enable = true;
  if (p->kind == KIND_AAC) {
    dc.dec_cfg = &ac;
    dc.cfg_size = sizeof(ac);
  }
  return esp_audio_simple_dec_open(&dc, &p->dec) == ESP_AUDIO_ERR_OK;
}

/* At least need bytes from buf_pos on in buf (an M4A sample), read from
 * the file as they come. False at the file's end. */
static bool m4a_need(player_t *p, uint32_t need) {
  while (p->buf_len - p->buf_pos < need) {
    if (p->buf_pos) {
      memmove(p->buf, p->buf + p->buf_pos, p->buf_len - p->buf_pos);
      p->buf_abs += (int64_t)p->buf_pos;
      p->buf_len -= p->buf_pos;
      p->buf_pos = 0;
    }
    if (p->eof || atomic_load(&s_stop)) return false;
    size_t room = p->buf_cap - p->buf_len;
    if (room > 32768U) room = 32768U;
    const int64_t t0 = esp_timer_get_time();
    const int n = p->src.read(&p->src, p->buf + p->buf_len, room);
    p->t_read_us += esp_timer_get_time() - t0;
    if (n <= 0) {
      if (n != PLAYER_SRC_INTERRUPTED) p->eof = true;
      return false;
    }
    p->buf_len += (size_t)n;
    p->read_bytes += (uint64_t)n;
  }
  return true;
}

/* M4A: the next few samples through the decoder; PCM on to push_pcm. A
 * sample elsewhere in the file (another track in between) is sought. */
static bool decode_m4a(player_t *p) {
  if (p->dpcm_pending && !p->probing) {
    const size_t fb = (size_t)p->wav.channels * (size_t)p->pcm_bytes;
    const uint32_t n = p->dpcm_pending;
    p->dpcm_pending = 0;
    if (!push_pcm(p, p->dpcm, n / fb, p->pcm_bytes, p->pcm_shift)) return false;
  }
  for (int k = 0; k < 8 && !atomic_load(&s_stop); ++k) {
    uint64_t off;
    uint32_t size;
    if (!m4a_iter_get(&p->m4a, &p->m4a_it, &off, &size)) {
      p->eof = true;
      p->dec_done = true;
      return true;
    }
    const int64_t here = p->buf_abs + (int64_t)p->buf_pos;
    if ((int64_t)off != here) {
      if ((int64_t)off > here && (int64_t)off <= p->buf_abs + (int64_t)p->buf_len) {
        p->buf_pos = (size_t)((int64_t)off - p->buf_abs);
      } else {
        const esp_err_t err = p->src.seek ? p->src.seek(&p->src, (int64_t)off) : ESP_FAIL;
        if (err != ESP_OK) {
          st_set(P_FAILED, "The M4A audio at byte %llu cannot be read", (unsigned long long)off);
          return false;
        }
        p->buf_len = p->buf_pos = 0;
        p->buf_abs = (int64_t)off;
        p->eof = false;
      }
    }
    if (!m4a_need(p, size)) {
      if (p->eof) p->dec_done = true; /* the file ends before its index says */
      return true;
    }
    uint8_t *frame = p->buf + p->buf_pos;
    uint32_t flen = size;
    if (p->m4a.codec == M4A_AAC) {
      m4a_adts_header(&p->m4a, size, p->afr);
      memcpy(p->afr + 7, frame, size);
      frame = p->afr;
      flen = size + 7U;
    }
    esp_audio_dec_in_raw_t raw = {.buffer = frame, .len = flen};
    esp_audio_dec_out_frame_t out = {.buffer = p->dpcm, .len = p->dpcm_cap};
    const int64_t t0 = esp_timer_get_time();
    const esp_audio_err_t r = esp_audio_dec_process(p->adec, &raw, &out);
    p->t_dec_us += esp_timer_get_time() - t0;
    if (r == ESP_AUDIO_ERR_BUFF_NOT_ENOUGH && out.needed_size > p->dpcm_cap) {
      uint8_t *n = heap_caps_realloc(p->dpcm, out.needed_size, MALLOC_CAP_SPIRAM);
      if (!n) {
        st_set(P_FAILED, "Out of memory");
        return false;
      }
      p->dpcm = n;
      p->dpcm_cap = out.needed_size;
      --k;
      continue; /* the same sample again */
    }
    /* the sample is done with, decoded or not */
    p->buf_pos += size;
    p->dec_bytes += size;
    m4a_iter_next(&p->m4a, &p->m4a_it);
    if (r != ESP_AUDIO_ERR_OK) {
      if (!p->m4a_warned) ESP_LOGW(TAG, "M4A sample %u: decode error %d", (unsigned)p->m4a_it.sample - 1U, (int)r);
      p->m4a_warned = true;
      continue;
    }
    if (!out.decoded_size) continue;
    if (!p->pcm_bytes) {
      esp_audio_dec_info_t di = {0};
      esp_audio_dec_get_info(p->adec, &di);
      const esp_audio_simple_dec_info_t info = {.sample_rate = di.sample_rate,
                                                .bits_per_sample = di.bits_per_sample,
                                                .channel = di.channel,
                                                .bitrate = di.bitrate,
                                                .frame_size = di.frame_size};
      if (!dec_layout(p, &info, out.decoded_size)) return false;
    }
    const size_t fb = (size_t)p->wav.channels * (size_t)p->pcm_bytes;
    if (out.decoded_size % fb) {
      st_set(P_FAILED, "%s decoder output of %" PRIu32 " bytes", kind_name(p), out.decoded_size);
      return false;
    }
    if (p->probing) {
      p->dpcm_pending = out.decoded_size;
      return true;
    }
    if (!push_pcm(p, p->dpcm, out.decoded_size / fb, p->pcm_bytes, p->pcm_shift)) return false;
  }
  return true;
}

/* FLAC: one whole frame at a time to esp_audio_dec. The simple decoder's
 * parser lost frames of a few bytes (digital silence: 16 of 68 in a test
 * file, 2026-11-18), so the player finds the frames itself: a frame ends
 * where the next frame header starts and the CRC-16 before it is right. */
static bool decode_flac(player_t *p) {
  const int ch = p->wav.channels, bits = p->wav.bits;
  for (int k = 0; k < 8 && !atomic_load(&s_stop); ++k) {
    size_t avail = p->buf_len - p->buf_pos;
    const uint8_t *b = p->buf + p->buf_pos;
    uint64_t first;
    if (avail >= 16 && !flac_frame_at(b, avail, &p->flac, ch, bits, &first)) {
      size_t i = 1; /* not at a frame: on to the next one */
      while (i + 16 <= avail && !(b[i] == 0xFF && flac_frame_at(b + i, avail - i, &p->flac, ch, bits, &first)))
        ++i;
      if (!p->m4a_warned) ESP_LOGW(TAG, "FLAC: %u bytes before a frame skipped", (unsigned)i);
      p->m4a_warned = true;
      p->buf_pos += i;
      p->flac_scan = 0;
      continue;
    }
    size_t end = 0;
    /* the next header needs 16 bytes to be sure of, except at the end of
     * the file: a last frame of digital silence can be 12 bytes long */
    const size_t room = p->eof ? 6U : 16U;
    for (size_t q = p->flac_scan > 6 ? p->flac_scan : 6; q + room <= avail; ++q) {
      if (b[q] == 0xFF && (b[q + 1] & 0xFE) == 0xF8 &&
          flac_frame_at(b + q, avail - q, &p->flac, ch, bits, &first) && flac_frame_crc_ok(b, q)) {
        end = q;
        break;
      }
    }
    if (!end) {
      if (p->eof) {
        if (avail >= 6 && flac_frame_crc_ok(b, avail)) {
          end = avail; /* the last frame */
        } else {
          if (avail) ESP_LOGW(TAG, "FLAC: %u bytes at the end are not a whole frame", (unsigned)avail);
          p->buf_pos = p->buf_len;
          p->dec_done = true;
          return true;
        }
      } else {
        p->flac_scan = avail > 16 ? avail - 15 : 6; /* look on from there next time */
        if (avail + 8192U > p->buf_cap) { /* a frame larger than the room */
          const size_t cap = p->buf_cap * 2U;
          uint8_t *nb = cap <= 4U * 1024U * 1024U ? heap_caps_realloc(p->buf, cap + 16U, MALLOC_CAP_SPIRAM) : NULL;
          if (!nb) {
            st_set(P_FAILED, "A FLAC frame larger than %u bytes", (unsigned)p->buf_cap);
            return false;
          }
          p->buf = nb;
          p->buf_cap = cap;
        }
        (void)m4a_need(p, (uint32_t)(avail + 8192U));
        if (p->buf_len - p->buf_pos <= avail && !p->eof) return true; /* nothing came */
        continue;
      }
    }
    esp_audio_dec_in_raw_t raw = {.buffer = (uint8_t *)b, .len = (uint32_t)end};
    esp_audio_dec_out_frame_t out = {.buffer = p->dpcm, .len = p->dpcm_cap};
    const int64_t t0 = esp_timer_get_time();
    esp_audio_err_t r = esp_audio_dec_process(p->adec, &raw, &out);
    if (r == ESP_AUDIO_ERR_BUFF_NOT_ENOUGH && out.needed_size > p->dpcm_cap) {
      uint8_t *n = heap_caps_realloc(p->dpcm, out.needed_size, MALLOC_CAP_SPIRAM);
      if (!n) {
        st_set(P_FAILED, "Out of memory");
        return false;
      }
      p->dpcm = n;
      p->dpcm_cap = out.needed_size;
      out = (esp_audio_dec_out_frame_t){.buffer = p->dpcm, .len = p->dpcm_cap};
      raw.consumed = 0;
      r = esp_audio_dec_process(p->adec, &raw, &out);
    }
    p->t_dec_us += esp_timer_get_time() - t0;
    /* Two frames given as one (their CRC-16 checks as the second's: after a
     * whole frame the CRC register is 0 again) are decoded one at a time:
     * on from what the decoder took. */
    const size_t used = r == ESP_AUDIO_ERR_OK && raw.consumed > 0 && raw.consumed < end
                            ? (size_t)raw.consumed : end;
    p->buf_pos += used;
    p->flac_scan = 0;
    p->dec_bytes += used;
    if (r != ESP_AUDIO_ERR_OK) {
      if (!p->m4a_warned) ESP_LOGW(TAG, "FLAC frame of %u bytes: decode error %d", (unsigned)end, (int)r);
      p->m4a_warned = true;
      continue;
    }
    if (!out.decoded_size) continue;
    if (!p->pcm_bytes) {
      esp_audio_dec_info_t di = {0};
      esp_audio_dec_get_info(p->adec, &di);
      const esp_audio_simple_dec_info_t info = {.sample_rate = di.sample_rate,
                                                .bits_per_sample = di.bits_per_sample,
                                                .channel = di.channel};
      if (!dec_layout(p, &info, out.decoded_size)) return false;
    }
    const size_t fb = (size_t)ch * (size_t)p->pcm_bytes;
    if (out.decoded_size % fb) {
      st_set(P_FAILED, "FLAC decoder output of %" PRIu32 " bytes", out.decoded_size);
      return false;
    }
    if (!push_pcm(p, p->dpcm, out.decoded_size / fb, p->pcm_bytes, p->pcm_shift)) return false;
  }
  return true;
}

static bool decode_any(player_t *p) {
  return p->kind == KIND_M4A ? decode_m4a(p) : p->kind == KIND_FLAC ? decode_flac(p)
                                                                     : decode_stream(p);
}

/* ---- the decoder task ----
 * On core 1, below the relay and lwIP: it reads the file and decodes it,
 * the player task (core 0) filters, encodes and sends. The player parks it
 * at a safe point (between two decoder calls) before it touches the input
 * itself: a seek, another track, the next track at the end. */

/* The input's reads give up (PLAYER_SRC_INTERRUPTED) when the player stops,
 * and in the decoder task also when it is to quit or park: a stop or a seek
 * never waits for the drive or the network. The player task's own reads
 * while the decoder is parked (a seek, the next track) go on. */
static bool src_interrupted(void *arg) {
  const player_t *p = arg;
  if (atomic_load(&s_stop)) return true;
  if (!p->w_task || xTaskGetCurrentTaskHandle() != p->w_task) return false;
  return p->w_quit || atomic_load(&p->park_req);
}

#define PL_WORKER_STACK    12288
#define PL_WORKER_PRIORITY 3 /* core 0 has little else; the radio is off while the player plays */
#define PL_WORKER_CORE     0 /* alone there: reading and decoding are the heaviest part */

static void worker_loop(player_t *p) {
  int64_t rest_us = esp_timer_get_time();
  for (;;) {
    if (p->w_quit || atomic_load(&s_stop)) return;
    /* a heavy file keeps it busy for long: one tick a second for core 0's
     * idle task (the task watchdog) and the tasks below it */
    if (esp_timer_get_time() - rest_us > 1000000) {
      vTaskDelay(1);
      rest_us = esp_timer_get_time();
    }
    if (atomic_load(&p->park_req)) {
      atomic_store(&p->w_parked, true);
      xSemaphoreTake(p->w_resume, portMAX_DELAY);
      atomic_store(&p->w_parked, false);
      continue;
    }
    if (p->in_done) { /* the end is in the queue: the player goes on from there */
      vTaskDelay(PL_TICKS(5));
      continue;
    }
    fill_buf(p);
    const bool ok = p->kind == KIND_WAV ? take_pcm(p) : decode_any(p);
    if (atomic_load(&p->park_req)) continue; /* what it made went nowhere */
    if (!ok) {
      pipe_mark(p, REC_ERR);
      p->in_done = true;
      continue;
    }
    const bool drained = p->kind != KIND_WAV
        ? p->dec_done && !p->dpcm_pending
        : p->buf_len - p->buf_pos < (size_t)p->wav.channels * p->wav.container_bits / 8U;
    if (p->eof && drained) {
      pipe_mark(p, REC_END);
      p->in_done = true;
    }
  }
}

static void worker_task(void *arg) {
  player_t *p = arg;
  worker_loop(p);
  atomic_store(&p->w_gone, true);
  xSemaphoreGive(p->w_exit);
  vTaskDeleteWithCaps(NULL);
}

static bool worker_start(player_t *p) {
  p->rb = xMessageBufferCreateWithCaps(PL_PIPE_BYTES, MALLOC_CAP_SPIRAM);
  p->w_msg = heap_caps_malloc(PL_PIPE_ITEM + sizeof(pcm_rec_t), MALLOC_CAP_SPIRAM);
  p->w_pack = heap_caps_malloc((DECIM_CHUNK / 2 + 1) * DECIM_SLOTS * sizeof(int32_t), MALLOC_CAP_SPIRAM);
  /* the player reads every sample of it: internal RAM when there is room */
  p->r_msg = heap_caps_malloc(PL_PIPE_ITEM + sizeof(pcm_rec_t), MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT);
  if (!p->r_msg) p->r_msg = heap_caps_malloc(PL_PIPE_ITEM + sizeof(pcm_rec_t), MALLOC_CAP_SPIRAM);
  p->w_resume = xSemaphoreCreateBinary();
  p->w_exit = xSemaphoreCreateBinary();
  atomic_store(&p->w_gone, false);
  if (!p->rb || !p->w_msg || !p->r_msg || !p->w_pack || !p->w_resume || !p->w_exit) return false;
  if (xTaskCreatePinnedToCoreWithCaps(worker_task, "strm_player_dec", PL_WORKER_STACK, p,
                                      PL_WORKER_PRIORITY, &p->w_task, PL_WORKER_CORE,
                                      MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT) != pdPASS)
    return false;
  p->w_alive = true;
  return true;
}

static void worker_stop(player_t *p) {
  if (p->w_alive) {
    p->w_quit = true;
    xSemaphoreGive(p->w_resume); /* in case it is parked */
    /* Its reads give up at once (src_interrupted): it is out in moments, a
     * server being opened again in ~10 s at most. Its buffers go only once
     * it is out, never under it. */
    for (int ms = 100; xSemaphoreTake(p->w_exit, pdMS_TO_TICKS(100)) != pdTRUE; ms += 100) {
      (void)xMessageBufferReceive(p->rb, p->r_msg, PL_PIPE_ITEM + sizeof(pcm_rec_t), 0);
      if (ms % 10000 == 0) ESP_LOGE(TAG, "the decoder task has not stopped in %d s", ms / 1000);
    }
    p->w_alive = false;
    p->w_task = NULL;
  }
  if (p->rb) vMessageBufferDeleteWithCaps(p->rb);
  free(p->w_msg);
  free(p->r_msg);
  free(p->w_pack);
  p->w_msg = p->r_msg = NULL;
  p->w_pack = NULL;
  if (p->w_resume) vSemaphoreDelete(p->w_resume);
  if (p->w_exit) vSemaphoreDelete(p->w_exit);
  p->rb = NULL;
  p->w_resume = p->w_exit = NULL;
}

/* The decoder task at a safe point, and what it made thrown away: the
 * input is the player's until pipe_resume. Nested calls count. */
static void pipe_park(player_t *p) {
  if (p->park_depth++ > 0 || !p->w_alive) return;
  atomic_store(&p->park_req, true);
  const size_t cap = PL_PIPE_ITEM + sizeof(pcm_rec_t);
  /* A decoder task that left on a stop (s_stop) parks no more: the input is
   * free then too. */
  const int64_t t0 = esp_timer_get_time();
  bool logged = false;
  while (!atomic_load(&p->w_parked) && !atomic_load(&p->w_gone)) {
    (void)xMessageBufferReceive(p->rb, p->r_msg, cap, PL_TICKS(5));
    if (!logged && esp_timer_get_time() - t0 > 5000000) {
      ESP_LOGW(TAG, "the decoder task takes more than 5 s to let go of the input");
      logged = true;
    }
  }
  while (xMessageBufferReceive(p->rb, p->r_msg, cap, 0) > 0) {
  }
}

static void pipe_resume(player_t *p) {
  if (p->park_depth > 0 && --p->park_depth > 0) return;
  if (!p->w_alive) return;
  atomic_store(&p->park_req, false);
  if (atomic_load(&p->w_parked)) xSemaphoreGive(p->w_resume);
}

/* ---- pause and seek ---- */

/* The RTP time the speakers play now (the next frame to send while the
 * stream is not anchored). */
static uint32_t play_rtp(const player_t *p) {
  if (p->paused) return p->paused_rtp;
  if (!p->playing) return p->rtp;
  int64_t d = now_ns() - p->anchor_ns;
  if (d < 0) d = 0;
  const uint32_t due = p->anchor_rtp + (uint32_t)rtp_time_frames(d, p->rate);
  return (int32_t)(p->rtp - due) < 0 ? p->rtp : due;
}

static double play_pos_s(const player_t *p) {
  return (double)(uint32_t)(play_rtp(p) - p->rtp0) / p->rate;
}

/* Pause as Apple's buffered senders do (SETRATEANCHORTIME rate 0): the
 * speakers keep what they hold, and resume plays on from the same RTP time
 * under a new anchor. */
static void do_pause(player_t *p) {
  if (p->paused) return;
  p->paused_rtp = play_rtp(p);
  (void)flush_wbuf(p);
  sound_engine_pause();
  p->playing = false;
  p->paused = true;
  ESP_LOGI(TAG, "paused at %.1f s", play_pos_s(p));
  st_set(P_PAUSED, NULL);
}

static void do_resume(player_t *p) {
  if (!p->paused) return;
  p->paused = false;
  if (!p->need_anchor) {
    p->anchor_ns = now_ns() + PL_RESUME_DELAY_NS;
    p->anchor_rtp = p->paused_rtp;
    sound_engine_set_anchor_time(p->clock_id, (uint64_t)p->anchor_ns, p->anchor_rtp);
    sound_engine_set_playing(true);
    p->playing = true;
  } /* else not anchored yet: the next frame anchors */
  ESP_LOGI(TAG, "resumed at %.1f s", play_pos_s(p));
  st_set(p->finishing ? P_FINISHING : P_PLAYING, NULL);
}

/* Bytes of the file: from buf when they are in it (buf holds the file from
 * byte base on), else read_at (when may_read). */
static bool file_bytes(player_t *p, const uint8_t *buf, int64_t base, size_t have, int64_t off,
                       uint8_t *dst, size_t n, bool may_read) {
  if (buf && off >= base && off + (int64_t)n <= base + (int64_t)have) {
    memcpy(dst, buf + (off - base), n);
    return true;
  }
  return may_read && p->src.read_at && p->src.read_at(&p->src, off, dst, n) == (int)n;
}

/* FLAC: STREAMINFO, the seek table and where the frames start. open_input
 * walks what it read of the file (may_read false: it stops where that
 * ends); the first seek goes on from there with read_at. */
static bool flac_walk(player_t *p, const uint8_t *buf, int64_t base, size_t have, bool may_read) {
  if (p->flac_scanned) return p->flac_audio_start > 0;
  if (!p->flac_walk_at) {
    uint8_t h[42];
    if (!file_bytes(p, buf, base, have, (int64_t)p->id3_bytes, h, sizeof(h), may_read))
      return false;
    if (memcmp(h, "fLaC", 4) != 0) {
      p->flac_scanned = true;
      return false;
    }
    flac_stream_info(h, &p->flac);
    p->flac_walk_at = (int64_t)p->id3_bytes + 4;
  }
  for (int k = 0; k < 128; ++k) {
    const int64_t at = p->flac_walk_at;
    uint8_t bh[4];
    if (!file_bytes(p, buf, base, have, at, bh, 4, may_read)) {
      if (may_read) p->flac_scanned = true;
      return false;
    }
    const uint32_t len = ((uint32_t)bh[1] << 16) | ((uint32_t)bh[2] << 8) | bh[3];
    if ((bh[0] & 0x7F) == 3 && !p->seekpts && len >= 18 && len <= 65536) {
      uint8_t *t = heap_caps_malloc(len, MALLOC_CAP_SPIRAM);
      if (!t) return false;
      if (!file_bytes(p, buf, base, have, at + 4, t, len, may_read)) {
        free(t);
        if (may_read) p->flac_scanned = true;
        return false; /* open_input: the first seek reads it */
      }
      p->seekpts = heap_caps_malloc((len / 18) * sizeof(flac_seekpt_t), MALLOC_CAP_SPIRAM);
      for (uint32_t i = 0; p->seekpts && i + 18 <= len; i += 18) {
        uint64_t smp = 0, off = 0;
        for (int b = 0; b < 8; ++b) {
          smp = (smp << 8) | t[i + b];
          off = (off << 8) | t[i + 8 + b];
        }
        if (smp == UINT64_MAX) continue; /* a placeholder */
        p->seekpts[p->n_seekpts].sample = smp;
        p->seekpts[p->n_seekpts].offset = off;
        p->n_seekpts++;
      }
      free(t);
    }
    p->flac_walk_at = at + 4 + (int64_t)len;
    if (bh[0] & 0x80) {
      p->flac_scanned = true;
      p->flac_audio_start = p->flac_walk_at;
      ESP_LOGI(TAG, "FLAC: frames from byte %lld, seek table of %u points, blocks %" PRIu32
               "..%" PRIu32, (long long)p->flac_audio_start, (unsigned)p->n_seekpts,
               p->flac.min_block, p->flac.max_block);
      return true;
    }
  }
  p->flac_scanned = true;
  return false;
}

static bool flac_scan(player_t *p) { return flac_walk(p, NULL, 0, 0, true); }

/* The first FLAC frame at or after byte off (looking 128 KiB on). */
static bool flac_frame_near(player_t *p, int64_t off, int64_t *pos, uint64_t *sample) {
  enum { CHUNK = 16384, HDR = 16 };
  uint8_t *b = heap_caps_malloc(CHUNK, MALLOC_CAP_SPIRAM);
  if (!b) return false;
  bool found = false;
  for (int k = 0; k < 8 && !found; ++k) {
    const int n = p->src.read_at(&p->src, off, b, CHUNK);
    if (n <= HDR) break;
    for (int i = 0; i + HDR <= n; ++i) {
      uint64_t s;
      if (b[i] == 0xFF && flac_frame_at(b + i, (size_t)(n - i), &p->flac, p->wav.channels,
                                        p->wav.bits, &s) &&
          (!p->total_frames || s < p->total_frames)) {
        *pos = off + i;
        *sample = s;
        found = true;
        break;
      }
    }
    off += n - HDR;
  }
  free(b);
  return found;
}

/* The last FLAC frame that starts at or before sample target, or one up to
 * half a second before it: the seek table (when there is one) brackets it,
 * then a search by the bytes narrows it down. */
static bool flac_locate(player_t *p, uint64_t target, int64_t *pos, uint64_t *sample) {
  if (!flac_scan(p)) return false;
  int64_t lo_off = p->flac_audio_start, hi_off = p->src.size;
  uint64_t lo_s = 0, hi_s = p->total_frames;
  for (size_t i = 0; i < p->n_seekpts; ++i) {
    const flac_seekpt_t *sp = &p->seekpts[i];
    if (sp->sample <= target) {
      lo_s = sp->sample;
      lo_off = p->flac_audio_start + (int64_t)sp->offset;
    } else {
      hi_s = sp->sample;
      hi_off = p->flac_audio_start + (int64_t)sp->offset;
      break;
    }
  }
  int tries = 0;
  if (hi_off > lo_off && hi_s > lo_s) {
    for (; tries < 16 && target - lo_s > (uint64_t)p->wav.rate / 2U; ++tries) {
      if (hi_off - lo_off < 64) break;
      int64_t guess = lo_off + (int64_t)((double)(target - lo_s) / (double)(hi_s - lo_s) *
                                         (double)(hi_off - lo_off));
      guess -= 8192; /* the frame found comes after the guess */
      if (guess <= lo_off) guess = lo_off + 1;
      if (guess >= hi_off) guess = lo_off + (hi_off - lo_off) / 2;
      int64_t fpos;
      uint64_t fs;
      if (!flac_frame_near(p, guess, &fpos, &fs) || fpos >= hi_off) {
        hi_off = guess; /* nothing new between the guess and hi */
        continue;
      }
      if (fs > target) {
        hi_off = fpos;
        hi_s = fs;
      } else if (fpos > lo_off) {
        lo_off = fpos;
        lo_s = fs;
      } else {
        break;
      }
    }
  }
  *pos = lo_off;
  *sample = lo_s;
  ESP_LOGI(TAG, "FLAC seek: frame at byte %lld, sample %llu (%d reads), %.2f s to drop",
           (long long)lo_off, (unsigned long long)lo_s, tries,
           (double)(target - lo_s) / p->wav.rate);
  return true;
}

/* A fresh FLAC decoder, fed fLaC and STREAMINFO before the frames. */
static bool flac_restart(player_t *p) {
  return decoder_open(p);
}

/* To to_s seconds: the speakers drop what they hold (FLUSH up to the next
 * frame's sequence number, as an AirPlay sender's FLUSHBUFFERED), the file
 * goes on from there, and the stream starts again under a new anchor. The
 * RTP time and sequence go on as they were. Nothing changes when the place
 * cannot be found. */
static void do_seek(player_t *p, double to_s, const char *why) {
  if (p->play_ix != p->in_ix) { /* the speakers still play the track before */
    (void)goto_track(p, p->play_ix, to_s);
    return;
  }
  if (!p->src.seek || !p->src.read_at) return;
  const uint64_t frate = (uint64_t)p->wav.rate; /* the file's: seeks count its frames */
  const uint64_t fac = p->hr.factor > 1 ? (uint64_t)p->hr.factor : 1U;
  uint64_t target = to_s > 0 ? (uint64_t)(to_s * (double)frate) : 0;
  if (p->total_frames && target >= p->total_frames) target = p->total_frames - 1;
  const int64_t t0 = esp_timer_get_time();
  int64_t pos;
  uint64_t at = target, skip = 0;
  uint32_t m4a_sample = 0;
  if (p->kind == KIND_WAV) {
    const uint64_t fb = (uint64_t)p->wav.channels * (uint64_t)p->wav.container_bits / 8U;
    pos = (int64_t)p->id3_bytes + (int64_t)p->wav.data_offset + (int64_t)(target * fb);
  } else if (p->kind == KIND_FLAC) {
    if (!flac_locate(p, target, &pos, &at)) {
      ESP_LOGW(TAG, "seek to %.1f s: no FLAC frame found there", to_s);
      return;
    }
    skip = target - at;
  } else if (p->kind == KIND_M4A) {
    /* exact: the sample that holds the place, from the index; AAC and MP3
     * start a sample earlier, as their frames overlap */
    const m4a_track_t *t = &p->m4a;
    uint64_t st = 0;
    const uint64_t media = target + p->trim_start; /* the encoder's delay comes first */
    const uint64_t ts = media * t->timescale / frate;
    m4a_sample = m4a_sample_at(t, ts, &st);
    if (m4a_sample >= t->samples) m4a_sample = t->samples - 1;
    if (t->codec != M4A_ALAC && m4a_sample > 0) {
      m4a_sample--;
      st -= m4a_sample_delta(t, m4a_sample);
    }
    uint64_t at_media = st * frate / t->timescale;
    if (at_media > media) at_media = media;
    skip = media - at_media;
    at = target;
    m4a_iter_t it;
    m4a_iter_seek(t, &it, m4a_sample);
    uint64_t off;
    uint32_t size;
    if (!m4a_iter_get(t, &it, &off, &size)) return;
    pos = (int64_t)off;
  } else {
    /* MP3 and AAC (ADTS): about the place, from the Xing TOC, the length or
     * the bit rate so far; the decoder finds the next frame */
    const int64_t audio0 = (int64_t)p->id3_bytes;
    const int64_t bytes = p->kind == KIND_MP3 && p->mp3_ok && p->mp3.xing_bytes
                              ? (int64_t)p->mp3.xing_bytes
                              : p->src.size - audio0;
    double frac = -1;
    if (bytes > 0 && p->total_frames) {
      const double pct = (double)target * 100.0 / (double)p->total_frames;
      if (p->kind == KIND_MP3 && p->mp3.has_toc) {
        const int i = pct < 99 ? (int)pct : 99;
        const double a = p->mp3.toc[i], b = i < 99 ? p->mp3.toc[i + 1] : 256.0;
        frac = (a + (b - a) * (pct - i)) / 256.0;
      } else {
        frac = pct / 100.0;
      }
    } else if (bytes > 0 && p->dec_frames >= frate) {
      frac = (double)target * (double)p->dec_bytes / (double)p->dec_frames / (double)bytes;
    } else if (bytes > 0 && p->kind == KIND_MP3 && p->mp3_ok && p->mp3.kbps) {
      frac = (double)target / (double)frate * p->mp3.kbps * 125.0 / (double)bytes;
    }
    if (frac < 0) {
      ESP_LOGW(TAG, "seek to %.1f s: the %s file's length is not known yet", to_s, kind_name(p));
      return;
    }
    if (frac > 0.999) frac = 0.999;
    pos = audio0 + (int64_t)(frac * (double)bytes);
  }
  pipe_park(p); /* the decoder task lets go of the input */
  const esp_err_t err = p->src.seek(&p->src, pos);
  if (err != ESP_OK) {
    ESP_LOGW(TAG, "seek to %.1f s: %s", to_s,
             err == ESP_ERR_NOT_SUPPORTED ? "the server does not seek (no HTTP Range)"
                                          : esp_err_to_name(err));
    pipe_resume(p);
    return;
  }
  p->in_done = false;
  /* the speakers and the relay drop what is not played yet */
  p->wlen = 0;
  sound_engine_pause();
  sound_engine_set_immediate_flush(p->seq, p->rtp);
  p->buf_len = p->buf_pos = 0;
  p->eof = false;
  p->dec_done = false;
  p->force_eos = false;
  p->eos_empty = p->eos_calls = 0;
  p->eos_frames = 0;
  p->dpcm_pending = 0;
  p->fill = 0;
  p->buf_abs = pos;
  if (p->kind == KIND_M4A) m4a_iter_seek(&p->m4a, &p->m4a_it, m4a_sample);
  if (p->kind != KIND_WAV &&
      !(p->kind == KIND_FLAC ? flac_restart(p) : decoder_open(p))) {
    st_set(P_FAILED, "No %s decoder after the seek", kind_name(p));
    atomic_store(&s_stop, true);
    pipe_resume(p);
    return;
  }
  if ((p->kind == KIND_MP3 || p->kind == KIND_AAC) && pos == (int64_t)p->id3_bytes)
    skip = p->trim_start; /* from the very start: the delay again */
  p->frames_read = at;
  p->skip_frames = skip;
  p->out_left = !p->trim_total ? UINT64_MAX : target < p->trim_total ? p->trim_total - target : 0;
  p->rtp0 = p->rtp - (uint32_t)(target / fac);
  decim_reset(&p->hr);
  p->burst_rtp = p->rtp;
  p->playing = false;
  p->paused = false;
  p->finishing = false;
  p->need_anchor = true;
  /* the CRC of 10 s from here: an exact seek gives the CRC the Mac finds
   * for that place in the file */
  p->crc = 0;
  p->crc_frames = 0;
  p->crc_logged = false;
  p->crc_from_s = (double)target / (double)frate;
  taskENTER_CRITICAL(&s_mux);
  s_st.pcm_crc10 = 0;
  taskEXIT_CRITICAL(&s_mux);
  ESP_LOGI(TAG, "%s %.1f s: byte %lld, in %lld ms", why ? why : "seek to", (double)target / (double)frate,
           (long long)pos, (long long)((esp_timer_get_time() - t0) / 1000));
  st_set(P_PLAYING, NULL);
  pipe_resume(p);
}

/* ---- the queue and gapless ---- */

static int queue_len(void) {
  xSemaphoreTake(s_qlock, portMAX_DELAY);
  const int n = s_queue_n;
  xSemaphoreGive(s_qlock);
  return n;
}

static bool queue_url(int k, char *out, size_t len) {
  xSemaphoreTake(s_qlock, portMAX_DELAY);
  const bool ok = k >= 0 && k < s_queue_n;
  if (ok) strlcpy(out, s_queue[k], len);
  xSemaphoreGive(s_qlock);
  return ok;
}

/* What the speakers play now, for the status. */
static void publish_track(const track_info_t *ti);
/* ---- tags and the cover ---- */

/* Metadata can finish after the user switches tracks or pulls the drive. */
static bool metadata_interrupted(void *arg) {
  const metadata_job_t *job = arg;
  taskENTER_CRITICAL(&s_mux);
  const bool current = s_st.track_id == job->id;
  taskEXIT_CRITICAL(&s_mux);
#if CONFIG_STREAMER_USB_PLAYER_USB
  if (job->track.media_id && strm_usb_media_id() != job->track.media_id) return true;
#endif
  return !current || atomic_load(&s_stop);
}

static void set_status_tags(const player_tags_t *t) {
  strlcpy(s_st.title, t->title, sizeof(s_st.title));
  strlcpy(s_st.artist, t->artist, sizeof(s_st.artist));
  strlcpy(s_st.album, t->album, sizeof(s_st.album));
  strlcpy(s_st.track, t->track, sizeof(s_st.track));
  strlcpy(s_st.year, t->year, sizeof(s_st.year));
}

#if CONFIG_STREAMER_USB_PLAYER_USB
static void folder_cover(const char *path, cover_ref_t *cover) {
  static const char *const names[] = {"cover.jpg", "folder.jpg", "Cover.jpg", "Folder.jpg",
                                      "front.jpg", "Front.jpg", "cover.png", "folder.png"};
  const char *slash = strrchr(path, '/');
  if (!slash) return;
  const int dir_len = (int)(slash - path + 1);
  char candidate[PL_URL_MAX + 8];
  for (size_t i = 0; i < sizeof(names) / sizeof(names[0]); ++i) {
    if (snprintf(candidate, sizeof(candidate), "%.*s%s", dir_len, path, names[i]) >=
        (int)sizeof(candidate)) continue;
    struct stat st;
    if (stat(candidate, &st) != 0 || !S_ISREG(st.st_mode) ||
        st.st_size <= 0 || st.st_size > (off_t)PL_COVER_MAX) continue;
    /* "usb:" and STRM_USB_MOUNT occupy the same four characters. */
    if (snprintf(cover->url, sizeof(cover->url), "usb:%s", candidate + strlen(STRM_USB_MOUNT)) >=
        (int)sizeof(cover->url)) return;
    cover->offset = 0;
    cover->length = (uint32_t)st.st_size;
    cover->modified = st.st_mtime;
    strlcpy(cover->mime, strstr(names[i], ".png") ? "image/png" : "image/jpeg",
            sizeof(cover->mime));
    return;
  }
}
#endif

static void resolve_metadata(metadata_job_t *job, player_tags_t *tags, cover_ref_t *cover) {
  const track_info_t *track = &job->track;
  const char *path = NULL;
#if CONFIG_STREAMER_USB_PLAYER_USB
  char filename[PL_URL_MAX + 8];
  if (track->media_id) {
    if (!strm_usb_acquire_media(track->media_id)) return;
    snprintf(filename, sizeof(filename), "%s%s", STRM_USB_MOUNT, track->url + 4);
    path = filename;
  }
#endif

  if (track->id3_bytes || track->flac_start) {
    player_source_t src;
    if (player_source_metadata_open(&src, track->url, path, track->source_size) == ESP_OK) {
      src.interrupted = metadata_interrupted;
      src.interrupted_arg = job;
      if (track->id3_bytes) tags_read_id3(&src, track->id3_bytes, tags);
      if (track->flac_start) tags_read_flac(&src, track->id3_bytes, track->flac_start, tags);
      src.close(&src);
    }
  }
  const player_tags_t *m = &track->container_tags;
  if (!tags->title[0]) strlcpy(tags->title, m->title, sizeof(tags->title));
  if (!tags->artist[0]) strlcpy(tags->artist, m->artist, sizeof(tags->artist));
  if (!tags->album[0]) strlcpy(tags->album, m->album, sizeof(tags->album));
  if (!tags->track[0]) strlcpy(tags->track, m->track, sizeof(tags->track));
  if (!tags->year[0]) strlcpy(tags->year, m->year, sizeof(tags->year));
#if CONFIG_STREAMER_USB_PLAYER_USB
  if (path && !metadata_interrupted(job)) folder_cover(path, cover);
#endif
  const player_tags_t *image = tags->cover_len ? tags : m;
  if (!cover->length && image->cover_len && image->cover_len <= PL_COVER_MAX) {
    strlcpy(cover->url, track->url, sizeof(cover->url));
    strlcpy(cover->mime, image->cover_mime, sizeof(cover->mime));
    cover->offset = image->cover_off;
    cover->length = image->cover_len;
#if CONFIG_STREAMER_USB_PLAYER_USB
    struct stat st;
    if (path && !metadata_interrupted(job) && stat(path, &st) == 0)
      cover->modified = st.st_mtime;
#endif
  }
#if CONFIG_STREAMER_USB_PLAYER_USB
  if (path) {
    cover->media_id = track->media_id;
#if CONFIG_IDF_TARGET_ESP32P4
    if (cover->length && (!strcasecmp(cover->mime, "image/jpeg") ||
                          !strcasecmp(cover->mime, "image/jpg")) && !metadata_interrupted(job)) {
      snprintf(filename, sizeof(filename), "%s%.*s", STRM_USB_MOUNT, PL_URL_MAX - 5, cover->url + 4);
      strm_cover_thumb_prepare(filename, cover->offset, cover->length,
                             metadata_interrupted, job, &cover->thumb);
    }
#endif
    strm_usb_release_media();
  }
#endif
}

/* Adjacent tracks from a mounted album often point to the same file. */
static uint32_t cover_id(const cover_ref_t *cover) {
  if (!cover->length) return 0;
  if (cover->media_id && s_last_usb_cover.id && cover->media_id == s_last_usb_cover.media_id &&
      cover->offset == s_last_usb_cover.offset && cover->length == s_last_usb_cover.length &&
      cover->modified == s_last_usb_cover.modified &&
      cover->thumb.length == s_last_usb_cover.thumb.length &&
      (!cover->thumb.length || !memcmp(cover->thumb.key, s_last_usb_cover.thumb.key, sizeof(cover->thumb.key))) &&
      !strcmp(cover->url, s_last_usb_cover.url))
    return s_last_usb_cover.id;
  if (++s_cover_id == 0) ++s_cover_id;
  if (cover->media_id) {
    s_last_usb_cover = *cover;
    s_last_usb_cover.id = s_cover_id;
  }
  return s_cover_id;
}

static void metadata_task(void *arg) {
  (void)arg;
  for (;;) {
    metadata_job_t job;
    if (xQueueReceive(s_metadata_jobs, &job, portMAX_DELAY) != pdTRUE) continue;
    if (metadata_interrupted(&job)) continue;
    const int64_t start = esp_timer_get_time();
    player_tags_t tags = {0};
    cover_ref_t cover = {0};
    resolve_metadata(&job, &tags, &cover);
    if (metadata_interrupted(&job)) continue;

    taskENTER_CRITICAL(&s_mux);
    if (s_st.track_id == job.id && !atomic_load(&s_stop)) {
      cover.id = cover_id(&cover);
      set_status_tags(&tags);
      s_st.cover = cover;
      s_st.metadata_pending = false;
    }
    taskEXIT_CRITICAL(&s_mux);
    ESP_LOGI(TAG, "PLAYER metadata track %d: %lld ms, cover %u B",
             job.track.ix + 1, (long long)((esp_timer_get_time() - start) / 1000), (unsigned)cover.length);
  }
}

static bool cover_sink(void *ctx, const uint8_t *b, size_t n) {
  return httpd_resp_send_chunk((httpd_req_t *)ctx, (const char *)b, (ssize_t)n) == ESP_OK;
}

#if CONFIG_STREAMER_USB_PLAYER_USB
static esp_err_t folder_cover_get(httpd_req_t *req);
#endif

static esp_err_t cover_handler(httpd_req_t *req) {
#if CONFIG_STREAMER_USB_PLAYER_USB
  if (httpd_req_get_url_query_len(req) > 0) { /* ?folder=/Artist/Album */
    char fq[16];
    char *q = heap_caps_malloc(PL_QUERY_MAX, MALLOC_CAP_SPIRAM);
    const bool folder = q && httpd_req_get_url_query_str(req, q, PL_QUERY_MAX) == ESP_OK &&
                        httpd_query_key_value(q, "folder", fq, sizeof(fq)) != ESP_ERR_NOT_FOUND;
    free(q);
    if (folder) return folder_cover_get(req);
  }
#endif
  char query[48], requested[16], current[16];
  taskENTER_CRITICAL(&s_mux);
  const cover_ref_t cover = s_st.cover;
  taskEXIT_CRITICAL(&s_mux);
  snprintf(current, sizeof(current), "%" PRIu32, cover.id);
  if (!cover.length || httpd_req_get_url_query_str(req, query, sizeof(query)) != ESP_OK ||
      httpd_query_key_value(query, "id", requested, sizeof(requested)) != ESP_OK ||
      strcmp(requested, current) != 0) {
    httpd_resp_set_hdr(req, "Cache-Control", "no-store");
    return httpd_resp_send_404(req);
  }
  if (strncmp(cover.url, "http://", 7) == 0) {
    httpd_resp_set_type(req, cover.mime);
    httpd_resp_set_hdr(req, "Cache-Control", "max-age=86400, immutable");
    if (player_http_span(cover.url, cover.offset, cover.length, cover_sink, req) != ESP_OK)
      return ESP_FAIL;
    return httpd_resp_send_chunk(req, NULL, 0);
  }
#if CONFIG_STREAMER_USB_PLAYER_USB
  if (!strm_usb_acquire_media(cover.media_id)) return httpd_resp_send_404(req);
  int fd = -1;
  uint32_t length = cover.length;
  int64_t offset = cover.offset;
  const char *mime = cover.mime;
  const char *cache_control = "max-age=86400, immutable";
#if CONFIG_IDF_TARGET_ESP32P4
  char original[4];
  const bool want_original = httpd_query_key_value(query, "original", original, sizeof(original)) == ESP_OK &&
                             strcmp(original, "1") == 0;
  if (cover.thumb.length && !want_original) {
    fd = strm_cover_thumb_open(&cover.thumb);
    if (fd >= 0) {
      length = cover.thumb.length;
      offset = sizeof(strm_cover_thumb_t);
      mime = "image/jpeg";
    } else {
      cache_control = "no-store";
    }
  }
#endif
  if (fd < 0) {
    char path[PL_URL_MAX + 8];
    snprintf(path, sizeof(path), "%s%.*s", STRM_USB_MOUNT, PL_URL_MAX - 5, cover.url + 4);
    struct stat st;
    /* FatFs fstat() has no modification time. Use the path for validation. */
    const bool matches = stat(path, &st) == 0 && st.st_mtime == cover.modified &&
                         offset >= 0 && offset <= st.st_size && length <= st.st_size - offset;
    if (matches) fd = open(path, O_RDONLY);
    if (fd < 0 || lseek(fd, (off_t)offset, SEEK_SET) != (off_t)offset) {
      if (fd >= 0) close(fd);
      strm_usb_release_media();
      httpd_resp_set_hdr(req, "Cache-Control", "no-store");
      return httpd_resp_send_404(req);
    }
  }
  /* FAT reads aligned sectors directly. */
  enum { COVER_CHUNK = 32768, COVER_SECTOR = 512 };
  uint8_t *buf = heap_caps_malloc(COVER_CHUNK, MALLOC_CAP_SPIRAM);
  if (!buf) {
    close(fd);
    strm_usb_release_media();
    return httpd_resp_send_500(req);
  }
  httpd_resp_set_type(req, mime);
  httpd_resp_set_hdr(req, "Cache-Control", cache_control);
  uint32_t done = 0;
  while (done < length && strm_usb_media_id() == cover.media_id) {
    size_t want = length - done < (uint32_t)COVER_CHUNK ? length - done : (size_t)COVER_CHUNK;
    const uint32_t mis = (uint32_t)((offset + done) % COVER_SECTOR);
    if (mis && want > COVER_SECTOR - mis) want = COVER_SECTOR - mis;
    const ssize_t n = read(fd, buf, want);
    if (n <= 0 || !cover_sink(req, buf, (size_t)n)) break;
    done += (uint32_t)n;
  }
  free(buf);
  close(fd);
  strm_usb_release_media();
  if (done != length) return ESP_FAIL;
  return httpd_resp_send_chunk(req, NULL, 0);
#else
  return httpd_resp_send_404(req);
#endif
}

/* What the speakers play now, for the status. */
static void publish_track(const track_info_t *ti) {
  taskENTER_CRITICAL(&s_mux);
  strlcpy(s_st.url, ti->url, sizeof(s_st.url));
  strlcpy(s_st.format, ti->format, sizeof(s_st.format));
  s_st.rate = ti->rate;
  s_st.bits = ti->bits;
  s_st.channels = ti->channels;
  s_st.layout = ti->layout;
  s_st.duration_s = ti->duration_s;
  strlcpy(s_st.warning, ti->warning, sizeof(s_st.warning));
  set_status_tags(&ti->container_tags);
  s_st.cover = (cover_ref_t){0};
  s_st.duration_estimated = false;
  s_st.index = ti->ix;
  if (++s_track_id == 0) ++s_track_id;
  const uint32_t id = s_track_id;
  const bool pending = s_metadata_jobs && (ti->id3_bytes || ti->flac_start ||
                                           ti->container_tags.cover_len || ti->media_id);
  s_st.track_id = id;
  s_st.metadata_pending = pending;
  taskEXIT_CRITICAL(&s_mux);

  if (pending) {
    const metadata_job_t job = {.track = *ti, .id = id};
    xQueueOverwrite(s_metadata_jobs, &job);
  }
}

/* Lets go of the input: its file and decoder. The buffers stay. */
static void track_close(player_t *p) {
  if (p->src.close) p->src.close(&p->src);
  memset(&p->src, 0, sizeof(p->src));
  if (p->dec) esp_audio_simple_dec_close(p->dec);
  p->dec = NULL;
  if (p->adec) esp_audio_dec_close(p->adec);
  p->adec = NULL;
  m4a_close(&p->m4a);
  memset(&p->m4a, 0, sizeof(p->m4a));
  memset(&p->m4a_it, 0, sizeof(p->m4a_it));
  free(p->afr);
  p->afr = NULL;
  free(p->seekpts);
  p->seekpts = NULL;
  p->n_seekpts = 0;
  p->kind = KIND_WAV;
  memset(&p->wav, 0, sizeof(p->wav));
  p->total_frames = 0;
  p->m4a_codec[0] = '\0';
  p->m4a_duration_s = 0;
  p->m4a_warned = false;
  memset(&p->mp3, 0, sizeof(p->mp3));
  p->mp3_ok = false;
  p->dpcm_pending = 0;
  p->dec_done = false;
  p->force_eos = false;
  p->eos_empty = p->eos_calls = 0;
  p->eos_frames = 0;
  p->probing = false;
  p->pcm_bytes = p->pcm_shift = 0;
  p->buf_len = p->buf_pos = 0;
  p->buf_abs = 0;
  p->frames_read = 0;
  p->eof = false;
  p->id3_bytes = 0;
  p->flac_scanned = false;
  p->flac_audio_start = 0;
  p->flac_walk_at = 0;
  p->flac_scan = 0;
  memset(&p->flac, 0, sizeof(p->flac));
  p->skip_frames = 0;
  p->dec_bytes = p->dec_frames = 0;
  p->out_left = UINT64_MAX;
  p->trim_start = p->trim_total = 0;
  p->track_frames = 0;
  p->src_usb = false;
  p->in_done = true; /* nothing to read: the decoder task waits */
}

/* Opens queue track *k, or the first after it that opens. */
/* ---- Room EQ's test: its sweep as a 16-bit stereo WAV, made as it is read ----
 * The same sweep on L and R: the stereo route then plays it on the fronts
 * (L, R, a Mono mix) and the subwoofer (0.5 (L + R)), as music. */
#define PL_TEST_BLOCK 1024U

typedef struct {
  uint32_t frames;           /* in the WAV */
  uint32_t pre, period, len; /* frames: before the first sweep, sweep to sweep, a sweep */
  uint8_t repeats;
  uint64_t pos;              /* byte read next */
  float *blk;                /* PL_TEST_BLOCK samples */
  uint8_t *bytes;            /* PL_TEST_BLOCK frames */
} test_src_t;

static void put_le(uint8_t *b, uint32_t v, int n) {
  for (int i = 0; i < n; ++i) b[i] = (uint8_t)(v >> (8 * i));
}

static void test_header(uint8_t h[44], uint32_t frames) {
  const uint32_t data = frames * 4U;
  memcpy(h, "RIFF", 4);
  put_le(h + 4, 36U + data, 4);
  memcpy(h + 8, "WAVEfmt ", 8);
  put_le(h + 16, 16U, 4);
  put_le(h + 20, 1U, 2); /* PCM */
  put_le(h + 22, 2U, 2);
  put_le(h + 24, PL_TEST_RATE, 4);
  put_le(h + 28, PL_TEST_RATE * 4U, 4);
  put_le(h + 32, 4U, 2);
  put_le(h + 34, 16U, 2);
  memcpy(h + 36, "data", 4);
  put_le(h + 40, data, 4);
}

/* k samples from frame f0: silence, or a stretch of one sweep. */
static void test_fill(test_src_t *t, uint32_t f0, uint32_t k) {
  for (uint32_t i = 0; i < k;) {
    const uint32_t f = f0 + i;
    uint32_t run = k - i;
    bool sweep = false;
    uint32_t w = 0;
    if (f < t->pre) {
      if (run > t->pre - f) run = t->pre - f;
    } else {
      const uint32_t r = f - t->pre, ix = r / t->period;
      w = r % t->period;
      if (ix < t->repeats && w < t->len) {
        sweep = true;
        if (run > t->len - w) run = t->len - w;
      } else if (ix < t->repeats && run > t->period - w) {
        run = t->period - w;
      }
    }
    if (sweep) {
      cal_sweep_fill_def(&s_test.def, w, PL_TEST_RATE, s_test.gain, t->blk + i, run, 1);
    } else {
      memset(t->blk + i, 0, run * sizeof(float));
    }
    i += run;
  }
}

static int test_read(player_source_t *s, uint8_t *buf, size_t len) {
  test_src_t *t = s->ctx;
  const uint64_t total = 44U + (uint64_t)t->frames * 4U;
  size_t n = 0;
  while (n < len && t->pos < total) {
    if (t->pos < 44U) {
      uint8_t h[44];
      test_header(h, t->frames);
      size_t m = 44U - (size_t)t->pos;
      if (m > len - n) m = len - n;
      memcpy(buf + n, h + t->pos, m);
      n += m;
      t->pos += m;
      continue;
    }
    const uint64_t b = t->pos - 44U;
    const uint32_t f0 = (uint32_t)(b / 4U), off = (uint32_t)(b % 4U);
    uint32_t k = t->frames - f0;
    if (k > PL_TEST_BLOCK) k = PL_TEST_BLOCK;
    test_fill(t, f0, k);
    for (uint32_t i = 0; i < k; ++i) {
      const float v = t->blk[i] * 32767.0f;
      const int16_t q = (int16_t)lrintf(v > 32767.0f ? 32767.0f : v < -32768.0f ? -32768.0f : v);
      put_le(t->bytes + 4U * i, (uint16_t)q, 2);
      put_le(t->bytes + 4U * i + 2U, (uint16_t)q, 2);
    }
    size_t m = 4U * k - off;
    if (m > len - n) m = len - n;
    memcpy(buf + n, t->bytes + off, m);
    n += m;
    t->pos += m;
  }
  return (int)n;
}

static void test_close(player_source_t *s) {
  test_src_t *t = s->ctx;
  if (t) {
    free(t->blk);
    free(t->bytes);
    free(t);
  }
  s->ctx = NULL;
}

static esp_err_t test_source_open(player_source_t *s) {
  memset(s, 0, sizeof(*s));
  test_src_t *t = heap_caps_calloc(1, sizeof(*t), MALLOC_CAP_SPIRAM);
  if (!t) return ESP_ERR_NO_MEM;
  t->blk = heap_caps_malloc(PL_TEST_BLOCK * sizeof(float), MALLOC_CAP_SPIRAM);
  t->bytes = heap_caps_malloc(PL_TEST_BLOCK * 4U, MALLOC_CAP_SPIRAM);
  s->ctx = t;
  s->close = test_close;
  if (!t->blk || !t->bytes) {
    test_close(s);
    return ESP_ERR_NO_MEM;
  }
  t->pre = (uint32_t)lround(s_test.pre_s * PL_TEST_RATE);
  t->period = (uint32_t)lround(s_test.def.period_s * PL_TEST_RATE);
  t->len = (uint32_t)ceil(s_test.def.length_s * PL_TEST_RATE);
  t->repeats = s_test.repeats;
  t->frames = t->pre + t->period * t->repeats + (uint32_t)lround(s_test.tail_s * PL_TEST_RATE);
  s->read = test_read;
  s->size = 44 + (int64_t)t->frames * 4;
  return ESP_OK;
}

static bool open_track(player_t *p, int *k) {
  for (; *k < queue_len() && !atomic_load(&s_stop); ++*k) {
    char url[PL_URL_MAX];
    if (!queue_url(*k, url, sizeof(url))) break;
    st_set(P_STARTING, "Opening %s", url);
    esp_err_t serr;
    uint32_t media_id = 0;
    if (strcmp(url, PL_TEST_URL) == 0) {
      serr = atomic_load(&s_test_on) ? test_source_open(&p->src) : ESP_ERR_INVALID_STATE;
    } else
#if CONFIG_STREAMER_USB_PLAYER_USB
    if (strncmp(url, "usb:", 4) == 0) {
      char path[PL_URL_MAX + 8];
      snprintf(path, sizeof(path), "%s%s", STRM_USB_MOUNT, url + 4);
      media_id = strm_usb_media_id();
      serr = media_id ? player_source_file_open(&p->src, path) : ESP_ERR_INVALID_STATE;
      p->src_usb = serr == ESP_OK;
      if (serr != ESP_OK)
        st_set(P_FAILED, "%s", strm_usb_ready() ? "The file is not on the USB drive" : "No USB drive");
    } else
#endif
    serr = player_source_http_open(&p->src, url);
    if (serr == ESP_OK) {
      p->src.interrupted = src_interrupted;
      p->src.interrupted_arg = p;
    }
    if (serr == ESP_OK && open_input(p)) {
      p->in_ix = *k;
      atomic_store(&s_in_ix, *k);
      p->ti.ix = *k;
      p->in_done = false;
      strlcpy(p->ti.url, url, sizeof(p->ti.url));
      p->ti.container_tags = p->kind == KIND_M4A ? p->m4a.tags : (player_tags_t){0};
      p->ti.id3_bytes = (int64_t)p->id3_bytes;
      p->ti.flac_start = p->kind == KIND_FLAC ? p->flac_audio_start : 0;
      p->ti.source_size = p->src.size;
      p->ti.media_id = media_id;
      p->t_input_us = esp_timer_get_time();
      ESP_LOGI(TAG, "track %d of %d: %s", *k + 1, queue_len(), url);
      return true;
    }
    if (atomic_load(&s_stop)) { /* stopped while it opened (its reads gave up): not the file's fault */
      st_set(P_STOPPING, "Stopping");
      track_close(p);
      break;
    }
    if (s_st.state != P_FAILED) st_set(P_FAILED, "The file is not reachable");
    ESP_LOGW(TAG, "track %d (%s) does not play: %s", *k + 1, url, s_st.message);
    track_close(p);
  }
  return false;
}

/* The speakers can go on with the new input in the same stream. */
static bool same_stream(const player_t *p) {
  const int out_rate = p->hr.factor > 1 ? p->hr.out_rate : p->wav.rate;
  return p->session && out_rate == p->sess_rate && p->pcm_bits == p->sess_bits &&
         p->wav.layout == p->sess_layout && p->wav.present == p->sess_present;
}

/* A stream for the input's format: the same one, or a new session (the
 * rate, the depth or the channels change). */
static bool stream_for_input(player_t *p) {
  if (same_stream(p)) return true;
  if (p->session) ESP_LOGI(TAG, "new format: a new stream to the speakers");
  session_close(p);
  memset(p->lane, 0, sizeof(p->lane));
  return session_open(p);
}

/* To queue track k (next, previous, a jump) at pos_s: the speakers drop
 * what they hold, as on a seek. */
static bool goto_track(player_t *p, int k, double pos_s) {
  p->t_start_us = esp_timer_get_time();
  pipe_park(p); /* stays parked when it fails: the player stops */
  if (p->session) {
    p->wlen = 0;
    sound_engine_pause();
    sound_engine_set_immediate_flush(p->seq, p->rtp);
  }
  p->fill = 0;
  p->n_bnd = 0;
  p->paused = p->finishing = p->playing = false;
  p->need_anchor = true;
  decim_reset(&p->hr);
  track_close(p);
  if (!open_track(p, &k)) return false;
  if (!stream_for_input(p)) return false;
  p->t_session_us = esp_timer_get_time();
  p->burst_rtp = p->rtp;
  p->rtp0 = p->rtp;
  p->play_ix = k;
  publish_track(&p->ti);
  p->crc = 0;
  p->crc_frames = 0;
  p->crc_logged = false;
  p->crc_from_s = 0;
  if (pos_s > 0) do_seek(p, pos_s, "track start at");
  st_set(P_PLAYING, NULL);
  pipe_resume(p);
  return true;
}

/* At the end of the input: the next track. Same format: its PCM goes on in
 * the frame being filled (gapless), and the status follows when the
 * speakers get there. Another format: the speakers play out what they
 * hold, then a new stream. False when the queue is done. */
static bool next_input(player_t *p) {
  int k = p->in_ix + 1;
  if (k >= queue_len()) return false;
  track_close(p);
  if (!open_track(p, &k)) return false;
  st_set(P_PLAYING, NULL); /* the speakers still play the track before */
  if (same_stream(p)) {
    if (p->n_bnd == PL_BOUNDARIES) { /* tracks shorter than the lead: drop the oldest */
      memmove(&p->bnd[0], &p->bnd[1], sizeof(p->bnd[0]) * (PL_BOUNDARIES - 1));
      p->n_bnd--;
    }
    p->bnd[p->n_bnd].rtp = p->rtp + p->fill;
    p->bnd[p->n_bnd].ti = p->ti;
    p->n_bnd++;
    ESP_LOGI(TAG, "gapless on into track %d", k + 1);
    return true;
  }
  /* the end of the last frame, then the speakers play out */
  if (p->fill) {
    for (int c = 0; c < 8; ++c) memset(&p->pcm[c][p->fill], 0, sizeof(int32_t) * (PL_FRAME - p->fill));
    p->fill = 0;
    if (!send_frame(p)) return false;
  }
  if (!flush_wbuf(p)) return false;
  st_set(P_FINISHING, "The speakers play out the track before a new format");
  while (!atomic_load(&s_stop) && (p->paused || (p->playing && lead_ns(p) > -200000000LL))) {
    if (atomic_load(&s_goto) != PL_GOTO_NONE || atomic_load(&s_seek_ms) >= 0)
      return controls(p); /* next, previous or a seek: for the track still heard */
    const int pr = atomic_exchange(&s_pause_req, 0);
    if (pr == 1) do_pause(p);
    else if (pr == 2) do_resume(p);
    status_update(p);
    vTaskDelay(pdMS_TO_TICKS(100));
  }
  p->n_bnd = 0;
  p->playing = false;
  if (!stream_for_input(p)) return false;
  p->rtp0 = p->rtp;
  p->burst_rtp = p->rtp;
  p->play_ix = k;
  publish_track(&p->ti);
  return true;
}

/* The speakers got to the next track: the status follows. */
static void boundaries(player_t *p) {
  while (p->n_bnd && p->playing && (int32_t)(play_rtp(p) - p->bnd[0].rtp) >= 0) {
    p->rtp0 = p->bnd[0].rtp;
    p->play_ix = p->bnd[0].ti.ix;
    publish_track(&p->bnd[0].ti);
    ESP_LOGI(TAG, "the speakers play track %d now", p->play_ix + 1);
    memmove(&p->bnd[0], &p->bnd[1], sizeof(p->bnd[0]) * (PL_BOUNDARIES - 1));
    p->n_bnd--;
  }
}

/* Requests from the web (pause, resume, seek, next, previous) and a
 * re-seek after a lane was added. */
static bool controls(player_t *p) {
  const int pr = atomic_exchange(&s_pause_req, 0);
  if (pr == 1) do_pause(p);
  else if (pr == 2) do_resume(p);
  const int g = atomic_exchange(&s_goto, PL_GOTO_NONE);
  if (g != PL_GOTO_NONE) {
    int k = g;
    if (g == PL_GOTO_NEXT) k = p->play_ix + 1;
    else if (g == PL_GOTO_PREV) k = play_pos_s(p) > 3.0 ? p->play_ix : p->play_ix - 1;
    if (k < 0) k = 0;
    if (k >= queue_len()) {
      ESP_LOGI(TAG, "next: the queue is done");
      return false;
    }
    ESP_LOGI(TAG, "to track %d", k + 1);
    if (!goto_track(p, k, 0)) return false;
  }
  const long long ms = atomic_exchange(&s_seek_ms, -1LL);
  if (ms >= 0) do_seek(p, (double)ms / 1000.0, NULL);
  if (p->reseek_at_us && esp_timer_get_time() >= p->reseek_at_us) {
    p->reseek_at_us = 0;
    if (p->playing && !p->paused && !p->finishing)
      do_seek(p, play_pos_s(p), "a speaker has a new role or lane: again from");
  }
  return true;
}

static void status_update(player_t *p) {
  boundaries(p);
  const int lm = (int)(lead_ns(p) / 1000000LL);
  taskENTER_CRITICAL(&s_mux);
  s_st.lead_ms = lm;
  s_st.position_s = play_pos_s(p); /* what the speakers play now */
  for (int k = 0; k < PL_LANES; ++k) s_st.lane_bytes[k] = p->lane[k].bytes;
  if ((p->kind == KIND_MP3 || p->kind == KIND_AAC) && !p->total_frames && p->src.size > 0 &&
      p->play_ix == p->in_ix && p->dec_bytes &&
      p->dec_frames >= (uint64_t)p->wav.rate * 2U) {
    /* bytes per second so far (exact for constant bit rate) */
    const double audio = (double)p->src.size - (double)p->id3_bytes;
    s_st.duration_s = audio * (double)p->dec_frames / (double)p->dec_bytes / p->wav.rate;
    s_st.duration_estimated = true;
  }
  taskEXIT_CRITICAL(&s_mux);
  const int64_t now_us = esp_timer_get_time();
  if (now_us - p->log_us >= PL_STATUS_LOG_MS * 1000LL) {
    p->log_us = now_us;
    taskENTER_CRITICAL(&s_mux);
    s_st.perf_speed = (double)p->frames_sent * PL_FRAME / p->rate / (PL_STATUS_LOG_MS / 1000.0);
    s_st.perf_read_ms = (int)(p->t_read_us / 1000);
    s_st.perf_enc_ms = (int)(p->t_enc_us / 1000);
    s_st.perf_send_ms = (int)(p->t_send_us / 1000);
    s_st.perf_read_kib = (int)(p->read_bytes / 1024U);
    s_st.perf_dec_ms = (int)(p->t_dec_us / 1000);
    taskEXIT_CRITICAL(&s_mux);
    ESP_LOGI(TAG, "PLAYER %s seq %" PRIu32 " lead %d ms, %.1f s of %.1f s | %u frames "
             "(%.2fx real time) | read %lld ms (%llu KiB), decode %lld ms, hi-res %lld ms, encode %lld ms, "
             "send %lld ms | queue full %lld ms, empty %lld ms",
             state_name(s_st.state), p->seq, lm, s_st.position_s, s_st.duration_s,
             (unsigned)p->frames_sent,
             (double)p->frames_sent * PL_FRAME / p->rate / (PL_STATUS_LOG_MS / 1000.0),
             (long long)(p->t_read_us / 1000), (unsigned long long)(p->read_bytes / 1024U),
             (long long)(p->t_dec_us / 1000), (long long)(p->t_hr_us / 1000),
             (long long)(p->t_enc_us / 1000), (long long)(p->t_send_us / 1000),
             (long long)(p->t_put_wait_us / 1000), (long long)(p->t_get_wait_us / 1000));
    p->t_read_us = p->t_enc_us = p->t_send_us = p->t_dec_us = p->t_hr_us = 0;
    p->t_put_wait_us = p->t_get_wait_us = 0;
    p->read_bytes = 0;
    p->frames_sent = 0;
  }
}

static void player_run(int start) {
  const int64_t start_us = esp_timer_get_time();
  const uint64_t clock_id = player_clock_id();
  if (!clock_id) {
    st_set(P_FAILED, "The Streamer clock identity is unavailable");
    return;
  }
  if (strm_radio_active()) strm_radio_stop(); /* one local sender at a time */
#if CONFIG_STREAMER_USB_AUDIO
  strm_uac_src_stop();
#endif
  /* Room EQ's test: Calibrate closed AirPlay and opens it when it ends. */
  const bool test = atomic_load(&s_test_on);
  if (!airplay_release()) {
    if (!atomic_load(&s_stop)) st_set(P_FAILED, "The AirPlay sender did not let go; try again");
    if (!test) airplay_listen();
    return;
  }
  take_speakers(clock_id);
  const bool listening = test || airplay_listen();

  player_t *p = heap_caps_calloc(1, sizeof(player_t), MALLOC_CAP_SPIRAM);
  if (!p) {
    st_set(P_FAILED, "Out of memory");
    goto out_nop;
  }
  p->sock = -1;
  p->buf = heap_caps_malloc(PL_HEADER_MAX + 16U, MALLOC_CAP_SPIRAM);
  p->buf_cap = PL_HEADER_MAX;
  p->out = heap_caps_malloc(PL_OUT, MALLOC_CAP_SPIRAM);
  p->pkt = NULL;
  p->wbuf = heap_caps_malloc(PL_WBUF, MALLOC_CAP_SPIRAM);
  if (!p->buf || !p->out || !p->wbuf) {
    st_set(P_FAILED, "Out of memory");
    goto out;
  }
  p->out_left = UINT64_MAX;
  p->t_start_us = start_us;
  {
    int k = start;
    if (!open_track(p, &k)) goto out;
    if (!session_open(p)) goto out;
    p->t_session_us = esp_timer_get_time();
    p->play_ix = k;
    publish_track(&p->ti);
    if (!worker_start(p)) {
      ESP_LOGE(TAG, "decoder task: %u KiB PSRAM free (largest block %u KiB)",
               (unsigned)(heap_caps_get_free_size(MALLOC_CAP_SPIRAM) / 1024U),
               (unsigned)(heap_caps_get_largest_free_block(MALLOC_CAP_SPIRAM) / 1024U));
      st_set(P_FAILED, "Out of memory for the decoder task");
      goto out;
    }
  }
  st_set(P_PLAYING, NULL);

  int64_t rest_us = esp_timer_get_time();
  while (!atomic_load(&s_stop)) {
    /* filling the lead goes flat out for seconds: one tick a second for
     * core 1's idle task (the task watchdog) */
    if (esp_timer_get_time() - rest_us > 1000000) {
      vTaskDelay(1);
      rest_us = esp_timer_get_time();
    }
    if (!controls(p)) break;
    if (p->paused) {
      status_update(p);
      vTaskDelay(pdMS_TO_TICKS(50));
      continue;
    }
    if (p->finishing) {
      /* not anchored (the end came while buffering): nothing more to play */
      if (!p->playing || lead_ns(p) <= -200000000LL) break;
      status_update(p);
      vTaskDelay(pdMS_TO_TICKS(100));
      continue;
    }
    if (p->playing && lead_ns(p) > p->max_lead_ns) {
      if (!flush_wbuf(p)) break;
      status_update(p);
      vTaskDelay(pdMS_TO_TICKS(20));
      continue;
    }
    if (p->playing && !p->in_done && lead_ns(p) < PL_MIN_LEAD_NS) {
      if (!flush_wbuf(p)) break;
      sound_engine_pause();
      p->playing = false;
      p->need_anchor = true;
      st_set(P_BUFFERING, "The file comes too slowly: buffering");
    }
    /* what the decoder task made */
    const int64_t tw = esp_timer_get_time();
    const size_t got = xMessageBufferReceive(p->rb, p->r_msg, PL_PIPE_ITEM + sizeof(pcm_rec_t),
                                             pdMS_TO_TICKS(20));
    p->t_get_wait_us += esp_timer_get_time() - tw;
    if (got < sizeof(pcm_rec_t)) {
      status_update(p);
      continue;
    }
    pcm_rec_t h;
    memcpy(&h, p->r_msg, sizeof(h));
    bool ok = true;
    if (h.type == REC_PCM) ok = pcm_in(p, p->r_msg + sizeof(h), h.n, h.bytes, h.shift);
    else if (h.type == REC_SLOTS) ok = slots_in(p, (const int32_t *)(p->r_msg + sizeof(h)), h.n);
    if (!ok || h.type == REC_ERR) break;
    if (h.type == REC_END) {
      pipe_park(p); /* the input is the player's now */
      ESP_LOGI(TAG, "track %d read: %llu frames out (%.3f s), %llu decoded, %llu of %lld bytes "
               "to the decoder", p->in_ix + 1,
               (unsigned long long)p->track_frames, (double)p->track_frames / p->wav.rate,
               (unsigned long long)p->dec_frames, (unsigned long long)p->dec_bytes,
               (long long)p->src.size);
      const bool more = next_input(p); /* the queue goes on */
      pipe_resume(p);
      if (more) continue;
      if (atomic_load(&s_stop) || !p->session) break;
      if (p->fill) { /* the last frame, filled with silence */
        for (int c = 0; c < 8; ++c)
          memset(&p->pcm[c][p->fill], 0, sizeof(int32_t) * (PL_FRAME - p->fill));
        p->fill = 0;
        if (!send_frame(p)) break;
      }
      if (!flush_wbuf(p)) break;
      st_set(P_FINISHING, "End of the file: the speakers play what they hold");
      p->finishing = true; /* a seek or a pause still works */
      continue;
    }
    if (p->playing && s_st.state != P_PLAYING) st_set(P_PLAYING, NULL);
    status_update(p);
  }

out:
  if (p) {
    if (s_st.state != P_FAILED) st_set(P_STOPPING, "Stopping");
    worker_stop(p); /* before the input goes */
    track_close(p);
    decim_free(&p->hr);
    free(p->dpcm);
    session_close(p);
    free(p->buf);
    free(p->out);
    free(p->wbuf);
    free(p);
  }
out_nop:
  atomic_store(&s_owns, false);
  if (!listening) (void)airplay_listen();
}

static void player_task(void *arg) {
  (void)arg;
  int start;
  taskENTER_CRITICAL(&s_mux);
  s_task = xTaskGetCurrentTaskHandle();
  start = s_queue_start;
  taskEXIT_CRITICAL(&s_mux);
  player_run(start);
  taskENTER_CRITICAL(&s_mux);
  if (s_st.state != P_FAILED) {
    s_st.state = P_IDLE;
    s_st.message[0] = '\0';
  }
  s_task = NULL;
  s_st.track_id = 0;
  s_st.metadata_pending = false;
  taskEXIT_CRITICAL(&s_mux);
  atomic_store(&s_test_on, false);
  atomic_store(&s_running, false);
  ESP_LOGI(TAG, "player stopped");
  xSemaphoreGive(s_done);
  vTaskDeleteWithCaps(NULL);
}

/* ---- control ---- */

static bool init_once(void) {
  if (!s_ctl) s_ctl = xSemaphoreCreateMutex();
  if (!s_done) s_done = xSemaphoreCreateBinary();
  if (!s_qlock) s_qlock = xSemaphoreCreateMutex();
  if (!s_queue) s_queue = heap_caps_calloc(PL_QUEUE_MAX, PL_URL_MAX, MALLOC_CAP_SPIRAM);
  if (!s_qmeta) s_qmeta = heap_caps_calloc(PL_QUEUE_MAX, sizeof(*s_qmeta), MALLOC_CAP_SPIRAM);
  return s_ctl && s_done && s_qlock && s_queue && s_qmeta;
}

static void stop_locked(void) {
  if (!atomic_load(&s_running)) return;
  atomic_store(&s_stop, true);
  int waited_ms = 0;
  while (atomic_load(&s_running)) {
    if (xSemaphoreTake(s_done, pdMS_TO_TICKS(500)) == pdTRUE) continue;
    waited_ms += 500;
    if (waited_ms % PL_STOP_WAIT_MS == 0)
      ESP_LOGW(TAG, "still waiting for the player to stop (%d ms)", waited_ms);
  }
  (void)xSemaphoreTake(s_done, 0);
}

void strm_player_stop(void) {
  if (!init_once()) return;
  xSemaphoreTake(s_ctl, portMAX_DELAY);
  stop_locked();
  xSemaphoreGive(s_ctl);
}

static bool url_ok(const char *url) {
  if (!url || strlen(url) >= PL_URL_MAX) return false;
  if (strncmp(url, "http://", 7) == 0) return true;
#if CONFIG_STREAMER_USB_PLAYER_USB
  if (strncmp(url, "usb:/", 5) == 0 && !strstr(url, "/../")) return true;
#endif
  return false;
}

bool strm_player_plays_usb(void) {
  if (!s_qlock || !s_queue) return false;
  bool usb = false;
  xSemaphoreTake(s_qlock, portMAX_DELAY);
  for (int i = 0; i < s_queue_n && !usb; ++i) usb = strncmp(s_queue[i], "usb:", 4) == 0;
  xSemaphoreGive(s_qlock);
  return usb;
}

static esp_err_t start_queue(const char *const *urls, const strm_player_meta_t *meta, int n,
                             int start, bool test);

esp_err_t strm_player_play(const char *url, int volume_db) {
  return strm_player_play_queue(&url, NULL, 1, 0, volume_db);
}

esp_err_t strm_player_play_test(const strm_player_test_t *t) {
  if (!t || t->repeats < 1U || t->def.period_s <= 0.0 || t->def.length_s <= 0.0 ||
      t->def.length_s > t->def.period_s || t->pre_s < 0.0 || t->tail_s < 0.0)
    return ESP_ERR_INVALID_ARG;
  if (!init_once()) return ESP_ERR_NO_MEM;
  taskENTER_CRITICAL(&s_mux);
  s_test = *t;
  s_test_gen = 0;
  s_test_anchor_ns = 0;
  taskEXIT_CRITICAL(&s_mux);
  const char *url = PL_TEST_URL;
  return start_queue(&url, NULL, 1, 0, true);
}

bool strm_player_test_anchor(int64_t *anchor_ns, uint32_t *gen) {
  taskENTER_CRITICAL(&s_mux);
  const uint32_t g = s_test_gen;
  const int64_t a = s_test_anchor_ns;
  taskEXIT_CRITICAL(&s_mux);
  if (anchor_ns) *anchor_ns = a;
  if (gen) *gen = g;
  return g > 0U;
}

bool strm_player_running(void) { return atomic_load(&s_running); }

esp_err_t strm_player_play_queue(const char *const *urls, const strm_player_meta_t *meta, int n,
                                 int start, int volume_db) {
  if (n < 1 || n > PL_QUEUE_MAX || start < 0 || start >= n) return ESP_ERR_INVALID_ARG;
  for (int i = 0; i < n; ++i)
    if (!url_ok(urls[i])) return ESP_ERR_INVALID_ARG;
  if (!init_once()) return ESP_ERR_NO_MEM;
  if (strm_calib_running()) return ESP_ERR_INVALID_STATE;
  strm_rew_stop_for("the USB player started");
  strm_calib_release_recording(); /* a Room EQ sweep's ~2 MiB: the player needs it */
  if (volume_db != STRM_LOCAL_VOLUME_KEEP_DB) {
    const esp_err_t err = strm_local_volume_set(strm_local_volume_from_db(volume_db), true);
    if (err != ESP_OK) return err;
  }
  return start_queue(urls, meta, n, start, false);
}

/* Stops what plays, then the queue from start; test: Room EQ's test. */
static esp_err_t start_queue(const char *const *urls, const strm_player_meta_t *meta, int n,
                             int start, bool test) {
  xSemaphoreTake(s_ctl, portMAX_DELAY);
  stop_locked();
  (void)xSemaphoreTake(s_done, 0);
  atomic_store(&s_test_on, test);
  xSemaphoreTake(s_qlock, portMAX_DELAY);
  for (int i = 0; i < n; ++i) strlcpy(s_queue[i], urls[i], PL_URL_MAX);
  if (meta) memcpy(s_qmeta, meta, (size_t)n * sizeof(*s_qmeta));
  else memset(s_qmeta, 0, (size_t)n * sizeof(*s_qmeta));
  s_queue_n = n;
  s_queue_gen++;
  xSemaphoreGive(s_qlock);
  const char *url = urls[start];
  atomic_store(&s_goto, PL_GOTO_NONE);
  atomic_store(&s_seek_ms, -1LL);
  atomic_store(&s_pause_req, 0);
  taskENTER_CRITICAL(&s_mux);
  memset(&s_st, 0, sizeof(s_st));
  s_st.state = P_STARTING;
  strlcpy(s_st.url, url, sizeof(s_st.url));
  s_st.index = start;
  s_queue_start = start;
  atomic_store(&s_in_ix, start);
  taskEXIT_CRITICAL(&s_mux);
  atomic_store(&s_stop, false);
  atomic_store(&s_running, true);
  TaskHandle_t t = NULL;
  /* PSRAM stack: internal RAM is the Streamer's scarce resource, and the task
   * never writes flash. */
  const BaseType_t ok = xTaskCreatePinnedToCoreWithCaps(player_task, "strm_player", PL_TASK_STACK,
                                                        NULL, PL_TASK_PRIORITY, &t, PL_TASK_CORE,
                                                        MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
  if (ok != pdPASS) {
    atomic_store(&s_test_on, false);
    atomic_store(&s_running, false);
  }
  xSemaphoreGive(s_ctl);
  if (ok != pdPASS) {
    st_set(P_FAILED, "Out of memory");
    return ESP_ERR_NO_MEM;
  }
  ESP_LOGI(TAG, "play %s (%d in the queue)", url, n);
  return ESP_OK;
}

/* ---- playlists ----
 * An .m3u/.m3u8 file on the drive or over HTTP: one entry a line, # lines
 * (#EXTM3U, #EXTINF) skipped; a relative entry is from the playlist's
 * folder, a /path from the drive's root (or the server's), an http:// one
 * as it is; Windows' backslashes and file:/// work. On the drive, entries
 * that are not there are left out. The first PL_QUEUE_MAX make the queue. */

#define PL_M3U_MAX (256U * 1024U)

/* a/b/../c -> a/c, ./ dropped: in the path part of an entry */
static void path_tidy(char *p) {
  char *out = p, *seg = p;
  char *starts[64];
  int depth = 0;
  if (*seg == '/') { *out++ = '/'; seg++; }
  while (*seg) {
    char *end = strchr(seg, '/');
    const size_t n = end ? (size_t)(end - seg) : strlen(seg);
    if (n == 0 || (n == 1 && seg[0] == '.')) {
      /* nothing */
    } else if (n == 2 && seg[0] == '.' && seg[1] == '.') {
      if (depth > 0) out = starts[--depth];
    } else {
      if (depth < 64) starts[depth++] = out;
      memmove(out, seg, n);
      out += n;
      if (end) *out++ = '/';
    }
    if (!end) break;
    seg = end + 1;
  }
  *out = '\0';
}

static int m3u_read(const char *url, char *buf, size_t cap) {
  int got = 0;
#if CONFIG_STREAMER_USB_PLAYER_USB
  if (strncmp(url, "usb:", 4) == 0) {
    char path[PL_URL_MAX + 8];
    snprintf(path, sizeof(path), "%s%s", STRM_USB_MOUNT, url + 4);
    const int fd = strm_usb_ready() ? open(path, O_RDONLY) : -1;
    if (fd < 0) return -1;
    ssize_t n;
    while ((size_t)got < cap && (n = read(fd, buf + got, cap - (size_t)got)) > 0) got += (int)n;
    close(fd);
    return got;
  }
#endif
  player_source_t src;
  if (player_source_http_open(&src, url) != ESP_OK) return -1;
  int n;
  while ((size_t)got < cap && (n = src.read(&src, (uint8_t *)buf + got, cap - (size_t)got)) > 0) got += n;
  src.close(&src);
  return got;
}

/* The entries of playlist url into list (up to max), in order. missing[i]
 * (when given) marks a drive entry that is not on the drive; without
 * missing, such entries are left out. -1 when the playlist does not open. */
static int m3u_parse(const char *url, char (*list)[PL_URL_MAX], bool *missing, int max) {
  char *buf = heap_caps_malloc(PL_M3U_MAX + 1U, MALLOC_CAP_SPIRAM);
  if (!buf) return -1;
  const int len = m3u_read(url, buf, PL_M3U_MAX);
  if (len < 0) {
    free(buf);
    return -1;
  }
  buf[len] = '\0';
  /* where relative entries start, and the root of absolute ones; the
   * buffers in PSRAM, as the web server's task calls this (8 KB stack) */
  struct {
    char base[PL_URL_MAX], root[PL_URL_MAX], e[PL_URL_MAX], path[PL_URL_MAX], fp[PL_URL_MAX + 8];
  } *w = heap_caps_malloc(sizeof(*w), MALLOC_CAP_SPIRAM);
  if (!w) {
    free(buf);
    return -1;
  }
  char *base = w->base, *root = w->root, *e = w->e, *path = w->path;
  strlcpy(base, url, PL_URL_MAX);
  char *slash = strrchr(base, '/');
  if (slash) slash[1] = '\0';
  if (strncmp(url, "usb:", 4) == 0) {
    strlcpy(root, "usb:", PL_URL_MAX);
  } else {
    strlcpy(root, url, PL_URL_MAX);
    char *h = strchr(root + 7, '/'); /* http://host[:port] */
    if (h) *h = '\0';
  }
  int n = 0;
  char *line = buf;
  if ((uint8_t)line[0] == 0xEF && (uint8_t)line[1] == 0xBB && (uint8_t)line[2] == 0xBF) line += 3;
  while (line && *line && n < max) {
    char *next = strpbrk(line, "\r\n");
    if (next) {
      *next++ = '\0';
      while (*next == '\r' || *next == '\n') next++;
    }
    while (*line == ' ' || *line == '\t') line++;
    size_t l = strlen(line);
    while (l && (line[l - 1] == ' ' || line[l - 1] == '\t')) line[--l] = '\0';
    if (l && line[0] != '#') {
      for (char *c = line; *c; ++c)
        if (*c == '\\') *c = '/';
      if (strncmp(line, "file://", 7) == 0) line += 7;
      bool ok = true, here = true;
      if (strncmp(line, "http://", 7) == 0) {
        ok = strlen(line) < PL_URL_MAX;
        if (ok) strlcpy(e, line, PL_URL_MAX);
      } else {
        const char *pre = line[0] == '/' ? root : base;
        const size_t pl = strncmp(pre, "usb:", 4) == 0 ? 4 : strlen(pre);
        ok = snprintf(path, PL_URL_MAX, "%s%s", pre + pl, line) < PL_URL_MAX;
        if (ok) {
          path_tidy(path);
          ok = snprintf(e, PL_URL_MAX, "%.*s%s", (int)pl, pre, path) < PL_URL_MAX;
        }
      }
#if CONFIG_STREAMER_USB_PLAYER_USB
      if (ok && strncmp(e, "usb:", 4) == 0) { /* is it on the drive? */
        struct stat st;
        snprintf(w->fp, sizeof(w->fp), "%s%s", STRM_USB_MOUNT, e + 4);
        here = stat(w->fp, &st) == 0 && !S_ISDIR(st.st_mode);
        if (!here) ESP_LOGW(TAG, "playlist: %s is not on the drive", e + 4);
      }
#endif
      if (ok && url_ok(e) && (here || missing)) {
        strlcpy(list[n], e, PL_URL_MAX);
        if (missing) missing[n] = !here;
        n++;
      }
    }
    line = next;
  }
  free(w);
  free(buf);
  return n;
}

esp_err_t strm_player_play_playlist(const char *url, int volume_db) {
  if (!url_ok(url)) return ESP_ERR_INVALID_ARG;
  char (*list)[PL_URL_MAX] = heap_caps_calloc(PL_QUEUE_MAX, PL_URL_MAX, MALLOC_CAP_SPIRAM);
  const char **ptrs = heap_caps_calloc(PL_QUEUE_MAX, sizeof(char *), MALLOC_CAP_SPIRAM);
  esp_err_t err = ESP_ERR_NO_MEM;
  if (list && ptrs) {
    const int n = m3u_parse(url, list, NULL, PL_QUEUE_MAX);
    if (n >= 0) ESP_LOGI(TAG, "playlist %s: %d entries", url, n);
    for (int i = 0; i < n; ++i) ptrs[i] = list[i];
    err = n < 0 ? ESP_ERR_NOT_FOUND : n ? strm_player_play_queue(ptrs, NULL, n, 0, volume_db) : ESP_ERR_NOT_FOUND;
  }
  free(list);
  free(ptrs);
  return err;
}

/* An entry's meta; zeros when meta is NULL. */
static void set_qmeta(int k, const strm_player_meta_t *meta) {
  if (meta) s_qmeta[k] = *meta;
  else memset(&s_qmeta[k], 0, sizeof(s_qmeta[k]));
}

esp_err_t strm_player_add(const char *url, const strm_player_meta_t *meta) {
  if (!url_ok(url)) return ESP_ERR_INVALID_ARG;
  if (!init_once()) return ESP_ERR_NO_MEM;
  if (atomic_load(&s_test_on)) return ESP_ERR_INVALID_STATE; /* Room EQ measures */
  xSemaphoreTake(s_qlock, portMAX_DELAY);
  const bool room = s_queue_n < PL_QUEUE_MAX;
  if (room) {
    set_qmeta(s_queue_n, meta);
    strlcpy(s_queue[s_queue_n++], url, PL_URL_MAX);
    s_queue_gen++;
  }
  xSemaphoreGive(s_qlock);
  return room ? ESP_OK : ESP_ERR_NO_MEM;
}

esp_err_t strm_player_add_next(const char *url, const strm_player_meta_t *meta) {
  if (!url_ok(url)) return ESP_ERR_INVALID_ARG;
  if (!init_once()) return ESP_ERR_NO_MEM;
  if (!atomic_load(&s_running) || atomic_load(&s_test_on)) return ESP_ERR_INVALID_STATE;
  taskENTER_CRITICAL(&s_mux);
  const int playing = s_st.index;
  taskEXIT_CRITICAL(&s_mux);
  const int in = atomic_load(&s_in_ix);
  xSemaphoreTake(s_qlock, portMAX_DELAY);
  const bool room = s_queue_n < PL_QUEUE_MAX;
  if (room) {
    int at = (in > playing ? in : playing) + 1;
    if (at > s_queue_n) at = s_queue_n;
    if (at < 0) at = 0;
    memmove(s_queue[at + 1], s_queue[at], (size_t)(s_queue_n - at) * PL_URL_MAX);
    memmove(&s_qmeta[at + 1], &s_qmeta[at], (size_t)(s_queue_n - at) * sizeof(*s_qmeta));
    strlcpy(s_queue[at], url, PL_URL_MAX);
    set_qmeta(at, meta);
    s_queue_n++;
    s_queue_gen++;
  }
  xSemaphoreGive(s_qlock);
  return room ? ESP_OK : ESP_ERR_NO_MEM;
}

static esp_err_t go(int g) {
  if (!atomic_load(&s_running) || !atomic_load(&s_owns) || atomic_load(&s_test_on))
    return ESP_ERR_INVALID_STATE;
  atomic_store(&s_goto, g);
  return ESP_OK;
}

esp_err_t strm_player_next(void) { return go(PL_GOTO_NEXT); }
esp_err_t strm_player_prev(void) { return go(PL_GOTO_PREV); }
esp_err_t strm_player_jump(int index) {
  if (index < 0 || index >= queue_len()) return ESP_ERR_INVALID_ARG;
  return go(index);
}

esp_err_t strm_player_pause(bool pause) {
  if (!atomic_load(&s_running) || !atomic_load(&s_owns)) return ESP_ERR_INVALID_STATE;
  atomic_store(&s_pause_req, pause ? 1 : 2);
  return ESP_OK;
}

bool strm_player_button(uint8_t command) {
  if (!atomic_load(&s_running) || !atomic_load(&s_owns)) return false;
  taskENTER_CRITICAL(&s_mux);
  const player_state_t state = s_st.state;
  taskEXIT_CRITICAL(&s_mux);
  switch (command) {
    case 2: /* play/pause */
      ESP_LOGI(TAG, "button: %s", state == P_PAUSED ? "play" : "pause");
      (void)strm_player_pause(state != P_PAUSED);
      return true;
    case 4:
      ESP_LOGI(TAG, "button: next");
      (void)strm_player_next();
      return true;
    case 5:
      ESP_LOGI(TAG, "button: previous");
      (void)strm_player_prev();
      return true;
    default:
      return false;
  }
}

bool strm_player_lane_status(int role, int second, int *channels, int *output_channel,
                             char *label, size_t label_len) {
  /* the speaker's names (aac_speaker_name), so the page reads both alike */
  static const char *const names[] = {
      "Mono mix",           "Front Left (L)",      "Front Right (R)",
      "Centre (C)",         "Subwoofer (LFE)",     "Surround Left (Ls)",
      "Surround Right (Rs)", "Top Left (Ltm)",     "Top Right (Rtm)"};
  if (role < -1 || role + 1 >= (int)(sizeof(names) / sizeof(names[0])) ||
      !atomic_load(&s_owns))
    return false;
  const bool pair = surround_pair_index(role, second) >= 0;
  const int k = surround_lane(role, second) - 1;
  taskENTER_CRITICAL(&s_mux);
  const int ch = s_st.channels;
  const bool lane = s_st.lane_bits[k] != 0;
  const unsigned has = s_st.lane_has[k];
  taskEXIT_CRITICAL(&s_mux);
  if (ch <= 2) return false; /* stereo and mono: the page's own stereo table is right */
  *channels = ch;
  if (pair) { /* slot 0 is the lower role's; the label says the output, as the decoder's does */
    const bool left = lane && (has & (role < second ? 1U : 2U)) != 0U;
    const bool right = lane && (has & (role < second ? 2U : 1U)) != 0U;
    *output_channel = left ? role : right ? second : -1;
    strlcpy(label, left && right ? "pair" : left ? "left" : right ? "right" : "silent", label_len);
    return true;
  }
  *output_channel = lane ? role : -1;
  strlcpy(label, lane ? names[role + 1] : "silent", label_len);
  return true;
}

esp_err_t strm_player_seek(double position_s) {
  if (!atomic_load(&s_running) || !atomic_load(&s_owns)) return ESP_ERR_INVALID_STATE;
  /* From JSON: a NaN or a huge value cast to long long is undefined.
   * do_seek() clamps a position past the end of the track; 24 h is past
   * every track. */
  if (!isfinite(position_s)) return ESP_ERR_INVALID_ARG;
  if (position_s < 0) position_s = 0;
  if (position_s > 24.0 * 3600.0) position_s = 24.0 * 3600.0;
  atomic_store(&s_seek_ms, (long long)(position_s * 1000.0));
  return ESP_OK;
}

/* ---- web ---- */

/* The queue generation a command's page has (POST /api/player, "qgen"):
 * its answer leaves the queue out unless it changed, as a GET does. The web
 * server runs one handler at a time. */
static long s_reply_qgen = -1;

static bool qmeta_empty(const strm_player_meta_t *m) {
  return !m->title[0] && !m->artist[0] && !m->album[0] && !m->art[0];
}

/* What the queue says about the track that plays, for the tags its file
 * lacks (a WAV from a DLNA server has none); art (may be NULL): the
 * server's cover. */
static void fill_from_qmeta(player_status_t *st, char *art, size_t art_len) {
  if (art) art[0] = '\0';
  if (!s_qlock || !s_qmeta) return;
  xSemaphoreTake(s_qlock, portMAX_DELAY);
  if (st->index >= 0 && st->index < s_queue_n && strcmp(s_queue[st->index], st->url) == 0) {
    const strm_player_meta_t *m = &s_qmeta[st->index];
    if (!st->title[0]) strlcpy(st->title, m->title, sizeof(st->title));
    if (!st->artist[0]) strlcpy(st->artist, m->artist, sizeof(st->artist));
    if (!st->album[0]) strlcpy(st->album, m->album, sizeof(st->album));
    if (art) strlcpy(art, m->art, art_len);
  }
  xSemaphoreGive(s_qlock);
}

/* An entry's meta for the page: null when there is none. */
static cJSON *qmeta_json(const strm_player_meta_t *m) {
  if (qmeta_empty(m)) return cJSON_CreateNull();
  cJSON *o = cJSON_CreateObject();
  if (o && m->title[0]) cJSON_AddStringToObject(o, "title", m->title);
  if (o && m->artist[0]) cJSON_AddStringToObject(o, "artist", m->artist);
  if (o && m->album[0]) cJSON_AddStringToObject(o, "album", m->album);
  if (o && m->art[0]) cJSON_AddStringToObject(o, "art", m->art);
  return o;
}

static esp_err_t status_handler(httpd_req_t *req) {
  player_status_t st;
  taskENTER_CRITICAL(&s_mux);
  st = s_st;
  taskEXIT_CRITICAL(&s_mux);
  char *art = heap_caps_malloc(sizeof(((strm_player_meta_t *)0)->art), MALLOC_CAP_SPIRAM);
  if (art) art[0] = '\0';
  if (st.state != P_IDLE) fill_from_qmeta(&st, art, sizeof(((strm_player_meta_t *)0)->art));
  cJSON *root = cJSON_CreateObject();
  if (!root) {
    free(art);
    return httpd_resp_send_500(req);
  }
  cJSON_AddStringToObject(root, "state", state_name(st.state));
  cJSON_AddBoolToObject(root, "active", strm_player_active());
  cJSON_AddStringToObject(root, "message", st.message);
  cJSON_AddStringToObject(root, "url", st.url);
  /* a song from a DLNA server the NAS tab found: the page lights NAS */
  if (strm_nas_serves(st.url)) cJSON_AddBoolToObject(root, "nas", true);
  cJSON_AddStringToObject(root, "format", st.format);
  if (st.warning[0]) cJSON_AddStringToObject(root, "warning", st.warning);
  if (st.title[0]) cJSON_AddStringToObject(root, "title", st.title);
  if (st.artist[0]) cJSON_AddStringToObject(root, "artist", st.artist);
  if (st.album[0]) cJSON_AddStringToObject(root, "album", st.album);
  if (st.track[0]) cJSON_AddStringToObject(root, "track", st.track);
  if (st.year[0]) cJSON_AddStringToObject(root, "year", st.year);
  cJSON_AddBoolToObject(root, "metadata_pending", st.metadata_pending);
  if (st.cover.length) {
    char c[48];
    snprintf(c, sizeof(c), "/api/player/cover?id=%" PRIu32, st.cover.id);
    cJSON_AddStringToObject(root, "cover", c);
    if (st.cover.thumb.length) {
      snprintf(c, sizeof(c), "/api/player/cover?id=%" PRIu32 "&original=1", st.cover.id);
      cJSON_AddStringToObject(root, "cover_original", c);
    }
  } else if (art && art[0]) {
    /* no cover in the file: the DLNA server's, which the page loads itself */
    cJSON_AddStringToObject(root, "art", art);
  }
  free(art);
  cJSON_AddNumberToObject(root, "rate", st.rate);
  cJSON_AddNumberToObject(root, "bits", st.bits);
  cJSON_AddNumberToObject(root, "channels", st.channels);
  const int32_t volume = strm_local_volume_get();
  cJSON_AddNumberToObject(root, "volume_db", strm_local_volume_db(volume));
  cJSON_AddNumberToObject(root, "volume_percent", strm_local_volume_percent(volume));
  cJSON_AddNumberToObject(root, "lead_ms", st.lead_ms);
  cJSON_AddNumberToObject(root, "position_s", st.position_s);
  cJSON_AddNumberToObject(root, "duration_s", st.duration_s);
  cJSON_AddNumberToObject(root, "index", st.index);
#if CONFIG_STREAMER_USB_PLAYER_USB
  {
    strm_usb_status_t u;
    strm_usb_status(&u);
    cJSON *usb = cJSON_AddObjectToObject(root, "usb");
    if (usb) {
      cJSON_AddStringToObject(usb, "state", u.state);
      if (u.message[0]) cJSON_AddStringToObject(usb, "message", u.message);
      if (u.size_bytes) cJSON_AddNumberToObject(usb, "size_mb", (double)(u.size_bytes / 1048576U));
      if (u.free_bytes) cJSON_AddNumberToObject(usb, "free_mb", (double)(u.free_bytes / 1048576U));
#if CONFIG_STREAMER_USB_AUDIO
      /* The port: the drive or the sound card (strm_uac.h). */
      cJSON_AddStringToObject(usb, "port", strm_usb_port_name(strm_usb_port_mode()));
      if (strm_usb_port_mode() == STRM_USB_PORT_CARD) {
        strm_uac_status_t c;
        strm_uac_status(&c);
        cJSON *card = cJSON_AddObjectToObject(usb, "card");
        if (card) {
          cJSON_AddBoolToObject(card, "connected", c.mounted);
          cJSON_AddBoolToObject(card, "playing", c.out_on);
          cJSON_AddBoolToObject(card, "recording", c.in_on);
          if (c.out_on) cJSON_AddNumberToObject(card, "out_bits", c.out_bits);
          if (c.in_on) cJSON_AddNumberToObject(card, "in_bits", c.in_bits);
          cJSON_AddNumberToObject(card, "volume_db", roundf(c.volume_db * 10.0f) / 10.0f);
          cJSON_AddBoolToObject(card, "mute", c.mute);
          strm_uac_src_status_t s;
          strm_uac_src_status(&s);
          cJSON_AddStringToObject(card, "state", s.state);
          cJSON_AddBoolToObject(card, "speakers", s.speakers);
          if (s.speakers) cJSON_AddNumberToObject(card, "lead_ms", s.lead_ms);
          if (s.message[0]) cJSON_AddStringToObject(card, "message", s.message);
        }
      }
#endif
    }
  }
#endif
  {
    char qs[32], v[12];
    long have = -1; /* the queue the page has, by its generation */
    if (req->method == HTTP_GET && httpd_req_get_url_query_str(req, qs, sizeof(qs)) == ESP_OK &&
        httpd_query_key_value(qs, "qgen", v, sizeof(v)) == ESP_OK)
      have = strtol(v, NULL, 10);
    else if (req->method == HTTP_POST)
      have = s_reply_qgen;
    if (s_qlock && s_queue) {
      xSemaphoreTake(s_qlock, portMAX_DELAY);
      cJSON_AddNumberToObject(root, "queue_gen", s_queue_gen);
      cJSON *q = have == (long)s_queue_gen ? NULL : cJSON_AddArrayToObject(root, "queue");
      for (int i = 0; q && i < s_queue_n; ++i) cJSON_AddItemToArray(q, cJSON_CreateString(s_queue[i]));
      /* names from a DLNA server, one for each entry; left out when none has one */
      bool named = false;
      for (int i = 0; q && i < s_queue_n && !named; ++i) named = !qmeta_empty(&s_qmeta[i]);
      cJSON *qm = named ? cJSON_AddArrayToObject(root, "queue_meta") : NULL;
      for (int i = 0; qm && i < s_queue_n; ++i) cJSON_AddItemToArray(qm, qmeta_json(&s_qmeta[i]));
      xSemaphoreGive(s_qlock);
    } else {
      cJSON_AddArrayToObject(root, "queue");
    }
  }
  if (st.duration_estimated) cJSON_AddBoolToObject(root, "duration_estimated", true);
  if (st.pcm_crc10) {
    char crc[12];
    snprintf(crc, sizeof(crc), "%08" PRIx32, st.pcm_crc10);
    cJSON_AddStringToObject(root, "pcm_crc10", crc);
  }
  cJSON *perf = cJSON_AddObjectToObject(root, "perf_10s");
  if (perf) {
    cJSON_AddNumberToObject(perf, "speed", st.perf_speed);
    cJSON_AddNumberToObject(perf, "read_ms", st.perf_read_ms);
    cJSON_AddNumberToObject(perf, "read_kib", st.perf_read_kib);
    cJSON_AddNumberToObject(perf, "decode_ms", st.perf_dec_ms);
    cJSON_AddNumberToObject(perf, "encode_ms", st.perf_enc_ms);
    cJSON_AddNumberToObject(perf, "send_ms", st.perf_send_ms);
  }
  cJSON *lanes = cJSON_AddArrayToObject(root, "lanes");
  for (int k = 0; lanes && k < PL_LANES; ++k) {
    if (!st.lane_bits[k]) continue;
    cJSON *l = cJSON_CreateObject();
    if (k < SURROUND_ROLES) {
      cJSON_AddStringToObject(l, "role", surround_role_name(k - 1));
    } else {
      cJSON_AddStringToObject(l, "role",
                              surround_role_name(surround_pair_roles[k - SURROUND_ROLES][0]));
      cJSON_AddStringToObject(l, "second",
                              surround_role_name(surround_pair_roles[k - SURROUND_ROLES][1]));
    }
    cJSON_AddNumberToObject(l, "bits", st.lane_bits[k]);
    cJSON_AddNumberToObject(l, "sent_kib", st.lane_bytes[k] / 1024U);
    cJSON_AddItemToArray(lanes, l);
  }
  char *s = cJSON_PrintUnformatted(root);
  cJSON_Delete(root);
  if (!s) return httpd_resp_send_500(req);
  httpd_resp_set_type(req, "application/json");
  const esp_err_t r = httpd_resp_sendstr(req, s);
  free(s);
  return r;
}

/* {"title", "artist", "album"} from the page (a DLNA item): false when o
 * is not an object. */
static bool meta_from_json(const cJSON *o, strm_player_meta_t *m) {
  memset(m, 0, sizeof(*m));
  if (!cJSON_IsObject(o)) return false;
  const char *v;
  if ((v = cJSON_GetStringValue(cJSON_GetObjectItem(o, "title")))) strlcpy(m->title, v, sizeof(m->title));
  if ((v = cJSON_GetStringValue(cJSON_GetObjectItem(o, "artist")))) strlcpy(m->artist, v, sizeof(m->artist));
  if ((v = cJSON_GetStringValue(cJSON_GetObjectItem(o, "album")))) strlcpy(m->album, v, sizeof(m->album));
  /* the cover: only a whole http(s) address (the page puts it in an <img>) */
  if ((v = cJSON_GetStringValue(cJSON_GetObjectItem(o, "art"))) && strlen(v) < sizeof(m->art) &&
      (strncmp(v, "http://", 7) == 0 || strncmp(v, "https://", 8) == 0))
    strlcpy(m->art, v, sizeof(m->art));
  return true;
}

static esp_err_t control_handler(httpd_req_t *req) {
  if (!web_admin_ok(req)) return ESP_OK;
  /* a full queue, each URL with its names */
  enum { BODY_MAX = PL_QUEUE_MAX * (PL_URL_MAX + sizeof(strm_player_meta_t) + 96) + 512 };
  if (req->content_len > BODY_MAX) return httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST, "Too long");
  char *body = heap_caps_malloc((size_t)req->content_len + 1U, MALLOC_CAP_SPIRAM);
  if (!body) return httpd_resp_send_500(req);
  if (web_recv_json(req, body, (size_t)req->content_len + 1U) != ESP_OK) {
    free(body);
    return httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST, "No body");
  }
  cJSON *j = cJSON_Parse(body);
  free(body);
  if (!j) return httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST, "Not JSON");
  const cJSON *cmd = cJSON_GetObjectItem(j, "cmd");
  const cJSON *url = cJSON_GetObjectItem(j, "url");
  const cJSON *vol = cJSON_GetObjectItem(j, "vol");
  const cJSON *qgen = cJSON_GetObjectItem(j, "qgen");
  s_reply_qgen = cJSON_IsNumber(qgen) ? (long)qgen->valuedouble : -1;
  esp_err_t err = ESP_ERR_INVALID_ARG;
  const cJSON *urls = cJSON_GetObjectItem(j, "urls");
  const cJSON *index = cJSON_GetObjectItem(j, "index");
  if (cJSON_IsString(cmd) && strcmp(cmd->valuestring, "play") == 0 && cJSON_IsArray(urls)) {
    const int n = cJSON_GetArraySize(urls);
    const char **list = n > 0 && n <= PL_QUEUE_MAX ? heap_caps_calloc((size_t)n, sizeof(char *), MALLOC_CAP_SPIRAM) : NULL;
    /* "meta": the names, one for each URL (the NAS tab) */
    const cJSON *metas = cJSON_GetObjectItem(j, "meta");
    strm_player_meta_t *meta = list && cJSON_IsArray(metas)
        ? heap_caps_calloc((size_t)n, sizeof(*meta), MALLOC_CAP_SPIRAM) : NULL;
    if (list && (meta || !cJSON_IsArray(metas))) {
      bool strings = true;
      for (int i = 0; i < n; ++i) {
        const cJSON *u = cJSON_GetArrayItem(urls, i);
        strings &= cJSON_IsString(u);
        list[i] = strings ? u->valuestring : NULL;
        if (meta) (void)meta_from_json(cJSON_GetArrayItem(metas, i), &meta[i]);
      }
      if (strings)
        err = strm_player_play_queue(list, meta, n, cJSON_IsNumber(index) ? index->valueint : 0,
                                   cJSON_IsNumber(vol) ? vol->valueint : STRM_LOCAL_VOLUME_KEEP_DB);
    } else if (list) {
      err = ESP_ERR_NO_MEM;
    }
    free(meta);
    free(list);
  } else if (cJSON_IsString(cmd) && strcmp(cmd->valuestring, "play") == 0 && cJSON_IsString(url)) {
    err = strm_player_play(url->valuestring, cJSON_IsNumber(vol) ? vol->valueint : STRM_LOCAL_VOLUME_KEEP_DB);
  } else if (cJSON_IsString(cmd) && strcmp(cmd->valuestring, "play") == 0 &&
             cJSON_IsString(cJSON_GetObjectItem(j, "playlist"))) {
    err = strm_player_play_playlist(cJSON_GetObjectItem(j, "playlist")->valuestring,
                                  cJSON_IsNumber(vol) ? vol->valueint : STRM_LOCAL_VOLUME_KEEP_DB);
  } else if (cJSON_IsString(cmd) && strcmp(cmd->valuestring, "add") == 0 && cJSON_IsString(url)) {
    strm_player_meta_t m;
    const bool named = meta_from_json(cJSON_GetObjectItem(j, "meta"), &m);
    err = strm_player_add(url->valuestring, named ? &m : NULL);
  } else if (cJSON_IsString(cmd) && strcmp(cmd->valuestring, "add_next") == 0 && cJSON_IsString(url)) {
    strm_player_meta_t m;
    const bool named = meta_from_json(cJSON_GetObjectItem(j, "meta"), &m);
    err = strm_player_add_next(url->valuestring, named ? &m : NULL);
  } else if (cJSON_IsString(cmd) && strcmp(cmd->valuestring, "next") == 0) {
    err = strm_player_next();
  } else if (cJSON_IsString(cmd) && strcmp(cmd->valuestring, "prev") == 0) {
    err = strm_player_prev();
  } else if (cJSON_IsString(cmd) && strcmp(cmd->valuestring, "jump") == 0 && cJSON_IsNumber(index)) {
    err = strm_player_jump(index->valueint);
#if CONFIG_STREAMER_USB_AUDIO
  } else if (cJSON_IsString(cmd) && strcmp(cmd->valuestring, "usb_port") == 0) {
    /* The USB port: "drive" or "card"; the Streamer restarts into it. */
    const cJSON *m = cJSON_GetObjectItem(j, "mode");
    strm_usb_port_t mode;
    bool restarting = false;
    if (cJSON_IsString(m) && strm_usb_port_from_name(m->valuestring, &mode)) {
      if (mode == STRM_USB_PORT_CARD) strm_player_stop(); /* nothing plays from the drive */
      err = strm_usb_port_set(mode, &restarting);
    }
    if (err == ESP_OK && restarting) {
      cJSON_Delete(j);
      httpd_resp_set_type(req, "application/json");
      return httpd_resp_sendstr(req, "{\"restarting\":true}");
    }
#endif
  } else if (cJSON_IsString(cmd) && strcmp(cmd->valuestring, "stop") == 0) {
    strm_player_stop();
    err = ESP_OK;
  } else if (cJSON_IsString(cmd) && strcmp(cmd->valuestring, "pause") == 0) {
    err = strm_player_pause(true);
  } else if (cJSON_IsString(cmd) && strcmp(cmd->valuestring, "resume") == 0) {
    err = strm_player_pause(false);
  } else if (cJSON_IsString(cmd) && strcmp(cmd->valuestring, "seek") == 0 &&
             cJSON_IsNumber(cJSON_GetObjectItem(j, "pos"))) {
    err = strm_player_seek(cJSON_GetObjectItem(j, "pos")->valuedouble);
  } else if (cJSON_IsString(cmd) && strcmp(cmd->valuestring, "volume") == 0) {
    const cJSON *percent = cJSON_GetObjectItem(j, "volume_percent");
    const bool has_percent = cJSON_IsNumber(percent) && isfinite(percent->valuedouble);
    if (has_percent || cJSON_IsNumber(vol)) {
      const int32_t volume = has_percent
          ? strm_local_volume_from_percent(percent->valuedouble) : strm_local_volume_from_db(vol->valueint);
      const bool live = cJSON_IsTrue(cJSON_GetObjectItem(j, "live"));
      err = strm_local_volume_set(volume, !live);
      if (err != ESP_OK) {
        cJSON_Delete(j);
        return httpd_resp_send_err(req, HTTPD_500_INTERNAL_SERVER_ERROR, "Volume not saved");
      }
    }
  }
  cJSON_Delete(j);
  if (err != ESP_OK)
    return httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST, esp_err_to_name(err));
  return status_handler(req);
}

#if CONFIG_STREAMER_USB_PLAYER_USB
/* ---- the drive's folders ----
 * GET /api/player/files?path=/Music: the folders and files there, folders
 * first, by name; "play" is a file the player takes (by its extension). */

#define PL_LIST_MAX 400

typedef struct {
  char *name; /* whole, in PSRAM (a FAT name takes up to 765 bytes in UTF-8) */
  bool dir;
  int64_t size;
} list_entry_t;

static char *ps_strdup(const char *s) {
  const size_t n = strlen(s) + 1;
  char *p = heap_caps_malloc(n, MALLOC_CAP_SPIRAM);
  if (p) memcpy(p, s, n);
  return p;
}

static void ents_free(list_entry_t *e, int n) {
  for (int i = 0; e && i < n; ++i) free(e[i].name);
  free(e);
}

static int url_unhex(int c) {
  return c >= '0' && c <= '9' ? c - '0' : c >= 'a' && c <= 'f' ? c - 'a' + 10
       : c >= 'A' && c <= 'F' ? c - 'A' + 10 : -1;
}

/* %XX and + in a query value */
static void url_decode(char *s) {
  char *o = s;
  for (const char *i = s; *i; ++i) {
    if (*i == '%' && url_unhex(i[1]) >= 0 && url_unhex(i[2]) >= 0) {
      *o++ = (char)(url_unhex(i[1]) * 16 + url_unhex(i[2]));
      i += 2;
    } else {
      *o++ = *i == '+' ? ' ' : *i;
    }
  }
  *o = '\0';
}

static const char *file_type(const char *name) {
  const char *dot = strrchr(name, '.');
  if (!dot) return NULL;
  static const char *const known[] = {"flac", "wav", "m4a", "mp4", "alac", "mp3", "aac", "m3u", "m3u8"};
  for (size_t i = 0; i < sizeof(known) / sizeof(known[0]); ++i)
    if (strcasecmp(dot + 1, known[i]) == 0) return known[i];
  return NULL;
}

static int entry_cmp(const void *a, const void *b) {
  const list_entry_t *x = a, *y = b;
  if (x->dir != y->dir) return x->dir ? -1 : 1;
  return strcasecmp(x->name, y->name);
}

/* ---- all songs under a folder ----
 * GET /api/player/files?path=/Artist&deep=1: the songs of the folder and of
 * its subfolders, 4 levels down, as groups by folder (the folder's own
 * songs first, then each subfolder by name), at most PL_QUEUE_MAX songs.
 * Playlists are not songs here. */

#define PL_DEEP_LEVELS 4

typedef struct {
  cJSON *groups;
  int songs;
  bool more;
} deep_t;

static bool song_type(const char *name) {
  const char *t = file_type(name);
  return t && strcmp(t, "m3u") != 0 && strcmp(t, "m3u8") != 0;
}

/* full: the folder on the drive; rel: the same from the folder asked for */
static void deep_walk(const char *full, const char *rel, int level, deep_t *d) {
  list_entry_t *ents = heap_caps_calloc(PL_LIST_MAX, sizeof(list_entry_t), MALLOC_CAP_SPIRAM);
  DIR *dir = ents ? opendir(full) : NULL;
  int n = 0;
  if (dir) {
    struct dirent *de;
    while ((de = readdir(dir)) != NULL && n < PL_LIST_MAX) {
      if (de->d_name[0] == '.') continue;
      const bool isdir = de->d_type == DT_DIR;
      if (!isdir && !song_type(de->d_name)) continue;
      if (!(ents[n].name = ps_strdup(de->d_name))) break;
      ents[n].dir = isdir;
      n++;
    }
    closedir(dir); /* before going down: the drive has few open handles */
    qsort(ents, (size_t)n, sizeof(ents[0]), entry_cmp);
  }
  cJSON *songs = NULL;
  for (int i = 0; i < n && !d->more; ++i) {
    if (ents[i].dir) continue;
    if (d->songs == PL_QUEUE_MAX) {
      d->more = true;
      break;
    }
    if (!songs) {
      cJSON *g = cJSON_CreateObject();
      if (!g) break;
      cJSON_AddStringToObject(g, "dir", rel);
      songs = cJSON_AddArrayToObject(g, "songs");
      cJSON_AddItemToArray(d->groups, g);
    }
    cJSON *o = cJSON_CreateObject();
    cJSON_AddStringToObject(o, "name", ents[i].name);
    cJSON_AddStringToObject(o, "type", file_type(ents[i].name));
    cJSON_AddItemToArray(songs, o);
    d->songs++;
  }
  if (level < PL_DEEP_LEVELS) {
    char *f2 = heap_caps_malloc(PL_URL_MAX + 8, MALLOC_CAP_SPIRAM);
    char *r2 = heap_caps_malloc(PL_URL_MAX, MALLOC_CAP_SPIRAM);
    for (int i = 0; f2 && r2 && i < n && !d->more; ++i) {
      if (!ents[i].dir) continue;
      const bool slash = full[strlen(full) - 1] == '/';
      if (snprintf(f2, PL_URL_MAX + 8, "%s%s%s", full, slash ? "" : "/", ents[i].name) >= PL_URL_MAX + 8) continue;
      if (snprintf(r2, PL_URL_MAX, "%s%s%s", rel, rel[0] ? "/" : "", ents[i].name) >= PL_URL_MAX) continue;
      deep_walk(f2, r2, level + 1, d);
    }
    free(f2);
    free(r2);
  }
  ents_free(ents, n);
}

/* ---- a folder's cover, for the All songs groups ----
 * GET /api/player/cover?folder=/Artist/Album: cover.jpg / folder.jpg ...
 * in the folder, else the picture in its first FLAC or MP3 (by name); on
 * the ESP32-P4 a large JPEG goes as the thumbnail it keeps on the stick. */

static void folder_embedded_cover(const char *full, cover_ref_t *c) {
  DIR *dir = opendir(full);
  if (!dir) return;
  char *best = NULL;
  struct dirent *de;
  while ((de = readdir(dir)) != NULL) {
    if (de->d_name[0] == '.' || de->d_type == DT_DIR) continue;
    const char *t = file_type(de->d_name);
    if (!t || (strcmp(t, "flac") != 0 && strcmp(t, "mp3") != 0)) continue;
    if (!best || strcasecmp(de->d_name, best) < 0) {
      free(best);
      best = ps_strdup(de->d_name);
    }
  }
  closedir(dir);
  if (!best) return;
  enum { FP_LEN = PL_URL_MAX + 8 };
  char *fp = heap_caps_malloc(FP_LEN, MALLOC_CAP_SPIRAM);
  const bool fits = fp && snprintf(fp, FP_LEN, "%s%s%s", full, full[strlen(full) - 1] == '/' ? "" : "/", best) < FP_LEN;
  free(best);
  struct stat st;
  if (!fits || stat(fp, &st) != 0) {
    free(fp);
    return;
  }
  player_source_t src;
  if (player_source_metadata_open(&src, "", fp, (int64_t)st.st_size) != ESP_OK) {
    free(fp);
    return;
  }
  player_tags_t *t = heap_caps_calloc(1, sizeof(*t), MALLOC_CAP_SPIRAM);
  uint8_t h[10];
  int64_t id3 = 0;
  if (t && src.read_at(&src, 0, h, 10) == 10 && memcmp(h, "ID3", 3) == 0)
    id3 = 10 + (((int64_t)(h[6] & 0x7f) << 21) | ((h[7] & 0x7f) << 14) | ((h[8] & 0x7f) << 7) | (h[9] & 0x7f)) +
          ((h[5] & 0x10) ? 10 : 0);
  if (t && src.read_at(&src, id3, h, 4) == 4 && memcmp(h, "fLaC", 4) == 0) {
    int64_t off = id3 + 4; /* the metadata blocks up to the audio */
    for (int i = 0; i < 128 && off + 4 <= (int64_t)st.st_size; ++i) {
      if (src.read_at(&src, off, h, 4) != 4) break;
      off += 4 + (((int64_t)h[1] << 16) | (h[2] << 8) | h[3]);
      if (h[0] & 0x80) break;
    }
    tags_read_flac(&src, id3, off, t);
  } else if (t && id3) {
    tags_read_id3(&src, id3, t);
  }
  src.close(&src);
  if (t && t->cover_len && t->cover_len <= PL_COVER_MAX &&
      snprintf(c->url, sizeof(c->url), "usb:%s", fp + strlen(STRM_USB_MOUNT)) < (int)sizeof(c->url)) {
    c->offset = t->cover_off;
    c->length = t->cover_len;
    c->modified = st.st_mtime;
    strlcpy(c->mime, t->cover_mime[0] ? t->cover_mime : "image/jpeg", sizeof(c->mime));
  }
  free(t);
  free(fp);
}

#if CONFIG_IDF_TARGET_ESP32P4
static bool folder_cover_cancelled(void *arg) { return strm_usb_media_id() != *(const uint32_t *)arg; }
#endif

static esp_err_t folder_cover_get(httpd_req_t *req) {
  char *q = heap_caps_malloc(PL_QUERY_MAX, MALLOC_CAP_SPIRAM);
  char *folder = heap_caps_calloc(1, PL_URL_MAX, MALLOC_CAP_SPIRAM);
  cover_ref_t *c = heap_caps_calloc(1, sizeof(*c), MALLOC_CAP_SPIRAM);
  bool ok = q && folder && c && httpd_req_get_url_query_str(req, q, PL_QUERY_MAX) == ESP_OK &&
            httpd_query_key_value(q, "folder", folder, PL_URL_MAX) == ESP_OK;
  free(q);
  if (ok) {
    url_decode(folder);
    ok = folder[0] == '/' && !strstr(folder, "..");
  }
  const uint32_t media = strm_usb_media_id();
  if (!ok || !strm_usb_ready() || !strm_usb_acquire_media(media)) {
    free(folder);
    free(c);
    httpd_resp_set_hdr(req, "Cache-Control", "no-store");
    return httpd_resp_send_404(req);
  }
  char full[PL_URL_MAX + 16];
  snprintf(full, sizeof(full), "%s%s", STRM_USB_MOUNT, folder);
  char probe[PL_URL_MAX + 24]; /* folder_cover looks next to a file */
  snprintf(probe, sizeof(probe), "%s%sx", full, full[strlen(full) - 1] == '/' ? "" : "/");
  folder_cover(probe, c);
  if (!c->length) folder_embedded_cover(full, c);
  free(folder);
  int fd = -1;
  int64_t offset = c->offset;
  uint32_t length = c->length;
  const char *mime = c->mime;
#if CONFIG_IDF_TARGET_ESP32P4
  if (c->length && (!strcasecmp(c->mime, "image/jpeg") || !strcasecmp(c->mime, "image/jpg"))) {
    char fp[PL_URL_MAX + 8];
    snprintf(fp, sizeof(fp), "%s%.*s", STRM_USB_MOUNT, PL_URL_MAX - 5, c->url + 4);
    uint32_t m = media;
    strm_cover_thumb_prepare(fp, c->offset, c->length, folder_cover_cancelled, &m, &c->thumb);
    if (c->thumb.length && (fd = strm_cover_thumb_open(&c->thumb)) >= 0) {
      offset = sizeof(strm_cover_thumb_t);
      length = c->thumb.length;
      mime = "image/jpeg";
      if (lseek(fd, (off_t)offset, SEEK_SET) != (off_t)offset) {
        close(fd);
        fd = -1;
      }
    }
  }
#endif
  if (fd < 0 && c->length) {
    char fp[PL_URL_MAX + 8];
    snprintf(fp, sizeof(fp), "%s%.*s", STRM_USB_MOUNT, PL_URL_MAX - 5, c->url + 4);
    offset = c->offset;
    length = c->length;
    mime = c->mime;
    fd = open(fp, O_RDONLY);
    if (fd >= 0 && lseek(fd, (off_t)offset, SEEK_SET) != (off_t)offset) {
      close(fd);
      fd = -1;
    }
  }
  enum { CHUNK = 32768, SECTOR = 512 };
  uint8_t *buf = fd >= 0 ? heap_caps_malloc(CHUNK, MALLOC_CAP_SPIRAM) : NULL;
  if (!buf) {
    if (fd >= 0) close(fd);
    free(c);
    strm_usb_release_media();
    httpd_resp_set_hdr(req, "Cache-Control", "max-age=300");
    return httpd_resp_send_404(req);
  }
  httpd_resp_set_type(req, mime);
  httpd_resp_set_hdr(req, "Cache-Control", "max-age=3600");
  uint32_t done = 0;
  while (done < length && strm_usb_media_id() == media) {
    size_t want = length - done < (uint32_t)CHUNK ? length - done : (size_t)CHUNK;
    const uint32_t mis = (uint32_t)((offset + done) % SECTOR); /* FAT reads aligned sectors directly */
    if (mis && want > SECTOR - mis) want = SECTOR - mis;
    const ssize_t n = read(fd, buf, want);
    if (n <= 0 || !cover_sink(req, buf, (size_t)n)) break;
    done += (uint32_t)n;
  }
  free(buf);
  close(fd);
  free(c);
  strm_usb_release_media();
  if (done != length) return ESP_FAIL;
  return httpd_resp_send_chunk(req, NULL, 0);
}

static esp_err_t files_reply(httpd_req_t *req, const char *path, bool deep_list);

static esp_err_t files_handler(httpd_req_t *req) {
  /* in PSRAM: the web server's task has an 8 KB stack */
  char *q = heap_caps_malloc(PL_QUERY_MAX, MALLOC_CAP_SPIRAM);
  char *path = heap_caps_malloc(PL_URL_MAX, MALLOC_CAP_SPIRAM);
  char deep[4] = "";
  if (!q || !path) {
    free(q);
    free(path);
    return httpd_resp_send_500(req);
  }
  strcpy(path, "/");
  if (httpd_req_get_url_query_str(req, q, PL_QUERY_MAX) == ESP_OK) {
    if (httpd_query_key_value(q, "path", path, PL_URL_MAX) == ESP_OK) url_decode(path);
    else strcpy(path, "/");
    (void)httpd_query_key_value(q, "deep", deep, sizeof(deep));
  }
  free(q);
  if (path[0] != '/' || strstr(path, "..")) {
    free(path);
    return httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST, "path");
  }
  const esp_err_t r = files_reply(req, path, deep[0] == '1');
  free(path);
  return r;
}

static esp_err_t files_reply(httpd_req_t *req, const char *path, bool deep_list) {
  strm_usb_status_t u;
  strm_usb_status(&u);
  cJSON *root = cJSON_CreateObject();
  if (!root) return httpd_resp_send_500(req);
  cJSON_AddStringToObject(root, "path", path);
  cJSON_AddStringToObject(root, "usb", u.state);
  if (deep_list) {
    deep_t d = {.groups = cJSON_AddArrayToObject(root, "groups")};
    if (strm_usb_ready() && d.groups) {
      char full[PL_URL_MAX + 8];
      snprintf(full, sizeof(full), "%s%s", STRM_USB_MOUNT, path);
      deep_walk(full, "", 0, &d);
      cJSON_AddNumberToObject(root, "songs", d.songs);
      if (d.more) cJSON_AddBoolToObject(root, "more", true);
    }
    char *s = cJSON_PrintUnformatted(root);
    cJSON_Delete(root);
    if (!s) return httpd_resp_send_500(req);
    httpd_resp_set_type(req, "application/json; charset=utf-8");
    const esp_err_t r = httpd_resp_sendstr(req, s);
    free(s);
    return r;
  }
  cJSON *arr = cJSON_AddArrayToObject(root, "entries");
  if (strm_usb_ready()) {
    char full[PL_URL_MAX + 8];
    snprintf(full, sizeof(full), "%s%s", STRM_USB_MOUNT, path);
    DIR *dir = opendir(full);
    list_entry_t *ents = heap_caps_calloc(PL_LIST_MAX, sizeof(list_entry_t), MALLOC_CAP_SPIRAM);
    enum { FP_LEN = PL_URL_MAX + 8 + 768 }; /* the folder and a whole FAT name */
    char *fp = heap_caps_malloc(FP_LEN, MALLOC_CAP_SPIRAM);
    int n = 0;
    bool more = false;
    if (dir && ents) {
      struct dirent *de;
      while ((de = readdir(dir)) != NULL) {
        if (de->d_name[0] == '.') continue; /* ., .., and the Mac's ._ files */
        if (n == PL_LIST_MAX) {
          more = true;
          break;
        }
        list_entry_t *e = &ents[n];
        if (!(e->name = ps_strdup(de->d_name))) break;
        n++;
        e->dir = de->d_type == DT_DIR;
        e->size = -1;
        if (!e->dir && fp) {
          const bool slash = full[strlen(full) - 1] == '/';
          const int w = snprintf(fp, FP_LEN, "%s%s%s", full, slash ? "" : "/", de->d_name);
          struct stat st;
          if (w > 0 && w < FP_LEN && stat(fp, &st) == 0) e->size = (int64_t)st.st_size;
        }
      }
      qsort(ents, (size_t)n, sizeof(ents[0]), entry_cmp);
      for (int i = 0; i < n && arr; ++i) {
        cJSON *o = cJSON_CreateObject();
        cJSON_AddStringToObject(o, "name", ents[i].name);
        if (ents[i].dir) {
          cJSON_AddBoolToObject(o, "dir", true);
        } else {
          const char *t = file_type(ents[i].name);
          cJSON_AddNumberToObject(o, "size", (double)ents[i].size);
          if (t) cJSON_AddStringToObject(o, "type", t);
          cJSON_AddBoolToObject(o, "play", t != NULL);
        }
        cJSON_AddItemToArray(arr, o);
      }
      if (more) cJSON_AddBoolToObject(root, "more", true);
    } else {
      cJSON_AddStringToObject(root, "error", dir ? "Out of memory" : "No such folder");
    }
    if (dir) closedir(dir);
    ents_free(ents, n);
    free(fp);
  }
  char *s = cJSON_PrintUnformatted(root);
  cJSON_Delete(root);
  if (!s) return httpd_resp_send_500(req);
  httpd_resp_set_type(req, "application/json; charset=utf-8");
  const esp_err_t r = httpd_resp_sendstr(req, s);
  free(s);
  return r;
}

/* ---- playlists of the page ----
 * .m3u8 / .m3u files in /Playlists on the drive, so they stay with the
 * music and other players read them too. GET /api/player/playlists lists
 * them; ?file=<name.m3u8> gives one's entries. POST changes them:
 * {cmd:"create"|"save"|"add"|"delete"|"rename", file, urls, to}. The page
 * writes an entry as its path from the drive's root (/Music/a.flac). */

#define PL_DIR "/Playlists"
#define PL_LISTS_MAX 200

static bool pl_file_ok(const char *f) {
  const size_t n = f ? strlen(f) : 0;
  if (n < 1 || n > 240 || f[0] == '.' || f[0] == ' ') return false; /* bytes: 100 Cyrillic letters fit */
  for (const char *c = f; *c; ++c)
    if ((unsigned char)*c < 0x20 || strchr("/\\:*?\"<>|", *c)) return false;
  const char *dot = strrchr(f, '.');
  return dot && dot != f && (strcasecmp(dot, ".m3u8") == 0 || strcasecmp(dot, ".m3u") == 0);
}

static void pl_path(char *out, size_t len, const char *file) {
  snprintf(out, len, "%s%s/%s", STRM_USB_MOUNT, PL_DIR, file);
}

static bool pl_exists(const char *file) {
  char fp[PL_URL_MAX + 32];
  struct stat st;
  pl_path(fp, sizeof(fp), file);
  return stat(fp, &st) == 0;
}

/* Entries of a playlist file: the lines that are not empty and not #. */
static int pl_count(const char *fp, char *buf, size_t cap) {
  FILE *f = fopen(fp, "rb");
  if (!f) return -1;
  const size_t got = fread(buf, 1, cap, f);
  fclose(f);
  int n = 0;
  bool start = true, entry = false;
  for (size_t i = 0; i < got; ++i) {
    const char c = buf[i];
    if (c == '\n' || c == '\r') {
      n += entry;
      start = true;
      entry = false;
    } else if (start && (c == ' ' || c == '\t')) {
      /* leading blanks */
    } else if (start) {
      start = false;
      entry = c != '#';
    }
  }
  return n + entry;
}

/* Writes a playlist whole: to a .tmp first, then over the old one. */
static esp_err_t pl_write(const char *file, char (*urls)[PL_URL_MAX], int n) {
  char fp[PL_URL_MAX + 32], tmp[PL_URL_MAX + 40];
  mkdir(STRM_USB_MOUNT PL_DIR, 0777); /* there already: EEXIST */
  pl_path(fp, sizeof(fp), file);
  snprintf(tmp, sizeof(tmp), "%s.tmp", fp);
  FILE *f = fopen(tmp, "wb");
  if (!f) return ESP_FAIL;
  bool ok = fputs("#EXTM3U\n", f) >= 0;
  for (int i = 0; ok && i < n; ++i) {
    const char *u = strncmp(urls[i], "usb:", 4) == 0 ? urls[i] + 4 : urls[i];
    ok = fputs(u, f) >= 0 && fputc('\n', f) != EOF;
  }
  ok = fclose(f) == 0 && ok;
  if (ok) {
    unlink(fp);
    ok = rename(tmp, fp) == 0;
  }
  if (!ok) unlink(tmp);
  return ok ? ESP_OK : ESP_FAIL;
}

static int pl_cmp(const void *a, const void *b) {
  return strcasecmp((const char *)a, (const char *)b);
}

static esp_err_t pl_send(httpd_req_t *req, cJSON *root) {
  char *s = cJSON_PrintUnformatted(root);
  cJSON_Delete(root);
  if (!s) return httpd_resp_send_500(req);
  httpd_resp_set_type(req, "application/json; charset=utf-8");
  const esp_err_t r = httpd_resp_sendstr(req, s);
  free(s);
  return r;
}

static esp_err_t playlists_get_handler(httpd_req_t *req) {
  char file[256] = "";
  char *q = heap_caps_malloc(PL_QUERY_MAX, MALLOC_CAP_SPIRAM);
  if (q && httpd_req_get_url_query_str(req, q, PL_QUERY_MAX) == ESP_OK &&
      httpd_query_key_value(q, "file", file, sizeof(file)) == ESP_OK)
    url_decode(file);
  free(q);
  strm_usb_status_t u;
  strm_usb_status(&u);
  cJSON *root = cJSON_CreateObject();
  if (!root) return httpd_resp_send_500(req);
  cJSON_AddStringToObject(root, "usb", u.state);
  cJSON_AddNumberToObject(root, "max", PL_QUEUE_MAX);
  if (!strm_usb_ready()) return pl_send(req, root);
  if (file[0]) { /* one playlist's entries */
    if (!pl_file_ok(file)) {
      cJSON_Delete(root);
      return httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST, "Not a playlist name");
    }
    char url[PL_URL_MAX];
    snprintf(url, sizeof(url), "usb:%s/%s", PL_DIR, file);
    char (*list)[PL_URL_MAX] = heap_caps_calloc(PL_QUEUE_MAX, PL_URL_MAX, MALLOC_CAP_SPIRAM);
    bool *missing = heap_caps_calloc(PL_QUEUE_MAX, sizeof(bool), MALLOC_CAP_SPIRAM);
    const int n = list && missing ? m3u_parse(url, list, missing, PL_QUEUE_MAX) : -1;
    cJSON_AddStringToObject(root, "file", file);
    if (n < 0) {
      cJSON_AddStringToObject(root, "error", list && missing ? "No such playlist" : "Out of memory");
    } else {
      cJSON *arr = cJSON_AddArrayToObject(root, "entries");
      for (int i = 0; arr && i < n; ++i) {
        cJSON *o = cJSON_CreateObject();
        cJSON_AddStringToObject(o, "url", list[i]);
        if (missing[i]) cJSON_AddBoolToObject(o, "missing", true);
        cJSON_AddItemToArray(arr, o);
      }
    }
    free(list);
    free(missing);
    return pl_send(req, root);
  }
  /* the list of playlists, by name */
  cJSON *arr = cJSON_AddArrayToObject(root, "playlists");
  char (*names)[256] = heap_caps_calloc(PL_LISTS_MAX, 256, MALLOC_CAP_SPIRAM);
  char *buf = heap_caps_malloc(PL_M3U_MAX, MALLOC_CAP_SPIRAM);
  DIR *dir = names && buf ? opendir(STRM_USB_MOUNT PL_DIR) : NULL;
  int n = 0;
  if (dir) {
    struct dirent *de;
    while ((de = readdir(dir)) != NULL && n < PL_LISTS_MAX)
      if (de->d_type != DT_DIR && pl_file_ok(de->d_name))
        strlcpy(names[n++], de->d_name, 256);
    closedir(dir);
    qsort(names, (size_t)n, 256, pl_cmp);
  }
  for (int i = 0; arr && i < n; ++i) {
    char fp[PL_URL_MAX + 32];
    pl_path(fp, sizeof(fp), names[i]);
    cJSON *o = cJSON_CreateObject();
    cJSON_AddStringToObject(o, "file", names[i]);
    cJSON_AddNumberToObject(o, "count", pl_count(fp, buf, PL_M3U_MAX));
    cJSON_AddItemToArray(arr, o);
  }
  free(names);
  free(buf);
  return pl_send(req, root);
}

static esp_err_t pl_fail(httpd_req_t *req, cJSON *j, const char *why) {
  cJSON_Delete(j);
  return httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST, why);
}

static esp_err_t playlists_post_handler(httpd_req_t *req) {
  if (!web_admin_ok(req)) return ESP_OK;
  enum { BODY_MAX = PL_QUEUE_MAX * PL_URL_MAX + 512 };
  if (req->content_len > BODY_MAX) return httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST, "Too long");
  char *body = heap_caps_malloc((size_t)req->content_len + 1U, MALLOC_CAP_SPIRAM);
  if (!body) return httpd_resp_send_500(req);
  if (web_recv_json(req, body, (size_t)req->content_len + 1U) != ESP_OK) {
    free(body);
    return httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST, "No body");
  }
  cJSON *j = cJSON_Parse(body);
  free(body);
  if (!j) return httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST, "Not JSON");
  if (!strm_usb_ready()) return pl_fail(req, j, "No USB drive");
  const cJSON *cmd = cJSON_GetObjectItem(j, "cmd"), *jf = cJSON_GetObjectItem(j, "file");
  const cJSON *urls = cJSON_GetObjectItem(j, "urls"), *to = cJSON_GetObjectItem(j, "to");
  if (!cJSON_IsString(cmd) || !cJSON_IsString(jf) || !pl_file_ok(jf->valuestring))
    return pl_fail(req, j, "Not a playlist name");
  const char *c = cmd->valuestring, *file = jf->valuestring;
  char fp[PL_URL_MAX + 32];
  pl_path(fp, sizeof(fp), file);
  esp_err_t err = ESP_OK;
  if (strcmp(c, "delete") == 0) {
    if (unlink(fp) != 0) return pl_fail(req, j, "No such playlist");
  } else if (strcmp(c, "rename") == 0) {
    if (!cJSON_IsString(to) || !pl_file_ok(to->valuestring)) return pl_fail(req, j, "Not a playlist name");
    if (strcasecmp(to->valuestring, file) != 0 && pl_exists(to->valuestring))
      return pl_fail(req, j, "A playlist with that name exists");
    char tp[PL_URL_MAX + 32];
    pl_path(tp, sizeof(tp), to->valuestring);
    if (rename(fp, tp) != 0) return pl_fail(req, j, "Not renamed");
  } else if (strcmp(c, "create") == 0 || strcmp(c, "save") == 0 || strcmp(c, "add") == 0) {
    const bool create = strcmp(c, "create") == 0, add = strcmp(c, "add") == 0;
    if (create && pl_exists(file)) return pl_fail(req, j, "A playlist with that name exists");
    const int m = cJSON_IsArray(urls) ? cJSON_GetArraySize(urls) : 0;
    char (*list)[PL_URL_MAX] = heap_caps_calloc(PL_QUEUE_MAX, PL_URL_MAX, MALLOC_CAP_SPIRAM);
    bool *missing = heap_caps_calloc(PL_QUEUE_MAX, sizeof(bool), MALLOC_CAP_SPIRAM);
    if (!list || !missing) {
      free(list);
      free(missing);
      return pl_fail(req, j, "Out of memory");
    }
    int n = 0;
    if (add) { /* what is there, then the new ones */
      char url[PL_URL_MAX];
      snprintf(url, sizeof(url), "usb:%s/%s", PL_DIR, file);
      n = m3u_parse(url, list, missing, PL_QUEUE_MAX);
      if (n < 0) n = 0; /* a new one */
    }
    bool ok = n + m <= PL_QUEUE_MAX;
    for (int i = 0; ok && i < m; ++i) {
      const cJSON *e = cJSON_GetArrayItem(urls, i);
      ok = cJSON_IsString(e) && url_ok(e->valuestring);
      if (ok) strlcpy(list[n++], e->valuestring, PL_URL_MAX);
    }
    if (ok) err = pl_write(file, list, n);
    free(list);
    free(missing);
    if (!ok) return pl_fail(req, j, n + m > PL_QUEUE_MAX ? "The playlist is full (500 songs)" : "Not a file the player takes");
    if (err != ESP_OK) return pl_fail(req, j, "Not written to the drive");
  } else {
    return pl_fail(req, j, "Unknown command");
  }
  cJSON_Delete(j);
  cJSON *root = cJSON_CreateObject();
  if (!root) return httpd_resp_send_500(req);
  cJSON_AddBoolToObject(root, "success", true);
  return pl_send(req, root);
}
#endif

/* The Speakers page's player controls (web/player.js). */
extern const uint8_t web_player_js_start[] asm("_binary_web_player_js_start");
extern const uint8_t web_player_js_end[] asm("_binary_web_player_js_end");

static esp_err_t player_js_handler(httpd_req_t *req) {
  httpd_resp_set_type(req, "application/javascript");
  httpd_resp_set_hdr(req, "Cache-Control", "no-cache");
  return httpd_resp_send(req, (const char *)web_player_js_start,
                         web_player_js_end - web_player_js_start);
}

void strm_player_register_web(httpd_handle_t server) {
  /* /api/player/cover?id=N: the browser keeps a cover a day, so the numbers
   * start somewhere new after every restart, never at an old track's id */
  s_cover_id = esp_random();
  s_metadata_jobs = xQueueCreate(1, sizeof(metadata_job_t));
  if (s_metadata_jobs &&
      xTaskCreatePinnedToCoreWithCaps(metadata_task, "strm_player_meta", 8192, NULL,
                                     2, NULL, PL_WORKER_CORE,
                                     MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT) != pdPASS) {
    vQueueDelete(s_metadata_jobs);
    s_metadata_jobs = NULL;
  }
  if (!s_metadata_jobs) ESP_LOGW(TAG, "metadata worker unavailable");
  const httpd_uri_t uris[] = {
      {.uri = "/api/player", .method = HTTP_GET, .handler = status_handler},
      {.uri = "/api/player", .method = HTTP_POST, .handler = control_handler},
      {.uri = "/player.js", .method = HTTP_GET, .handler = player_js_handler},
      {.uri = "/api/player/cover", .method = HTTP_GET, .handler = cover_handler},
      {.uri = "/api/player/nas", .method = HTTP_POST, .handler = strm_nas_handler},
#if CONFIG_STREAMER_USB_PLAYER_USB
      {.uri = "/api/player/files", .method = HTTP_GET, .handler = files_handler},
      {.uri = "/api/player/playlists", .method = HTTP_GET, .handler = playlists_get_handler},
      {.uri = "/api/player/playlists", .method = HTTP_POST, .handler = playlists_post_handler},
#endif
  };
  for (size_t i = 0; i < sizeof(uris) / sizeof(uris[0]); ++i) {
    const esp_err_t err = httpd_register_uri_handler(server, &uris[i]);
    if (err != ESP_OK)
      ESP_LOGE(TAG, "web handler %s not registered: %s (max_uri_handlers?)", uris[i].uri,
               esp_err_to_name(err));
  }
}
