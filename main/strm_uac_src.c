/* The USB sound card's audio to the speakers. See strm_uac_src.h.
 *
 * A local realtime AirPlay sender (type 96, UDP): strm_uac.c's task takes the
 * computer's samples at the card's 44.1 kHz and puts them, as 16-bit
 * stereo, in a ring; this task makes 352-sample ALAC frames of them, seals
 * each as AirPlay does and sends it over loopback UDP to the Streamer's
 * realtime relay (strm_rt_relay.c), which copies it to every speaker. Every
 * second a sync packet (D7) tells the speakers which sample plays when.
 *
 * A speaker that misses a packet asks for it again (a NACK, through the
 * relay); the answer comes from the last packets kept here. So a lost packet
 * costs one round trip, and the packets after it do not wait for it, as on
 * the TCP of a buffered stream. The audio arrives in real time, so the lead
 * never grows: the first frame is anchored UAC_LEAD_NS ahead and the lead
 * stays there. */

#include "strm_uac_src.h"

#include <inttypes.h>
#include <math.h>
#include <stdarg.h>
#include <stdatomic.h>
#include <stdio.h>
#include <string.h>

#include "ap2_port.h"
#include "esp_alac_enc.h"
#include "esp_heap_caps.h"
#include "esp_log.h"
#include "esp_random.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "freertos/stream_buffer.h"
#include "freertos/task.h"
#include "strm_calib.h"
#include "strm_local_volume.h"
#include "strm_radio.h"
#include "strm_uac.h"
#include "lwip/sockets.h"
#include "rtp_time.h"
#include "rtsp_server.h"
#include "sdkconfig.h"
#include "sodium.h"
#include "sound_engine.h"
#if CONFIG_STREAMER_USB_PLAYER
#include "strm_player.h"
#endif

static const char *TAG = "strm_uac_src";

/* The realtime stream's format, the only one the speakers take over UDP,
 * and the card's (STRM_UAC_RATE_HZ, usb_audio/strm_tusb_config.h). */
#define UAC_RATE          44100
#define UAC_BITS          16
#define UAC_FRAME         352U /* samples per ALAC frame, like AirPlay */
#define UAC_FRAME_BYTES   (UAC_FRAME * 2U * 2U)
#define UAC_RING_BYTES    (UAC_RATE * 4U)         /* 1 s of 16-bit stereo */
/* 1 s ahead (docs/usb-audio-design.md, Delay). Over TCP the Streamer's
 * frames to a speaker sometimes stopped for 0.4 to 1.3 s (lwIP's resend
 * timeout), and 1 s ran a speaker dry; over UDP a lost packet is asked for
 * again 0.1 s after the speaker sees the gap, and asked again every 0.25 s. */
#define UAC_LEAD_NS       1000000000LL
#define UAC_MIN_LEAD_NS   500000000LL             /* under this: skip ahead */
/* The packets kept for the speakers' NACKs: 2 s, more than the lead. */
#define UAC_HISTORY       256U
#define UAC_SYNC_US       1000000LL               /* a sync packet a second, as AirPlay */
#define UAC_SYNC_FAST_US  250000LL                /* ... every 0.25 s for the first 2 s */
#define UAC_SYNC_FAST_FOR_US 2000000LL
#define UAC_SILENCE_US    (30LL * 1000000LL)      /* silence this long: let go */
#define UAC_CLOSED_US     (2LL * 1000000LL)       /* output closed this long: let go */
#define UAC_REARM_US      (2LL * 1000000LL)       /* silence this long: may take over again */
#define UAC_AUDIBLE       1                       /* 16-bit units: about -90 dBFS */
#define UAC_SENDER_STOP_MS 8000
#define UAC_TASK_STACK    8192
#define UAC_TASK_PRIORITY 4
#define UAC_TASK_CORE     0
#define UAC_TAG_LEN       16U
#define UAC_NONCE_TAIL    8U
#define UAC_LOG_US        (60LL * 1000000LL)      /* as strm_uac.c's (a crackle test) */
/* The realtime control packets (payload types, with the marker bit). */
#define UAC_PT_AUDIO      0x60U
#define UAC_PT_NACK       0x55U
#define UAC_PT_RTX        0xD6U
#define UAC_PT_SYNC       0xD7U
#define UAC_SYNC_LEN      28U
#define UAC_NACK_LEN      8U

