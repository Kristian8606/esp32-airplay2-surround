#include "strm_speakers.h"

#include <arpa/inet.h>
#include <errno.h>
#include <inttypes.h>
#include <math.h>
#include <string.h>
#include <sys/select.h>
#include <netinet/in.h>
#include <sys/socket.h>
#include <unistd.h>

#include "airplay_log.h"
#include "esp_heap_caps.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "esp_wifi.h"
#include "strm_calib.h"
#include "strm_fw.h"
#include "strm_local_src.h"
#include "strm_radio.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "freertos/task.h"
#include "mdns.h"
#include "apple_clock.h"
#include "nvs.h"
#include "settings.h"
#include "socket_utils.h"
#include "surround_route.h"
#include "tsf_fit.h"

static const char *TAG = "strm_speakers";

#define STRM_SPEAKERS_CORE      1
#define STRM_SPEAKERS_PRIORITY  5
#define STRM_SPEAKERS_STACK     5120U
#define STRM_SPEAKERS_POLL_MS   200
/* lwIP may retry FIN allocation during shutdown/close even with nonblocking
 * sends. Bound that retry so a failed link cannot hold TIME for 20 seconds. */
#define STRM_CONTROL_CLOSE_TIMEOUT_MS 200
#define STRM_FRAME_MAX          (3U + SURROUND_MAX_PAYLOAD)
/* What the control socket did not take (a Wi-Fi dropout: TIME goes out
 * 8 times a second, TCP_NODELAY, and lwIP queues ~90 segments, ~11 s, while a
 * speaker in a stream may be away 20 s): sent on as soon as it can. TIME and
 * PING are skipped meanwhile (the next one says the same). Full, the speaker
 * is dropped as before. */
#define STRM_TX_BACKLOG         512U
/* A START the speaker answered with an error (no memory yet, the engine
 * busy): sent again after 1, 2 and 4 s; then it waits for the next FLUSH. */
#define STRM_START_TRIES        3
#define STRM_BSSID_REFRESH_MS   2000
#define STRM_TIME_LOG_MS        10000
/* A speaker playing calibration chirps answers within this time. */
#define STRM_CAL_LINK_GRACE_US  (15LL * 1000000LL)
/* Firmware from the Streamer: tries per speaker and image, how long one
 * install may take (counted only while nothing plays: the speaker restarts
 * only between streams), and how long nothing must have played (a track
 * change is a STOP and a new SETUP 50 ms apart). A speaker that went away
 * and is not back at all by then may not start with the image: the rollout
 * stops there (strm_fw_halt) instead of taking the next speaker. One that is
 * back with its old build only failed: the others go on, and it is tried
 * again once no untried speaker has come for STRM_FW_RETRY_US (one of another
 * protocol version connects every few seconds and is refused meanwhile, so it
 * counts as back for STRM_FW_SEEN_US). The speaker fetches the image from the
 * web server (main.c). */
#define STRM_FW_ATTEMPTS        3
#define STRM_FW_TIMEOUT_US      (180LL * 1000000LL)
#define STRM_FW_RETRY_US        (20LL * 1000000LL)
#define STRM_FW_SEEN_US         (30LL * 1000000LL)
/* The transfer ended this long ago and the speaker is there with another
 * build: it does not install any more, no need for the whole timeout. */
#define STRM_FW_SETTLE_US       (45LL * 1000000LL)
#define STRM_FW_HTTP_PORT       80

typedef enum {
  SPK_FREE = 0,
  SPK_CONNECTED, /* TCP up, no HELLO yet */
  SPK_WAITING,   /* joined during a stream: waits for the sender's FLUSH */
  SPK_ACTIVE,    /* receives every forwarded call */
} spk_state_t;

typedef struct {
  int fd;
  spk_state_t state;
  bool dead; /* a send failed: shut down, the task closes it */
  char ip[16];
  uint32_t ip_addr; /* network byte order */
  surround_hello_t hello;
  surround_config_t config; /* last CONFIG from the speaker */
  bool config_valid;
  surround_outputs_t outputs; /* last OUTPUTS, follows every CONFIG */
  bool outputs_valid;
  /* A CONFIG whose OUTPUTS is not here yet: the two are taken together, so a
   * pair never looks like one speaker in between. */
  surround_config_t config_next;
  bool config_waits;
  surround_status_t status; /* last STATUS */
  int64_t status_us;        /* when it came, 0 = never */
  /* Audio target (strm_audio_target_t), from START_RESULT; 0 while none. */
  uint16_t audio_port;      /* buffered TCP */
  uint16_t rt_data_port;    /* realtime UDP */
  uint16_t rt_control_port;
  uint32_t audio_id;
  bool audio_pending;
  int64_t audio_pending_since_us;
  int64_t last_rx_us;
  /* CAL_PLAY sent: the speaker plays chirps and is silent meanwhile, so the
   * link timeout waits until this time. 0 = none. */
  int64_t cal_until_us;
  /* FW_UPDATE sent to a speaker of another protocol version: it stays
   * connected (without joining) until it restarts. */
  bool fw_only;
  uint8_t rx[STRM_FRAME_MAX];
  size_t rx_have;
  uint8_t tx[STRM_TX_BACKLOG]; /* STRM_TX_BACKLOG */
  size_t tx_len;
  uint8_t start_tries;       /* STRM_START_TRIES */
  int64_t start_retry_us;    /* 0 = none */
  /* Front high-pass last sent (front_hp_tick), and when; 0 = never. */
  uint16_t hp_sent;
  int64_t hp_sent_us;
} strm_speaker_t;

/* The session state the active speakers already have, replayed to a waiting
 * speaker when it joins at a FLUSH. */
typedef enum {
  REC_STREAM_TYPE,
  REC_FORMAT,
  REC_ENCRYPTION,
  REC_START,
  REC_CLIENT_CONTROL,
  REC_LATENCY,
  REC_VOLUME,
  REC_ANCHOR, /* SET_ANCHOR or REALTIME_ANCHOR */
  REC_PLAY, /* last SET_PLAYING or PAUSE */
  REC_COUNT
} rec_kind_t;

typedef struct {
  bool valid;
  uint8_t type;
  uint8_t len;
  uint8_t payload[SURROUND_MAX_PAYLOAD];
} rec_t;

static SemaphoreHandle_t s_lock;
static int s_listen = -1;
static strm_speaker_t s_spk[SURROUND_MAX_SPEAKERS];
static rec_t s_rec[REC_COUNT];
static uint32_t s_audio_gen;
static uint32_t s_next_audio_id;
/* Sender time (TIME messages); used by the speakers task only. */
static tsf_fit_t s_tsf;
/* A copy for other tasks (room calibration), under s_lock. */
static tsf_fit_t s_tsf_shared;
static uint8_t s_bssid[6];
static int64_t s_bssid_read_us;
static int64_t s_time_log_us;
/* Firmware from the Streamer, under s_lock: tries per speaker for the
 * current image, and the one install under way. */
typedef struct {
  uint8_t mac[6];
  uint32_t generation;
  uint8_t attempts;
  bool manual;       /* too old for FW_UPDATE */
  int8_t channel;
  char name[24];
  char ip[16];
  char firmware[24];
  int64_t seen_us;   /* last HELLO of another protocol version, 0 = none */
} fw_try_t;
#define FW_TRIES (2U * SURROUND_MAX_SPEAKERS)
static fw_try_t *s_fw_tries; /* FW_TRIES, in PSRAM */
static uint32_t s_fw_tries_next;
static struct {
  bool active;
  uint8_t mac[6];
  char name[24];
  char ip[16];
  char firmware[24];
  int8_t channel;
  uint32_t ip_addr;
  uint32_t generation; /* of the image it was sent for */
  int64_t since_us; /* FW_UPDATE sent; STRM_FW_TIMEOUT_US from here */
  bool left; /* its connection closed since FW_UPDATE (it restarted) */
  int64_t seen_us; /* last HELLO with another build since then, 0 = none */
} s_fw_busy;
static int64_t s_fw_ended_us; /* when the last install ended */
#if defined(SURROUND_PROTO_MEASURE)
/* REW mode (strm_speakers_set_measure), under s_lock. */
static surround_measure_t s_measure;
static uint8_t s_measure_mac[6];
static bool s_measure_mac_valid;

#endif
/* strm_speakers_post_volume() -> speakers task. */
static int32_t s_volume_next;
static bool s_volume_dirty;

/* Caller holds s_lock. */
static void audio_changed(void) {
  __atomic_add_fetch(&s_audio_gen, 1U, __ATOMIC_RELEASE);
}

static const char *state_name(spk_state_t st) {
  switch (st) {
    case SPK_CONNECTED: return "connected";
    case SPK_WAITING: return "waiting for FLUSH";
    case SPK_ACTIVE: return "active";
    default: return "free";
  }
}

static const char *spk_label(const strm_speaker_t *sp) {
  return sp->hello.name[0] ? sp->hello.name : sp->ip;
}

static bool has_audio(const strm_speaker_t *sp) {
  return sp->audio_port || sp->rt_data_port || sp->audio_pending;
}

/* Caller holds s_lock. */
static void clear_audio(strm_speaker_t *sp) {
  if (!has_audio(sp)) return;
  sp->audio_port = 0;
  sp->rt_data_port = 0;
  sp->rt_control_port = 0;
  sp->audio_pending = false;
  audio_changed();
}

