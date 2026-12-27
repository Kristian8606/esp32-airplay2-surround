#include "strm_relay.h"

#include <errno.h>
#include <fcntl.h>
#include <inttypes.h>
#include <netinet/in.h>
#include <stdio.h>
#include <string.h>
#include <sys/select.h>
#include <sys/socket.h>
#include <unistd.h>

#include "airplay_log.h"
#include "rtp_time.h"
#include "sound_engine.h"
#include "esp_heap_caps.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "strm_speakers.h"
#include "apple_clock.h"
#include "socket_utils.h"
#include "sdkconfig.h"
#if CONFIG_STREAMER_USB_AUDIO
#include "strm_uac_src.h"
#endif
#if defined(CONFIG_AIRPLAY_SURROUND_PLAYER_STREAMS) && CONFIG_AIRPLAY_SURROUND_PLAYER_STREAMS
#include <sys/uio.h>
#endif

static const char *TAG = "strm_relay";

/* Same placement as the speaker's buffered TCP reader (aac_fifo_rx). */
#define STRM_RELAY_CORE        1
#define STRM_RELAY_PRIORITY    4
#define STRM_RELAY_STACK       5120U
#define STRM_RELAY_CHUNK       4096U
#define STRM_RELAY_POLL_MS     200
/* While a speaker is about to join or pacing holds the sending back, poll
 * often to go on promptly. */
#define STRM_RELAY_HOLD_POLL_MS 20
#define STRM_RELAY_STATS_MS    5000
#define STRM_RELAY_STOP_WAIT_MS 1000
/* Also bounds lwIP's FIN-allocation retries on close; sends stay nonblocking. */
#define STRM_RELAY_CLOSE_TIMEOUT_MS 200
/* Same bound as ap2_buffered_fifo: length bytes + 12-byte RTP header. */
#define STRM_RELAY_MIN_WIRE_LEN 14U
/* The sender's audio waits here, in PSRAM, between reading and sending.
 * The sender is read whenever there is room, so at a FLUSH the old track is
 * here, dropped at once, instead of queued in TCP: read and sent at paced
 * speed only to be thrown away, that took 2-4 s per track change from an
 * iPhone (board, 11-02). The byte ring supports sizes that are not powers
 * of two; the frame index below uses a power-of-two size. */
#define STRM_RELAY_RING_BYTES  ((uint32_t)CONFIG_AIRPLAY_STREAMER_RELAY_RING_KIB * 1024U)
/* Where each frame starts, with its sequence number and RTP time. */
#define STRM_RELAY_INDEX       65536U
#define STRM_RELAY_INDEX_MASK  (STRM_RELAY_INDEX - 1U)
/* The stream waits this long for a speaker that is starting its listener or
 * being connected, so it does not miss the start: what it would miss is kept
 * in the buffer meanwhile. */
#define STRM_RELAY_HOLD_MS     1000
#define STRM_RELAY_CONNECT_TIMEOUT_MS 3000
#define STRM_RELAY_RETRY_MS    1000
#define STRM_RELAY_STALL_LOG_MS 5000
/* A playing speaker takes audio at least at real time: one that took none
 * for this long while another went further is stuck (strm_relay.h)... */
#define STRM_RELAY_STALL_DROP_MS  10000
/* ...but it is dropped only once it holds a buffer with less than this
 * free (or an eighth of the frame index): until then it holds back nobody,
 * and a Wi-Fi gap of 10 s cost a speaker 70 s of silence (v4.5.72). */
#define STRM_RELAY_STALL_ROOM_BYTES (512U * 1024U)
/* ...and is connected again after this. */
#define STRM_RELAY_STALL_RETRY_MS 30000
/* A speaker that takes a little now and then (which keeps the stall above
 * from counting) but less than it plays: it holds the oldest frame of a
 * buffer that is nearly full, the others are further on, and its own FIFO
 * (its STATUS) is nearly empty, for this long: dropped the same way, so the
 * sender is not held back to its speed and the others keep playing. */
#define STRM_RELAY_SLOW_DROP_MS   10000
#define STRM_RELAY_SLOW_FIFO_KIB  64U
/* Send pacing. The sender sends a new track's audio as fast as the network
 * takes it (~300 KB/s per speaker seen), and the Streamer sends it again to
 * every speaker: with five speakers the Wi-Fi was busy enough that the
 * sender's PTP Syncs arrived late. The speakers keep up to ~90 s of audio,
 * so the relay sends at most STRM_RELAY_PACE_FACTOR times real time (plus a
 * start of STRM_RELAY_PACE_BURST_S at full speed); the buffer above takes
 * the sender's audio meanwhile. Real time comes from the frames' RTP
 * timestamps. */
#define STRM_RELAY_PACE_FACTOR  2.0
#define STRM_RELAY_PACE_BURST_S 0.5
/* RTP jumps more than this (a seek, a new track): pacing starts over. */
#define STRM_RELAY_PACE_JUMP_S  1.0
/* A frame that would reach the speakers more than this after its time to
 * play (from the sender's anchor) is not sent: they drop late audio, and
 * sending it at the paced speed only holds back the frames that still play.
 * After a seek near a track's end with AutoMix, an iPhone sent nothing for
 * ~55 s and then the next track ~57 s late: paced, the speakers stayed
 * silent that long again (11-19). Only for a sender on the Apple clock,
 * not in lane mode, and for the USB sound card (strm_uac_src.c), whose line is
 * the Streamer's own time: with its short lead (2 s), a Wi-Fi stall towards
 * the speakers otherwise left a growing backlog of frames they only drop
 * (4.7 MB in a test on a busy channel, a crackle every few seconds). */
#define STRM_RELAY_LATE_SKIP_NS (500LL * 1000000LL)
/* Later than this is no lateness but an RTP time from another timeline:
 * left to the speakers. */
#define STRM_RELAY_LATE_MAX_NS  (600LL * 1000000000LL)
/* The anchor's local time is taken from the Apple clock again this often. */
#define STRM_RELAY_ANCHOR_REFRESH_US 1000000LL
/* Deferred FLUSHes remembered: speakers up to v4.5.165 start one only on the
 * frame with exactly its fromSeq, so that frame is always sent. */
#define STRM_RELAY_DEFER_KEEP   8U
/* Buffered frames carry a 23-bit sequence number (sound_engine.c). */
#define STRM_RELAY_SEQ_MASK    0x007fffffU

typedef struct {
  uint64_t off; /* absolute byte offset of the frame in the stream */
  uint32_t seq;
  uint32_t rtp;
} frame_ix_t;

typedef struct {
  /* Frame walker over the TCP byte stream. */
  uint8_t len_bytes[2];
  uint8_t len_have;
  uint16_t wire_len;
  uint16_t body_have;
  uint8_t header[12];
  uint64_t frame_start;
  /* Per-connection totals and the current stats window. */
  uint64_t total_bytes;
  uint64_t total_packets;
  uint32_t win_bytes;
  uint32_t win_packets;
  uint32_t win_first_seq, win_last_seq;
  uint32_t win_first_rtp, win_last_rtp;
  int64_t win_start_us;
  uint32_t win_paced_ms;
  uint32_t win_dropped;
  uint32_t win_late;
  uint32_t win_buffer_peak;
  uint32_t stream_buffer_peak;
  uint64_t win_rx_ring_hold_us;
  uint64_t win_rx_index_hold_us;
  /* The longest time between two frames from the sender in the window
   * (a diagnosis: the USB card's frames come every 7.3 ms). */
  int64_t last_frame_us;
  int64_t win_rx_gap_max_us;
} relay_stream_t;

typedef enum {
  RX_READY,
  RX_RING_FULL,
  RX_INDEX_FULL,
} relay_rx_limit_t;

typedef enum {
  TGT_IDLE = 0,   /* no connection; connects while the sender is connected */
  TGT_CONNECTING, /* non-blocking connect in progress */
  TGT_SYNC,       /* connected: its stream starts at a frame boundary */
  TGT_LIVE,       /* receives the stream from a frame boundary on */
} tgt_state_t;