typedef enum { S_IDLE = 0, S_STARTING, S_PLAYING, S_STOPPING } src_state_t;

static const char *state_name(src_state_t s) {
  return s == S_STARTING ? "starting" : s == S_PLAYING ? "playing" : s == S_STOPPING ? "stopping" : "idle";
}

static portMUX_TYPE s_mux = portMUX_INITIALIZER_UNLOCKED;
static TaskHandle_t s_task;
static StreamBufferHandle_t s_ring;
static SemaphoreHandle_t s_ctl;  /* stop, one caller at a time */
static SemaphoreHandle_t s_done; /* given when a session ended */
static atomic_bool s_session;    /* a session runs (start to end) */
static atomic_bool s_stop;
static atomic_bool s_owns;       /* holds the speakers */
static atomic_bool s_feed;       /* the producer writes the ring */
static atomic_bool s_allowed;    /* may take the speakers on sound */
static apple_clock_line_t s_line;
static int64_t s_owns_since_us;
static uint16_t s_epoch = 0x5500;
/* The producer's (strm_uac.c's task) view. */
static bool s_out_on;
static int64_t s_last_audible_us, s_closed_us;
static src_state_t s_state;
static int s_lead_ms;
static char s_message[80];

static void set_state(src_state_t st, const char *fmt, ...) __attribute__((format(printf, 2, 3)));
static void set_state(src_state_t st, const char *fmt, ...) {
  char m[sizeof(s_message)] = "";
  if (fmt) {
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(m, sizeof(m), fmt, ap);
    va_end(ap);
  }
  taskENTER_CRITICAL(&s_mux);
  s_state = st;
  strlcpy(s_message, m, sizeof(s_message));
  taskEXIT_CRITICAL(&s_mux);
  if (m[0]) ESP_LOGI(TAG, "%s: %s", state_name(st), m);
}

static int64_t now_ns(void) { return esp_timer_get_time() * 1000LL; }

/* The computer's volume and mute (its feature unit): the card is a hardware
 * volume device, so the computer sends its audio at full level and the
 * Streamer sets the speakers' volume from them. They are the USB sound's
 * own; the radio's and player's saved volume (strm_local_volume) stays. Only
 * this task calls sound_engine (another task's call would stop this
 * sender: strm_uac_src_yield). */
static int32_t computer_q15(void) {
  strm_uac_status_t st;
  strm_uac_status(&st);
  if (st.mute) return 0;
  return strm_local_volume_from_db((int)lroundf(st.volume_db));
}

/* ---- the producer (strm_uac.c's task) ---- */

void strm_uac_src_output(bool on) {
  s_out_on = on;
  const int64_t now = esp_timer_get_time();
  if (on) {
    atomic_store(&s_allowed, true); /* the computer opened it: it may play */
  } else {
    s_closed_us = now;
  }
}

void strm_uac_src_feed(const uint8_t *pcm, size_t frames, uint8_t bits) {
  if (!s_ring || frames == 0) return;
  const int64_t now = esp_timer_get_time();
  static uint8_t out[UAC_FRAME_BYTES];
  bool audible = false;
  size_t done = 0;
  while (done < frames) {
    const size_t n = frames - done < UAC_FRAME ? frames - done : UAC_FRAME;
    uint8_t *d = out;
    for (size_t i = 0; i < n * 2U; ++i) {
      int16_t v = 0;
      if (pcm) {
        /* 16 bits as they came; 24 bits (not offered now) by their top 16. */
        const uint8_t *s = pcm + (done * 2U + i) * (bits == 24 ? 3U : 2U);
        v = bits == 24 ? (int16_t)((uint16_t)s[1] | ((uint16_t)s[2] << 8))
                       : (int16_t)((uint16_t)s[0] | ((uint16_t)s[1] << 8));
      }
      if (v > UAC_AUDIBLE || v < -UAC_AUDIBLE) audible = true;
      *d++ = (uint8_t)v;
      *d++ = (uint8_t)((uint16_t)v >> 8);
    }
    if (atomic_load(&s_feed)) (void)xStreamBufferSend(s_ring, out, n * 4U, 0); /* full: dropped */
    done += n;
  }
  if (audible) {
    s_last_audible_us = now;
  } else if (now - s_last_audible_us > UAC_REARM_US) {
    atomic_store(&s_allowed, true); /* a pause: the next sound may take over */
  }
  /* Sound from the computer and nothing took the speakers from it since: start. */
  if (audible && !atomic_load(&s_session) && atomic_load(&s_allowed) && !strm_calib_running() && s_task) {
    atomic_store(&s_allowed, false);
    atomic_store(&s_session, true);
    atomic_store(&s_stop, false);
    xTaskNotifyGive(s_task);
  }
}