/* Caller holds s_lock. */
static void drop_link(strm_speaker_t *sp, const char *what, uint8_t type, int n) {
  AP_LOGW(TAG, "speaker %s dropped: %s of message 0x%02x (%d, errno=%d)",
          spk_label(sp), what, type, n, errno);
  sp->dead = true;
  shutdown(sp->fd, SHUT_RDWR);
  clear_audio(sp);
}

/* Caller holds s_lock. The backlog on; false when the link broke. */
static bool tx_flush(strm_speaker_t *sp) {
  if (sp->fd < 0 || sp->dead) return false;
  if (!sp->tx_len) return true;
  const int n = send(sp->fd, sp->tx, sp->tx_len, MSG_DONTWAIT);
  if (n > 0) {
    sp->tx_len -= (size_t)n;
    memmove(sp->tx, sp->tx + n, sp->tx_len);
    return true;
  }
  if (n < 0 && (errno == EAGAIN || errno == EWOULDBLOCK || errno == EINTR)) return true;
  drop_link(sp, "send of the backlog failed", sp->tx[2], n);
  return false;
}

/* Caller holds s_lock. */
static void send_frame(strm_speaker_t *sp, uint8_t type, const void *payload,
                       size_t len) {
  if (sp->fd < 0 || sp->dead || len > SURROUND_MAX_PAYLOAD) return;
  uint8_t buf[STRM_FRAME_MAX];
  const size_t body = 1U + len;
  const size_t total = 2U + body;
  buf[0] = (uint8_t)(body >> 8);
  buf[1] = (uint8_t)body;
  buf[2] = type;
  if (len) memcpy(buf + 3, payload, len);
  const bool skippable = type == SURROUND_MSG_TIME || type == SURROUND_MSG_PING;
  /* A speaker playing CAL_PLAY reads nothing until it ends: TIME and PING
   * would only pile up in its receive queue (protocol 17). */
  if (skippable && sp->cal_until_us && esp_timer_get_time() < sp->cal_until_us) return;
  if (!tx_flush(sp)) return;
  if (sp->tx_len) { /* behind what waits: in order, after it */
    if (skippable) return;
    if (sp->tx_len + total > sizeof(sp->tx)) {
      drop_link(sp, "the control link is full: no room", type, -1);
      return;
    }
    memcpy(sp->tx + sp->tx_len, buf, total);
    sp->tx_len += total;
  } else {
    const int n = send(sp->fd, buf, total, MSG_DONTWAIT);
    if (n != (int)total) {
      if (n < 0 && errno != EAGAIN && errno != EWOULDBLOCK && errno != EINTR) {
        drop_link(sp, "send failed", type, n);
        return;
      }
      const size_t sent = n > 0 ? (size_t)n : 0U;
      if (!sent && skippable) return; /* the next one says the same */
      /* the rest goes when the socket has room: a partial frame never
       * breaks the framing */
      memcpy(sp->tx, buf + sent, total - sent);
      sp->tx_len = total - sent;
    }
  }
  /* The speaker opens (START_*) or closes (STOP) its audio ports: the
   * relays follow. */
  if (type == SURROUND_MSG_START_BUFFERED) {
    clear_audio(sp);
    sp->audio_pending = true;
    sp->audio_pending_since_us = esp_timer_get_time();
    audio_changed();
  } else if (type == SURROUND_MSG_START_STREAM || type == SURROUND_MSG_STOP) {
    clear_audio(sp);
  }
}

/* Caller holds s_lock. Only the speakers task closes sockets, so the fd set it
 * selects on never contains a closed descriptor. */
static void close_speaker(strm_speaker_t *sp, const char *why) {
  if (sp->fd < 0) return;
  AP_LOGI(TAG, "speaker %s disconnected (%s)", spk_label(sp), why);
  if (s_fw_busy.active && memcmp(s_fw_busy.mac, sp->hello.mac, 6) == 0) {
    s_fw_busy.left = true;
  }
  if (has_audio(sp)) audio_changed();
  close(sp->fd);
  memset(sp, 0, sizeof(*sp));
  sp->fd = -1;
}

static bool session_active(void) {
  return s_rec[REC_FORMAT].valid || s_rec[REC_START].valid;
}

/* Realtime audio is near-live (about 2 s ahead) and carries its timing in
 * every second's sync packet: a speaker can join at once. */
static bool realtime_session(void) {
  return s_rec[REC_STREAM_TYPE].valid &&
         s_rec[REC_STREAM_TYPE].payload[0] == SURROUND_STREAM_REALTIME;
}

/* A speaker in a stream may be silent this long (a Wi-Fi dropout) before it
 * is dropped; it plays on its buffer meanwhile. Caller holds s_lock. */
static int64_t link_timeout_us(const strm_speaker_t *sp) {
  const bool stream = session_active() && sp->state != SPK_CONNECTED;
  return (int64_t)(stream ? SURROUND_LINK_TIMEOUT_STREAM_MS
                          : SURROUND_LINK_TIMEOUT_MS) * 1000LL;
}

/* ---- Firmware from the Streamer (strm_fw.c); caller holds s_lock ---- */

static fw_try_t *fw_tries(const uint8_t mac[6], uint32_t generation) {
  fw_try_t *t = NULL;
  for (size_t i = 0; i < FW_TRIES; ++i) {
    if (memcmp(s_fw_tries[i].mac, mac, 6) == 0) t = &s_fw_tries[i];
  }
  if (!t) {
    t = &s_fw_tries[s_fw_tries_next];
    s_fw_tries_next = (s_fw_tries_next + 1U) % FW_TRIES;
    memcpy(t->mac, mac, 6);
    t->generation = generation;
    t->attempts = 0;
  }
  if (t->generation != generation) {
    t->generation = generation; /* a new image: new tries */
    t->attempts = 0;
  }
  return t;
}

/* The attempts of this speaker at this image, without making an entry: the
 * speakers list only reads (it runs every few seconds for the page). */
static uint8_t fw_attempts(const uint8_t mac[6], uint32_t generation) {
  for (size_t i = 0; i < FW_TRIES; ++i) {
    if (memcmp(s_fw_tries[i].mac, mac, 6) == 0)
      return s_fw_tries[i].generation == generation ? s_fw_tries[i].attempts : 0U;
  }
  return 0U;
}

/* What the page shows of a speaker the Streamer cannot take. */
static void fw_note(const strm_speaker_t *sp, const surround_hello_t *h, uint32_t generation) {
  fw_try_t *t = fw_tries(h->mac, generation);
  t->manual = h->version < SURROUND_PROTO_FW_UPDATE;
  t->channel = h->channel;
  strlcpy(t->name, h->name, sizeof(t->name));
  strlcpy(t->ip, sp->ip, sizeof(t->ip));
  strlcpy(t->firmware, h->firmware, sizeof(t->firmware));
}

/* A speaker that runs the image has not failed at it (updated by hand). */
static void fw_installed(const surround_hello_t *h) {
  strm_fw_image_t img;
  strm_fw_get(&img);
  for (size_t i = 0; i < FW_TRIES; ++i) {
    fw_try_t *t = &s_fw_tries[i];
    if (memcmp(t->mac, h->mac, 6) != 0) continue;
    t->seen_us = 0; /* it is in the list now */
    if (img.valid && strcmp(h->firmware, img.id) == 0) t->attempts = 0;
  }
}

/* A speaker may update now: at once, even during a stream (that speaker
 * stops playing for it), only not during a room calibration. */
static bool fw_allowed(void) { return !strm_calib_running(); }

/* The speaker can take the image and runs another build. One that failed
 * before lets the untried speakers go first. */
static bool fw_wanted(const surround_hello_t *h, const strm_fw_image_t *img,
                      int64_t now_us) {
  if (!img->valid || img->halted || h->version < SURROUND_PROTO_FW_UPDATE ||
      strcmp(h->firmware, img->id) == 0) {
    return false;
  }
  const uint8_t tries = fw_attempts(h->mac, img->generation);
  return tries == 0U ||
         (tries < STRM_FW_ATTEMPTS && now_us - s_fw_ended_us > STRM_FW_RETRY_US);
}

/* The speaker of the install that ran out of time went away: it is back, on
 * its old build. */
static bool fw_busy_back(int64_t now_us) {
  for (size_t i = 0; i < SURROUND_MAX_SPEAKERS; ++i) {
    const strm_speaker_t *sp = &s_spk[i];
    if (sp->fd >= 0 && !sp->dead &&
        memcmp(sp->hello.mac, s_fw_busy.mac, sizeof(s_fw_busy.mac)) == 0) {
      return true;
    }
  }
  return s_fw_busy.seen_us != 0 && now_us - s_fw_busy.seen_us < STRM_FW_SEEN_US;
}

static void fw_send(strm_speaker_t *sp, const surround_hello_t *h,
                    const strm_fw_image_t *img, int64_t now_us) {
  surround_fw_update_t m = {.size = img->size, .http_port = STRM_FW_HTTP_PORT};
  memcpy(m.sha256, img->sha256, sizeof(m.sha256));
  strm_fw_progress_clear(); /* before it asks for the image */
  send_frame(sp, SURROUND_MSG_FW_UPDATE, &m, sizeof(m));
  fw_note(sp, h, img->generation);
  fw_tries(h->mac, img->generation)->attempts++;
  s_fw_busy.active = true;
  memcpy(s_fw_busy.mac, h->mac, sizeof(s_fw_busy.mac));
  strlcpy(s_fw_busy.name, h->name, sizeof(s_fw_busy.name));
  strlcpy(s_fw_busy.ip, sp->ip, sizeof(s_fw_busy.ip));
  strlcpy(s_fw_busy.firmware, h->firmware, sizeof(s_fw_busy.firmware));
  s_fw_busy.channel = h->channel;
  s_fw_busy.ip_addr = sp->ip_addr;
  s_fw_busy.generation = img->generation;
  s_fw_busy.since_us = now_us;
  s_fw_busy.left = false;
  s_fw_busy.seen_us = 0;
  AP_LOGI(TAG, "speaker %s (%s) runs %s: installing %s from the Streamer", h->name,
          sp->ip, h->firmware, img->id);
}

