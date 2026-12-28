#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "esp_err.h"
#include "surround_proto.h"

/* Streamer registry of the speakers' control links.
 *
 * Starts the control listener (SURROUND_CONTROL_PORT), advertises it by mDNS
 * and runs one task that accepts speakers, reads HELLO/PONG/START_RESULT and
 * pings them. Call after mdns_airplay_init(). */
esp_err_t strm_speakers_start(void);

/* Forward one sound_engine call to the speakers. Never waits on a
 * socket: a speaker whose socket cannot take the whole frame at once is
 * dropped.
 *
 * A speaker that connects during a stream waits for the sender's next FLUSH:
 * on SEEK_FLUSH, DEFERRED_FLUSH or IMMEDIATE_FLUSH it first receives the
 * session state the other speakers already have (stream type, format, key,
 * start, playout latency, volume, anchor, play state), then the flush. */
void strm_speakers_send(surround_msg_type_t type, const void *payload,
                      size_t len);

/* Forward a volume later, from the speakers task (within one TIME interval).
 * Only atomics: safe inside a critical section, where RTSP sets the volume. */
void strm_speakers_post_volume(int32_t volume_q15);

/* One speaker for the web page (registered speakers only). */
typedef struct {
  char name[40]; /* strm_speakers_list_each() adds " · Amp out L" */
  char ip[16];
  uint8_t mac[6];
  char firmware[24];
  const char *state; /* "active", "waiting for FLUSH" */
  bool config_valid;
  surround_config_t config;
  /* The speaker can drive two speakers, one per output; what the right
   * output plays (second SURROUND_ROLE_NONE: one speaker). */
  bool outputs_valid;
  surround_outputs_t outputs;
  bool audio; /* has an audio port (a stream is on) */
  bool status_valid; /* a recent STATUS */
  surround_status_t status;
  /* Firmware from the Streamer (strm_fw.c), NULL while it holds none:
   * "current", "pending", "updating", "failed", "halted" (the rollout
   * stopped at another speaker) or "manual" (too old to update itself). */
  const char *fw_update;
} strm_speaker_info_t;

size_t strm_speakers_list(strm_speaker_info_t out[SURROUND_MAX_SPEAKERS]);

/* ---- Two speakers on one board, each by itself (calibration, Room EQ, REW) ----
 * A speaker's id: the board's MAC; the second speaker's has the group bit of
 * the first byte set, which no board's own MAC has. Which of a pair is the
 * second goes by the roles (the higher aac_speaker_t: the top beside its
 * surround, Surround Right beside Surround Left), not by the outputs: a swap
 * of the outputs changes no id, and what is kept by id stays with its
 * speaker. */
#define STRM_ID_SECOND 0x01U
static inline void strm_id_board(const uint8_t id[6], uint8_t mac[6]) {
  for (int i = 0; i < 6; ++i) mac[i] = id[i];
  mac[0] &= (uint8_t)~STRM_ID_SECOND;
}
static inline bool strm_same_board(const uint8_t a[6], const uint8_t b[6]) {
  uint8_t x[6], y[6];
  strm_id_board(a, x);
  strm_id_board(b, y);
  for (int i = 0; i < 6; ++i)
    if (x[i] != y[i]) return false;
  return true;
}
/* The board drives two speakers and can measure and set each by itself. */
static inline bool strm_info_pair(const strm_speaker_info_t *s) {
  return s->config_valid && s->outputs_valid && (s->outputs.flags & SURROUND_OUTPUTS_EACH) &&
         surround_pair_valid(s->config.channel, s->outputs.second);
}
/* The id of the speaker on the left (0) or right (1) output of a pair. */
static inline void strm_info_id(const strm_speaker_info_t *s, int output, uint8_t id[6]) {
  const bool left_second = s->config.channel > s->outputs.second;
  strm_id_board(s->mac, id);
  if ((output == 0) == left_second) id[0] |= STRM_ID_SECOND;
}
/* strm_speakers_list() with a pair as two speakers: mac is the speaker's id,
 * config its own role, level and delay, the name with its output; outputs
 * is not valid in them. At most SURROUND_MAX_SPEAKERS. */
size_t strm_speakers_list_each(strm_speaker_info_t out[SURROUND_MAX_SPEAKERS]);
/* The level and delay (cfg->fields: SURROUND_SET_TRIM, _DELAY) of the speaker
 * with this id, if it has that role now. ESP_ERR_NOT_FOUND: no such speaker. */
esp_err_t strm_speakers_set_speaker(const uint8_t id[6], int8_t role,
                                  const surround_set_config_t *cfg);

/* The speaker installing the Streamer's firmware right now, if any (it may be
 * one that strm_speakers_list() does not show: an older protocol). */