/* ---- the sender ---- */

static uint64_t src_clock_id(void) {
  uint8_t mac[6];
  if (ap2_port_device_mac(mac) != ESP_OK) return 0;
  /* As the radio's ("RD") and the player's ("PL"), with "US" in the middle. */
  return ((uint64_t)mac[0] << 56) | ((uint64_t)mac[1] << 48) | ((uint64_t)mac[2] << 40) | (0x55ULL << 32) |
         (0x53ULL << 24) | ((uint64_t)mac[3] << 16) | ((uint64_t)mac[4] << 8) | mac[5];
}

bool strm_uac_src_clock_line(apple_clock_line_t *out) {
  if (!atomic_load(&s_owns)) return false;
  taskENTER_CRITICAL(&s_mux);
  *out = s_line;
  taskEXIT_CRITICAL(&s_mux);
  return true;
}

void strm_uac_src_yield(void) {
  if (!atomic_load(&s_owns)) return;
  if (s_task && xTaskGetCurrentTaskHandle() == s_task) return;
  ESP_LOGI(TAG, "an AirPlay sender takes the speakers: the computer's sound stops");
  strm_uac_src_stop();
}

typedef struct {
  int sock;                     /* UDP on loopback: to the relay, NACKs back */
  struct sockaddr_in data_to, control_to;
  bool session, playing;
  void *enc;
  int in_size, out_size;
  uint8_t *out;
  uint8_t *hist;                /* UAC_HISTORY packets of slot bytes */
  uint16_t hist_len[UAC_HISTORY];
  uint16_t hist_seq[UAC_HISTORY];
  size_t slot;
  uint8_t *rtx;                 /* one packet with the 4-byte RTX header */
  uint8_t key[32];
  uint64_t nonce;
  uint16_t seq;
  uint32_t rtp, ssrc, anchor_rtp;
  int64_t anchor_ns;
  int64_t sync_due_us, sync_fast_until_us;
  uint64_t clock_id;
  int32_t volume_q15;           /* the computer's, as the speakers have it */
  uint32_t enc_errors, ring_short, send_errors; /* frames left out; short ring reads; sends lost */
  uint32_t nacks, rtx_sent, rtx_gone, skips;    /* NACKs in; packets sent again; asked, no longer kept */
} stream_t;

static int64_t lead_ns(const stream_t *o) {
  if (!o->playing) return UAC_LEAD_NS;
  const int64_t since_ns = now_ns() - o->anchor_ns;
  return rtp_time_ns(rtp_time_from_anchor(o->rtp, o->anchor_rtp, since_ns, UAC_RATE), UAC_RATE) - since_ns;
}

static void put_be16(uint8_t *p, uint16_t v) {
  p[0] = (uint8_t)(v >> 8);
  p[1] = (uint8_t)v;
}

static void put_be32(uint8_t *p, uint32_t v) {
  p[0] = (uint8_t)(v >> 24);
  p[1] = (uint8_t)(v >> 16);
  p[2] = (uint8_t)(v >> 8);
  p[3] = (uint8_t)v;
}

static void put_be64(uint8_t *p, uint64_t v) {
  put_be32(p, (uint32_t)(v >> 32));
  put_be32(p + 4, (uint32_t)v);
}