/* A speaker of another protocol version is tried again only at its HELLO: end
 * its link so it connects again. */
static void fw_only_end(void) {
  for (size_t i = 0; i < SURROUND_MAX_SPEAKERS; ++i) {
    strm_speaker_t *sp = &s_spk[i];
    if (sp->fd >= 0 && sp->fw_only &&
        memcmp(sp->hello.mac, s_fw_busy.mac, sizeof(s_fw_busy.mac)) == 0) {
      close_speaker(sp, "firmware not installed");
    }
  }
}

/* Once a second: the next speaker with another build. */
static void fw_tick(int64_t now_us) {
  strm_fw_image_t img;
  strm_fw_get(&img);
  if (s_fw_busy.active && img.valid && img.generation != s_fw_busy.generation) {
    s_fw_busy.active = false; /* another image now: this install is void */
    fw_only_end();
  }
  strm_fw_progress_t tx;
  strm_fw_progress(&tx);
  const bool settled = s_fw_busy.active && tx.ip == s_fw_busy.ip_addr && !tx.active &&
                       tx.ended_us != 0 && now_us - tx.ended_us > STRM_FW_SETTLE_US &&
                       fw_busy_back(now_us);
  if (s_fw_busy.active &&
      (settled || now_us - s_fw_busy.since_us > STRM_FW_TIMEOUT_US)) {
    s_fw_busy.active = false;
    s_fw_ended_us = now_us;
    if (s_fw_busy.left && !fw_busy_back(now_us)) {
      /* It restarted and is not back at all: it may not start with the
       * image. No other speaker gets it. */
      ESP_LOGE(TAG, "speaker %s did not come back with the new firmware: the "
                   "update of the other speakers is stopped",
              s_fw_busy.name);
      strm_fw_halt(s_fw_busy.name);
    } else {
      /* Still connected, or back: the download or install failed (or the
       * image did not start) and it runs its old firmware. */
      AP_LOGW(TAG, "speaker %s did not install the new firmware: it keeps its old one",
              s_fw_busy.name);
      fw_only_end();
    }
  }
  if (!fw_allowed() || s_fw_busy.active) return;
  strm_fw_get(&img); /* strm_fw_halt() above */
  if (!img.valid || img.halted) return;
  strm_speaker_t *next = NULL;
  uint8_t least = STRM_FW_ATTEMPTS;
  for (size_t i = 0; i < SURROUND_MAX_SPEAKERS; ++i) {
    strm_speaker_t *sp = &s_spk[i];
    if (sp->fd < 0 || sp->dead || sp->state == SPK_CONNECTED) continue;
    if (!fw_wanted(&sp->hello, &img, now_us)) continue;
    const uint8_t tries = fw_attempts(sp->hello.mac, img.generation);
    if (tries < least) {
      least = tries;
      next = sp;
    }
  }
  if (next) fw_send(next, &next->hello, &img, now_us);
}

/* Caller holds s_lock. Bring one speaker to the state the others have. */
static void replay(strm_speaker_t *sp) {
  for (int k = 0; k < REC_COUNT; ++k) {
    if (s_rec[k].valid)
      send_frame(sp, s_rec[k].type, s_rec[k].payload, s_rec[k].len);
  }
}

static int rec_kind(uint8_t type) {
  switch (type) {
    case SURROUND_MSG_SET_STREAM_TYPE: return REC_STREAM_TYPE;
    case SURROUND_MSG_SET_FORMAT: return REC_FORMAT;
    case SURROUND_MSG_SET_ENCRYPTION: return REC_ENCRYPTION;
    case SURROUND_MSG_START_BUFFERED:
    case SURROUND_MSG_START_STREAM: return REC_START;
    case SURROUND_MSG_SET_CLIENT_CONTROL: return REC_CLIENT_CONTROL;
    case SURROUND_MSG_SET_PLAYOUT_LATENCY: return REC_LATENCY;
    case SURROUND_MSG_SET_VOLUME: return REC_VOLUME;
    case SURROUND_MSG_SET_ANCHOR:
    case SURROUND_MSG_REALTIME_ANCHOR: return REC_ANCHOR;
    case SURROUND_MSG_SET_PLAYING:
    case SURROUND_MSG_PAUSE: return REC_PLAY;
    default: return -1;
  }
}

static bool is_flush(uint8_t type) {
  return type == SURROUND_MSG_SEEK_FLUSH ||
         type == SURROUND_MSG_DEFERRED_FLUSH ||
         type == SURROUND_MSG_IMMEDIATE_FLUSH;
}

void strm_speakers_send(surround_msg_type_t type, const void *payload,
                      size_t len) {
  if (!s_lock || len > SURROUND_MAX_PAYLOAD) return;
  xSemaphoreTake(s_lock, portMAX_DELAY);

  if (is_flush(type)) {
    for (size_t i = 0; i < SURROUND_MAX_SPEAKERS; ++i) {
      strm_speaker_t *sp = &s_spk[i];
      if (sp->fd < 0 || sp->dead || sp->state != SPK_WAITING) continue;
      sp->start_tries = 0; /* new tries for its START */
      replay(sp);
      if (!sp->dead) {
        sp->state = SPK_ACTIVE;
        AP_LOGI(TAG, "speaker %s joins at this FLUSH", spk_label(sp));
      }
    }
  }

  for (size_t i = 0; i < SURROUND_MAX_SPEAKERS; ++i) {
    if (s_spk[i].state == SPK_ACTIVE) send_frame(&s_spk[i], type, payload, len);
  }

  if (type == SURROUND_MSG_STOP) {
    /* The stream ended: nothing left to join, so waiting speakers are now in
     * step with the rest. The volume is kept across streams. */
    for (int k = 0; k < REC_COUNT; ++k) {
      if (k != REC_VOLUME) s_rec[k].valid = false;
    }
    for (size_t i = 0; i < SURROUND_MAX_SPEAKERS; ++i) {
      if (s_spk[i].state == SPK_WAITING) s_spk[i].state = SPK_ACTIVE;
      s_spk[i].start_tries = 0;
      s_spk[i].start_retry_us = 0;
    }
  } else {
    const int k = rec_kind(type);
    if (k >= 0) {
      s_rec[k].valid = true;
      s_rec[k].type = (uint8_t)type;
      s_rec[k].len = (uint8_t)len;
      if (len) memcpy(s_rec[k].payload, payload, len);
    }
  }

  xSemaphoreGive(s_lock);
}

/* The role on the right output of a board with two speakers, else
 * SURROUND_ROLE_NONE. Caller holds s_lock. */
static int8_t second_role(const strm_speaker_t *sp) {
  return sp->config_valid && sp->outputs_valid &&
                 surround_pair_valid(sp->config.channel, sp->outputs.second)
             ? sp->outputs.second
             : SURROUND_ROLE_NONE;
}

/* Whether id is on this board: 0 its only speaker (both outputs), 1 or 2 the
 * one of two on the left or right output, -1 not here. Caller holds s_lock. */
static int id_output(const strm_speaker_t *sp, const uint8_t id[6]) {
  if (!strm_same_board(sp->hello.mac, id)) return -1;
  const bool second = (id[0] & STRM_ID_SECOND) != 0U;
  if (!(sp->outputs.flags & SURROUND_OUTPUTS_EACH) || second_role(sp) == SURROUND_ROLE_NONE)
    return second ? -1 : 0;
  const bool left_second = sp->config.channel > sp->outputs.second;
  return second == left_second ? 1 : 2;
}

#if defined(SURROUND_PROTO_MEASURE)
/* The REW mode's state for this speaker. Caller holds s_lock. */
static void send_measure(strm_speaker_t *sp) {
  surround_measure_t m = s_measure;
  const int out = m.active && s_measure_mac_valid ? id_output(sp, s_measure_mac) : -1;
  m.play = out >= 0;
  if (out > 0) m.way = out == 1 ? SURROUND_MEASURE_WAY_LEFT : SURROUND_MEASURE_WAY_RIGHT;
  send_frame(sp, SURROUND_MSG_SET_MEASURE, &m, sizeof(m));
}
#endif