typedef struct {
  uint8_t mac[6];
  char name[24];
  char ip[16];
  char firmware[24];
  int8_t channel;
  const char *state; /* as fw_update in strm_speaker_info_t; NULL: no image */
} strm_fw_other_t;
typedef struct {
  bool active;
  strm_fw_other_t speaker;
  uint32_t seconds; /* since FW_UPDATE */
  /* "starting", "sending", "restarting" (it has the whole image) or
   * "stopped" (the transfer broke off), and how much of it went out. */
  const char *phase;
  uint8_t percent;
  /* Speakers that did not install the stored image in all their tries; also
   * those strm_speakers_list() does not show. */
  uint8_t failed_count;
  char failed[SURROUND_MAX_SPEAKERS][24];
  /* Speakers strm_speakers_list() does not show, without the one above: of an
   * older protocol (they try to connect every few seconds), or failed. */
  uint8_t other_count;
  strm_fw_other_t others[SURROUND_MAX_SPEAKERS];
} strm_fw_busy_t;
void strm_speakers_fw_busy(strm_fw_busy_t *out);

/* Send SET_CONFIG to the speaker with this MAC; it answers CONFIG, which the
 * next strm_speakers_list() shows. ESP_ERR_NOT_FOUND when not connected. */
esp_err_t strm_speakers_set_config(const uint8_t mac[6],
                                 const surround_set_config_t *cfg);
/* Two speakers on one board. ESP_ERR_NOT_SUPPORTED: its firmware cannot;
 * _NOT_ALLOWED: its outputs are bi-amp; _INVALID_STATE: its amplifier is in
 * PBTL (one channel). */
esp_err_t strm_speakers_set_outputs(const uint8_t mac[6],
                                  const surround_set_outputs_t *cfg);

/* The subwoofer's "Front speakers" setting: true (the default) gives the L,
 * R and mono mix speakers a high-pass at the subwoofer's crossover for
 * stereo sources, while a subwoofer with a crossover is connected; false
 * keeps them full range. Saved in NVS and sent to the speakers at once. */
bool strm_speakers_front_hp(void);
esp_err_t strm_speakers_set_front_hp(bool on);

/* The subwoofer's alignment from Room EQ: its delay minus the mean delay of
 * the fronts (L, R, mono mix), in us, -50..50 ms. Saved in NVS; Calibrate
 * sets the subwoofer from it after the fronts. false when not aligned. */
bool strm_speakers_sub_align(int32_t *offset_us);
esp_err_t strm_speakers_set_sub_align(bool on, int32_t offset_us);
/* The last CONFIG of the joined speaker with this MAC; false when there is
 * none. */
bool strm_speakers_config_of(const uint8_t mac[6], surround_config_t *out);

/* Room calibration: ask the speaker with this id to play test chirps; its
 * CAL_RESULT goes to strm_calib_on_result(). The link waits play_ms longer for
 * it than for chirps (it plays instead of answering). ESP_ERR_NOT_FOUND when
 * not connected. */
esp_err_t strm_speakers_cal_play(const uint8_t mac[6], uint32_t play_ms,
                               const surround_cal_play_t *m);

/* The access point's TSF to this ESP's clock (esp_timer, ns), through the
 * fit the TIME messages use. False until it has enough samples. */
bool strm_speakers_tsf_to_local(int64_t tsf_ns, int64_t *local_ns);

/* Where the relay copies the buffered audio stream, one entry per speaker
 * slot. */
typedef struct {
  /* Nonzero while the speaker has a buffered listener; a new value on every
   * START_RESULT, so the relay reconnects when the speaker restarted. */
  uint32_t id;
  uint32_t ip;  /* IPv4, network byte order */
  uint16_t port; /* buffered TCP listener, 0 for realtime */
  uint16_t rt_data_port; /* realtime UDP ports, 0 for buffered */
  uint16_t rt_control_port;
  /* START_BUFFERED sent, START_RESULT not back yet: the relay holds the
   * stream briefly so the speaker does not miss its start. */
  bool pending;
  int64_t pending_since_us;
  char name[24];
#if defined(CONFIG_AIRPLAY_SURROUND_PLAYER_STREAMS) && CONFIG_AIRPLAY_SURROUND_PLAYER_STREAMS
  /* The player's lane for its role, or for the two of a pair
   * (surround_route.h surround_lane(); strm_relay.c lane mode). */
  uint8_t lane;
#endif
} strm_audio_target_t;

/* The speaker of that audio id (strm_audio_target_t.id) plays and its last
 * STATUS (at most 5 s old) says its FIFO holds less than kib. */
bool strm_speakers_fifo_low(uint32_t audio_id, uint32_t kib);

/* Changes whenever any entry of strm_speakers_audio_targets() changes. */
#if defined(SURROUND_PROTO_MEASURE)
/* REW measuring mode (strm_rew.c): *m to every speaker now and to every one
 * that joins later, with play = 1 only for the speaker with this id (NULL:
 * none plays). m->active = 0 ends the mode on all of them. */
void strm_speakers_set_measure(const surround_measure_t *m, const uint8_t *mac);
#endif

uint32_t strm_speakers_audio_generation(void);
void strm_speakers_audio_targets(strm_audio_target_t out[SURROUND_MAX_SPEAKERS]);
