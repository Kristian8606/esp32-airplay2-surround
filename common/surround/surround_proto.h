#pragma once

/* Streamer <-> speaker control link (one TCP connection per speaker).
 *
 * The speaker finds the Streamer by mDNS (_apsurround._tcp) and connects.
 * Every frame is [u16 big-endian length of type+payload][u8 type][payload].
 * Payloads are the packed structs below; both ends are ESP32-S3 built from
 * this tree, so they share layout and byte order. HELLO carries the protocol
 * version; a speaker whose version differs does not join (the Streamer may
 * first send it FW_UPDATE, see SURROUND_PROTO_FW_UPDATE).
 *
 * Streamer -> speaker messages are the sound_engine.h calls RTSP makes on
 * the Streamer, with the same arguments; the speaker makes the same calls
 * locally. The audio stream travels on a separate TCP connection
 * (strm_relay.c connects to the port in START_RESULT), so a backlog of audio
 * never delays a command. */

#include <assert.h>
#include <stdbool.h>
#include <stdint.h>

#include "sdkconfig.h"
#include "surround_route.h"

#define SURROUND_PROTO_VERSION_SWEEPS 12

#if defined(CONFIG_AIRPLAY_SURROUND_PLAYER_STREAMS) && CONFIG_AIRPLAY_SURROUND_PLAYER_STREAMS
/* 13: USB player lanes (surround_player_formats.h) and SET_ALAC_CONFIG. Only
 * with the option (on by default), on both sides: a speaker that cannot play
 * the player's lanes does not join a Streamer that sends them, and gets the
 * Streamer's firmware through FW_UPDATE as for any version change.
 * 14: Room EQ's sweeps as REW's (docs/room-eq-design.md): CAL_PLAY carries the
 * sweep's length, range and RMS level, and pink noise for Check levels.
 * 15: REW measuring mode (docs/calibration.md, Set up with REW): SET_MEASURE and
 * STATUS.measure_*. Built on 13, so with the same option.
 * 16: the front speakers' high-pass matching the subwoofer's crossover and
 * the output polarity (CONFIG, SET_CONFIG).
 * 17: while a speaker plays CAL_PLAY (its link task plays, it reads nothing),
 * the Streamer sends it no TIME and no PING, and the speaker counts its link
 * timeout from the end of the play. Before, 20 s of sweeps (a bi-amp
 * speaker's alignment) filled the speaker's receive queue with TIME, TCP
 * backed off, and the speaker dropped the link 6 s after the play.
 * 18: Front Left and Front Right on one board, and the player's lanes with
 * the two channels of a pair (surround_player_formats.h). */
#define SURROUND_PROTO_VERSION   18
#define SURROUND_PROTO_ROOMEQ    1
#define SURROUND_PROTO_MEASURE   1
#else
#define SURROUND_PROTO_VERSION   SURROUND_PROTO_VERSION_SWEEPS
#endif
/* The first version whose speakers install firmware from the Streamer
 * (FW_UPDATE). A Streamer keeps updating a speaker of any version from this
 * one on, also when their versions differ: HELLO and FW_UPDATE never change
 * layout, so a later protocol can always bring older speakers up to it. */
#define SURROUND_PROTO_FW_UPDATE 9
#define SURROUND_STR_(x)         #x
#define SURROUND_STR(x)          SURROUND_STR_(x)
#define SURROUND_HELLO_MAGIC     0x53524e44U /* "SRND" */
#define SURROUND_MDNS_SERVICE    "_apsurround"
#define SURROUND_MDNS_PROTO      "_tcp"
#define SURROUND_CONTROL_PORT    7100U
#define SURROUND_MAX_SPEAKERS    8U
/* Largest payload of any message; frames are bounded by it. */
#define SURROUND_MAX_PAYLOAD     64U

/* Liveness: the Streamer sends PING every interval and the speaker answers
 * PONG; either side drops the link after the timeout without traffic. */