/* Caller holds s_lock. */
static void handle_hello(strm_speaker_t *sp, const uint8_t *p, size_t len) {
  if (sp->state != SPK_CONNECTED) {
    /* Once per connection: a second HELLO must not move a speaker that is
     * playing back to "waiting". */
    AP_LOGW(TAG, "speaker %s: repeated HELLO ignored", spk_label(sp));
    return;
  }
  surround_hello_t h;
  if (len != sizeof(h)) {
    AP_LOGW(TAG, "%s: HELLO of %u bytes, expected %u", sp->ip, (unsigned)len,
            (unsigned)sizeof(h));
    close_speaker(sp, "bad HELLO");
    return;
  }
  memcpy(&h, p, sizeof(h));
  h.name[sizeof(h.name) - 1] = '\0';
  h.firmware[sizeof(h.firmware) - 1] = '\0';
  const bool version_supported = h.version == SURROUND_PROTO_VERSION;
  if (h.magic == SURROUND_HELLO_MAGIC && s_fw_busy.active &&
      memcmp(s_fw_busy.mac, h.mac, sizeof(h.mac)) == 0) {
    /* One that has the image but speaks a newer protocol than this Streamer
     * is not back: the rollout stops there. */
    strm_fw_image_t img;
    strm_fw_get(&img);
    if (strcmp(h.firmware, img.id) != 0) s_fw_busy.seen_us = esp_timer_get_time();
  }
  if (h.magic != SURROUND_HELLO_MAGIC || !version_supported) {
    AP_LOGW(TAG, "%s: protocol version %u, Streamer speaks %u", sp->ip,
            (unsigned)h.version, (unsigned)SURROUND_PROTO_VERSION);
    /* It cannot join, but it can take the firmware that lets it. */
    const int64_t now_us = esp_timer_get_time();
    strm_fw_image_t img;
    strm_fw_get(&img);
    if (h.magic == SURROUND_HELLO_MAGIC) {
      fw_note(sp, &h, img.generation);
      fw_tries(h.mac, img.generation)->seen_us = now_us;
    }
    if (h.magic == SURROUND_HELLO_MAGIC && !s_fw_busy.active && fw_allowed() &&
        fw_wanted(&h, &img, now_us)) {
      sp->fw_only = true;
      sp->hello = h; /* its MAC: close_speaker() notes when it restarts */
      fw_send(sp, &h, &img, now_us);
      return;
    }
    close_speaker(sp, "protocol version mismatch");
    return;
  }
  /* A rebooted speaker reconnects before its old link times out. */
  for (size_t i = 0; i < SURROUND_MAX_SPEAKERS; ++i) {
    strm_speaker_t *other = &s_spk[i];
    if (other != sp && other->fd >= 0 && other->state != SPK_CONNECTED &&
        memcmp(other->hello.mac, h.mac, sizeof(h.mac)) == 0) {
      close_speaker(other, "replaced by a new connection from the same speaker");
    }
  }
  sp->hello = h;
  fw_installed(&h);
  if (s_fw_busy.active && memcmp(s_fw_busy.mac, h.mac, sizeof(h.mac)) == 0) {
    strm_fw_image_t img;
    strm_fw_get(&img);
    if (strcmp(h.firmware, img.id) == 0) {
      AP_LOGI(TAG, "speaker %s updated to %s", h.name, h.firmware);
      s_fw_busy.active = false;
      s_fw_ended_us = esp_timer_get_time();
    }
  }
  const bool join_now = session_active() && realtime_session();
  sp->state = session_active() && !join_now ? SPK_WAITING : SPK_ACTIVE;
  AP_LOGI(TAG,
          "speaker %s %02x:%02x:%02x:%02x:%02x:%02x at %s, channel %d, proto %u, fw %s: %s%s",
          h.name, h.mac[0], h.mac[1], h.mac[2], h.mac[3], h.mac[4], h.mac[5],
          sp->ip, (int)h.channel, (unsigned)h.version, h.firmware, state_name(sp->state),
          join_now ? ", joins the realtime stream now" : "");
  if (join_now) {
    replay(sp);
  } else if (s_rec[REC_VOLUME].valid) {
    send_frame(sp, s_rec[REC_VOLUME].type, s_rec[REC_VOLUME].payload,
               s_rec[REC_VOLUME].len);
  }
#if defined(SURROUND_PROTO_MEASURE)
  if (s_measure.active) send_measure(sp); /* the REW mode is on */
#endif
}

/* Caller holds s_lock. The speaker's settings as it has them now. */
static void take_config(strm_speaker_t *sp, const surround_config_t *c) {
#if defined(CONFIG_AIRPLAY_SURROUND_PLAYER_STREAMS) && CONFIG_AIRPLAY_SURROUND_PLAYER_STREAMS
  /* A new role is a new lane: the relay follows it at once. */
  const int8_t old_channel = sp->config_valid ? sp->config.channel : sp->hello.channel;
#endif
  sp->config = *c;
  sp->config_valid = true;
#if defined(CONFIG_AIRPLAY_SURROUND_PLAYER_STREAMS) && CONFIG_AIRPLAY_SURROUND_PLAYER_STREAMS
  if (sp->config.channel != old_channel) audio_changed();
#endif
  AP_LOGI(TAG, "speaker %s: channel %d, trim %.1f dB, delay %" PRId32
               " us, crossover %u Hz, LFE gain +%u dB",
          spk_label(sp), (int)sp->config.channel,
          sp->config.trim_db10 / 10.0, sp->config.delay_us,
          (unsigned)sp->config.lowpass_hz,
          (unsigned)sp->config.lfe_gain_db);
  if (sp->config.highpass_hz || sp->config.invert)
    AP_LOGI(TAG, "speaker %s: high-pass %u Hz, polarity %s", spk_label(sp),
            (unsigned)sp->config.highpass_hz, sp->config.invert ? "180" : "0");
}

/* Caller holds s_lock. */
static void handle_message(strm_speaker_t *sp, uint8_t type, const uint8_t *p,
                           size_t len) {
  if (type == SURROUND_MSG_HELLO) {
    handle_hello(sp, p, len);
    return;
  }
  if (sp->state == SPK_CONNECTED) {
    if (!sp->fw_only) AP_LOGW(TAG, "%s: message 0x%02x before HELLO", sp->ip, type);
    return;
  }
  switch (type) {
    case SURROUND_MSG_PONG:
      break;
    case SURROUND_MSG_STATUS:
      /* an older speaker's STATUS has no signal: rssi_dbm stays 0 */
      if (len != sizeof(sp->status) && len != SURROUND_STATUS_LEN_NO_RSSI) break;
      memset(&sp->status, 0, sizeof(sp->status));
      memcpy(&sp->status, p, len);
      sp->status.codec[sizeof(sp->status.codec) - 1] = '\0';
      sp->status.label[sizeof(sp->status.label) - 1] = '\0';
      sp->status_us = esp_timer_get_time();
      break;
    case SURROUND_MSG_CONFIG: {
      surround_config_t c;
      if (len != sizeof(c)) break;
      memcpy(&c, p, sizeof(c));
      if (sp->outputs_valid) { /* this speaker sends OUTPUTS after every CONFIG */
        sp->config_next = c;
        sp->config_waits = true;
      } else {
        take_config(sp, &c);
      }
      break;
    }
    case SURROUND_MSG_OUTPUTS: {
      if (len != sizeof(sp->outputs)) break;
      const int8_t old_second = second_role(sp);
      memcpy(&sp->outputs, p, sizeof(sp->outputs));
      sp->outputs_valid = true;
      if (sp->config_waits) {
        sp->config_waits = false;
        take_config(sp, &sp->config_next);
      }
      /* One speaker or two is another lane, also with the same left role. */
      if (second_role(sp) != old_second) audio_changed();
      if (sp->outputs.second != SURROUND_ROLE_NONE)
        AP_LOGI(TAG, "speaker %s: right output channel %d, trim %.1f dB, delay %" PRId32 " us",
                spk_label(sp), (int)sp->outputs.second, sp->outputs.trim_db10 / 10.0,
                sp->outputs.delay_us);
#if defined(SURROUND_PROTO_MEASURE)
      /* REW mode: the marked speaker may be on the other output now. */
      if (s_measure.active && sp->state != SPK_CONNECTED && !sp->fw_only) send_measure(sp);
#endif
      break;
    }
    case SURROUND_MSG_CAL_RESULT: {
      surround_cal_result_t r;
      if (len != sizeof(r)) break;
      memcpy(&r, p, sizeof(r));
      sp->cal_until_us = 0;
      strm_calib_on_result(sp->hello.mac, &r);
      break;
    }
    case SURROUND_MSG_START_RESULT: {
      surround_start_result_t r;
      if (len != sizeof(r)) break;
      memcpy(&r, p, sizeof(r));
      const bool ok = r.err == ESP_OK;
      sp->audio_port = ok ? r.port : 0;
      sp->rt_data_port = ok ? r.rt_data_port : 0;
      sp->rt_control_port = ok ? r.rt_control_port : 0;
      sp->audio_id = 0;
      if (sp->audio_port || sp->rt_data_port) {
        if (++s_next_audio_id == 0U) ++s_next_audio_id; /* 0 means none */
        sp->audio_id = s_next_audio_id;
      }
      sp->audio_pending = false;
      audio_changed();
      if (ok) {
        sp->start_tries = 0;
        sp->start_retry_us = 0;
      } else if (r.err != ESP_ERR_NOT_SUPPORTED && sp->state == SPK_ACTIVE &&
                 s_rec[REC_START].valid) {
        if (sp->start_tries < STRM_START_TRIES) {
          const int s = 1 << sp->start_tries;
          sp->start_retry_us = esp_timer_get_time() + (int64_t)s * 1000000LL;
          AP_LOGW(TAG, "speaker %s could not start (%s): again in %d s", spk_label(sp),
                  esp_err_to_name(r.err), s);
        } else {
          /* it takes the stream at the next FLUSH, like a speaker that joins */
          sp->state = SPK_WAITING;
          AP_LOGW(TAG, "speaker %s could not start %d times (%s): it waits for the next FLUSH",
                  spk_label(sp), STRM_START_TRIES + 1, esp_err_to_name(r.err));
        }
      }
      if (r.rt_data_port || r.rt_control_port) {
        AP_LOGI(TAG, "speaker %s start_stream: %s, realtime ports %u/%u",
                spk_label(sp), esp_err_to_name(r.err),
                (unsigned)r.rt_data_port, (unsigned)r.rt_control_port);
      } else {
        AP_LOGI(TAG, "speaker %s start: %s, audio port %u", spk_label(sp),
                esp_err_to_name(r.err), (unsigned)r.port);
      }
      break;
    }
    default:
      AP_LOGW(TAG, "speaker %s: unknown message 0x%02x", spk_label(sp), type);
      break;
  }
}