/* One speaker's copy of the stream. Its connection mirrors the sender's:
 * opened when the sender connects, closed when the sender closes, so the
 * speaker's FIFO sees the same connection epochs as with a direct sender. */
typedef struct {
  strm_audio_target_t want;
  tgt_state_t state;
  int fd;
  bool hold;           /* first connect for this sender connection */
  int64_t since_us;    /* CONNECTING: connect start; IDLE: earliest retry */
  uint64_t pos;        /* LIVE: next byte of the stream to send */
  uint64_t ix;         /* LIVE: the frame pos lies in (or the next one) */
  uint32_t flush_gen;  /* the last FLUSH this speaker's stream skipped */
  int64_t blocked_since_us;
  bool stall_logged;
  int64_t slow_since_us; /* STRM_RELAY_SLOW_DROP_MS; 0 = not slow */
  uint64_t total_bytes;
  uint32_t win_bytes;
  /* The longest time in the window that it had audio to take and its
   * connection took none (a diagnosis: a TCP retransmission, Wi-Fi). */
  int64_t win_wait_max_us;
} relay_target_t;

static struct {
  int listen_sock;
  int client_sock;
  uint16_t port;
  volatile bool running;
  TaskHandle_t task;
  relay_stream_t stream;
  relay_target_t tgt[SURROUND_MAX_SPEAKERS];
  uint32_t targets_gen;
  /* The buffer: bytes [tail, head) of the stream, frames [ix_tail, ix_head)
   * complete up to frames_end. */
  uint8_t *ring;
  frame_ix_t *ix;
  uint64_t head, tail, frames_end;
  uint64_t ix_head, ix_tail;
  /* Frames before release_ix may be sent (pacing); release_end is where
   * the first one not released starts. */
  uint64_t release_ix, release_end;
  bool pace_valid;
  uint32_t pace_rtp0, pace_last_rtp;
  int64_t pace_t0_us;
  bool paced;
  /* A FLUSH: frames before flush_seq are skipped. release_flush_gen catches
   * up once the first frame from flush_seq on has been read. Written by
   * strm_relay_flush() under flush_mux, copied by the relay task. */
  uint32_t flush_gen, flush_seq, release_flush_gen;
  /* The sender's anchor as local time (relay task; take_anchor()): valid
   * only while it plays on the Apple clock. Frames before late_ix were
   * already late when released (STRM_RELAY_LATE_SKIP_NS). */
  uint32_t anchor_gen;
  bool anchor_ok;
  int64_t anchor_local_ns;
  uint32_t anchor_rtp;
  int64_t anchor_conv_us;
  uint64_t late_ix;
  /* A speaker about to join: the buffer keeps from hold_ix on for it. */
  bool hold_active;
  uint64_t hold_ix;
  /* The sender plays (strm_relay_set_playing), since when (relay task). */
  bool playing;
  bool was_playing;
  int64_t playing_since_us;
#if defined(CONFIG_AIRPLAY_SURROUND_PLAYER_STREAMS) && CONFIG_AIRPLAY_SURROUND_PLAYER_STREAMS
  /* This sender connection is the Streamer's own player in lane mode
   * (latched at accept from s_lanes_next): every frame carries its lane in
   * the RTP header and each speaker gets only its own. */
  bool lanes;
#endif
} s = {.listen_sock = -1, .client_sock = -1};

static portMUX_TYPE s_flush_mux = portMUX_INITIALIZER_UNLOCKED;
static uint32_t s_flush_req_gen, s_flush_req_seq;
#if defined(CONFIG_AIRPLAY_SURROUND_PLAYER_STREAMS) && CONFIG_AIRPLAY_SURROUND_PLAYER_STREAMS
static bool s_lanes_next; /* strm_relay_set_lanes(): for the next connection */
#endif
/* The sender's anchor and its deferred FLUSHes, posted by strm_proxy.c. */
static portMUX_TYPE s_anchor_mux = portMUX_INITIALIZER_UNLOCKED;
static struct {
  uint32_t gen;
  bool valid;
  uint64_t clock_id, network_ns;
  uint32_t rtp;
} s_anchor_req;
static uint32_t s_defer_from[STRM_RELAY_DEFER_KEEP];
static uint32_t s_defer_count;

static uint32_t read_be32(const uint8_t *p) {
  return ((uint32_t)p[0] << 24) | ((uint32_t)p[1] << 16) |
         ((uint32_t)p[2] << 8) | (uint32_t)p[3];
}

/* a is at or after b, modulo the 23-bit sequence. */
static bool seq_ge(uint32_t a, uint32_t b) {
  return ((a - b) & STRM_RELAY_SEQ_MASK) < (STRM_RELAY_SEQ_MASK + 1U) / 2U;
}

static frame_ix_t *fx(uint64_t i) { return &s.ix[i & STRM_RELAY_INDEX_MASK]; }

static uint64_t frame_start(uint64_t i) {
  return i < s.ix_head ? fx(i)->off : s.frames_end;
}

static uint64_t frame_end(uint64_t i) {
  return i + 1U < s.ix_head ? fx(i + 1U)->off : s.frames_end;
}

#if defined(CONFIG_AIRPLAY_SURROUND_PLAYER_STREAMS) && CONFIG_AIRPLAY_SURROUND_PLAYER_STREAMS
/* ---- lane mode (USB player, docs/player-design.md) ----
 * The player writes one sub-frame per lane for every RTP frame, with the
 * same seq and RTP time. The lane is in the RTP header's CC bits (byte 0,
 * low nibble): the speakers read only the 23-bit sequence number from that
 * word and the cipher authenticates bytes 4..11 only, so the frame goes to
 * the speaker unchanged. Lane = role + 2 (mono mix 1, L 2 ... Rrs 9); 0 =
 * every speaker. FLUSH, pacing, hold, joining and stall handling are the
 * shared stream's, as for Apple; a speaker just skips the other lanes. */
#define STRM_RELAY_LANE_IOV 16

static uint8_t frame_lane(uint64_t i) {
  return s.ring[(fx(i)->off + 2U) % STRM_RELAY_RING_BYTES] & 0x0FU;
}

static bool lane_frame_for(const relay_target_t *t, uint64_t i) {
  const uint8_t lane = frame_lane(i);
  return lane == 0U || lane == (uint8_t)(t->want.channel + 2);
}

/* At a frame boundary, past the released frames of other lanes: a speaker
 * never waits for (or holds the buffer with) frames it does not get. */
static void lane_skip(relay_target_t *t) {
  if (t->state != TGT_LIVE) return;
  while (t->pos == frame_start(t->ix) && t->ix < s.release_ix &&
         !lane_frame_for(t, t->ix)) {
    t->ix++;
    t->pos = frame_start(t->ix);
  }
}
#endif

static const char *tgt_state_name(tgt_state_t st) {
  switch (st) {
    case TGT_CONNECTING: return "connecting";
    case TGT_SYNC: return "sync";
    case TGT_LIVE: return "live";
    default: return "idle";
  }
}

static void take_flush(void);

/* A new sender connection: an empty buffer, pacing and FLUSH from scratch
 * (a FLUSH posted for the previous connection does not touch the new one:
 * its sequence numbers are unrelated). */
static void stream_reset(void) {
  take_flush();
  memset(&s.stream, 0, sizeof(s.stream));
  s.stream.win_start_us = esp_timer_get_time();
  s.head = s.tail = s.frames_end = 0;
  s.ix_head = s.ix_tail = 0;
  s.release_ix = s.release_end = 0;
  s.pace_valid = false;
  s.paced = false;
  s.hold_active = false;
  s.release_flush_gen = s.flush_gen;
  s.late_ix = 0;
}