#define SURROUND_PING_INTERVAL_MS 2000U
#define SURROUND_LINK_TIMEOUT_MS  6000U
/* During a stream both sides wait this long instead: a Wi-Fi dropout of a
 * few seconds must not cost a speaker the rest of the stream (it could only
 * join again at the next FLUSH). Meanwhile the speaker plays its buffer on
 * the last timeline (PTP_EXTERNAL_CARRY_NS in ptp_clock.c). */
#define SURROUND_LINK_TIMEOUT_STREAM_MS 20000U

/* Sender time: the Streamer sends TIME at the sender's PTP Sync rate. Both
 * ends are stations of the same Wi-Fi access point, so they share its TSF
 * (802.11 beacon timer): the Streamer says "sender PTP time P is TSF T, and
 * runs at 1 + rate against the TSF" (apple_clock), and the speaker turns T
 * into its own clock through its own TSF reading. The transport delay of the
 * message does not enter the result. */
#define SURROUND_TIME_INTERVAL_MS 125U
#define SURROUND_STATUS_MS        2000U

/* sound_stream_t values, for code that does not include
 * sound_engine.h. */
#define SURROUND_STREAM_REALTIME 96U
#define SURROUND_STREAM_BUFFERED 103U

typedef enum {
  /* speaker -> Streamer */
  SURROUND_MSG_HELLO = 0x01,
  SURROUND_MSG_START_RESULT = 0x02,
  SURROUND_MSG_PONG = 0x03,
  SURROUND_MSG_CONFIG = 0x04, /* after HELLO and after every SET_CONFIG */
  SURROUND_MSG_STATUS = 0x05, /* what it plays, every SURROUND_STATUS_MS */
  SURROUND_MSG_CAL_RESULT = 0x06, /* answer to CAL_PLAY */
  /* After every CONFIG, from speakers that can drive two speakers, one per
   * amplifier output. Added within version 17: a Streamer that does not know
   * it skips it, and a speaker that never sends it gets no SET_OUTPUTS. */
  SURROUND_MSG_OUTPUTS = 0x07,

  /* Streamer -> speaker: sound_engine.h calls */
  SURROUND_MSG_SET_STREAM_TYPE = 0x10,
  SURROUND_MSG_SET_FORMAT = 0x11,
  SURROUND_MSG_SET_ENCRYPTION = 0x12,
  SURROUND_MSG_START_BUFFERED = 0x13,
  SURROUND_MSG_STOP = 0x14,
  SURROUND_MSG_SET_VOLUME = 0x15,
  SURROUND_MSG_SEEK_FLUSH = 0x16,
  SURROUND_MSG_DEFERRED_FLUSH = 0x17,
  SURROUND_MSG_IMMEDIATE_FLUSH = 0x18,
  SURROUND_MSG_PAUSE = 0x19,
  SURROUND_MSG_SET_PLAYING = 0x1a,
  SURROUND_MSG_SET_ANCHOR = 0x1b,
  SURROUND_MSG_SET_PLAYOUT_LATENCY = 0x1c,
  /* Realtime (type 96) ALAC: the UDP packets go through strm_rt_relay.c. */
  SURROUND_MSG_START_STREAM = 0x1d,      /* answered by START_RESULT */
  SURROUND_MSG_SET_CLIENT_CONTROL = 0x1e, /* NACKs go to the Streamer */
  SURROUND_MSG_REALTIME_FLUSH_TO_RTP = 0x1f,
  SURROUND_MSG_REALTIME_FLUSH_WAIT_ANCHOR = 0x20,
  SURROUND_MSG_REALTIME_ANCHOR = 0x21,
  /* USB player (version 13): the ALACSpecificConfig of the lane encoder,
   * before START_BUFFERED. Optional: without it the speaker builds the
   * reference cookie (pb/mb/kb 40/10/14) as for every ALAC stream. */
  SURROUND_MSG_SET_ALAC_CONFIG = 0x22,

  /* Streamer -> speaker: link */
  SURROUND_MSG_PING = 0x30,
  SURROUND_MSG_TIME = 0x31,
  /* Streamer -> speaker: its own settings (Streamer web page) */
  SURROUND_MSG_SET_CONFIG = 0x32,
  /* Streamer -> speaker: room calibration (strm_calib.c) */
  SURROUND_MSG_CAL_PLAY = 0x33,
  /* Streamer -> speaker: install the firmware the Streamer holds (strm_fw.c).
   * Type and layout are fixed for good (SURROUND_PROTO_FW_UPDATE). */
  SURROUND_MSG_FW_UPDATE = 0x34,
  /* Streamer -> speaker: REW measuring mode (version 15, strm_rew.c) */
  SURROUND_MSG_SET_MEASURE = 0x35,
  /* Streamer -> speaker: two speakers on one board (see OUTPUTS) */
  SURROUND_MSG_SET_OUTPUTS = 0x36,
} surround_msg_type_t;