/* Caller holds s_lock. Feeds received bytes through the frame parser. */
static void receive(strm_speaker_t *sp, const uint8_t *data, size_t n) {
  while (n > 0 && sp->fd >= 0) {
    size_t take = sizeof(sp->rx) - sp->rx_have;
    if (take > n) take = n;
    memcpy(sp->rx + sp->rx_have, data, take);
    sp->rx_have += take;
    data += take;
    n -= take;
    while (sp->fd >= 0 && sp->rx_have >= 2U) {
      const size_t body = ((size_t)sp->rx[0] << 8) | sp->rx[1];
      if (body < 1U || body > 1U + SURROUND_MAX_PAYLOAD) {
        close_speaker(sp, "invalid frame length");
        return;
      }
      if (sp->rx_have < 2U + body) break;
      handle_message(sp, sp->rx[2], sp->rx + 3, body - 1U);
      if (sp->fd < 0) return;
      sp->rx_have -= 2U + body;
      memmove(sp->rx, sp->rx + 2U + body, sp->rx_have);
    }
  }
}

static void accept_speaker(void) {
  struct sockaddr_in addr;
  socklen_t alen = sizeof(addr);
  const int c = accept(s_listen, (struct sockaddr *)&addr, &alen);
  if (c < 0) return;
  const int one = 1;
  (void)setsockopt(c, IPPROTO_TCP, TCP_NODELAY, &one, sizeof(one));
  const struct timeval tx_tv = {
      .tv_sec = 0, .tv_usec = STRM_CONTROL_CLOSE_TIMEOUT_MS * 1000};
  (void)setsockopt(c, SOL_SOCKET, SO_SNDTIMEO, &tx_tv, sizeof(tx_tv));
  xSemaphoreTake(s_lock, portMAX_DELAY);
  strm_speaker_t *sp = NULL;
  for (size_t i = 0; i < SURROUND_MAX_SPEAKERS && !sp; ++i) {
    if (s_spk[i].fd < 0) sp = &s_spk[i];
  }
  if (!sp) {
    xSemaphoreGive(s_lock);
    AP_LOGW(TAG, "speaker from %s refused: all %u slots in use",
            inet_ntoa(addr.sin_addr), (unsigned)SURROUND_MAX_SPEAKERS);
    close(c);
    return;
  }
  memset(sp, 0, sizeof(*sp));
  sp->fd = c;
  sp->state = SPK_CONNECTED;
  sp->last_rx_us = esp_timer_get_time();
  strlcpy(sp->ip, inet_ntoa(addr.sin_addr), sizeof(sp->ip));
  sp->ip_addr = addr.sin_addr.s_addr;
  xSemaphoreGive(s_lock);
  AP_LOGI(TAG, "control connection from %s", sp->ip);
}

/* Map the one Apple clock line onto the unchanged TSF/TIME protocol. */
static void time_tick(int64_t now_us) {
  int64_t local_ns = 0, tsf_ns = 0;
  if (!tsf_fit_read_sample(&local_ns, &tsf_ns)) return;
  const bool tsf_restarted =
      tsf_fit_add(&s_tsf, local_ns, tsf_ns) == TSF_FIT_RESTARTED;
  if (tsf_restarted) {
    AP_LOGW(TAG, "TSF stepped (access point restarted or changed): time fit "
                 "restarted");
  }
  xSemaphoreTake(s_lock, portMAX_DELAY);
  s_tsf_shared = s_tsf;
  xSemaphoreGive(s_lock);
  surround_time_t m = {0};
  int64_t tsf_now_ns = 0;
  if (!tsf_fit_tsf_at(&s_tsf, local_ns, &tsf_now_ns)) return;
  m.tsf_ns = tsf_now_ns; /* packed member: no pointer to it */

  if (s_bssid_read_us == 0 ||
      now_us - s_bssid_read_us > STRM_BSSID_REFRESH_MS * 1000LL) {
    wifi_ap_record_t ap;
    if (esp_wifi_sta_get_ap_info(&ap) == ESP_OK) {
      memcpy(s_bssid, ap.bssid, sizeof(s_bssid));
    }
    s_bssid_read_us = now_us;
  }
  memcpy(m.bssid, s_bssid, sizeof(m.bssid));

  apple_clock_line_t al;
  /* While the web radio plays, its line (the Streamer's own clock). */
  if (!strm_local_src_clock_line(&al)) apple_clock_get(&al);
  int64_t tsf_b_ns = 0;
  if (al.ready &&
      tsf_fit_tsf_at(&s_tsf, local_ns + 1000000000LL, &tsf_b_ns) &&
      tsf_b_ns > m.tsf_ns) {
    const int64_t a = apple_clock_at(&al, local_ns);
    const int64_t b = apple_clock_at(&al, local_ns + 1000000000LL);
    const int64_t dtsf = tsf_b_ns - m.tsf_ns;
    const int64_t age_ms = (local_ns - al.ready_since_ns) / 1000000LL;
    m.ptp_ns = a;
    m.rate_ppb = (int32_t)(((b - a) - dtsf) * 1000000000LL / dtsf);
    m.epoch = (uint16_t)al.epoch;
    m.source_clock_id = al.source_clock_id;
    m.grandmaster_clock_id = al.grandmaster_clock_id;
    m.mastership_age_ms = age_ms <= 0 ? 0U : age_ms > UINT32_MAX
                                              ? UINT32_MAX : (uint32_t)age_ms;
    m.sample_count = al.samples;
    m.flags = SURROUND_TIME_PTP_VALID | SURROUND_TIME_PTP_LOCKED |
              (al.realtime ? SURROUND_TIME_REALTIME : 0U);
  }

  xSemaphoreTake(s_lock, portMAX_DELAY);
  for (size_t i = 0; i < SURROUND_MAX_SPEAKERS; ++i) {
    strm_speaker_t *sp = &s_spk[i];
    if (sp->fd >= 0 && sp->state != SPK_CONNECTED) {
      send_frame(sp, SURROUND_MSG_TIME, &m, sizeof(m));
    }
  }
  xSemaphoreGive(s_lock);

  if (now_us - s_time_log_us >= STRM_TIME_LOG_MS * 1000LL) {
    s_time_log_us = now_us;
    ESP_LOGI(TAG, "TIME apple_clock ready=%d epoch=%u rate=%+.3f ppm (TSF) | "
             "TSF %u samples %+.3f ppm rms %.2f us restarts %u",
             (m.flags & SURROUND_TIME_PTP_VALID) != 0, (unsigned)m.epoch,
             m.rate_ppb / 1000.0, (unsigned)s_tsf.count,
             s_tsf.slope * 1e6, s_tsf.rms_ns / 1000.0, (unsigned)s_tsf.restarts);
  }
}

void strm_speakers_post_volume(int32_t volume_q15) {
  __atomic_store_n(&s_volume_next, volume_q15, __ATOMIC_RELEASE);
  __atomic_store_n(&s_volume_dirty, true, __ATOMIC_RELEASE);
}

/* Speakers task: send a volume posted by RTSP. */
static void forward_posted_volume(void) {
  if (!__atomic_exchange_n(&s_volume_dirty, false, __ATOMIC_ACQ_REL)) return;
  const int32_t v = __atomic_load_n(&s_volume_next, __ATOMIC_ACQUIRE);
  if (v == 0) {
    AP_LOGI(TAG, "FWD set_volume_q15 0 (mute)");
  } else {
    AP_LOGI(TAG, "FWD set_volume_q15 %" PRId32 " (%.1f dB)", v,
            20.0 * log10((double)v / 32768.0));
  }
  const surround_volume_t m = {.volume_q15 = v};
  strm_speakers_send(SURROUND_MSG_SET_VOLUME, &m, sizeof(m));
}

/* The subwoofer's "Front speakers" setting: with it on (the default), the
 * L, R and mono mix speakers get the LR4 high-pass that matches the
 * subwoofer's crossover, for stereo sources, while a subwoofer with a
 * crossover is connected; otherwise they play full range. Kept in NVS. */
#define FRONT_HP_NVS_NS  "strm_spk"
#define FRONT_HP_NVS_KEY "front_hp"
#define FRONT_HP_RESEND_US (2LL * 1000000LL)
/* A live speaker sends STATUS and PONG every 2 s. A subwoofer silent this
 * long counts as gone for the fronts' high-pass at once, long before its link
 * times out (up to 20 s while streaming): the fronts take the bass back. */
#define FRONT_HP_SUB_SILENT_US (4LL * 1000000LL)
static bool s_front_hp = true;

static void front_hp_load(void) {
  nvs_handle_t h;
  if (nvs_open(FRONT_HP_NVS_NS, NVS_READONLY, &h) != ESP_OK) return;
  uint8_t v = 1;
  if (nvs_get_u8(h, FRONT_HP_NVS_KEY, &v) == ESP_OK) s_front_hp = v != 0;
  nvs_close(h);
}

static bool spk_joined(const strm_speaker_t *sp) {
  return sp->fd >= 0 && !sp->dead && sp->state != SPK_CONNECTED &&
         !sp->fw_only && sp->config_valid;
}

/* Caller holds s_lock. The high-pass the fronts should use now: the first
 * connected subwoofer's crossover, 0 when none (or it went silent) or when
 * the setting is off. */
