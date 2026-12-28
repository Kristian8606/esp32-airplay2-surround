#pragma once

/* The Streamer's own player (docs/player-design.md;
 * CONFIG_STREAMER_USB_PLAYER). Like the web radio it is a buffered sender
 * inside the Streamer, under its own clock line, but it sends one lane per
 * speaker role through the relay's lane mode: each speaker gets only its
 * own channel as one-channel ALAC (common/surround/surround_route.h).
 *
 * Files from the USB drive or over HTTP: WAV and FLAC (16 or 24 bit,
 * 44.1 to 192 kHz; mono, stereo, 5.1 or 7.1), ALAC in M4A (the same),
 * MP3, AAC (ADTS) and AAC in M4A (mono or stereo). AirPlay wins as with
 * the radio: a
 * sender's first sound_engine call stops the player (strm_local_src.h). */

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "apple_clock.h"
#include "cal_chirp.h"
#include "esp_err.h"
#include "esp_http_server.h"

/* Room EQ's fronts and subwoofer together (strm_calib.c): repeats sweeps of
 * def at peak gain on L and R of a 48 kHz stereo WAV made as it is read,
 * pre_s of silence before the first, period_s from one to the next, tail_s
 * after the last. The stereo route plays it as music: the fronts and the
 * subwoofer, each with its Delay, Level, EQ and filters, at the shared
 * volume as it is. For Calibrate, which holds the speakers: AirPlay stays
 * closed, the recording is kept, and the web player cannot add to it. */
typedef struct {
  cal_sweep_def_t def;
  float gain;
  uint8_t repeats;
  double pre_s, tail_s;
} strm_player_test_t;
esp_err_t strm_player_play_test(const strm_player_test_t *t);
/* When the WAV's first sample plays (esp_timer ns), and how many times the
 * stream was anchored since (1 as it should be: more split the sweep).
 * False before the first. */
bool strm_player_test_anchor(int64_t *anchor_ns, uint32_t *gen);
/* The player's task runs: plays, or still stops. */
bool strm_player_running(void);

/* Plays url (http://) with the shared volume, or sets it from volume_db
 * (-60..0, STRM_LOCAL_VOLUME_KEEP_DB to keep it). Stops the radio or a file
 * that plays. Returns at once; GET /api/player shows how it goes. */
esp_err_t strm_player_play(const char *url, int volume_db);
/* url: http://... or, with CONFIG_STREAMER_USB_PLAYER_USB, usb:/folder/file
 * (the drive mounted at /usb). */

/* What a DLNA server says about a song: shown where the file has no tags
 * (or cover) of its own, and in Up next. Empty strings when unknown; art is
 * the server's http(s) address of the cover, which the page loads itself. */
typedef struct {
  char title[96], artist[96], album[96];
  char art[256];
} strm_player_meta_t;

/* A queue of up to 500 URLs from index start; same-format
 * tracks follow each other gapless. add puts one more at the end (also
 * while it plays); next and prev (to the start of the track after 3 s)
 * and jump go to another track at once. meta: NULL, or one for each URL. */
esp_err_t strm_player_play_queue(const char *const *urls, const strm_player_meta_t *meta, int n,
                                 int start, int volume_db);
esp_err_t strm_player_add(const char *url, const strm_player_meta_t *meta);
/* One more right after the track that plays (or the one the decoder has
 * already started for a gapless change), while the queue plays. */
esp_err_t strm_player_add_next(const char *url, const strm_player_meta_t *meta);
/* An .m3u/.m3u8 (usb: or http://) as the queue. */
esp_err_t strm_player_play_playlist(const char *url, int volume_db);
esp_err_t strm_player_next(void);
esp_err_t strm_player_prev(void);
esp_err_t strm_player_jump(int index);

/* Stops the player and waits until it let go of the speakers. Nothing when
 * it does not play. Not from the player's own task. */
void strm_player_stop(void);

/* Pause (true) or resume (false), and seek to a place in the
 * file (WAV and FLAC for now). ESP_ERR_INVALID_STATE when nothing plays. */
esp_err_t strm_player_pause(bool pause);
esp_err_t strm_player_seek(double position_s);

/* The player holds the speakers. */
bool strm_player_active(void);

/* A hardware button (playback_buttons.c, rtsp_remote command
 * numbers): play/pause, next and previous go to the player while it holds
 * the speakers. False when it does not handle the command. */
bool strm_player_button(uint8_t command);

/* For /api/speakers: a 5.1/7.1 file in lane mode sends each speaker its
 * own channel in a stream the speaker sees as 2-channel ALAC, so the speaker
 * cannot say which channel it plays (an Apple 5.1 stream it decodes itself).
 * While the player holds the speakers with more than 2 channels: true, with
 * the file's channels, the role's channel (-1 for the mono mix) and a label
 * like the speaker's own ("Centre (C)", or "silent" with no lane). second:
 * the role on the right output of a board with two speakers
 * (SURROUND_ROLE_NONE: one); the label then says which of them the file has:
 * "pair", "left", "right" or "silent". */
bool strm_player_lane_status(int role, int second, int *channels, int *output_channel,
                             char *label, size_t label_len);

/* The queue has a usb: file (the drive is pulled out). */
bool strm_player_plays_usb(void);

/* See strm_local_src.h. */
void strm_player_yield(void);
bool strm_player_clock_line(apple_clock_line_t *out);

/* GET /api/player (status) and POST /api/player {"cmd":"play","url":...,
 * "vol":-30} | {"cmd":"stop"} | {"cmd":"volume","volume_percent":50,"live":true}
 * | {"cmd":"pause"}. Volume changes are saved unless live is true. Legacy
 * volume requests may still send "vol" in dB.
 * | {"cmd":"resume"} | {"cmd":"seek","pos":95.5} | {"cmd":"play","urls":[...],
 * "index":0} | {"cmd":"add","url":...} | {"cmd":"next"} | {"cmd":"prev"} |
 * {"cmd":"jump","index":2}. The status shows the queue and its index. POST asks the
 * admin password like the other settings. */
void strm_player_register_web(httpd_handle_t server);