/* Fixed for good, like FW_UPDATE: a Streamer reads it from speakers of any
 * protocol version. */
typedef struct __attribute__((packed)) {
  uint32_t magic;
  uint16_t version;
  uint8_t mac[6];
  int8_t channel;     /* aac_speaker_t the speaker plays, -1 = mono mix */
  char name[24];      /* device name, NUL-terminated */
  char firmware[24];  /* esp_app_desc_t version, NUL-terminated */
} surround_hello_t;

typedef struct __attribute__((packed)) {
  int32_t err;   /* esp_err_t of the start call */
  uint16_t port; /* buffered: the speaker's TCP audio port, 0 otherwise */
  uint16_t rt_data_port;    /* realtime: the speaker's UDP ports */
  uint16_t rt_control_port;
} surround_start_result_t;

typedef struct __attribute__((packed)) {
  uint16_t port; /* the Streamer's realtime control port (its IP is the link's) */
} surround_client_control_t;

typedef struct __attribute__((packed)) {
  uint32_t rtp;
} surround_realtime_flush_t;

/* A realtime SETRATEANCHORTIME in the sender's clock; the speaker maps it to
 * its own clock exactly as RTSP on the Streamer maps it to the Streamer's. */
typedef struct __attribute__((packed)) {
  uint64_t clock_id;
  uint64_t remote_ptp_ns;
  uint32_t rtp_time;
} surround_realtime_anchor_t;

typedef struct __attribute__((packed)) {
  uint8_t stream_type; /* sound_stream_t */
} surround_stream_type_t;

/* The 24-byte ALACSpecificConfig, big-endian fields as in the MP4 'alac'
 * atom: frameLength(4) compatibleVersion(1) bitDepth(1) pb mb kb (1 each)
 * numChannels(1) maxRun(2) maxFrameBytes(4) avgBitRate(4) sampleRate(4). */
typedef struct __attribute__((packed)) {
  uint8_t config[24];
} surround_alac_config_t;

typedef struct __attribute__((packed)) {
  char codec[16];
  int32_t sample_rate;
  int32_t channels;
  int32_t bits_per_sample;
  int32_t frame_size;
} surround_format_t;

typedef struct __attribute__((packed)) {
  uint8_t type; /* sound_cipher_kind_t */
  uint8_t key_len;
  uint8_t key[32];
  uint8_t iv[16];
} surround_encryption_t;

typedef struct __attribute__((packed)) {
  int32_t volume_q15;
} surround_volume_t;

typedef struct __attribute__((packed)) {
  uint32_t from_seq;
  uint32_t from_ts;
  uint32_t until_seq;
  uint32_t until_ts;
  uint8_t timestamps_valid;
} surround_deferred_flush_t;

typedef struct __attribute__((packed)) {
  uint32_t until_seq;
  uint32_t until_ts;
} surround_immediate_flush_t;

typedef struct __attribute__((packed)) {
  uint8_t playing;
} surround_playing_t;

typedef struct __attribute__((packed)) {
  uint64_t clock_id;
  uint64_t network_time_ns;
  uint32_t rtp_time;
} surround_anchor_t;