static uint16_t front_hp_wanted(int64_t now_us) {
  if (!s_front_hp) return 0;
  for (size_t i = 0; i < SURROUND_MAX_SPEAKERS; ++i) {
    const strm_speaker_t *sp = &s_spk[i];
    if (spk_joined(sp) && sp->config.channel == SURROUND_ROLE_LFE &&
        sp->config.lowpass_hz != 0 &&
        now_us - sp->last_rx_us < FRONT_HP_SUB_SILENT_US)
      return sp->config.lowpass_hz;
  }
  return 0;
}

/* Caller holds s_lock. Every joined speaker whose CONFIG shows another
 * high-pass than it should use gets SET_CONFIG; it answers CONFIG. A front
 * that has not answered is asked again after FRONT_HP_RESEND_US. */
static void front_hp_tick(int64_t now_us) {
  const uint16_t hz = front_hp_wanted(now_us);
  for (size_t i = 0; i < SURROUND_MAX_SPEAKERS; ++i) {
    strm_speaker_t *sp = &s_spk[i];
    if (!spk_joined(sp)) continue;
    const int8_t ch = sp->config.channel;
    const bool front = ch == 0 || ch == 1 || ch == SURROUND_ROLE_MIX;
    const uint16_t want = front ? hz : 0;
    if (sp->config.highpass_hz == want) continue;
    if (sp->hp_sent_us != 0 && sp->hp_sent == want &&
        now_us - sp->hp_sent_us < FRONT_HP_RESEND_US)
      continue;
    const surround_set_config_t cfg = {.fields = SURROUND_SET_HIGHPASS,
                                       .highpass_hz = want};
    AP_LOGI(TAG, "speaker %s: front high-pass %u Hz", spk_label(sp),
            (unsigned)want);
    send_frame(sp, SURROUND_MSG_SET_CONFIG, &cfg, sizeof(cfg));
    sp->hp_sent = want;
    sp->hp_sent_us = now_us;
  }
}

bool strm_speakers_front_hp(void) { return s_front_hp; }

esp_err_t strm_speakers_set_front_hp(bool on) {
  if (!s_lock) return ESP_ERR_INVALID_STATE;
  nvs_handle_t h;
  esp_err_t err = nvs_open(FRONT_HP_NVS_NS, NVS_READWRITE, &h);
  if (err != ESP_OK) return err;
  err = nvs_set_u8(h, FRONT_HP_NVS_KEY, on ? 1U : 0U);
  if (err == ESP_OK) err = nvs_commit(h);
  nvs_close(h);
  if (err != ESP_OK) return err;
  xSemaphoreTake(s_lock, portMAX_DELAY);
  if (s_front_hp != on) {
    s_front_hp = on;
    AP_LOGI(TAG, "front speakers: %s", on ? "high-pass at the crossover" : "full range");
    front_hp_tick(esp_timer_get_time());
  }
  xSemaphoreGive(s_lock);
  return ESP_OK;
}

/* The subwoofer's alignment from Room EQ: its delay minus the mean delay of
 * the fronts (L, R, mono mix), in us. Calibrate sets the fronts by distance
 * and then the subwoofer from this, so the alignment survives it. Kept in
 * NVS; no key means not aligned. */
#define SUB_ALIGN_NVS_KEY "sub_align"
#define SUB_ALIGN_MAX_US 50000
static bool s_sub_aligned;
static int32_t s_sub_align_us;

static void sub_align_load(void) {
  nvs_handle_t h;
  if (nvs_open(FRONT_HP_NVS_NS, NVS_READONLY, &h) != ESP_OK) return;
  int32_t v = 0;
  if (nvs_get_i32(h, SUB_ALIGN_NVS_KEY, &v) == ESP_OK && v >= -SUB_ALIGN_MAX_US &&
      v <= SUB_ALIGN_MAX_US) {
    s_sub_aligned = true;
    s_sub_align_us = v;
  }
  nvs_close(h);
}

bool strm_speakers_sub_align(int32_t *offset_us) {
  if (!s_lock) return false;
  xSemaphoreTake(s_lock, portMAX_DELAY);
  const bool on = s_sub_aligned;
  if (on && offset_us) *offset_us = s_sub_align_us;
  xSemaphoreGive(s_lock);
  return on;
}

esp_err_t strm_speakers_set_sub_align(bool on, int32_t offset_us) {
  if (!s_lock) return ESP_ERR_INVALID_STATE;
  if (on && (offset_us < -SUB_ALIGN_MAX_US || offset_us > SUB_ALIGN_MAX_US))
    return ESP_ERR_INVALID_ARG;
  nvs_handle_t h;
  esp_err_t err = nvs_open(FRONT_HP_NVS_NS, NVS_READWRITE, &h);
  if (err != ESP_OK) return err;
  if (on) {
    err = nvs_set_i32(h, SUB_ALIGN_NVS_KEY, offset_us);
  } else {
    err = nvs_erase_key(h, SUB_ALIGN_NVS_KEY);
    if (err == ESP_ERR_NVS_NOT_FOUND) err = ESP_OK;
  }
  if (err == ESP_OK) err = nvs_commit(h);
  nvs_close(h);
  if (err != ESP_OK) return err;
  xSemaphoreTake(s_lock, portMAX_DELAY);
  if (s_sub_aligned != on || (on && s_sub_align_us != offset_us)) {
    if (on) {
      AP_LOGI(TAG, "subwoofer aligned: %.2f ms from the fronts", offset_us / 1000.0);
    } else {
      AP_LOGI(TAG, "subwoofer alignment cleared");
    }
  }
  s_sub_aligned = on;
  s_sub_align_us = on ? offset_us : 0;
  xSemaphoreGive(s_lock);
  return ESP_OK;
}

bool strm_speakers_config_of(const uint8_t mac[6], surround_config_t *out) {
  if (!s_lock || !mac || !out) return false;
  bool found = false;
  xSemaphoreTake(s_lock, portMAX_DELAY);
  for (size_t i = 0; i < SURROUND_MAX_SPEAKERS; ++i) {
    const strm_speaker_t *sp = &s_spk[i];
    if (spk_joined(sp) && memcmp(sp->hello.mac, mac, 6) == 0) {
      *out = sp->config;
      found = true;
      break;
    }
  }
  xSemaphoreGive(s_lock);
  return found;
}

static void speakers_task(void *arg) {
  (void)arg;
  int64_t last_ping_us = 0;
  int64_t last_fw_us = 0;
  int64_t next_time_us = 0;
  uint8_t buf[256];
  for (;;) {
    fd_set rd;
    FD_ZERO(&rd);
    FD_SET(s_listen, &rd);
    int maxfd = s_listen;
    xSemaphoreTake(s_lock, portMAX_DELAY);
    for (size_t i = 0; i < SURROUND_MAX_SPEAKERS; ++i) {
      if (s_spk[i].fd >= 0) {
        FD_SET(s_spk[i].fd, &rd);
        if (s_spk[i].fd > maxfd) maxfd = s_spk[i].fd;
      }
    }
    xSemaphoreGive(s_lock);

    /* Wake for the next TIME at the latest. */
    int64_t wait_us = next_time_us - esp_timer_get_time();
    if (wait_us < 0) wait_us = 0;
    if (wait_us > STRM_SPEAKERS_POLL_MS * 1000LL) wait_us = STRM_SPEAKERS_POLL_MS * 1000LL;
    struct timeval tv = {.tv_sec = 0, .tv_usec = (suseconds_t)wait_us};
    const int n = select(maxfd + 1, &rd, NULL, NULL, &tv);
    if (n < 0 && errno != EINTR) {
      ESP_LOGE(TAG, "select errno=%d", errno);
      vTaskDelay(pdMS_TO_TICKS(100));
      continue;
    }
    const int64_t now_us = esp_timer_get_time();

    if (n > 0 && FD_ISSET(s_listen, &rd)) accept_speaker();

    for (size_t i = 0; n > 0 && i < SURROUND_MAX_SPEAKERS; ++i) {
      xSemaphoreTake(s_lock, portMAX_DELAY);
      strm_speaker_t *sp = &s_spk[i];
      const int fd = sp->fd;
      xSemaphoreGive(s_lock);
      if (fd < 0 || !FD_ISSET(fd, &rd)) continue;
      const int r = recv(fd, buf, sizeof(buf), MSG_DONTWAIT);
      xSemaphoreTake(s_lock, portMAX_DELAY);
      if (sp->fd == fd) {
        if (r > 0) {
          sp->last_rx_us = now_us;
          receive(sp, buf, (size_t)r);
        } else if (r == 0 || (errno != EAGAIN && errno != EWOULDBLOCK)) {
          close_speaker(sp, sp->dead ? "send failed" : "connection closed");
        }
      }
      xSemaphoreGive(s_lock);
    }

    forward_posted_volume();

    if (now_us - last_fw_us >= 1000000LL) {
      last_fw_us = now_us;
      xSemaphoreTake(s_lock, portMAX_DELAY);
      fw_tick(now_us);
      xSemaphoreGive(s_lock);
    }

    if (now_us >= next_time_us) {
      /* A fixed cadence, not drifting with the select wake-ups. */
      next_time_us = next_time_us == 0 || now_us - next_time_us >
                                              (int64_t)SURROUND_TIME_INTERVAL_MS * 1000LL
                         ? now_us + (int64_t)SURROUND_TIME_INTERVAL_MS * 1000LL
                         : next_time_us + (int64_t)SURROUND_TIME_INTERVAL_MS * 1000LL;
      time_tick(now_us);
    }

    const bool ping = now_us - last_ping_us >=
                      (int64_t)SURROUND_PING_INTERVAL_MS * 1000LL;
    if (ping) last_ping_us = now_us;
    xSemaphoreTake(s_lock, portMAX_DELAY);
    front_hp_tick(now_us);
    for (size_t i = 0; i < SURROUND_MAX_SPEAKERS; ++i) {
      strm_speaker_t *sp = &s_spk[i];
      if (sp->fd < 0) continue;
      if (!sp->dead) (void)tx_flush(sp);
      if (sp->start_retry_us && now_us >= sp->start_retry_us && !sp->dead) {
        sp->start_retry_us = 0;
        sp->start_tries++;
        if (sp->state == SPK_ACTIVE && s_rec[REC_START].valid) {
          /* the session's state again, as a joining speaker gets it */
          AP_LOGI(TAG, "speaker %s: START again (%u of %d)", spk_label(sp),
                  (unsigned)sp->start_tries, STRM_START_TRIES);
          replay(sp);
        }
      }
      if (sp->dead) {
        close_speaker(sp, "send failed");
      } else if (now_us - sp->last_rx_us > link_timeout_us(sp) &&
                 now_us >= sp->cal_until_us) {
        close_speaker(sp, sp->state == SPK_CONNECTED ? "no HELLO"
                                                     : "no answer to PING");
      } else if (ping && (sp->state != SPK_CONNECTED || sp->fw_only)) {
        /* Also one that only installs firmware: its link stays up until it
         * restarts, so close_speaker() notes the restart and nothing else. */
        send_frame(sp, SURROUND_MSG_PING, NULL, 0);
      }
    }
    xSemaphoreGive(s_lock);
  }
}