static void log_targets(void) {
  static char line[8U * 48U];
  size_t pos = 0;
  for (size_t i = 0; i < SURROUND_MAX_SPEAKERS; ++i) {
    relay_target_t *t = &s.tgt[i];
    if (!t->want.port && t->fd < 0) continue;
    const int n = snprintf(line + pos, sizeof(line) - pos, " %.12s:%s %" PRIu32 "KiB wait %" PRId64 "ms",
                           t->want.name, tgt_state_name(t->state),
                           t->win_bytes / 1024U, t->win_wait_max_us / 1000LL);
    t->win_bytes = 0;
    t->win_wait_max_us = 0;
    if (n < 0 || (size_t)n >= sizeof(line) - pos) break;
    pos += (size_t)n;
  }
  if (pos) ESP_LOGI(TAG, "RELAY tx%s", line);
  else ESP_LOGI(TAG, "RELAY tx: no speaker has a buffered listener");
}

static void log_window(bool force) {
  relay_stream_t *st = &s.stream;
  const int64_t now_us = esp_timer_get_time();
  const int64_t span_us = now_us - st->win_start_us;
  if (!force && span_us < (int64_t)STRM_RELAY_STATS_MS * 1000LL) return;
  bool has_tx = false;
  for (size_t i = 0; i < SURROUND_MAX_SPEAKERS; ++i) {
    has_tx |= s.tgt[i].win_bytes > 0U;
  }
  const bool awaiting_flush_seq = s.release_flush_gen != s.flush_gen;
  const uint32_t buffered = (uint32_t)(s.head - s.tail);
  if (st->win_packets > 0U || has_tx || st->win_buffer_peak > 0U ||
      awaiting_flush_seq || force) {
    apple_clock_line_t ps = {0};
    apple_clock_get(&ps);
    const double kbit_s =
        span_us > 0 ? (double)st->win_bytes * 8000.0 / (double)span_us : 0.0;
    ESP_LOGI(TAG,
             "RELAY rx %" PRIu32 " pkts %" PRIu32 " B (%.0f kbit/s) seq %" PRIu32
             "..%" PRIu32 " rtp %" PRIu32 "..%" PRIu32 " | total %" PRIu64
             " pkts %" PRIu64 " KiB | flushed %" PRIu32
             " pkts, late %" PRIu32 " pkts, paced %" PRIu32 " ms, rx gap %" PRId64 " ms, flush_pending=%d"
             " | apple_clock ready=%d gm=%016" PRIx64
             " offset=%" PRId64 " ns",
             st->win_packets, st->win_bytes, kbit_s, st->win_first_seq,
             st->win_last_seq, st->win_first_rtp, st->win_last_rtp,
             st->total_packets, st->total_bytes / 1024U,
             st->win_dropped, st->win_late, st->win_paced_ms, st->win_rx_gap_max_us / 1000LL,
             awaiting_flush_seq,
             ps.ready, ps.grandmaster_clock_id,
             ps.ready ? apple_clock_at(&ps, now_us * 1000LL) - now_us * 1000LL : 0LL);
    ESP_LOGW(TAG, "RELAY buffer %" PRIu32 "/%" PRIu32 " KiB (%" PRIu32 "%%)"
             ", 5s peak %" PRIu32 " KiB, stream peak %" PRIu32 " KiB"
             " | RX held: ring %" PRIu64 " ms, index %" PRIu64 " ms",
             buffered / 1024U, STRM_RELAY_RING_BYTES / 1024U,
             (uint32_t)((uint64_t)buffered * 100U / STRM_RELAY_RING_BYTES),
             st->win_buffer_peak / 1024U, st->stream_buffer_peak / 1024U,
             st->win_rx_ring_hold_us / 1000U, st->win_rx_index_hold_us / 1000U);
    log_targets();
  }
  st->win_bytes = 0;
  st->win_packets = 0;
  st->win_first_seq = st->win_last_seq = 0;
  st->win_first_rtp = st->win_last_rtp = 0;
  st->win_paced_ms = 0;
  st->win_dropped = 0;
  st->win_late = 0;
  st->win_buffer_peak = buffered;
  st->win_rx_ring_hold_us = 0;
  st->win_rx_index_hold_us = 0;
  st->win_rx_gap_max_us = 0;
  st->win_start_us = now_us;
}

static void frame_done(void) {
  relay_stream_t *st = &s.stream;
  const uint32_t seq = read_be32(st->header) & STRM_RELAY_SEQ_MASK;
  const uint32_t rtp = read_be32(st->header + 4);
  if (st->win_packets == 0U) {
    st->win_first_seq = seq;
    st->win_first_rtp = rtp;
  }
  st->win_last_seq = seq;
  st->win_last_rtp = rtp;
  st->win_packets++;
  st->total_packets++;
  const int64_t now_us = esp_timer_get_time();
  if (st->last_frame_us && now_us - st->last_frame_us > st->win_rx_gap_max_us) {
    st->win_rx_gap_max_us = now_us - st->last_frame_us;
  }
  st->last_frame_us = now_us;
  *fx(s.ix_head) = (frame_ix_t){st->frame_start, seq, rtp};
  s.ix_head++;
  s.frames_end = st->frame_start + st->wire_len;
}

/* Walk the frames in bytes just read into the buffer at stream offset abs.
 * False on invalid framing, which aborts the connection exactly like the
 * speaker's FIFO does. */
static bool consume(const uint8_t *data, size_t len, uint64_t abs) {
  relay_stream_t *st = &s.stream;
  const uint8_t *const base = data;
  st->total_bytes += len;
  st->win_bytes += (uint32_t)len;
  while (len > 0) {
    if (st->len_have < 2U) {
      if (st->len_have == 0U) st->frame_start = abs + (uint64_t)(data - base);
      st->len_bytes[st->len_have++] = *data++;
      len--;
      if (st->len_have == 2U) {
        st->wire_len = (uint16_t)((st->len_bytes[0] << 8) | st->len_bytes[1]);
        st->body_have = 0;
        if (st->wire_len < STRM_RELAY_MIN_WIRE_LEN) {
          ESP_LOGE(TAG, "invalid frame length %u after %" PRIu64 " packets",
                   (unsigned)st->wire_len, st->total_packets);
          return false;
        }
      }
      continue;
    }
    const size_t body_len = (size_t)st->wire_len - 2U;
    size_t take = body_len - st->body_have;
    if (take > len) take = len;
    if (st->body_have < sizeof(st->header)) {
      size_t h = sizeof(st->header) - st->body_have;
      if (h > take) h = take;
      memcpy(st->header + st->body_have, data, h);
    }
    st->body_have += (uint16_t)take;
    data += take;
    len -= take;
    if (st->body_have == body_len) {
      frame_done();
      st->len_have = 0;
    }
  }
  return true;
}

/* Take a FLUSH posted by strm_relay_flush(). */
static void take_flush(void) {
  taskENTER_CRITICAL(&s_flush_mux);
  const uint32_t gen = s_flush_req_gen, seq = s_flush_req_seq;
  taskEXIT_CRITICAL(&s_flush_mux);
  if (gen == s.flush_gen) return;
  s.flush_gen = gen;
  s.flush_seq = seq;
  if (s.ix_tail < s.ix_head) {
    const frame_ix_t *first = fx(s.ix_tail);
    const frame_ix_t *last = fx(s.ix_head - 1U);
    AP_LOGI(TAG, "FLUSH until seq %" PRIu32 ": buffered %" PRIu32
            " KiB seq %" PRIu32 "..%" PRIu32 " rtp %" PRIu32 "..%" PRIu32,
            seq, (uint32_t)((s.head - s.tail) / 1024U),
            first->seq, last->seq, first->rtp, last->rtp);
  } else {
    AP_LOGI(TAG, "FLUSH until seq %" PRIu32 ": no complete frames buffered", seq);
  }
}

/* Take the anchor posted by strm_relay_set_anchor(): its local time from the
 * Apple clock, again every STRM_RELAY_ANCHOR_REFRESH_US (the line moves). No
 * anchor while paused, in lane mode, or for a sender not on the Apple clock
 * (the Streamer's own player and radio). */
