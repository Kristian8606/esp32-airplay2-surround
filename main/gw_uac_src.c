/* The USB sound card's audio to the speakers (phase 2). See gw_uac_src.h.
 *
 * The same sender as the web radio (gw_radio.c), fed from the USB card
 * instead of a station: gw_uac.c's task takes the computer's samples at the
 * Gateway's 48 kHz and puts them, as 24-bit packed stereo, in a ring; this
 * task makes 352-sample ALAC frames of them, seals each like an AirPlay
 * buffered packet and writes it to the Gateway's relay over loopback TCP.
 * The audio arrives in real time, so the lead never grows: the first frame
 * is anchored UAC_LEAD_NS ahead and the lead stays there. */

#include "gw_uac_src.h"

#include <inttypes.h>
#include <math.h>
#include <stdarg.h>
#include <stdatomic.h>
#include <stdio.h>
#include <string.h>

#include "ap2_port.h"
#include "airplay_audio_formats.h"
#include "esp_alac_enc.h"
#include "esp_heap_caps.h"
#include "esp_log.h"
#include "esp_random.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "freertos/stream_buffer.h"
#include "freertos/task.h"
#include "gw_calib.h"
#include "gw_local_volume.h"
#include "gw_radio.h"
#include "gw_speakers.h"
#include "gw_uac.h"
#include "lwip/sockets.h"
#include "rtsp_server.h"
#include "sdkconfig.h"
#include "sodium.h"
#include "sound_engine.h"
#if CONFIG_GATEWAY_USB_PLAYER
#include "gw_player.h"
#endif

static const char *TAG = "gw_uac_src";

#define UAC_RATE          48000
#define UAC_BITS          24
#define UAC_FRAME         352U /* samples per ALAC frame, like AirPlay */
#define UAC_FRAME_BYTES   (UAC_FRAME * 2U * 3U)
#define UAC_RING_BYTES    (UAC_RATE * 6U)         /* 1 s of 24-bit stereo */
/* 2 s ahead, as AirPlay's real-time audio (docs/usb-audio-design.md,
 * decision 3: 0.5 s first). The Gateway's frames to a speaker sometimes stop
 * for 1.5 to 2 s on Wi-Fi: at 0.5 s (and at 1 s) the speaker runs dry. */
#define UAC_LEAD_NS       2000000000LL
#define UAC_MIN_LEAD_NS   500000000LL             /* under this: pause, anchor again */
#define UAC_SILENCE_US    (30LL * 1000000LL)      /* silence this long: let go */
#define UAC_CLOSED_US     (2LL * 1000000LL)       /* output closed this long: let go */
#define UAC_REARM_US      (2LL * 1000000LL)       /* silence this long: may take over again */
#define UAC_AUDIBLE       256                     /* 24-bit units: about -90 dBFS */
#define UAC_SENDER_STOP_MS 8000
#define UAC_TASK_STACK    8192
#define UAC_TASK_PRIORITY 4
#define UAC_TASK_CORE     0
#define UAC_SEQ_MASK      0x007fffffU
#define UAC_TAG_LEN       16U
#define UAC_NONCE_TAIL    8U
#define UAC_LOG_US        (60LL * 1000000LL)      /* as gw_uac.c's (a crackle test) */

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
/* The producer's (gw_uac.c's task) view. */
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
 * Gateway sets the speakers' volume from them. They are the USB sound's
 * own; the radio's and player's saved volume (gw_local_volume) stays. Only
 * this task calls sound_engine (another task's call would stop this
 * sender: gw_uac_src_yield). */
static int32_t computer_q15(void) {
  gw_uac_status_t st;
  gw_uac_status(&st);
  if (st.mute) return 0;
  return gw_local_volume_from_db((int)lroundf(st.volume_db));
}

/* ---- the producer (gw_uac.c's task) ---- */

void gw_uac_src_output(bool on) {
  s_out_on = on;
  const int64_t now = esp_timer_get_time();
  if (on) {
    atomic_store(&s_allowed, true); /* the computer opened it: it may play */
  } else {
    s_closed_us = now;
  }
}