bool strm_speakers_fifo_low(uint32_t audio_id, uint32_t kib) {
  if (!s_lock || !audio_id) return false;
  const int64_t now_us = esp_timer_get_time();
  bool low = false;
  xSemaphoreTake(s_lock, portMAX_DELAY);
  for (size_t i = 0; i < SURROUND_MAX_SPEAKERS; ++i) {
    const strm_speaker_t *sp = &s_spk[i];
    if (sp->fd < 0 || sp->audio_id != audio_id) continue;
    const uint8_t want = SURROUND_STATUS_ACTIVE | SURROUND_STATUS_PLAYING;
    low = sp->status_us && now_us - sp->status_us < 5000000LL &&
          (sp->status.flags & want) == want && sp->status.fifo_used_kib < kib;
    break;
  }
  xSemaphoreGive(s_lock);
  return low;
}

size_t strm_speakers_list(strm_speaker_info_t out[SURROUND_MAX_SPEAKERS]) {
  size_t n = 0;
  if (!s_lock) return 0;
  strm_fw_image_t img;
  strm_fw_get(&img);
  xSemaphoreTake(s_lock, portMAX_DELAY);
  for (size_t i = 0; i < SURROUND_MAX_SPEAKERS; ++i) {
    const strm_speaker_t *sp = &s_spk[i];
    if (sp->fd < 0 || sp->dead || sp->state == SPK_CONNECTED) continue;
    strm_speaker_info_t *o = &out[n++];
    memset(o, 0, sizeof(*o));
    strlcpy(o->name, sp->hello.name, sizeof(o->name));
    strlcpy(o->ip, sp->ip, sizeof(o->ip));
    memcpy(o->mac, sp->hello.mac, sizeof(o->mac));
    strlcpy(o->firmware, sp->hello.firmware, sizeof(o->firmware));
    o->state = state_name(sp->state);
    o->config_valid = sp->config_valid;
    o->config = sp->config;
    o->outputs_valid = sp->config_valid && sp->outputs_valid;
    o->outputs = sp->outputs;
    o->audio = sp->audio_port != 0 || sp->rt_data_port != 0;
    /* A STATUS older than three periods is stale. */
    o->status_valid = sp->status_us != 0 &&
        esp_timer_get_time() - sp->status_us <
            3LL * SURROUND_STATUS_MS * 1000LL;
    o->status = sp->status;
    if (img.valid) {
      const surround_hello_t *h = &sp->hello;
      o->fw_update = strcmp(h->firmware, img.id) == 0 ? "current"
          : s_fw_busy.active && memcmp(s_fw_busy.mac, h->mac, 6) == 0 ? "updating"
          : h->version < SURROUND_PROTO_FW_UPDATE ? "manual"
          : img.halted ? "halted"
          : fw_attempts(h->mac, img.generation) >= STRM_FW_ATTEMPTS ? "failed"
                                                                         : "pending";
    }
  }
  xSemaphoreGive(s_lock);
  return n;
}

size_t strm_speakers_list_each(strm_speaker_info_t out[SURROUND_MAX_SPEAKERS]) {
  size_t n = strm_speakers_list(out);
  for (size_t i = 0; i < n; ++i) {
    if (!strm_info_pair(&out[i])) {
      out[i].outputs_valid = false;
      continue;
    }
    const bool room = n < SURROUND_MAX_SPEAKERS;
    if (!room)
      ESP_LOGW(TAG, "%s: more than %u speakers, its right output's is left out", out[i].name,
               (unsigned)SURROUND_MAX_SPEAKERS);
    uint8_t left[6], right[6];
    strm_info_id(&out[i], 0, left);
    strm_info_id(&out[i], 1, right);
    if (room) {
      memmove(&out[i + 2], &out[i + 1], (n - i - 1U) * sizeof(out[0]));
      ++n;
      strm_speaker_info_t *r = &out[i + 1];
      *r = out[i];
      memcpy(r->mac, right, sizeof(right));
      r->config.channel = r->outputs.second;
      r->config.trim_db10 = r->outputs.trim_db10;
      r->config.delay_us = r->outputs.delay_us;
      r->outputs_valid = false;
      strlcat(r->name, " · Amp out R", sizeof(r->name));
    }
    memcpy(out[i].mac, left, sizeof(left));
    out[i].outputs_valid = false;
    strlcat(out[i].name, " · Amp out L", sizeof(out[i].name));
    if (room) ++i;
  }
  return n;
}

esp_err_t strm_speakers_set_speaker(const uint8_t id[6], int8_t role,
                                  const surround_set_config_t *cfg) {
  if (!s_lock || !cfg) return ESP_ERR_INVALID_STATE;
  if (cfg->fields & ~(SURROUND_SET_TRIM | SURROUND_SET_DELAY)) return ESP_ERR_INVALID_ARG;
  surround_set_config_t m = *cfg;
  esp_err_t err = ESP_ERR_NOT_FOUND;
  xSemaphoreTake(s_lock, portMAX_DELAY);
  for (size_t i = 0; i < SURROUND_MAX_SPEAKERS; ++i) {
    strm_speaker_t *sp = &s_spk[i];
    if (sp->fd < 0 || sp->dead || sp->state == SPK_CONNECTED || !sp->config_valid) continue;
    const int out = id_output(sp, id);
    if (out < 0 || (out == 2 ? sp->outputs.second : sp->config.channel) != role) continue;
    if (out == 2) m.fields |= SURROUND_SET_RIGHT;
    send_frame(sp, SURROUND_MSG_SET_CONFIG, &m, sizeof(m));
    err = sp->dead ? ESP_FAIL : ESP_OK;
    break;
  }
  xSemaphoreGive(s_lock);
  return err;
}

void strm_speakers_fw_busy(strm_fw_busy_t *out) {
  memset(out, 0, sizeof(*out));
  if (!s_lock) return;
  strm_fw_image_t img;
  strm_fw_get(&img);
  xSemaphoreTake(s_lock, portMAX_DELAY);
  const int64_t now_us = esp_timer_get_time();
  for (size_t i = 0; i < FW_TRIES; ++i) {
    const fw_try_t *t = &s_fw_tries[i];
    if (!t->name[0]) continue;
    if (s_fw_busy.active && memcmp(s_fw_busy.mac, t->mac, sizeof(t->mac)) == 0) continue;
    const bool failed = img.valid && t->generation == img.generation &&
                        t->attempts >= STRM_FW_ATTEMPTS;
    if (failed && out->failed_count < SURROUND_MAX_SPEAKERS)
      strlcpy(out->failed[out->failed_count++], t->name, sizeof(out->failed[0]));
    bool listed = false;
    for (size_t k = 0; k < SURROUND_MAX_SPEAKERS && !listed; ++k) {
      const strm_speaker_t *sp = &s_spk[k];
      listed = sp->fd >= 0 && !sp->dead && sp->state != SPK_CONNECTED &&
               memcmp(sp->hello.mac, t->mac, sizeof(t->mac)) == 0;
    }
    if (listed || out->other_count >= SURROUND_MAX_SPEAKERS) continue;
    if (!failed && (t->seen_us == 0 || now_us - t->seen_us > STRM_FW_SEEN_US)) continue;
    strm_fw_other_t *o = &out->others[out->other_count++];
    memcpy(o->mac, t->mac, sizeof(o->mac));
    strlcpy(o->name, t->name, sizeof(o->name));
    strlcpy(o->ip, t->ip, sizeof(o->ip));
    strlcpy(o->firmware, t->firmware, sizeof(o->firmware));
    o->channel = t->channel;
    o->state = !img.valid ? NULL
               : t->manual ? "manual"
               : img.halted ? "halted"
               : failed     ? "failed"
                            : "pending";
  }
  if (s_fw_busy.active) {
    strm_fw_progress_t tx;
    strm_fw_progress(&tx);
    const bool mine = tx.ip != 0 && tx.ip == s_fw_busy.ip_addr && tx.size != 0;
    out->active = true;
    memcpy(out->speaker.mac, s_fw_busy.mac, sizeof(out->speaker.mac));
    strlcpy(out->speaker.name, s_fw_busy.name, sizeof(out->speaker.name));
    strlcpy(out->speaker.ip, s_fw_busy.ip, sizeof(out->speaker.ip));
    strlcpy(out->speaker.firmware, s_fw_busy.firmware, sizeof(out->speaker.firmware));
    out->speaker.channel = s_fw_busy.channel;
    out->speaker.state = "updating";
    out->seconds = (uint32_t)((now_us - s_fw_busy.since_us) / 1000000LL);
    out->percent = mine ? (uint8_t)(100ULL * tx.sent / tx.size) : 0U;
    out->phase = !mine ? "starting"
                 : tx.active ? "sending"
                 : tx.sent >= tx.size ? "restarting"
                                      : "stopped";
  }
  xSemaphoreGive(s_lock);
}