static void take_anchor(int64_t now_us) {
  taskENTER_CRITICAL(&s_anchor_mux);
  const uint32_t gen = s_anchor_req.gen;
  const bool valid = s_anchor_req.valid;
  const uint64_t clock_id = s_anchor_req.clock_id;
  const uint64_t network_ns = s_anchor_req.network_ns;
  const uint32_t rtp = s_anchor_req.rtp;
  taskEXIT_CRITICAL(&s_anchor_mux);
  bool usable = valid && __atomic_load_n(&s.playing, __ATOMIC_ACQUIRE);
#if defined(CONFIG_AIRPLAY_SURROUND_PLAYER_STREAMS) && CONFIG_AIRPLAY_SURROUND_PLAYER_STREAMS
  if (s.lanes) usable = false;
#endif
  if (!usable) {
    s.anchor_ok = false;
    s.anchor_gen = gen;
    s.anchor_conv_us = INT64_MIN / 2; /* taken at once once usable */
    return;
  }
  /* Also a clock_id not on the Apple clock is tried again only this often. */
  if (gen == s.anchor_gen && now_us - s.anchor_conv_us < STRM_RELAY_ANCHOR_REFRESH_US)
    return;
  const bool fresh = gen != s.anchor_gen || !s.anchor_ok;
  apple_clock_line_t ps = {0};
  apple_clock_get(&ps);
  uint64_t local_ns = 0;
  s.anchor_gen = gen;
  s.anchor_ok = apple_clock_to_local(&ps, clock_id, network_ns, &local_ns);
#if CONFIG_STREAMER_USB_AUDIO
  /* The USB sound card's anchor is already local time (rate 0, offset 0). */
  apple_clock_line_t usb = {0};
  if (!s.anchor_ok && strm_uac_src_clock_line(&usb) && usb.grandmaster_clock_id == clock_id) {
    local_ns = network_ns;
    s.anchor_ok = true;
  }
#endif
  s.anchor_local_ns = (int64_t)local_ns;
  s.anchor_rtp = rtp;
  s.anchor_conv_us = now_us;
  if (fresh && s.anchor_ok) {
    AP_LOGI(TAG, "anchor rtp %" PRIu32 " plays %+" PRId64
            " ms from now: frames late by more than %lld ms are not sent",
            rtp, (s.anchor_local_ns - now_us * 1000LL) / 1000000LL,
            STRM_RELAY_LATE_SKIP_NS / 1000000LL);
  }
}

static bool deferred_from(uint32_t seq) {
  bool hit = false;
  taskENTER_CRITICAL(&s_anchor_mux);
  const uint32_t n = s_defer_count < STRM_RELAY_DEFER_KEEP ? s_defer_count
                                                         : STRM_RELAY_DEFER_KEEP;
  for (uint32_t k = 0; k < n && !hit; ++k) hit = s_defer_from[k] == seq;
  taskEXIT_CRITICAL(&s_anchor_mux);
  return hit;
}

/* How late frame i would be if sent now (ns; negative: still to play), or
 * false without an anchor or for an RTP time far off its timeline. */
static bool frame_lateness(uint64_t i, int64_t now_ns, int64_t *late_ns) {
  if (!s.anchor_ok) return false;
  const int rate = (int)sound_engine_get_sample_rate();
  const int64_t since_ns = now_ns - s.anchor_local_ns;
  *late_ns = since_ns - rtp_time_ns(rtp_time_from_anchor(fx(i)->rtp, s.anchor_rtp,
                                                         since_ns, rate), rate);
  return *late_ns <= STRM_RELAY_LATE_MAX_NS;
}

static bool frame_late(uint64_t i, int64_t now_ns) {
  int64_t late_ns;
  return frame_lateness(i, now_ns, &late_ns) && late_ns > STRM_RELAY_LATE_SKIP_NS;
}

/* Frames from release_ix on that are already late are released at once
 * (late_ix) and not sent: the speakers' streams skip them (target_late). */
static void skip_late(int64_t now_us) {
  if (!s.anchor_ok) return;
  const int64_t now_ns = now_us * 1000LL;
  uint64_t j = s.release_ix;
  while (j < s.ix_head && frame_late(j, now_ns)) j++;
  if (j == s.release_ix) return;
  const uint32_t n = (uint32_t)(j - s.release_ix);
  if (s.late_ix < s.release_ix) {
    int64_t late_ns = 0;
    (void)frame_lateness(s.release_ix, now_ns, &late_ns);
    AP_LOGI(TAG, "frames already late (first by %lld ms, seq %" PRIu32
            "): not sent", (long long)(late_ns / 1000000LL),
            fx(s.release_ix)->seq);
  }
  s.stream.win_late += n;
  s.release_ix = j;
  s.late_ix = j;
  s.pace_valid = false; /* what still plays starts with a burst */
}

/* A speaker's stream at a frame boundary skips the late frames before
 * late_ix, each checked again (it keeps the ones that still play), except
 * the first frame of a deferred FLUSH. Only once it has taken the latest
 * FLUSH. */
static void target_late(relay_target_t *t) {
  if (t->ix >= s.late_ix || t->flush_gen != s.flush_gen ||
      t->pos != frame_start(t->ix))
    return;
  const int64_t now_ns = esp_timer_get_time() * 1000LL;
  uint64_t j = t->ix;
  while (j < s.late_ix && frame_late(j, now_ns) && !deferred_from(fx(j)->seq))
    j++;
  if (j == t->ix) return;
  t->ix = j;
  t->pos = frame_start(j);
}

/* Frames are released for sending as pacing allows. A FLUSH moves the
 * release on to the first frame from its sequence number at once, and
 * pacing starts over there (a new track). */
static void advance_release(int64_t now_us) {
  if (s.release_flush_gen != s.flush_gen) {
    uint64_t j = s.release_ix;
    while (j < s.ix_head && !seq_ge(fx(j)->seq, s.flush_seq)) j++;
    s.stream.win_dropped += (uint32_t)(j - s.release_ix);
    s.release_ix = j;
    if (j < s.ix_head) {
      s.release_flush_gen = s.flush_gen;
      s.pace_valid = false;
      AP_LOGI(TAG, "FLUSH resume at seq %" PRIu32 " rtp %" PRIu32,
              fx(j)->seq, fx(j)->rtp);
    }
  }
  const double rate = (double)sound_engine_get_sample_rate();
  s.paced = false;
  if (s.release_flush_gen == s.flush_gen) skip_late(now_us);
  while (s.release_flush_gen == s.flush_gen && s.release_ix < s.ix_head) {
    const uint32_t rtp = fx(s.release_ix)->rtp;
    if (!s.pace_valid) {
      s.pace_valid = true;
      s.pace_rtp0 = rtp;
      s.pace_t0_us = now_us;
    } else {
      const int32_t step = (int32_t)(rtp - s.pace_last_rtp);
      if (step < 0 || (double)step > STRM_RELAY_PACE_JUMP_S * rate) {
        s.pace_rtp0 = rtp; /* a seek or a new track */
        s.pace_t0_us = now_us;
      }
    }
    const double media_s = (double)(uint32_t)(rtp - s.pace_rtp0) / rate;
    const double elapsed_s = (double)(now_us - s.pace_t0_us) / 1e6;
    const double allowed_s = STRM_RELAY_PACE_BURST_S + STRM_RELAY_PACE_FACTOR * elapsed_s;
    if (allowed_s - media_s > STRM_RELAY_PACE_BURST_S) {
      /* Held back by the speakers or the sender: no credit beyond one burst
       * piles up for later. */
      s.pace_t0_us = now_us - (int64_t)(media_s / STRM_RELAY_PACE_FACTOR * 1e6);
    } else if (media_s > allowed_s) {
      s.paced = true;
      break;
    }
    s.pace_last_rtp = rtp;
    s.release_ix++;
  }
  s.release_end = frame_start(s.release_ix);
}

/* A speaker whose stream has not yet skipped the latest FLUSH: at a frame
 * boundary it moves on to the first frame from the FLUSH's sequence number
 * (or past every frame read so far, until that one comes). */
static void target_flush(relay_target_t *t) {
  if (t->flush_gen == s.flush_gen || t->pos != frame_start(t->ix)) return;
  uint64_t j = t->ix;
  while (j < s.ix_head && !seq_ge(fx(j)->seq, s.flush_seq)) j++;
  t->ix = j;
  t->pos = frame_start(j);
  if (j < s.ix_head) t->flush_gen = s.flush_gen;
}