void gw_uac_src_feed(const uint8_t *pcm, size_t frames, uint8_t bits) {
  if (!s_ring || frames == 0) return;
  const int64_t now = esp_timer_get_time();
  static uint8_t out[UAC_FRAME_BYTES];
  bool audible = false;
  size_t done = 0;
  while (done < frames) {
    const size_t n = frames - done < UAC_FRAME ? frames - done : UAC_FRAME;
    uint8_t *d = out;
    for (size_t i = 0; i < n * 2U; ++i) {
      int32_t v = 0;
      if (pcm) {
        const uint8_t *s = pcm + (done * 2U + i) * (bits == 24 ? 3U : 2U);
        v = bits == 24 ? (int32_t)((uint32_t)s[0] | ((uint32_t)s[1] << 8) | ((uint32_t)(int8_t)s[2] << 16))
                       : (int32_t)(int16_t)((uint16_t)s[0] | ((uint16_t)s[1] << 8)) * 256;
      }
      if (v > UAC_AUDIBLE || v < -UAC_AUDIBLE) audible = true;
      *d++ = (uint8_t)v;
      *d++ = (uint8_t)(v >> 8);
      *d++ = (uint8_t)(v >> 16);
    }
    if (atomic_load(&s_feed)) (void)xStreamBufferSend(s_ring, out, n * 6U, 0); /* full: dropped */
    done += n;
  }
  if (audible) {
    s_last_audible_us = now;
  } else if (now - s_last_audible_us > UAC_REARM_US) {
    atomic_store(&s_allowed, true); /* a pause: the next sound may take over */
  }
  /* Sound from the computer and nothing took the speakers from it since: start. */
  if (audible && !atomic_load(&s_session) && atomic_load(&s_allowed) && !gw_calib_running() && s_task) {
    atomic_store(&s_allowed, false);
    atomic_store(&s_session, true);
    atomic_store(&s_stop, false);
    xTaskNotifyGive(s_task);
  }
}

/* ---- the sender, as the radio's ---- */

static uint64_t src_clock_id(void) {
  uint8_t mac[6];
  if (ap2_port_device_mac(mac) != ESP_OK) return 0;
  /* As the radio's ("RD") and the player's ("PL"), with "US" in the middle. */
  return ((uint64_t)mac[0] << 56) | ((uint64_t)mac[1] << 48) | ((uint64_t)mac[2] << 40) | (0x55ULL << 32) |
         (0x53ULL << 24) | ((uint64_t)mac[3] << 16) | ((uint64_t)mac[4] << 8) | mac[5];
}

bool gw_uac_src_clock_line(apple_clock_line_t *out) {
  if (!atomic_load(&s_owns)) return false;
  taskENTER_CRITICAL(&s_mux);
  *out = s_line;
  taskEXIT_CRITICAL(&s_mux);
  return true;
}

bool gw_uac_src_active(void) { return atomic_load(&s_owns); }

void gw_uac_src_yield(void) {
  if (!atomic_load(&s_owns)) return;
  if (s_task && xTaskGetCurrentTaskHandle() == s_task) return;
  ESP_LOGI(TAG, "an AirPlay sender takes the speakers: the computer's sound stops");
  gw_uac_src_stop();
}

typedef struct {
  int sock;
  bool session, playing, need_anchor;
  void *enc;
  int in_size, out_size;
  uint8_t *out, *pkt;
  uint8_t key[32];
  uint64_t nonce;
  uint32_t seq, rtp, ssrc, anchor_rtp;
  int64_t anchor_ns;
  uint64_t clock_id;
  int32_t volume_q15; /* the computer's, as the speakers have it */
  uint32_t enc_errors, ring_short; /* frames left out; reads that found the ring short */
} stream_t;

static int64_t lead_ns(const stream_t *o) {
  if (!o->playing) return UAC_LEAD_NS;
  return o->anchor_ns + (int64_t)(uint32_t)(o->rtp - o->anchor_rtp) * 1000000000LL / UAC_RATE - now_ns();
}