esp_err_t strm_speakers_set_config(const uint8_t mac[6],
                                 const surround_set_config_t *cfg) {
  if (!s_lock || !cfg) return ESP_ERR_INVALID_STATE;
  esp_err_t err = ESP_ERR_NOT_FOUND;
  xSemaphoreTake(s_lock, portMAX_DELAY);
  for (size_t i = 0; i < SURROUND_MAX_SPEAKERS; ++i) {
    strm_speaker_t *sp = &s_spk[i];
    if (sp->fd < 0 || sp->dead || sp->state == SPK_CONNECTED ||
        memcmp(sp->hello.mac, mac, sizeof(sp->hello.mac)) != 0)
      continue;
    send_frame(sp, SURROUND_MSG_SET_CONFIG, cfg, sizeof(*cfg));
    err = sp->dead ? ESP_FAIL : ESP_OK;
    break;
  }
  xSemaphoreGive(s_lock);
  return err;
}

esp_err_t strm_speakers_set_outputs(const uint8_t mac[6],
                                  const surround_set_outputs_t *cfg) {
  if (!s_lock || !cfg) return ESP_ERR_INVALID_STATE;
  esp_err_t err = ESP_ERR_NOT_FOUND;
  xSemaphoreTake(s_lock, portMAX_DELAY);
  for (size_t i = 0; i < SURROUND_MAX_SPEAKERS; ++i) {
    strm_speaker_t *sp = &s_spk[i];
    if (sp->fd < 0 || sp->dead || sp->state == SPK_CONNECTED ||
        memcmp(sp->hello.mac, mac, sizeof(sp->hello.mac)) != 0)
      continue;
    if (!sp->outputs_valid) {
      err = ESP_ERR_NOT_SUPPORTED;
    } else if (sp->outputs.flags & SURROUND_OUTPUTS_BIAMP) {
      err = ESP_ERR_NOT_ALLOWED;
    } else if (sp->outputs.flags & SURROUND_OUTPUTS_PBTL) {
      err = ESP_ERR_INVALID_STATE;
    } else {
      send_frame(sp, SURROUND_MSG_SET_OUTPUTS, cfg, sizeof(*cfg));
      err = sp->dead ? ESP_FAIL : ESP_OK;
    }
    break;
  }
  xSemaphoreGive(s_lock);
  return err;
}

esp_err_t strm_speakers_cal_play(const uint8_t mac[6], uint32_t play_ms,
                               const surround_cal_play_t *m) {
  if (!s_lock || !m) return ESP_ERR_INVALID_STATE;
  esp_err_t err = ESP_ERR_NOT_FOUND;
  xSemaphoreTake(s_lock, portMAX_DELAY);
  for (size_t i = 0; i < SURROUND_MAX_SPEAKERS; ++i) {
    strm_speaker_t *sp = &s_spk[i];
    if (sp->fd < 0 || sp->dead || sp->state == SPK_CONNECTED) continue;
    const int out = id_output(sp, mac);
    if (out < 0) continue;
    surround_cal_play_t play = *m;
    if (out > 0) play.flags |= out == 1 ? SURROUND_CAL_LEFT : SURROUND_CAL_RIGHT;
    send_frame(sp, SURROUND_MSG_CAL_PLAY, &play, sizeof(play));
    sp->cal_until_us = esp_timer_get_time() + STRM_CAL_LINK_GRACE_US + (int64_t)play_ms * 1000LL;
    err = sp->dead ? ESP_FAIL : ESP_OK;
    break;
  }
  xSemaphoreGive(s_lock);
  return err;
}

bool strm_speakers_tsf_to_local(int64_t tsf_ns, int64_t *local_ns) {
  if (!s_lock) return false;
  xSemaphoreTake(s_lock, portMAX_DELAY);
  const bool ok = tsf_fit_local_at(&s_tsf_shared, tsf_ns, local_ns);
  xSemaphoreGive(s_lock);
  return ok;
}

#if defined(SURROUND_PROTO_MEASURE)
void strm_speakers_set_measure(const surround_measure_t *m, const uint8_t *mac) {
  if (!s_lock || !m) return;
  xSemaphoreTake(s_lock, portMAX_DELAY);
  s_measure = *m;
  if (!s_measure.active) memset(&s_measure, 0, sizeof(s_measure));
  s_measure_mac_valid = s_measure.active && mac != NULL;
  if (s_measure_mac_valid) memcpy(s_measure_mac, mac, sizeof(s_measure_mac));
  for (size_t i = 0; i < SURROUND_MAX_SPEAKERS; ++i) {
    strm_speaker_t *sp = &s_spk[i];
    if (sp->fd < 0 || sp->dead || sp->state == SPK_CONNECTED || sp->fw_only) continue;
    send_measure(sp);
  }
  xSemaphoreGive(s_lock);
}
#endif

uint32_t strm_speakers_audio_generation(void) {
  return __atomic_load_n(&s_audio_gen, __ATOMIC_ACQUIRE);
}

void strm_speakers_audio_targets(strm_audio_target_t out[SURROUND_MAX_SPEAKERS]) {
  memset(out, 0, sizeof(strm_audio_target_t) * SURROUND_MAX_SPEAKERS);
  if (!s_lock) return;
  xSemaphoreTake(s_lock, portMAX_DELAY);
  for (size_t i = 0; i < SURROUND_MAX_SPEAKERS; ++i) {
    const strm_speaker_t *sp = &s_spk[i];
    if (sp->fd < 0 || sp->dead) continue;
    strm_audio_target_t *t = &out[i];
    if (sp->audio_port || sp->rt_data_port) {
      t->id = sp->audio_id;
      t->ip = sp->ip_addr;
      t->port = sp->audio_port;
      t->rt_data_port = sp->rt_data_port;
      t->rt_control_port = sp->rt_control_port;
    }
    t->pending = sp->audio_pending;
    t->pending_since_us = sp->audio_pending_since_us;
    strlcpy(t->name, spk_label(sp), sizeof(t->name));
#if defined(CONFIG_AIRPLAY_SURROUND_PLAYER_STREAMS) && CONFIG_AIRPLAY_SURROUND_PLAYER_STREAMS
    t->lane = surround_lane(sp->config_valid ? sp->config.channel : sp->hello.channel,
                            second_role(sp));
#endif
  }
  xSemaphoreGive(s_lock);
}

esp_err_t strm_speakers_start(void) {
  if (s_lock) return ESP_OK;
  s_fw_tries = heap_caps_calloc_prefer(FW_TRIES, sizeof(*s_fw_tries), 2,
                                       MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT, MALLOC_CAP_8BIT);
  if (!s_fw_tries) return ESP_ERR_NO_MEM;
  for (size_t i = 0; i < SURROUND_MAX_SPEAKERS; ++i) s_spk[i].fd = -1;
  s_lock = xSemaphoreCreateMutex();
  if (!s_lock) return ESP_ERR_NO_MEM;
  front_hp_load();
  sub_align_load();

  uint16_t bound = SURROUND_CONTROL_PORT;
  s_listen = socket_utils_bind_tcp_listener(SURROUND_CONTROL_PORT,
                                            SURROUND_MAX_SPEAKERS, true, &bound);
  if (s_listen < 0) {
    ESP_LOGE(TAG, "control listener on port %u failed",
             (unsigned)SURROUND_CONTROL_PORT);
    return ESP_FAIL;
  }
  if (xTaskCreatePinnedToCore(speakers_task, "strm_speakers", STRM_SPEAKERS_STACK,
                              NULL, STRM_SPEAKERS_PRIORITY, NULL,
                              STRM_SPEAKERS_CORE) != pdPASS) {
    close(s_listen);
    s_listen = -1;
    return ESP_FAIL;
  }

  char name[65] = {0};
  if (settings_get_device_name(name, sizeof(name)) != ESP_OK || !name[0]) {
    strlcpy(name, "AirPlay Surround Streamer", sizeof(name));
  }
  mdns_txt_item_t txt[] = {{"ver", SURROUND_STR(SURROUND_PROTO_VERSION)}};
  esp_err_t err = mdns_service_add(name, SURROUND_MDNS_SERVICE,
                                   SURROUND_MDNS_PROTO, bound, txt, 1);
  if (err != ESP_OK) {
    /* Speakers can still reach the Streamer by a configured address. */
    ESP_LOGE(TAG, "mDNS %s.%s not advertised: %s", SURROUND_MDNS_SERVICE,
             SURROUND_MDNS_PROTO, esp_err_to_name(err));
  }
  ESP_LOGI(TAG, "speaker control listener on port %u (%s.%s)", (unsigned)bound,
           SURROUND_MDNS_SERVICE, SURROUND_MDNS_PROTO);
  return ESP_OK;
}