typedef struct __attribute__((packed)) {
  uint32_t latency_samples;
} surround_playout_latency_t;

#define SURROUND_TIME_PTP_VALID  0x01U /* ptp_ns and the clock ids are set */
#define SURROUND_TIME_PTP_LOCKED 0x02U /* the Streamer's PTP lock */
#define SURROUND_TIME_REALTIME   0x04U /* realtime-mode estimate (type 96) */

typedef struct __attribute__((packed)) {
  /* The Streamer's TSF (ns) at one instant, from its smoothed TSF fit. */
  int64_t tsf_ns;
  /* The sender's PTP time at the same instant: the Streamer's smooth line
   * (apple_clock), not its raw estimate. */
  int64_t ptp_ns;
  uint64_t source_clock_id;
  uint64_t grandmaster_clock_id;
  /* Of the Streamer's PTP estimate, at most how long its line has been ready
   * (0 before: speakers start on it only past their PTP readiness). */
  uint32_t mastership_age_ms;
  uint32_t sample_count;
  uint8_t bssid[6]; /* the access point whose TSF this is */
  uint8_t flags;    /* SURROUND_TIME_* */
  /* The line's rate, d(ptp)/d(tsf) - 1 in ppb: the speaker carries the time
   * forward between messages with it. */
  int32_t rate_ppb;
  uint16_t epoch; /* changes when the line steps */
} surround_time_t;

/* A speaker's own settings, kept in its NVS. The Streamer web page shows and
 * edits them; the speaker applies a change at once and answers CONFIG. */
#define SURROUND_TRIM_MIN_DB10  (-300) /* level trim, tenths of a dB */
#define SURROUND_TRIM_MAX_DB10  0
#define SURROUND_DELAY_MIN_US   0      /* extra delay, e.g. distance */
#define SURROUND_DELAY_MAX_US   50000
/* Subwoofer crossover: the low-pass a speaker in the subwoofer role puts on
 * what it plays (the mix of a stereo source, the LFE channel of 5.1/7.1),
 * Linkwitz-Riley 24 dB/octave. 0 = off; other roles ignore it. */
#define SURROUND_LOWPASS_OFF        0
#define SURROUND_LOWPASS_MIN_HZ     40
#define SURROUND_LOWPASS_MAX_HZ     250
#define SURROUND_LOWPASS_DEFAULT_HZ 120
/* Subwoofer LFE gain for 5.1/7.1 in dB: the 10 dB the LFE channel is mixed
 * below the others (Dolby/DTS in-band gain). Stereo is not affected. */
#define SURROUND_LFE_GAIN_MAX_DB     10
#define SURROUND_LFE_GAIN_DEFAULT_DB 10

typedef struct __attribute__((packed)) {
  int8_t channel;      /* aac_speaker_t, -1 = mono mix */
  int16_t trim_db10;
  int32_t delay_us;
  uint8_t multichannel; /* built with CONFIG_AIRPLAY_MULTICHANNEL */
  uint16_t lowpass_hz;  /* subwoofer crossover, SURROUND_LOWPASS_* */
  uint8_t lfe_gain_db;  /* subwoofer LFE gain, 0 .. SURROUND_LFE_GAIN_MAX_DB */
  uint8_t invert;       /* output polarity flipped (saved on the speaker) */
  uint16_t highpass_hz; /* front high-pass in use, 0 = full range */
} surround_config_t;

#define SURROUND_SET_CHANNEL 0x01U
#define SURROUND_SET_TRIM    0x02U
#define SURROUND_SET_DELAY   0x04U
#define SURROUND_SET_LOWPASS 0x08U
#define SURROUND_SET_LFE_GAIN 0x10U
#define SURROUND_SET_INVERT   0x20U
/* The front speakers' high-pass (L, R, mono mix; other roles ignore it), set
 * by the Streamer to the subwoofer's crossover while a subwoofer is there.
 * Stereo sources only; not saved, the Streamer sends it on every link. */