/* One datagram over loopback. lwIP's loopback queue holds 8 packets
 * (CONFIG_LWIP_LOOPBACK_MAX_PBUFS): a full one waits a tick and tries once
 * more, as a burst of resends can fill it. */
static bool send_udp(stream_t *o, const uint8_t *p, size_t n, const struct sockaddr_in *to) {
  for (int tries = 0; tries < 2; ++tries) {
    if (sendto(o->sock, p, n, 0, (const struct sockaddr *)to, sizeof(*to)) == (ssize_t)n) return true;
    if (errno != ENOMEM && errno != ENOBUFS && errno != EAGAIN) break;
    vTaskDelay(1);
  }
  o->send_errors++;
  return false;
}

/* The sync packet (D7): the sample that plays at a time on the Streamer's
 * clock (the line in TIME), the next sample to be sent, the clock. Its time
 * is taken on a whole sample, so every sync says the same mapping. */
static void send_sync(stream_t *o) {
  const int64_t since_ns = now_ns() - o->anchor_ns;
  const int64_t k = since_ns >= 0 ? rtp_time_frames(since_ns, UAC_RATE)
                                  : -((-since_ns * UAC_RATE + 999999999LL) / 1000000000LL);
  const uint64_t at_ns = (uint64_t)(o->anchor_ns + rtp_time_ns(k, UAC_RATE));
  uint8_t p[UAC_SYNC_LEN];
  p[0] = 0x80;
  p[1] = UAC_PT_SYNC;
  put_be16(p + 2, 0x0006);
  put_be32(p + 4, o->anchor_rtp + (uint32_t)k);
  put_be64(p + 8, at_ns);
  put_be32(p + 16, o->rtp);
  put_be64(p + 20, o->clock_id);
  (void)send_udp(o, p, sizeof(p), &o->control_to);
}

/* The speakers' NACKs (the relay passes one per missing range): each packet
 * still kept goes again, inside an RTX packet, to the relay's control port. */
static void serve_nacks(stream_t *o) {
  uint8_t req[32];
  for (;;) {
    const int n = recv(o->sock, req, sizeof(req), MSG_DONTWAIT);
    if (n <= 0) return;
    if (n != (int)UAC_NACK_LEN || (req[1] & 0x7fU) != UAC_PT_NACK) continue;
    o->nacks++;
    const uint16_t first = (uint16_t)((req[4] << 8) | req[5]);
    const uint16_t count = (uint16_t)((req[6] << 8) | req[7]);
    for (uint16_t i = 0; i < count && i < UAC_HISTORY; ++i) {
      const uint16_t seq = (uint16_t)(first + i);
      const size_t at = seq % UAC_HISTORY;
      if (o->hist_seq[at] != seq || o->hist_len[at] == 0) {
        o->rtx_gone++;
        continue;
      }
      o->rtx[0] = 0x80;
      o->rtx[1] = UAC_PT_RTX;
      put_be16(o->rtx + 2, seq);
      memcpy(o->rtx + 4, o->hist + at * o->slot, o->hist_len[at]);
      if (send_udp(o, o->rtx, 4U + o->hist_len[at], &o->control_to)) o->rtx_sent++;
    }
  }
}

static void anchor_now(stream_t *o) {
  o->anchor_ns = now_ns() + UAC_LEAD_NS;
  o->anchor_rtp = o->rtp;
  o->playing = true;
  const int64_t now_us = esp_timer_get_time();
  o->sync_fast_until_us = now_us + UAC_SYNC_FAST_FOR_US;
  send_sync(o);
  o->sync_due_us = now_us + UAC_SYNC_FAST_US;
}