/* How far the speaker's stream may be sent now. */
static uint64_t target_limit(const relay_target_t *t) {
  uint64_t limit = s.release_end;
  /* A FLUSH waits for the end of the frame being sent. */
  if (t->flush_gen != s.flush_gen && t->ix < s.ix_head) {
    const uint64_t end = frame_end(t->ix);
    if (end < limit) limit = end;
  }
  return limit;
}

/* The oldest frame a live speaker still needs: where a new one starts. */
static uint64_t live_start_ix(void) {
  uint64_t m = s.release_ix;
  for (size_t i = 0; i < SURROUND_MAX_SPEAKERS; ++i) {
    const relay_target_t *t = &s.tgt[i];
    if (t->state == TGT_LIVE && t->ix < m) m = t->ix;
  }
  return m < s.ix_tail ? s.ix_tail : m;
}

/* Free what no speaker needs any more. */
static void advance_tail(void) {
  uint64_t m = live_start_ix();
  if (s.hold_active && s.hold_ix < m) m = s.hold_ix;
  if (m > s.ix_tail) s.ix_tail = m;
  s.tail = frame_start(s.ix_tail);
}

/* retry: connect again after STRM_RELAY_RETRY_MS while the sender stays. */
static void close_target(relay_target_t *t, const char *why, bool retry) {
  if (t->fd < 0) return;
  AP_LOGI(TAG, "speaker %s audio closed (%s): %" PRIu64 " KiB sent",
          t->want.name, why, t->total_bytes / 1024U);
  close(t->fd);
  t->fd = -1;
  t->state = TGT_IDLE;
  t->hold = false;
  t->since_us = retry ? esp_timer_get_time() + STRM_RELAY_RETRY_MS * 1000LL : 0;
}

static void open_target(relay_target_t *t, int64_t now_us) {
  t->total_bytes = 0;
  t->stall_logged = false;
  t->slow_since_us = 0;
  const int fd = socket(AF_INET, SOCK_STREAM, IPPROTO_IP);
  if (fd < 0) {
    AP_LOGW(TAG, "speaker %s: no socket for audio (errno=%d)", t->want.name,
            errno);
    t->hold = false;
    t->since_us = now_us + STRM_RELAY_RETRY_MS * 1000LL;
    return;
  }
  const int flags = fcntl(fd, F_GETFL, 0);
  (void)fcntl(fd, F_SETFL, flags | O_NONBLOCK);
  const struct timeval tx_tv = {
      .tv_sec = 0, .tv_usec = STRM_RELAY_CLOSE_TIMEOUT_MS * 1000};
  (void)setsockopt(fd, SOL_SOCKET, SO_SNDTIMEO, &tx_tv, sizeof(tx_tv));
  struct sockaddr_in addr = {
      .sin_family = AF_INET,
      .sin_port = htons(t->want.port),
      .sin_addr.s_addr = t->want.ip,
  };
  t->fd = fd;
  t->since_us = now_us;
  if (connect(fd, (struct sockaddr *)&addr, sizeof(addr)) == 0) {
    t->state = TGT_SYNC;
    t->hold = false;
    AP_LOGI(TAG, "speaker %s audio connected to port %u", t->want.name,
            (unsigned)t->want.port);
  } else if (errno == EINPROGRESS) {
    t->state = TGT_CONNECTING;
  } else {
    AP_LOGW(TAG, "speaker %s audio connect to port %u failed (errno=%d)",
            t->want.name, (unsigned)t->want.port, errno);
    close_target(t, "connect failed", true);
  }
}

/* Follow the registry: a speaker that left, stopped or restarted its stream
 * loses its connection; a new listener is connected by start_connects(). */
static void refresh_targets(void) {
  const uint32_t gen = strm_speakers_audio_generation();
  if (gen == s.targets_gen) return;
  s.targets_gen = gen;
  strm_audio_target_t now[SURROUND_MAX_SPEAKERS];
  strm_speakers_audio_targets(now);
  for (size_t i = 0; i < SURROUND_MAX_SPEAKERS; ++i) {
    relay_target_t *t = &s.tgt[i];
    if (now[i].id != t->want.id) {
      close_target(t, now[i].id ? "speaker restarted its stream"
                                : "speaker left the stream",
                   false);
      t->state = TGT_IDLE;
      t->since_us = 0;
      t->hold = true; /* a new listener: do not let it miss the start */
    }
    t->want = now[i];
  }
}

static void start_connects(int64_t now_us) {
  for (size_t i = 0; i < SURROUND_MAX_SPEAKERS; ++i) {
    relay_target_t *t = &s.tgt[i];
    if (t->state == TGT_IDLE && t->fd < 0 && t->want.id && t->want.port &&
        now_us >= t->since_us) {
      open_target(t, now_us);
    }
  }
}

/* True while a speaker is about to join. A connected one waits only for the
 * first frame: without the hold, a burst released before that frame
 * arrives would be freed, and the speaker would start that much late
 * (2.4 s on the board, v4.5.37). */
static bool should_hold(int64_t now_us) {
  const int64_t hold_us = STRM_RELAY_HOLD_MS * 1000LL;
  for (size_t i = 0; i < SURROUND_MAX_SPEAKERS; ++i) {
    const relay_target_t *t = &s.tgt[i];
    if (t->state == TGT_SYNC) return true;
    if (t->want.pending && now_us - t->want.pending_since_us < hold_us)
      return true;
    if (t->state == TGT_CONNECTING && t->hold && now_us - t->since_us < hold_us)
      return true;
  }
  return false;
}

/* A connected speaker starts with the slowest live one (or, while one is
 * about to join, where the hold began), at a frame boundary. */
static void join_targets(int64_t now_us) {
  for (size_t i = 0; i < SURROUND_MAX_SPEAKERS; ++i) {
    relay_target_t *t = &s.tgt[i];
    if (t->state != TGT_SYNC) continue;
    uint64_t start = live_start_ix();
    if (s.hold_active && s.hold_ix < start) start = s.hold_ix;
    if (start >= s.ix_head) continue; /* no frame yet */
    t->state = TGT_LIVE;
    t->ix = start;
    t->pos = fx(start)->off;
    t->flush_gen = s.release_flush_gen == s.flush_gen ? s.flush_gen
                                                      : s.flush_gen - 1U;
    t->blocked_since_us = now_us;
#if defined(CONFIG_AIRPLAY_SURROUND_PLAYER_STREAMS) && CONFIG_AIRPLAY_SURROUND_PLAYER_STREAMS
    if (s.lanes) lane_skip(t);
#endif
    AP_LOGI(TAG, "speaker %s audio starts at the next frame boundary",
            t->want.name);
  }
}

/* A diagnosis: how long the speaker had audio to take and took none. A
 * long one is logged when it ends, with the time (a USB card stall). */
#define STRM_RELAY_WAIT_LOG_US 400000LL
static void note_wait(relay_target_t *t, int64_t now_us, bool sent) {
  const int64_t w = now_us - t->blocked_since_us;
  if (w > t->win_wait_max_us) t->win_wait_max_us = w;
  if (sent && !t->stall_logged && w >= STRM_RELAY_WAIT_LOG_US) {
    AP_LOGW(TAG, "speaker %s: its connection took no audio for %" PRId64 " ms",
            t->want.name, w / 1000LL);
  }
}

#if defined(CONFIG_AIRPLAY_SURROUND_PLAYER_STREAMS) && CONFIG_AIRPLAY_SURROUND_PLAYER_STREAMS
/* Lane mode: the speaker's own frames from pos up to the limit, gathered
 * into one sendmsg(); pos then stays inside an own frame or moves to the
 * next one. */