#define SURROUND_SET_HIGHPASS 0x40U
/* TRIM and DELAY are the right output's: a second speaker's (OUTPUTS). Only to
 * a speaker that says SURROUND_OUTPUTS_EACH. */
#define SURROUND_SET_RIGHT    0x80U

typedef struct __attribute__((packed)) {
  uint8_t fields; /* SURROUND_SET_*: which of the values below to apply */
  int8_t channel;
  int16_t trim_db10;
  int32_t delay_us;
  uint16_t lowpass_hz;
  uint8_t lfe_gain_db;
  uint8_t invert;
  uint16_t highpass_hz; /* 0 or SURROUND_LOWPASS_MIN_HZ .. _MAX_HZ */
} surround_set_config_t;

/* Two speakers on one board: CONFIG's channel, trim and delay are the left
 * amplifier output's, these the right one's. A role set with SET_CONFIG
 * alone goes back to one speaker on both outputs. */
#define SURROUND_OUTPUTS_BIAMP 0x01U /* woofer and tweeter: no second speaker */
/* Each output's speaker is measured and set by itself: SURROUND_SET_RIGHT,
 * SURROUND_CAL_LEFT / _RIGHT, SURROUND_MEASURE_WAY_LEFT / _RIGHT, and its EQ
 * by role (GET and POST /api/eq?role=). */
#define SURROUND_OUTPUTS_EACH  0x02U
/* A new board: both outputs are silent until the user chooses, on the
 * speaker's EQ page, what is wired to them. */
#define SURROUND_OUTPUTS_SILENT  0x04U
/* The saved EQ could not be used: no filters (bi-amp: the crossover only). */
#define SURROUND_OUTPUTS_EQ_LOST 0x08U
/* The amplifier's outputs are joined (PBTL): it plays the left channel only,
 * so neither bi-amp nor a second speaker. */
#define SURROUND_OUTPUTS_PBTL    0x10U

/* Two speakers a board can play, in either order (surround_route.h). */
static inline bool surround_pair_valid(int a, int b) { return surround_pair_index(a, b) >= 0; }

typedef struct __attribute__((packed)) {
  int8_t second; /* aac_speaker_t, or SURROUND_ROLE_NONE */
  int16_t trim_db10;
  int32_t delay_us;
  uint8_t flags; /* SURROUND_OUTPUTS_* */
} surround_outputs_t;

/* The whole setting at once, so no half of it is ever heard. The speaker
 * takes it only for a pair it can play (surround_route.h), without bi-amp and
 * with an amplifier that has two channels; it answers CONFIG and OUTPUTS in
 * every case. */
typedef struct __attribute__((packed)) {
  int8_t channel;
  int8_t second;
  int16_t trim_db10;
  int16_t second_trim_db10;
  int32_t delay_us;
  int32_t second_delay_us;
} surround_set_outputs_t;

#define SURROUND_STATUS_ACTIVE    0x01U /* a stream is started */
#define SURROUND_STATUS_PLAYING   0x02U
#define SURROUND_STATUS_SYNC      0x04U /* sync_us/servo_ppm are valid */
#define SURROUND_STATUS_MC        0x08U /* multichannel decode: label valid */
#define SURROUND_STATUS_TIME      0x10U /* sender time from the Streamer */
/* The speaker's amplifier (TAS5805M builds): a warning (over-temperature
 * warning), and an error that keeps it silent (it did not answer, or a
 * fault). Free bits before: an older Streamer ignores them. */
#define SURROUND_STATUS_AMP_WARN  0x20U
#define SURROUND_STATUS_AMP_FAULT 0x40U