static bool send_all(int sock, const uint8_t *p, size_t n) {
  while (n > 0) {
    if (atomic_load(&s_stop)) return false;
    const int w = send(sock, p, n, 0);
    if (w > 0) {
      p += w;
      n -= (size_t)w;
    } else if (w < 0 && (errno == EAGAIN || errno == EWOULDBLOCK)) {
      continue;
    } else {
      ESP_LOGW(TAG, "relay connection lost (errno %d)", errno);
      return false;
    }
  }
  return true;
}

static void put_be32(uint8_t *p, uint32_t v) {
  p[0] = (uint8_t)(v >> 24);
  p[1] = (uint8_t)(v >> 16);
  p[2] = (uint8_t)(v >> 8);
  p[3] = (uint8_t)v;
}

static void anchor_now(stream_t *o) {
  o->anchor_ns = now_ns() + UAC_LEAD_NS;
  o->anchor_rtp = o->rtp;
  sound_engine_set_anchor_time(o->clock_id, (uint64_t)o->anchor_ns, o->anchor_rtp);
  sound_engine_set_playing(true);
  o->playing = true;
  o->need_anchor = false;
}

/* Encode, seal and send one frame of 24-bit packed stereo. */
static bool send_frame(stream_t *o, uint8_t *in) {
  esp_audio_enc_in_frame_t fi = {.buffer = in, .len = (uint32_t)o->in_size};
  esp_audio_enc_out_frame_t fo = {.buffer = o->out, .len = (uint32_t)o->out_size};
  if (esp_alac_enc_process(o->enc, &fi, &fo) != ESP_AUDIO_ERR_OK || fo.encoded_bytes == 0) {
    o->rtp += UAC_FRAME; /* left out: every speaker skips the same 7 ms */
    o->enc_errors++;
    return true;
  }
  if (o->need_anchor) anchor_now(o);
  const size_t wire = 2U + 12U + fo.encoded_bytes + UAC_TAG_LEN + UAC_NONCE_TAIL;
  uint8_t *p = o->pkt;
  p[0] = (uint8_t)(wire >> 8);
  p[1] = (uint8_t)wire;
  uint8_t *h = p + 2;
  put_be32(h, 0x80000000U | (o->seq & UAC_SEQ_MASK));
  put_be32(h + 4, o->rtp);
  put_be32(h + 8, o->ssrc);
  uint8_t nonce[12] = {0};
  memcpy(nonce + 4, &o->nonce, 8);
  o->nonce++;
  unsigned long long clen = 0;
  crypto_aead_chacha20poly1305_ietf_encrypt(h + 12, &clen, o->out, fo.encoded_bytes, h + 4, 8, NULL, nonce, o->key);
  memcpy(h + 12 + clen, nonce + 4, UAC_NONCE_TAIL);
  o->seq = (o->seq + 1U) & UAC_SEQ_MASK;
  o->rtp += UAC_FRAME;
  return send_all(o->sock, p, wire);
}

