#pragma once

#include <stdbool.h>
#include <stdint.h>

#include "esp_err.h"
#include "sdkconfig.h"

/* Streamer side of the AirPlay 2 buffered (type 103) audio TCP stream.
 *
 * The sender connects to the listener and streams frames of
 * [2-byte big-endian length incl. itself][12-byte RTP header][encrypted body].
 * The relay walks the frames for its statistics and copies every byte
 * unchanged to each speaker's buffered listener (strm_speakers_audio_targets()).
 *
 * Each speaker connection mirrors the sender connection: opened when the
 * sender connects, closed when it closes. A speaker that connects mid-stream
 * starts at a frame boundary, with the slowest connected speaker.
 *
 * The sender is read whenever there is room in a 4 MiB buffer in PSRAM;
 * each speaker is sent from it at its own speed, at most twice real time
 * after a start at full speed (pacing keeps the Wi-Fi calm). At a FLUSH
 * (strm_relay_flush) the old track is in the buffer, not queued in TCP: each
 * speaker's stream skips, at its next frame boundary, to the first frame
 * from the FLUSH's sequence number, at once. A speaker that keeps old audio
 * longest holds the buffer; when it is full the sender waits. While a
 * speaker is starting its listener or being connected, the buffer keeps
 * the audio from then on for up to ~1 s so it does not miss the start. */

/* The audio buffer (5 MiB of PSRAM with its index), allocated once and kept.
 * Called at start-up, before the Streamer's own senders and the room
 * calibration take PSRAM: allocated by the first stream instead, it sits
 * wherever their buffers left room and splits the PSRAM that is free once
 * they are gone (the calibration's recording needs ~2 MiB in one block).
 * strm_relay_start() calls it too, for a start-up that found no room. */
esp_err_t strm_relay_reserve(void);

/* Idempotent while running: returns the port already bound. */
esp_err_t strm_relay_start(uint16_t requested_port, uint16_t *bound_port);
/* Closes the listener and the sender connection; waits up to ~1 s for the
 * relay task to exit. */
void strm_relay_stop(void);
bool strm_relay_is_idle(void);

/* The sender plays (strm_proxy.c, from SET_PLAYING / PAUSE / STOP). Only while
 * it plays must every speaker take audio: one that took none for
 * STRM_RELAY_STALL_DROP_MS while the others took theirs, and whose audio fills
 * the Streamer's buffer (less than STRM_RELAY_STALL_ROOM_BYTES free), is dropped
 * from the stream (connected again after STRM_RELAY_STALL_RETRY_MS), so it
 * does not hold back the rest until their buffers run dry. Until the buffer
 * fills it is waited for, and a short Wi-Fi gap stays unheard. While paused
 * full FIFOs are normal. */
void strm_relay_set_playing(bool playing);

/* An immediate FLUSH (FLUSHBUFFERED without a start): the frames before
 * until_seq are not sent to the speakers any more (they drop them as well);
 * until 0, every frame still is. The anchor goes with it
 * (strm_relay_clear_anchor). */
void strm_relay_flush(uint32_t until_seq);

/* The sender's anchor (SETRATEANCHORTIME, strm_proxy.c): with it the relay
 * knows when each frame plays, and a frame that is already more than 0.5 s
 * late is not sent (the speakers would drop it; paced, it only held back
 * what still plays: after a seek near a track's end with AutoMix, an
 * iPhone sent the next track ~1 min late). Only for a clock_id on the
 * Apple clock, while playing, not in lane mode. Pausing (also
 * strm_relay_set_playing(false)) and an immediate FLUSH clear it. */
void strm_relay_set_anchor(uint64_t clock_id, uint64_t network_time_ns,
                         uint32_t rtp_time);
void strm_relay_clear_anchor(void);
/* A deferred FLUSH: older speakers start it only on the frame with exactly
 * from_seq, so that frame is sent even when late. */
void strm_relay_deferred_flush(uint32_t from_seq);

#if defined(CONFIG_AIRPLAY_SURROUND_PLAYER_STREAMS) && CONFIG_AIRPLAY_SURROUND_PLAYER_STREAMS
/* USB player: the next sender connection is the Streamer's own player in
 * lane mode (one sub-frame per lane, lane in the RTP header CC bits; each
 * speaker gets only its role's lane). Call before connecting; cleared by
 * strm_relay_stop(). An Apple sender's connection is never in lane mode. */
void strm_relay_set_lanes(bool lanes);
#endif