/* What a speaker plays, for the Streamer web page. */
typedef struct __attribute__((packed)) {
  uint8_t flags;           /* SURROUND_STATUS_* */
  uint8_t stream_type;     /* SURROUND_STREAM_*, 0 = none */
  char codec[6];           /* "AAC", "ALAC" */
  uint32_t sample_rate;
  uint8_t bits;            /* bits per sample of the stream */
  uint8_t stream_channels; /* channels in the stream (8 = 7.1) */
  int8_t output_channel;   /* decoded channel played, -1 = mix */
  char label[10];          /* decoder's name for it, e.g. "front #1" */
  int32_t sync_us;
  int16_t servo_ppm;
  uint16_t fifo_used_kib;
  uint16_t fifo_capacity_kib;
  uint16_t tsf_rms_ns10;   /* TSF fit residual, units of 10 ns */
#if defined(SURROUND_PROTO_MEASURE)
  /* REW mode: samples above full scale since the last STATUS (saturating)
   * and their highest peak, tenths of a dB above full scale. */
  uint16_t measure_clips;
  uint16_t measure_peak_db10;
#endif
  /* The access point's signal as the speaker hears it, dBm (0 = unknown).
   * Added last: a STATUS without it (an older speaker) is
   * SURROUND_STATUS_LEN_NO_RSSI bytes, and the Streamer takes both. */
  int8_t rssi_dbm;
} surround_status_t;
#define SURROUND_STATUS_LEN_NO_RSSI (sizeof(surround_status_t) - 1U)

/* REW measuring mode (SURROUND_MSG_SET_MEASURE, version 15). Every speaker
 * gets it, the one that plays with play = 1. A stereo source plays as L+R
 * (not halved) on both outputs; a speaker with play = 0 is silent but stays
 * in the stream and in sync. Nothing is saved: active = 0, a lost link or a
 * restart bring every setting back. Loudness and the LFE limiter are off. */
#define SURROUND_MEASURE_WAY_FULL    0U
#define SURROUND_MEASURE_WAY_WOOFER  1U
#define SURROUND_MEASURE_WAY_TWEETER 2U
/* Two speakers on one board: only the one on this output */
#define SURROUND_MEASURE_WAY_LEFT    3U
#define SURROUND_MEASURE_WAY_RIGHT   4U

typedef struct __attribute__((packed)) {
  uint8_t active;
  uint8_t play;           /* this speaker plays */
  uint8_t way;            /* SURROUND_MEASURE_WAY_*: bi-amp, or two speakers */
  uint8_t eq_on;          /* 0: no preamp and filters (the crossover stays) */
  uint8_t invert_tweeter; /* bi-amp: tweeter polarity flipped */
} surround_measure_t;

/* Room calibration. The speaker plays CAL_CHIRP_BURSTS test chirps
 * (cal_chirp.h) through its EQ while the Streamer records its microphone, and
 * answers when each chirp left the speaker, on the access point's TSF (output
 * latency included). The Streamer finds the chirps in the recording: the
 * difference is the sound's travel time. Only between streams.
 *
 * Room EQ: a sweep (cal_chirp.h) instead, for one speaker's frequency
 * response. SURROUND_CAL_RAW plays it without the speaker's EQ, preamp,
 * polarity and delay: only a bi-amp crossover (which protects the tweeter)
 * and the subwoofer's low-pass stay. SURROUND_CAL_PER_WAY: a bi-amp speaker
 * plays one sweep per driver, tweeter first, the other output silent; the
 * speaker chooses (it alone knows its outputs) and says so in way[]. */
#define SURROUND_CAL_BURSTS_MAX 6
#define SURROUND_CAL_RAW        0x01U
#define SURROUND_CAL_PER_WAY    0x02U
/* With PER_WAY on a bi-amp speaker (version 14, Room EQ): after the tweeter
 * and the woofer also both drivers together, in the same playback; repeats
 * take turns (tweeter, woofer, both, tweeter, ...). */
#define SURROUND_CAL_ALL_WAYS   0x04U
/* Two speakers on one board: only the one on this output plays. */
#define SURROUND_CAL_LEFT       0x08U
#define SURROUND_CAL_RIGHT      0x10U