static void send_pending_lanes(relay_target_t *t, int64_t now_us) {
  target_flush(t);
  lane_skip(t);
  const uint64_t limit = target_limit(t);
  if (t->pos >= limit) {
    t->blocked_since_us = now_us; /* nothing to send: not stalled */
    return;
  }
  struct iovec iov[STRM_RELAY_LANE_IOV];
  uint64_t seg_end[STRM_RELAY_LANE_IOV]; /* stream offset where segment k ends */
  uint64_t seg_ix[STRM_RELAY_LANE_IOV];  /* its frame */
  int nseg = 0;
  uint64_t j = t->ix, from = t->pos;
  while (j < s.ix_head && nseg < STRM_RELAY_LANE_IOV) {
    const uint64_t end = frame_end(j);
    if (end > limit) break;
    if (from == frame_start(j) && !lane_frame_for(t, j)) {
      j++;
      from = frame_start(j);
      continue;
    }
    /* [from, end) of frame j, split where the ring wraps */
    while (from < end && nseg < STRM_RELAY_LANE_IOV) {
      const size_t at = (size_t)(from % STRM_RELAY_RING_BYTES);
      size_t len = (size_t)(end - from);
      if (len > STRM_RELAY_RING_BYTES - at) len = STRM_RELAY_RING_BYTES - at;
      iov[nseg].iov_base = s.ring + at;
      iov[nseg].iov_len = len;
      from += len;
      seg_end[nseg] = from;
      seg_ix[nseg] = j;
      nseg++;
    }
    if (from < end) break; /* out of segments inside this frame */
    j++;
    from = frame_start(j);
  }
  if (nseg == 0) {
    t->blocked_since_us = now_us;
    return;
  }
  struct msghdr msg = {.msg_iov = iov, .msg_iovlen = nseg};
  const int n = sendmsg(t->fd, &msg, MSG_DONTWAIT);
  if (n > 0) {
    uint64_t left = (uint64_t)n;
    for (int k = 0; k < nseg; ++k) {
      const uint64_t seg_start = seg_end[k] - iov[k].iov_len;
      t->ix = seg_ix[k];
      if (left < iov[k].iov_len) {
        t->pos = seg_start + left;
        left = 0;
        break;
      }
      left -= iov[k].iov_len;
      t->pos = seg_end[k];
    }
    while (t->ix < s.ix_head && frame_end(t->ix) <= t->pos) t->ix++;
    if (t->ix < s.ix_head && t->pos < frame_start(t->ix)) t->pos = frame_start(t->ix);
    lane_skip(t);
    t->total_bytes += (uint64_t)n;
    t->win_bytes += (uint32_t)n;
    note_wait(t, now_us, true);
    if (t->stall_logged) {
      AP_LOGI(TAG, "speaker %s takes audio again after %" PRId64 " ms",
              t->want.name, (now_us - t->blocked_since_us) / 1000LL);
      t->stall_logged = false;
    }
    t->blocked_since_us = now_us;
  } else if (n < 0 && (errno == EAGAIN || errno == EWOULDBLOCK ||
                       errno == EINTR)) {
    /* Its FIFO or the network is full: it waits, the others go on. */
    note_wait(t, now_us, false);
  } else {
    close_target(t, "send failed", true);
  }
}
#endif

static void send_pending(relay_target_t *t, int64_t now_us) {
  if (t->state != TGT_LIVE) return;
#if defined(CONFIG_AIRPLAY_SURROUND_PLAYER_STREAMS) && CONFIG_AIRPLAY_SURROUND_PLAYER_STREAMS
  if (s.lanes) {
    send_pending_lanes(t, now_us);
    return;
  }
#endif
  target_flush(t);
  target_late(t);
  const uint64_t limit = target_limit(t);
  if (t->pos >= limit) {
    t->blocked_since_us = now_us; /* nothing to send: not stalled */
    return;
  }
  const size_t at = (size_t)(t->pos % STRM_RELAY_RING_BYTES);
  size_t len = (size_t)(limit - t->pos);
  if (len > STRM_RELAY_RING_BYTES - at) len = STRM_RELAY_RING_BYTES - at;
  const int n = send(t->fd, s.ring + at, len, MSG_DONTWAIT);
  if (n > 0) {
    t->pos += (uint64_t)n;
    while (t->ix < s.ix_head && frame_end(t->ix) <= t->pos) t->ix++;
    t->total_bytes += (uint64_t)n;
    t->win_bytes += (uint32_t)n;
    note_wait(t, now_us, true);
    if (t->stall_logged) {
      AP_LOGI(TAG, "speaker %s takes audio again after %" PRId64 " ms",
              t->want.name, (now_us - t->blocked_since_us) / 1000LL);
      t->stall_logged = false;
    }
    t->blocked_since_us = now_us;
  } else if (n < 0 && (errno == EAGAIN || errno == EWOULDBLOCK ||
                       errno == EINTR)) {
    /* Its FIFO or the network is full: it waits, the others go on. */
    note_wait(t, now_us, false);
  } else {
    close_target(t, "send failed", true);
  }
}

static bool wants_write(relay_target_t *t) {
  if (t->state != TGT_LIVE) return false;
  target_flush(t);
  target_late(t); /* nothing in lane mode: no anchor there */
#if defined(CONFIG_AIRPLAY_SURROUND_PLAYER_STREAMS) && CONFIG_AIRPLAY_SURROUND_PLAYER_STREAMS
  if (s.lanes) lane_skip(t);
#endif
  return t->pos < target_limit(t);
}

/* Another live speaker is further on: this one, not the sender, is slow. */
static bool other_ahead(size_t self) {
  for (size_t i = 0; i < SURROUND_MAX_SPEAKERS; ++i) {
    const relay_target_t *t = &s.tgt[i];
    if (i != self && t->state == TGT_LIVE && t->pos > s.tgt[self].pos) return true;
  }
  return false;
}

/* The buffer is nearly full: the sender's audio will soon wait for room. */
static bool buffer_low(void) {
  return STRM_RELAY_RING_BYTES - (s.head - s.tail) < STRM_RELAY_STALL_ROOM_BYTES ||
         STRM_RELAY_INDEX - (s.ix_head - s.ix_tail) < STRM_RELAY_INDEX / 8U;
}

static void check_targets(int64_t now_us) {
  const bool playing = __atomic_load_n(&s.playing, __ATOMIC_ACQUIRE);
  if (playing && !s.was_playing) s.playing_since_us = now_us;
  s.was_playing = playing;
  for (size_t i = 0; i < SURROUND_MAX_SPEAKERS; ++i) {
    relay_target_t *t = &s.tgt[i];
    if (t->state == TGT_CONNECTING &&
        now_us - t->since_us > STRM_RELAY_CONNECT_TIMEOUT_MS * 1000LL) {
      close_target(t, "connect timed out", true);
      continue;
    }
    if (t->state != TGT_LIVE) continue;
#if defined(CONFIG_AIRPLAY_SURROUND_PLAYER_STREAMS) && CONFIG_AIRPLAY_SURROUND_PLAYER_STREAMS
    if (s.lanes) lane_skip(t);
#endif
    if (t->pos >= target_limit(t)) {
      /* Nothing to send is not a stall: the sender sends in bursts (6 s
       * apart from the iPhone, 102 s at the end of a track on the board,
       * v4.5.38), and without this the first audio after such a gap read as
       * a stall that long. */
      t->blocked_since_us = now_us;
      continue;
    }
    if (!t->stall_logged &&
        now_us - t->blocked_since_us > STRM_RELAY_STALL_LOG_MS * 1000LL) {
      /* Normal while paused with full FIFOs; otherwise this speaker keeps
       * old audio in the buffer. */
      AP_LOGW(TAG, "speaker %s has not taken audio for %d s",
              t->want.name, STRM_RELAY_STALL_LOG_MS / 1000);
      t->stall_logged = true;
    }
    /* Stalled while the sender plays: counted from the later of its last
     * progress and the start of playing (a resume after a pause). */
    const int64_t since = t->blocked_since_us > s.playing_since_us
                              ? t->blocked_since_us : s.playing_since_us;
    /* Dropped only when it is what fills the buffer (the oldest frame kept
     * is its own): otherwise it may still catch up without a gap. */
    if (playing && now_us - since > STRM_RELAY_STALL_DROP_MS * 1000LL &&
        other_ahead(i) && t->ix == s.ix_tail && buffer_low()) {
      AP_LOGW(TAG, "speaker %s took no audio for %" PRId64 " s while the others "
                   "did and fills the buffer (%u KiB): dropped from the stream "
                   "so they keep playing, again in %d s",
              t->want.name, (now_us - since) / 1000000LL,
              (unsigned)((s.head - s.tail) / 1024U),
              STRM_RELAY_STALL_RETRY_MS / 1000);
      close_target(t, "stalled", true);
      t->since_us = now_us + STRM_RELAY_STALL_RETRY_MS * 1000LL;
      continue;
    }
    /* The cheap tests first: the FIFO is asked only for the one that holds
     * the buffer. */
    const bool slow = playing && t->ix == s.ix_tail && other_ahead(i) && buffer_low() &&
                      strm_speakers_fifo_low(t->want.id, STRM_RELAY_SLOW_FIFO_KIB);
    if (!slow) {
      t->slow_since_us = 0;
    } else if (!t->slow_since_us) {
      t->slow_since_us = now_us;
    } else if (now_us - t->slow_since_us > STRM_RELAY_SLOW_DROP_MS * 1000LL) {
      AP_LOGW(TAG, "speaker %s takes audio slower than it plays (its FIFO under %u KiB for "
                   "%d s) and holds the buffer (%u KiB): dropped from the stream so the "
                   "others keep playing, again in %d s",
              t->want.name, (unsigned)STRM_RELAY_SLOW_FIFO_KIB, STRM_RELAY_SLOW_DROP_MS / 1000,
              (unsigned)((s.head - s.tail) / 1024U), STRM_RELAY_STALL_RETRY_MS / 1000);
      close_target(t, "too slow", true);
      t->since_us = now_us + STRM_RELAY_STALL_RETRY_MS * 1000LL;
    }
  }
}