/* Encode, seal, keep and send one frame of 16-bit stereo. */
static bool send_frame(stream_t *o, uint8_t *in) {
  esp_audio_enc_in_frame_t fi = {.buffer = in, .len = (uint32_t)o->in_size};
  esp_audio_enc_out_frame_t fo = {.buffer = o->out, .len = (uint32_t)o->out_size};
  if (esp_alac_enc_process(o->enc, &fi, &fo) != ESP_AUDIO_ERR_OK || fo.encoded_bytes == 0) {
    o->rtp += UAC_FRAME; /* left out: every speaker skips the same 8 ms */
    o->enc_errors++;
    return true;
  }
  if (!o->playing) anchor_now(o);
  const size_t at = o->seq % UAC_HISTORY;
  uint8_t *h = o->hist + at * o->slot;
  h[0] = 0x80;
  h[1] = UAC_PT_AUDIO;
  put_be16(h + 2, o->seq);
  put_be32(h + 4, o->rtp);
  put_be32(h + 8, o->ssrc);
  uint8_t nonce[12] = {0};
  memcpy(nonce + 4, &o->nonce, 8);
  o->nonce++;
  unsigned long long clen = 0;
  crypto_aead_chacha20poly1305_ietf_encrypt(h + 12, &clen, o->out, fo.encoded_bytes, h + 4, 8, NULL, nonce, o->key);
  memcpy(h + 12 + clen, nonce + 4, UAC_NONCE_TAIL);
  const size_t len = 12U + (size_t)clen + UAC_NONCE_TAIL;
  o->hist_len[at] = (uint16_t)len;
  o->hist_seq[at] = o->seq;
  o->seq++;
  o->rtp += UAC_FRAME;
  (void)send_udp(o, h, len, &o->data_to); /* lost: a speaker asks for it */
  return true;
}

/* Two free UDP ports for the relay, as RTSP takes them for a sender. */
static bool free_udp_pair(uint16_t *data_port, uint16_t *control_port) {
  int fds[2] = {-1, -1};
  uint16_t ports[2] = {0, 0};
  bool ok = true;
  for (int i = 0; i < 2 && ok; ++i) {
    struct sockaddr_in a = {.sin_family = AF_INET, .sin_addr.s_addr = htonl(INADDR_ANY)};
    socklen_t len = sizeof(a);
    fds[i] = socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
    ok = fds[i] >= 0 && bind(fds[i], (struct sockaddr *)&a, sizeof(a)) == 0 &&
         getsockname(fds[i], (struct sockaddr *)&a, &len) == 0;
    if (ok) ports[i] = ntohs(a.sin_port);
  }
  for (int i = 0; i < 2; ++i) {
    if (fds[i] >= 0) close(fds[i]);
  }
  *data_port = ports[0];
  *control_port = ports[1];
  return ok;
}