typedef struct __attribute__((packed)) {
  uint8_t seq;      /* echoed in CAL_RESULT */
  uint8_t kind;     /* cal_chirp_kind_t */
  int8_t level_db;  /* chirp peak, dB below full scale */
  uint8_t bursts;   /* 1 .. SURROUND_CAL_BURSTS_MAX (per way: ignored) */
  uint8_t flags;    /* SURROUND_CAL_* */
#if defined(SURROUND_PROTO_ROOMEQ)
  /* Version 14, Room EQ as REW: a sweep of sweep_ms (cal_sweep_custom) for
   * lo_hz .. hi_hz, or with kind CAL_NOISE_PINK the pink noise; both at
   * level_rms_db10 (RMS, tenths of a dB below full scale; a sine sweep's
   * peak is 3 dB above it) instead of level_db. Repeats: bursts sweeps (or,
   * per way, bursts per driver, the drivers taking turns). sweep_ms = 0
   * with a sweep kind: its fixed sweep, as before. */
  uint16_t sweep_ms;
  uint16_t lo_hz;
  uint16_t hi_hz;
  int16_t level_rms_db10;
#endif
} surround_cal_play_t;

/* way[] of CAL_RESULT: the outputs that played (left, right) and, with
 * bi-amp, which driver is on them. */
#define SURROUND_CAL_WAY_LEFT    0x01U
#define SURROUND_CAL_WAY_RIGHT   0x02U
#define SURROUND_CAL_WAY_TWEETER 0x04U
#define SURROUND_CAL_WAY_WOOFER  0x08U

typedef struct __attribute__((packed)) {
  uint8_t seq;
  uint8_t n;        /* valid entries of emit_tsf_ns and way */
  int16_t err;      /* esp_err_t */
  int64_t emit_tsf_ns[SURROUND_CAL_BURSTS_MAX];
  uint8_t way[SURROUND_CAL_BURSTS_MAX];
} surround_cal_result_t;

/* The speaker fetches the image over HTTP from the Streamer's web server at
 * the link's address (GET SURROUND_FW_PATH), checks size and SHA-256,
 * installs it and restarts; it comes back with the new firmware in HELLO. */
#define SURROUND_FW_PATH "/api/speakers/firmware.bin"
typedef struct __attribute__((packed)) {
  uint32_t size;
  uint16_t http_port;
  uint8_t sha256[32];
} surround_fw_update_t;

static_assert(sizeof(surround_hello_t) <= SURROUND_MAX_PAYLOAD, "hello");
static_assert(sizeof(surround_hello_t) == 61, "HELLO layout is fixed");
static_assert(sizeof(surround_fw_update_t) == 38, "FW_UPDATE layout is fixed");
static_assert(sizeof(surround_cal_result_t) <= SURROUND_MAX_PAYLOAD,
              "cal result");
static_assert(sizeof(surround_cal_play_t) <= SURROUND_MAX_PAYLOAD, "cal play");
static_assert(sizeof(surround_status_t) <= SURROUND_MAX_PAYLOAD, "status");
static_assert(sizeof(surround_measure_t) <= SURROUND_MAX_PAYLOAD, "measure");
static_assert(sizeof(surround_config_t) <= SURROUND_MAX_PAYLOAD, "config");
static_assert(sizeof(surround_set_outputs_t) <= SURROUND_MAX_PAYLOAD, "outputs");
static_assert(sizeof(surround_time_t) <= SURROUND_MAX_PAYLOAD, "time");
static_assert(sizeof(surround_format_t) <= SURROUND_MAX_PAYLOAD, "format");
static_assert(sizeof(surround_alac_config_t) == 24, "ALACSpecificConfig");
static_assert(sizeof(surround_encryption_t) <= SURROUND_MAX_PAYLOAD, "key");
static_assert(sizeof(surround_deferred_flush_t) <= SURROUND_MAX_PAYLOAD,
              "flush");
static_assert(sizeof(surround_anchor_t) <= SURROUND_MAX_PAYLOAD, "anchor");