static void close_client(const char *why) {
  if (s.client_sock < 0) return;
  log_window(true);
  AP_LOGI(TAG, "sender audio connection closed (%s): %" PRIu64 " pkts, %" PRIu64
               " KiB",
          why, s.stream.total_packets, s.stream.total_bytes / 1024U);
  close(s.client_sock);
  s.client_sock = -1;
  /* Mirror the sender: each speaker's connection ends with it. */
  for (size_t i = 0; i < SURROUND_MAX_SPEAKERS; ++i) {
    close_target(&s.tgt[i], "sender closed its connection", false);
    s.tgt[i].hold = true;
  }
  stream_reset();
}

static void accept_client(void) {
  const int c = accept(s.listen_sock, NULL, NULL);
  if (c < 0) return;
  const struct timeval tx_tv = {
      .tv_sec = 0, .tv_usec = STRM_RELAY_CLOSE_TIMEOUT_MS * 1000};
  (void)setsockopt(c, SOL_SOCKET, SO_SNDTIMEO, &tx_tv, sizeof(tx_tv));
  /* A newly accepted connection is a fresh sequential byte stream. */
  close_client("replaced by a new connection");
  s.client_sock = c;
  stream_reset();
#if defined(CONFIG_AIRPLAY_SURROUND_PLAYER_STREAMS) && CONFIG_AIRPLAY_SURROUND_PLAYER_STREAMS
  s.lanes = __atomic_load_n(&s_lanes_next, __ATOMIC_ACQUIRE);
  if (s.lanes) AP_LOGI(TAG, "sender is the Streamer's player: lane mode");
#endif
  for (size_t i = 0; i < SURROUND_MAX_SPEAKERS; ++i) {
    s.tgt[i].hold = true;
    s.tgt[i].since_us = 0;
  }
  AP_LOGI(TAG, "sender audio connected on port %u", (unsigned)s.port);
}

/* Room in the buffer for another read: bytes, and frame entries for the
 * smallest frames it could hold. */
static relay_rx_limit_t receive_limit(void) {
  if (STRM_RELAY_RING_BYTES - (s.head - s.tail) < STRM_RELAY_CHUNK)
    return RX_RING_FULL;
  if (STRM_RELAY_INDEX - (s.ix_head - s.ix_tail) <=
      STRM_RELAY_CHUNK / STRM_RELAY_MIN_WIRE_LEN + 1U)
    return RX_INDEX_FULL;
  return RX_READY;
}

static void receive(void) {
  const size_t at = (size_t)(s.head % STRM_RELAY_RING_BYTES);
  size_t room = STRM_RELAY_RING_BYTES - (size_t)(s.head - s.tail);
  if (room > STRM_RELAY_CHUNK) room = STRM_RELAY_CHUNK;
  if (room > STRM_RELAY_RING_BYTES - at) room = STRM_RELAY_RING_BYTES - at;
  const int r = recv(s.client_sock, s.ring + at, room, 0);
  if (r > 0) {
    if (!consume(s.ring + at, (size_t)r, s.head)) {
      close_client("invalid framing");
      return;
    }
    s.head += (uint64_t)r;
    /* Sample before the relay frees sent bytes, including between log windows. */
    const uint32_t buffered = (uint32_t)(s.head - s.tail);
    if (buffered > s.stream.win_buffer_peak) s.stream.win_buffer_peak = buffered;
    if (buffered > s.stream.stream_buffer_peak) s.stream.stream_buffer_peak = buffered;
  } else if (r == 0) {
    close_client("sender closed");
  } else if (errno != EAGAIN && errno != EWOULDBLOCK && errno != EINTR) {
    close_client("recv error");
  }
}

static void relay_task(void *arg) {
  (void)arg;
  uint8_t scratch[16];
  while (s.running) {
    int64_t now_us = esp_timer_get_time();
    refresh_targets();
    take_flush();
    take_anchor(now_us);
    const bool connected = s.client_sock >= 0;
    if (connected) start_connects(now_us);
    const bool hold = connected && should_hold(now_us);
    if (hold && !s.hold_active) {
      s.hold_active = true;
      s.hold_ix = live_start_ix();
    } else if (!hold) {
      s.hold_active = false;
    }
    advance_release(now_us);
    join_targets(now_us);
#if defined(CONFIG_AIRPLAY_SURROUND_PLAYER_STREAMS) && CONFIG_AIRPLAY_SURROUND_PLAYER_STREAMS
    if (s.lanes)
      for (size_t i = 0; i < SURROUND_MAX_SPEAKERS; ++i) lane_skip(&s.tgt[i]);
#endif
    advance_tail();
    const relay_rx_limit_t rx_limit = connected ? receive_limit() : RX_READY;
    const int sel_client = connected && rx_limit == RX_READY ? s.client_sock : -1;

    fd_set rd, wr;
    FD_ZERO(&rd);
    FD_ZERO(&wr);
    FD_SET(s.listen_sock, &rd);
    int maxfd = s.listen_sock;
    if (sel_client >= 0) {
      FD_SET(sel_client, &rd);
      if (sel_client > maxfd) maxfd = sel_client;
    }
    for (size_t i = 0; i < SURROUND_MAX_SPEAKERS; ++i) {
      relay_target_t *t = &s.tgt[i];
      if (t->fd < 0) continue;
      FD_SET(t->fd, &rd); /* speakers send nothing: readable means closed */
      if (t->state == TGT_CONNECTING || wants_write(t)) FD_SET(t->fd, &wr);
      if (t->fd > maxfd) maxfd = t->fd;
    }
    const int poll_ms = hold || s.paced ? STRM_RELAY_HOLD_POLL_MS : STRM_RELAY_POLL_MS;
    if (s.paced) s.stream.win_paced_ms += (uint32_t)poll_ms;
    struct timeval tv = {.tv_sec = 0, .tv_usec = poll_ms * 1000};
    const int64_t wait_start_us = rx_limit != RX_READY ? esp_timer_get_time() : 0;
    const int n = select(maxfd + 1, &rd, &wr, NULL, &tv);
    now_us = esp_timer_get_time();
    if (rx_limit == RX_RING_FULL)
      s.stream.win_rx_ring_hold_us += (uint64_t)(now_us - wait_start_us);
    else if (rx_limit == RX_INDEX_FULL)
      s.stream.win_rx_index_hold_us += (uint64_t)(now_us - wait_start_us);
    if (!s.running) break;
    if (n < 0) {
      if (errno != EINTR) {
        ESP_LOGE(TAG, "select errno=%d", errno);
        vTaskDelay(pdMS_TO_TICKS(20));
      }
      continue;
    }

    /* The sender first, so what it sent can go out in this pass; then the
     * speakers; then a new sender. Closing happens only after every
     * descriptor in the sets has been looked at. */
    if (n > 0 && sel_client >= 0 && sel_client == s.client_sock &&
        FD_ISSET(sel_client, &rd)) {
      receive();
      take_flush();
      advance_release(now_us);
    }
    for (size_t i = 0; n > 0 && i < SURROUND_MAX_SPEAKERS; ++i) {
      relay_target_t *t = &s.tgt[i];
      if (t->fd < 0) continue;
      if (FD_ISSET(t->fd, &rd)) {
        const int r = recv(t->fd, scratch, sizeof(scratch), MSG_DONTWAIT);
        if (r == 0 || (r < 0 && errno != EAGAIN && errno != EWOULDBLOCK &&
                       errno != EINTR)) {
          close_target(t, r == 0 ? "speaker closed" : "connection error", true);
          continue;
        }
      }
      if (!FD_ISSET(t->fd, &wr)) continue;
      if (t->state == TGT_CONNECTING) {
        int err = 0;
        socklen_t elen = sizeof(err);
        (void)getsockopt(t->fd, SOL_SOCKET, SO_ERROR, &err, &elen);
        if (err == 0) {
          t->state = TGT_SYNC;
          t->hold = false;
          AP_LOGI(TAG, "speaker %s audio connected to port %u in %" PRId64 " ms",
                  t->want.name, (unsigned)t->want.port,
                  (now_us - t->since_us) / 1000LL);
        } else {
          AP_LOGW(TAG, "speaker %s audio connect to port %u failed (errno=%d)",
                  t->want.name, (unsigned)t->want.port, err);
          close_target(t, "connect failed", true);
        }
      } else {
        send_pending(t, now_us);
      }
    }
    check_targets(now_us); /* may drop a stalled speaker */

    if (n > 0 && FD_ISSET(s.listen_sock, &rd)) accept_client();

    if (s.client_sock >= 0) log_window(false);
  }

  close_client("relay stopped");
  for (size_t i = 0; i < SURROUND_MAX_SPEAKERS; ++i) {
    close_target(&s.tgt[i], "relay stopped", false);
  }
  close(s.listen_sock);
  s.listen_sock = -1;
  s.task = NULL;
  vTaskDelete(NULL);
}