static bool session_open(stream_t *o) {
  const airplay_audio_format_t *f =
      airplay_audio_format_resolve(SOUND_STREAM_BUFFERED, 0, 2, UAC_RATE, UAC_FRAME, UAC_BITS, 2);
  if (!f) {
    set_state(S_STOPPING, "The speakers do not take 48 kHz / 24 bit");
    return false;
  }
  o->ssrc = f->ssrc;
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
  o->out = heap_caps_malloc((size_t)o->out_size, MALLOC_CAP_SPIRAM);
  o->pkt = heap_caps_malloc((size_t)o->out_size + 64U, MALLOC_CAP_SPIRAM);
  if (!o->out || !o->pkt) {
    set_state(S_STOPPING, "Out of memory");
    return false;
  }
  esp_fill_random(o->key, sizeof(o->key));
  o->seq = esp_random() & UAC_SEQ_MASK;
  o->rtp = esp_random();
  o->clock_id = s_line.grandmaster_clock_id;
  /* The speakers take the anchor once a few TIME messages carried the line. */
  while (esp_timer_get_time() - s_owns_since_us < 1000000LL && !atomic_load(&s_stop)) vTaskDelay(pdMS_TO_TICKS(50));

  sound_format_t fmt = {.sample_rate = UAC_RATE, .channels = 2, .bits_per_sample = UAC_BITS, .frame_size = UAC_FRAME};
  strlcpy(fmt.codec, "ALAC", sizeof(fmt.codec));
  sound_cipher_t ciph = {.type = SOUND_CIPHER_CHACHA20_POLY1305, .key_len = sizeof(o->key)};
  memcpy(ciph.key, o->key, sizeof(o->key));
  sound_engine_set_stream_type(SOUND_STREAM_BUFFERED);
  sound_engine_set_format(&fmt);
  sound_engine_set_encryption(&ciph);
  memset(&ciph, 0, sizeof(ciph));
  if (sound_engine_start_buffered(0) != ESP_OK) {
    set_state(S_STOPPING, "The relay did not start");
    return false;
  }
  o->session = true;
  sound_engine_set_playout_latency_samples(0);
  const uint16_t port = sound_engine_get_buffered_port();
  o->sock = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
  struct sockaddr_in a = {.sin_family = AF_INET, .sin_port = htons(port), .sin_addr.s_addr = htonl(INADDR_LOOPBACK)};
  if (o->sock < 0 || connect(o->sock, (struct sockaddr *)&a, sizeof(a)) != 0) {
    set_state(S_STOPPING, "No connection to the relay (errno %d)", errno);
    return false;
  }
  const int one = 1;
  setsockopt(o->sock, IPPROTO_TCP, TCP_NODELAY, &one, sizeof(one));
  const struct timeval tv = {.tv_sec = 1, .tv_usec = 0};
  setsockopt(o->sock, SOL_SOCKET, SO_SNDTIMEO, &tv, sizeof(tv));
  o->volume_q15 = computer_q15();
  sound_engine_set_volume_q15(o->volume_q15);
  o->need_anchor = true;
  ESP_LOGI(TAG, "stream to the speakers: ALAC 48000 Hz / 24 bit / stereo, %lld ms ahead, relay port %u, "
           "the computer's volume %d dB",
           (long long)(UAC_LEAD_NS / 1000000LL), (unsigned)port, gw_local_volume_db(o->volume_q15));
  return true;
}

static void session_close(stream_t *o) {
  if (o->sock >= 0) {
    shutdown(o->sock, SHUT_RDWR);
    close(o->sock);
    o->sock = -1;
  }
  if (o->session) {
    sound_engine_stop();
    o->session = false;
  }
  if (o->enc) esp_alac_enc_close(o->enc);
  o->enc = NULL;
  free(o->out);
  free(o->pkt);
  o->out = o->pkt = NULL;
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
      .realtime = false,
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
  ESP_LOGI(TAG, "the speakers follow the Gateway's clock %016" PRIx64 " (epoch %u)", clock_id, (unsigned)l.epoch);
}