static bool session_open(stream_t *o) {
  esp_alac_enc_config_t ec = ESP_ALAC_ENC_CONFIG_DEFAULT();
  ec.sample_rate = UAC_RATE;
  ec.channel = 2;
  ec.bits_per_sample = UAC_BITS;
  ec.fast_mode = true;
  ec.frame_samples = UAC_FRAME;
  if (esp_alac_enc_open(&ec, sizeof(ec), &o->enc) != ESP_AUDIO_ERR_OK) {
    set_state(S_STOPPING, "ALAC encoder not available");
    return false;
  }
  esp_alac_enc_get_frame_size(o->enc, &o->in_size, &o->out_size);
  if (o->in_size != (int)UAC_FRAME_BYTES) {
    set_state(S_STOPPING, "ALAC frame of %d bytes, not %u", o->in_size, (unsigned)UAC_FRAME_BYTES);
    return false;
  }
  o->slot = 12U + (size_t)o->out_size + UAC_TAG_LEN + UAC_NONCE_TAIL;
  o->out = heap_caps_malloc((size_t)o->out_size, MALLOC_CAP_SPIRAM);
  o->hist = heap_caps_calloc(UAC_HISTORY, o->slot, MALLOC_CAP_SPIRAM);
  o->rtx = heap_caps_malloc(o->slot + 4U, MALLOC_CAP_SPIRAM);
  if (!o->out || !o->hist || !o->rtx) {
    set_state(S_STOPPING, "Out of memory");
    return false;
  }
  esp_fill_random(o->key, sizeof(o->key));
  o->seq = (uint16_t)esp_random();
  o->rtp = esp_random();
  o->ssrc = esp_random();
  o->clock_id = s_line.grandmaster_clock_id;
  /* The speakers take the sync packets once a few TIME messages carried the
   * line (a realtime line counts from 0.4 s of mastership). */
  while (esp_timer_get_time() - s_owns_since_us < 1000000LL && !atomic_load(&s_stop)) vTaskDelay(pdMS_TO_TICKS(50));

  o->sock = socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
  struct sockaddr_in me = {.sin_family = AF_INET, .sin_addr.s_addr = htonl(INADDR_LOOPBACK)};
  socklen_t me_len = sizeof(me);
  if (o->sock < 0 || bind(o->sock, (struct sockaddr *)&me, sizeof(me)) != 0 ||
      getsockname(o->sock, (struct sockaddr *)&me, &me_len) != 0) {
    set_state(S_STOPPING, "No UDP socket (errno %d)", errno);
    return false;
  }
  uint16_t data_port = 0, control_port = 0;
  if (!free_udp_pair(&data_port, &control_port)) {
    set_state(S_STOPPING, "No UDP ports for the relay");
    return false;
  }
  o->data_to = (struct sockaddr_in){.sin_family = AF_INET, .sin_port = htons(data_port),
                                    .sin_addr.s_addr = htonl(INADDR_LOOPBACK)};
  o->control_to = (struct sockaddr_in){.sin_family = AF_INET, .sin_port = htons(control_port),
                                       .sin_addr.s_addr = htonl(INADDR_LOOPBACK)};

  /* What RTSP does for a realtime sender (rtsp_core.c). */
  sound_format_t fmt = {.sample_rate = UAC_RATE, .channels = 2, .bits_per_sample = UAC_BITS, .frame_size = UAC_FRAME};
  strlcpy(fmt.codec, "ALAC", sizeof(fmt.codec));
  sound_cipher_t ciph = {.type = SOUND_CIPHER_CHACHA20_POLY1305, .key_len = sizeof(o->key)};
  memcpy(ciph.key, o->key, sizeof(o->key));
  sound_engine_set_stream_type(SOUND_STREAM_REALTIME);
  sound_engine_set_format(&fmt);
  sound_engine_set_encryption(&ciph);
  memset(&ciph, 0, sizeof(ciph));
  if (sound_engine_start_stream(data_port, control_port, 0) != ESP_OK) {
    set_state(S_STOPPING, "The relay did not start");
    return false;
  }
  o->session = true;
  sound_engine_set_playout_latency_samples(0); /* the lead is in the sync packets */
  sound_engine_set_client_control(me.sin_addr.s_addr, ntohs(me.sin_port));
  o->volume_q15 = computer_q15();
  sound_engine_set_volume_q15(o->volume_q15);
  sound_engine_set_playing(true);
  ESP_LOGI(TAG, "stream to the speakers: realtime ALAC %d Hz / %d bit / stereo over UDP, %lld ms ahead, "
           "relay ports %u/%u, NACKs to %u, the computer's volume %d dB",
           UAC_RATE, UAC_BITS, (long long)(UAC_LEAD_NS / 1000000LL), (unsigned)data_port, (unsigned)control_port,
           (unsigned)ntohs(me.sin_port), strm_local_volume_db(o->volume_q15));
  return true;
}

static void session_close(stream_t *o) {
  if (o->session) {
    sound_engine_stop();
    o->session = false;
  }
  if (o->sock >= 0) {
    close(o->sock);
    o->sock = -1;
  }
  if (o->enc) esp_alac_enc_close(o->enc);
  o->enc = NULL;
  free(o->out);
  free(o->hist);
  free(o->rtx);
  o->out = o->hist = o->rtx = NULL;
}

static bool airplay_release(void) {
  rtsp_server_stop();
  for (int i = 0; i < UAC_SENDER_STOP_MS / 100; ++i) {
    if (rtsp_server_is_idle() && sound_engine_is_idle()) return true;
    if (atomic_load(&s_stop)) return false;
    vTaskDelay(pdMS_TO_TICKS(100));
  }
  return rtsp_server_is_idle() && sound_engine_is_idle();
}

static bool airplay_listen(void) {
  const esp_err_t err = rtsp_server_start();
  if (err != ESP_OK) ESP_LOGE(TAG, "AirPlay listener did not start again: %s", esp_err_to_name(err));
  return err == ESP_OK;
}