esp_err_t strm_relay_reserve(void) {
  /* Kept for every later stream once allocated. */
  if (!s.ring) {
    s.ring = heap_caps_malloc(STRM_RELAY_RING_BYTES,
                              MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
  }
  if (!s.ix) {
    s.ix = heap_caps_malloc(STRM_RELAY_INDEX * sizeof(frame_ix_t),
                            MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
  }
  if (!s.ring || !s.ix) {
    ESP_LOGE(TAG, "no PSRAM for the %u KiB audio buffer",
             (unsigned)(STRM_RELAY_RING_BYTES / 1024U));
    return ESP_ERR_NO_MEM;
  }
  return ESP_OK;
}

esp_err_t strm_relay_start(uint16_t requested_port, uint16_t *bound_port) {
  if (s.running) {
    if (bound_port) *bound_port = s.port;
    return ESP_OK;
  }
  if (s.task) return ESP_ERR_INVALID_STATE;
  const esp_err_t mem = strm_relay_reserve();
  if (mem != ESP_OK) return mem;

  uint16_t bound = requested_port;
  s.listen_sock = socket_utils_bind_tcp_listener(requested_port, 1, true, &bound);
  if (s.listen_sock < 0) return ESP_FAIL;
  s.port = bound;
  stream_reset();
  /* Take the registry as it is now on the first pass. */
  s.targets_gen = strm_speakers_audio_generation() - 1U;
  for (size_t i = 0; i < SURROUND_MAX_SPEAKERS; ++i) {
    memset(&s.tgt[i], 0, sizeof(s.tgt[i]));
    s.tgt[i].fd = -1;
  }
  s.running = true;
  if (xTaskCreatePinnedToCore(relay_task, "strm_relay", STRM_RELAY_STACK, NULL,
                              STRM_RELAY_PRIORITY, &s.task,
                              STRM_RELAY_CORE) != pdPASS) {
    s.running = false;
    close(s.listen_sock);
    s.listen_sock = -1;
    return ESP_FAIL;
  }
  AP_LOGI(TAG, "buffered audio listener port=%u; ring %" PRIu32
          " KiB, advertised %" PRIu32 " KiB",
          (unsigned)bound, STRM_RELAY_RING_BYTES / 1024U,
          AP2_BUFFERED_AUDIO_ADVERTISED_BYTES / 1024U);
  if (bound_port) *bound_port = bound;
  return ESP_OK;
}

void strm_relay_stop(void) {
#if defined(CONFIG_AIRPLAY_SURROUND_PLAYER_STREAMS) && CONFIG_AIRPLAY_SURROUND_PLAYER_STREAMS
  __atomic_store_n(&s_lanes_next, false, __ATOMIC_RELEASE);
#endif
  s.running = false;
  for (int i = 0; s.task && i < STRM_RELAY_STOP_WAIT_MS / 10; ++i) {
    vTaskDelay(pdMS_TO_TICKS(10));
  }
  if (s.task) ESP_LOGE(TAG, "relay task did not stop within %d ms",
                       STRM_RELAY_STOP_WAIT_MS);
  else s.port = 0;
}

bool strm_relay_is_idle(void) { return !s.running && !s.task; }

void strm_relay_set_playing(bool playing) {
  __atomic_store_n(&s.playing, playing, __ATOMIC_RELEASE);
  if (!playing) strm_relay_clear_anchor();
}

void strm_relay_set_anchor(uint64_t clock_id, uint64_t network_time_ns,
                         uint32_t rtp_time) {
  taskENTER_CRITICAL(&s_anchor_mux);
  s_anchor_req.gen++;
  s_anchor_req.valid = true;
  s_anchor_req.clock_id = clock_id;
  s_anchor_req.network_ns = network_time_ns;
  s_anchor_req.rtp = rtp_time;
  taskEXIT_CRITICAL(&s_anchor_mux);
}

void strm_relay_clear_anchor(void) {
  taskENTER_CRITICAL(&s_anchor_mux);
  if (s_anchor_req.valid) {
    s_anchor_req.gen++;
    s_anchor_req.valid = false;
  }
  taskEXIT_CRITICAL(&s_anchor_mux);
}

void strm_relay_deferred_flush(uint32_t from_seq) {
  taskENTER_CRITICAL(&s_anchor_mux);
  s_defer_from[s_defer_count % STRM_RELAY_DEFER_KEEP] = from_seq & STRM_RELAY_SEQ_MASK;
  s_defer_count++;
  taskEXIT_CRITICAL(&s_anchor_mux);
}

#if defined(CONFIG_AIRPLAY_SURROUND_PLAYER_STREAMS) && CONFIG_AIRPLAY_SURROUND_PLAYER_STREAMS
void strm_relay_set_lanes(bool lanes) {
  __atomic_store_n(&s_lanes_next, lanes, __ATOMIC_RELEASE);
}
#endif

void strm_relay_flush(uint32_t until_seq) {
  strm_relay_clear_anchor(); /* the next track comes with its own */
  /* Until block 0: no frame is discarded, as in the speakers
   * (sound_engine_set_immediate_flush). As a sequence number, 0 would hold
   * back the upper half of them. */
  if ((until_seq & STRM_RELAY_SEQ_MASK) == 0U) return;
  taskENTER_CRITICAL(&s_flush_mux);
  s_flush_req_seq = until_seq & STRM_RELAY_SEQ_MASK;
  s_flush_req_gen++;
  taskEXIT_CRITICAL(&s_flush_mux);
}