static void session_run(void) {
  const uint64_t clock_id = src_clock_id();
  if (!clock_id) {
    set_state(S_STOPPING, "The Gateway clock identity is unavailable");
    return;
  }
  set_state(S_STARTING, "The computer plays: taking the speakers");
  /* One local sender at a time: the last one started plays. */
  if (gw_radio_active()) gw_radio_stop();
#if CONFIG_GATEWAY_USB_PLAYER
  if (gw_player_active()) gw_player_stop();
#endif
  if (!airplay_release()) {
    if (!atomic_load(&s_stop)) set_state(S_STOPPING, "The AirPlay sender did not let go");
    airplay_listen();
    return;
  }
  take_speakers(clock_id);
  const bool listening = airplay_listen(); /* AirPlay can take them back */

  stream_t o = {.sock = -1};
  uint8_t *frame = heap_caps_malloc(UAC_FRAME_BYTES, MALLOC_CAP_SPIRAM);
  if (!frame || !session_open(&o)) goto out;
  xStreamBufferReset(s_ring);
  atomic_store(&s_feed, true);
  set_state(S_PLAYING, NULL);
  int64_t log_us = esp_timer_get_time(), join_check_us = log_us;
  int waiting_checks = 0;
  size_t fill = 0;
  while (!atomic_load(&s_stop)) {
    const size_t got = xStreamBufferReceive(s_ring, frame + fill, UAC_FRAME_BYTES - fill, pdMS_TO_TICKS(100));
    fill += got;
    if (fill < UAC_FRAME_BYTES && got == 0) o.ring_short++;
    const int64_t now_us = esp_timer_get_time();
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
    if (q15 != o.volume_q15) {
      o.volume_q15 = q15;
      sound_engine_set_volume_q15(q15);
    }
    if (fill < UAC_FRAME_BYTES) continue;
    fill = 0;
    /* A speaker that connected during the stream (the speakers come back a
     * few seconds after the Gateway restarts into the card, and the
     * computer often plays at once) waits for a FLUSH: this sender never
     * seeks, so it flushes for it and plays on from now, as the player does
     * when a speaker joins. Seen twice, 0.5 s apart, so the speaker has
     * settled. */
    if (now_us - join_check_us >= 500000) {
      join_check_us = now_us;
      waiting_checks = gw_speakers_waiting() ? waiting_checks + 1 : 0;
      if (waiting_checks >= 2 && o.playing) {
        waiting_checks = 0;
        sound_engine_pause();
        sound_engine_set_immediate_flush(o.seq, o.rtp);
        o.playing = false;
        o.need_anchor = true;
        ESP_LOGI(TAG, "a speaker joined: all play again from now, %lld ms ahead",
                 (long long)(UAC_LEAD_NS / 1000000LL));
      }
    }
    if (o.playing && lead_ns(&o) < UAC_MIN_LEAD_NS) {
      /* The relay held this task: the frames would be late. */
      sound_engine_pause();
      o.playing = false;
      o.need_anchor = true;
      ESP_LOGW(TAG, "behind the play position: anchored again %lld ms ahead", (long long)(UAC_LEAD_NS / 1000000LL));
    }
    if (!send_frame(&o, frame)) break;
    const int lm = (int)(lead_ns(&o) / 1000000LL);
    taskENTER_CRITICAL(&s_mux);
    s_lead_ms = lm;
    taskEXIT_CRITICAL(&s_mux);
    if (now_us - log_us >= UAC_LOG_US) {
      log_us = now_us;
      ESP_LOGI(TAG, "USB AUDIO playing seq %" PRIu32 " rtp %" PRIu32 " lead %d ms, ring %u B, %" PRIu32
               " frames not encoded, %" PRIu32 " waits for the ring", o.seq, o.rtp, lm,
               (unsigned)xStreamBufferBytesAvailable(s_ring), o.enc_errors, o.ring_short);
    }
  }
out:
  atomic_store(&s_feed, false);
  if (s_state != S_STOPPING) set_state(S_STOPPING, "Stopping");
  session_close(&o);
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

void gw_uac_src_stop(void) {
  if (!s_ctl) return;
  if (s_task && xTaskGetCurrentTaskHandle() == s_task) return;
  xSemaphoreTake(s_ctl, portMAX_DELAY);
  /* Someone else takes the speakers: no taking them back until the computer
   * opens its output again or pauses (gw_uac_src_feed). */
  atomic_store(&s_allowed, false);
  if (atomic_load(&s_session)) {
    atomic_store(&s_stop, true);
    while (atomic_load(&s_session)) (void)xSemaphoreTake(s_done, pdMS_TO_TICKS(500));
  }
  (void)xSemaphoreTake(s_done, 0);
  xSemaphoreGive(s_ctl);
}

esp_err_t gw_uac_src_init(void) {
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

void gw_uac_src_status(gw_uac_src_status_t *out) {
  taskENTER_CRITICAL(&s_mux);
  out->state = state_name(s_state);
  out->lead_ms = s_lead_ms;
  strlcpy(out->message, s_message, sizeof(out->message));
  taskEXIT_CRITICAL(&s_mux);
  out->speakers = atomic_load(&s_owns);
}