static void take_speakers(uint64_t clock_id) {
  const apple_clock_line_t l = {
      .ready = true,
      .realtime = true, /* the speakers' realtime receivers convert the sync packets' time with it */
      .source_clock_id = clock_id,
      .grandmaster_clock_id = clock_id,
      .epoch = s_epoch++,
      .samples = 1000,
      .points = 100,
  };
  taskENTER_CRITICAL(&s_mux);
  s_line = l;
  taskEXIT_CRITICAL(&s_mux);
  s_owns_since_us = esp_timer_get_time();
  atomic_store(&s_owns, true);
  ESP_LOGI(TAG, "the speakers follow the Streamer's clock %016" PRIx64 " (epoch %u)", clock_id, (unsigned)l.epoch);
}

static void session_run(void) {
  const uint64_t clock_id = src_clock_id();
  if (!clock_id) {
    set_state(S_STOPPING, "The Streamer clock identity is unavailable");
    return;
  }
  set_state(S_STARTING, "The computer plays: taking the speakers");
  /* One local sender at a time: the last one started plays. */
  if (strm_radio_active()) strm_radio_stop();
#if CONFIG_STREAMER_USB_PLAYER
  if (strm_player_active()) strm_player_stop();
#endif
  if (!airplay_release()) {
    if (!atomic_load(&s_stop)) set_state(S_STOPPING, "The AirPlay sender did not let go");
    airplay_listen();
    return;
  }
  take_speakers(clock_id);
  const bool listening = airplay_listen(); /* AirPlay can take them back */

  stream_t *o = heap_caps_calloc(1, sizeof(stream_t), MALLOC_CAP_SPIRAM);
  uint8_t *frame = heap_caps_malloc(UAC_FRAME_BYTES, MALLOC_CAP_SPIRAM);
  if (!o || !frame) {
    set_state(S_STOPPING, "Out of memory");
    goto out;
  }
  o->sock = -1;
  if (!session_open(o)) goto out;
  xStreamBufferReset(s_ring);
  atomic_store(&s_feed, true);
  set_state(S_PLAYING, NULL);
  int64_t log_us = esp_timer_get_time();
  size_t fill = 0;
  while (!atomic_load(&s_stop)) {
    /* One tick at most (10 ms): a frame is 8 ms, and the NACKs wait no longer. */
    const size_t got = xStreamBufferReceive(s_ring, frame + fill, UAC_FRAME_BYTES - fill, 1);
    fill += got;
    if (fill < UAC_FRAME_BYTES && got == 0) o->ring_short++;
    serve_nacks(o);
    const int64_t now_us = esp_timer_get_time();
    if (o->playing && now_us >= o->sync_due_us) {
      send_sync(o);
      o->sync_due_us = now_us + (now_us < o->sync_fast_until_us ? UAC_SYNC_FAST_US : UAC_SYNC_US);
    }
    if (!s_out_on && now_us - s_closed_us > UAC_CLOSED_US) {
      set_state(S_STOPPING, "The computer closed its output");
      break;
    }
    if (now_us - s_last_audible_us > UAC_SILENCE_US) {
      set_state(S_STOPPING, "30 s of silence from the computer");
      break;
    }
    /* The computer's volume keys or mute. */
    const int32_t q15 = computer_q15();
    if (q15 != o->volume_q15) {
      o->volume_q15 = q15;
      sound_engine_set_volume_q15(q15);
    }
    if (fill < UAC_FRAME_BYTES) continue;
    fill = 0;
    /* This task fell behind (samples dropped from a full ring): its frames
     * would be late. The time line stays; the next frame goes as far ahead
     * as the first, and every speaker leaves the same gap. */
    const int64_t lead = lead_ns(o);
    if (o->playing && lead < UAC_MIN_LEAD_NS) {
      const int64_t skip_samples = (UAC_LEAD_NS - lead) * UAC_RATE / 1000000000LL;
      const uint32_t frames = (uint32_t)((skip_samples + UAC_FRAME - 1) / UAC_FRAME);
      o->rtp += frames * UAC_FRAME;
      o->skips++;
      ESP_LOGW(TAG, "behind the play position by %lld ms: %u frames skipped, %lld ms ahead again",
               (long long)((UAC_LEAD_NS - lead) / 1000000LL), (unsigned)frames, (long long)(lead_ns(o) / 1000000LL));
    }
    if (!send_frame(o, frame)) break;
    const int lm = (int)(lead_ns(o) / 1000000LL);
    taskENTER_CRITICAL(&s_mux);
    s_lead_ms = lm;
    taskEXIT_CRITICAL(&s_mux);
    if (now_us - log_us >= UAC_LOG_US) {
      log_us = now_us;
      ESP_LOGI(TAG, "USB AUDIO playing seq %u rtp %" PRIu32 " lead %d ms, ring %u B, %" PRIu32
               " frames not encoded, %" PRIu32 " waits for the ring | NACK %" PRIu32 ", sent again %" PRIu32
               ", no longer kept %" PRIu32 ", send errors %" PRIu32 ", skips %" PRIu32,
               (unsigned)o->seq, o->rtp, lm, (unsigned)xStreamBufferBytesAvailable(s_ring), o->enc_errors,
               o->ring_short, o->nacks, o->rtx_sent, o->rtx_gone, o->send_errors, o->skips);
    }
  }
out:
  atomic_store(&s_feed, false);
  if (s_state != S_STOPPING) set_state(S_STOPPING, "Stopping");
  if (o) session_close(o);
  free(o);
  free(frame);
  atomic_store(&s_owns, false); /* TIME follows the Apple clock again */
  if (!listening) (void)airplay_listen();
}

static void src_task(void *arg) {
  (void)arg;
  for (;;) {
    ulTaskNotifyTake(pdTRUE, portMAX_DELAY);
    session_run();
    taskENTER_CRITICAL(&s_mux);
    s_state = S_IDLE;
    s_lead_ms = 0;
    taskEXIT_CRITICAL(&s_mux);
    atomic_store(&s_session, false);
    ESP_LOGI(TAG, "the computer's sound let go of the speakers");
    xSemaphoreGive(s_done);
  }
}

void strm_uac_src_stop(void) {
  if (!s_ctl) return;
  if (s_task && xTaskGetCurrentTaskHandle() == s_task) return;
  xSemaphoreTake(s_ctl, portMAX_DELAY);
  /* Someone else takes the speakers: no taking them back until the computer
   * opens its output again or pauses (strm_uac_src_feed). */
  atomic_store(&s_allowed, false);
  if (atomic_load(&s_session)) {
    atomic_store(&s_stop, true);
    while (atomic_load(&s_session)) (void)xSemaphoreTake(s_done, pdMS_TO_TICKS(500));
  }
  (void)xSemaphoreTake(s_done, 0);
  xSemaphoreGive(s_ctl);
}

esp_err_t strm_uac_src_init(void) {
  if (s_task) return ESP_OK;
  uint8_t *store = heap_caps_malloc(UAC_RING_BYTES + 1U, MALLOC_CAP_SPIRAM);
  static StaticStreamBuffer_t sb;
  s_ctl = xSemaphoreCreateMutex();
  s_done = xSemaphoreCreateBinary();
  if (!store || !s_ctl || !s_done) return ESP_ERR_NO_MEM;
  s_ring = xStreamBufferCreateStatic(UAC_RING_BYTES, 1, store, &sb);
  if (!s_ring) return ESP_ERR_NO_MEM;
  if (xTaskCreatePinnedToCore(src_task, "usb_src", UAC_TASK_STACK, NULL, UAC_TASK_PRIORITY, &s_task, UAC_TASK_CORE) !=
      pdPASS)
    return ESP_ERR_NO_MEM;
  return ESP_OK;
}

void strm_uac_src_status(strm_uac_src_status_t *out) {
  taskENTER_CRITICAL(&s_mux);
  out->state = state_name(s_state);
  out->lead_ms = s_lead_ms;
  strlcpy(out->message, s_message, sizeof(out->message));
  taskEXIT_CRITICAL(&s_mux);
  out->speakers = atomic_load(&s_owns);
}
