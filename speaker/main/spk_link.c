#include "spk_link.h"

#include <arpa/inet.h>
#include <errno.h>
#include <inttypes.h>
#include <math.h>
#include <netinet/in.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <unistd.h>

#include "aac_decoder.h"
#include "alac_decoder.h"
#include "airplay_log.h"
#include "amp_control.h"
#if CONFIG_SPK_AMP_TAS5805M
#include "amp_tas5805m.h"
#endif
#include "audio_eq.h"
#include "audio_loudness.h"
#include "sound_engine.h"
#include "cal_chirp.h"
#include "cal_playback.h"
#include "firmware_id.h"
#include "esp_log.h"
#include "esp_mac.h"
#include "esp_system.h"
#include "esp_timer.h"
#include "esp_wifi.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "mdns.h"
#include "ptp_clock.h"
#include "rtsp_events.h"
#include "sdkconfig.h"
#include "settings.h"
#include "socket_utils.h"
#include "spk_time.h"
#include "spk_update.h"
#include "surround_proto.h"

static const char *TAG = "spk_link";

/* Core 1 next to the buffered TCP reader and I2S playout; core 0 stays with
 * the FDK decoder. Above the reader (4), below playout (8). */
#define SPK_LINK_CORE        1
#define SPK_LINK_PRIORITY    7
#define SPK_LINK_STACK       6144U
#define SPK_LINK_RETRY_MS    2000U
#define SPK_LINK_RX_POLL_MS  500
#define SPK_MDNS_TIMEOUT_MS  3000U
/* A send to the Streamer that cannot complete in this time ends the link
 * (the Streamer stopped reading), instead of blocking the link task. */
#define SPK_LINK_TX_TIMEOUT_MS 2000
/* The settings the Streamer changes are saved by their own task, a moment
 * after the last change (save_later). */
#define SPK_SAVE_CORE        0
#define SPK_SAVE_PRIORITY    2
#define SPK_SAVE_STACK       4608U
#define SPK_SAVE_DELAY_MS    1000

/* The key is copied between these two structs byte for byte. */
static_assert(sizeof(((sound_cipher_t *)0)->key) ==
                  sizeof(((surround_encryption_t *)0)->key),
              "key size");
static_assert(sizeof(((sound_cipher_t *)0)->iv) ==
                  sizeof(((surround_encryption_t *)0)->iv),
              "iv size");

static bool s_stream_started; /* START_* done, no STOP yet */
static uint32_t s_streamer_ip;  /* of the current link, network byte order */
/* Web page requests (other tasks): drop the link and stay away, or report
 * changed settings to the Streamer. */
static volatile bool s_suspend;
static volatile bool s_idle = true; /* no link and no stream */
static volatile bool s_config_dirty;
static volatile int s_link_fd = -1;
/* Tuning from the Streamer web page (settings_get_surround_tuning). The trim
 * scales the sender's volume here: the audio plays the product, loudness
 * follows the sender's volume alone (apply_volume). */
static int32_t s_trim_db10;
static int32_t s_delay_us;
/* The right output's own, with two speakers on this board
 * (aac_decoder_get_second); the ones above are then the left output's. */
static int32_t s_second_trim_db10;
static int32_t s_second_delay_us;
static int32_t s_sender_volume_q15 = 32768;
/* Subwoofer crossover (settings_get_lfe_lowpass), used in the subwoofer
 * role only. */
static int32_t s_lowpass_hz = SURROUND_LOWPASS_DEFAULT_HZ;
/* Subwoofer LFE gain for 5.1/7.1 (settings_get_lfe_gain), subwoofer role
 * only. */
static int32_t s_lfe_gain_db = SURROUND_LFE_GAIN_DEFAULT_DB;
/* Output polarity (settings_get_invert), any role; the page shows it on the
 * subwoofer. */
static bool s_invert;
/* The front speakers' high-pass from the Streamer (the subwoofer's
 * crossover while there is one), used in the L, R and mono mix roles. RAM
 * only: the Streamer sends it on every link. */
static int32_t s_highpass_hz;
#if defined(SURROUND_PROTO_MEASURE)
/* REW measuring mode from the Streamer (SET_MEASURE). RAM only: a lost link
 * or a restart ends it. */
static surround_measure_t s_measure;
#endif

static bool measure_active(void) {
#if defined(SURROUND_PROTO_MEASURE)
  return s_measure.active != 0U;
#else
  return false;
#endif
}

static bool lowpass_valid(int32_t hz) {
  return hz == SURROUND_LOWPASS_OFF ||
         (hz >= SURROUND_LOWPASS_MIN_HZ && hz <= SURROUND_LOWPASS_MAX_HZ);
}

/* "120 Hz" or "off", for the log. */
static const char *lowpass_text(uint32_t hz, char *buf, size_t len) {
  if (hz == 0U) return "off";
  snprintf(buf, len, "%" PRIu32 " Hz", hz);
  return buf;
}

static bool send_all(int fd, const uint8_t *data, size_t len) {
  while (len > 0) {
    const int n = send(fd, data, len, 0);
    if (n <= 0) {
      if (n < 0 && errno == EINTR) continue;
      /* A timeout may follow a partial frame. Callers must not append a new
       * frame to that prefix: end this link and let its owner reconnect. */
      shutdown(fd, SHUT_RDWR);
      return false;
    }
    data += n;
    len -= (size_t)n;
  }
  return true;
}

static bool send_msg(int fd, uint8_t type, const void *payload, size_t len) {
  uint8_t buf[3U + SURROUND_MAX_PAYLOAD];
  if (len > SURROUND_MAX_PAYLOAD) return false;
  const size_t body = 1U + len;
  buf[0] = (uint8_t)(body >> 8);
  buf[1] = (uint8_t)body;
  buf[2] = type;
  if (len) memcpy(buf + 3, payload, len);
  return send_all(fd, buf, 2U + body);
}

static bool first_ipv4(const mdns_ip_addr_t *a, uint32_t *ip) {
  for (; a; a = a->next) {
    if (a->addr.type == ESP_IPADDR_TYPE_V4) {
      *ip = a->addr.u_addr.ip4.addr;
      return true;
    }
  }
  return false;
}

static bool find_streamer(struct sockaddr_in *out) {
  memset(out, 0, sizeof(*out));
  out->sin_family = AF_INET;
  const char *host = CONFIG_AIRPLAY_SURROUND_STREAMER_HOST;
  if (host[0]) {
    if (inet_pton(AF_INET, host, &out->sin_addr) != 1) {
      ESP_LOGE(TAG, "Streamer address '%s' is not an IPv4 address", host);
      return false;
    }
    out->sin_port = htons(SURROUND_CONTROL_PORT);
    return true;
  }

  mdns_result_t *results = NULL;
  if (mdns_query_ptr(SURROUND_MDNS_SERVICE, SURROUND_MDNS_PROTO,
                     SPK_MDNS_TIMEOUT_MS, 4, &results) != ESP_OK) {
    return false;
  }
  bool found = false;
  for (mdns_result_t *r = results; r && !found; r = r->next) {
    uint32_t ip = 0;
    bool have_ip = first_ipv4(r->addr, &ip);
    if (!have_ip && r->hostname) {
      /* The A record did not come with the PTP answer: ask for it. */
      esp_ip4_addr_t a = {0};
      if (mdns_query_a(r->hostname, SPK_MDNS_TIMEOUT_MS, &a) == ESP_OK) {
        ip = a.addr;
        have_ip = true;
      }
    }
    if (have_ip && r->port) {
      out->sin_addr.s_addr = ip;
      out->sin_port = htons(r->port);
      found = true;
    }
  }
  mdns_query_results_free(results);
  return found;
}

static void send_hello(int fd) {
  surround_hello_t h = {
      .magic = SURROUND_HELLO_MAGIC,
      .version = SURROUND_PROTO_VERSION,
      .channel = (int8_t)aac_decoder_get_speaker(),
  };
  esp_read_mac(h.mac, ESP_MAC_WIFI_STA);
  char name[65] = {0};
  if (settings_get_device_name(name, sizeof(name)) == ESP_OK) {
    strlcpy(h.name, name, sizeof(h.name));
  }
  firmware_id(h.firmware, sizeof(h.firmware));
  (void)send_msg(fd, SURROUND_MSG_HELLO, &h, sizeof(h));
}

/* The front high-pass this speaker uses now: its role's, 0 for the others. */
static uint32_t front_highpass_hz(void) {
  const int role = aac_decoder_get_speaker();
  return role == AAC_SPEAKER_L || role == AAC_SPEAKER_R || role == AAC_SPEAKER_MIX
             ? (uint32_t)s_highpass_hz
             : 0U;
}

/* Which part of a stereo source this speaker plays, as an AV receiver does
 * it: the front pair plays left and right, the subwoofer the mix of both
 * (its own crossover keeps the bass), centre and surrounds are silent. A
 * "mono mix" speaker plays the mix. A board with both front speakers plays
 * each side on its own output. */
static void apply_stereo_route(void) {
  const int role = aac_decoder_get_speaker(), second = aac_decoder_get_second();
  sound_stereo_route_t route;
  switch (role) {
    case AAC_SPEAKER_L:
      route = SOUND_STEREO_ROUTE_LEFT;
      break;
    case AAC_SPEAKER_R:
      route = SOUND_STEREO_ROUTE_RIGHT;
      break;
    case AAC_SPEAKER_C:
    case AAC_SPEAKER_LS:
    case AAC_SPEAKER_RS:
    case AAC_SPEAKER_LRS:
    case AAC_SPEAKER_RRS:
      route = SOUND_STEREO_ROUTE_MUTE;
      break;
    case AAC_SPEAKER_LFE:
    default:
      route = SOUND_STEREO_ROUTE_MONO;
      break;
  }
  if (role == AAC_SPEAKER_L && second == AAC_SPEAKER_R) route = SOUND_STEREO_ROUTE_STEREO;
  if (role == AAC_SPEAKER_R && second == AAC_SPEAKER_L) route = SOUND_STEREO_ROUTE_SWAPPED;
  /* REW mode: every speaker takes the sum, so choosing the one that plays
   * (an output mute after the FIFO) is heard at once. */
  const bool measure = measure_active();
  if (measure) route = SOUND_STEREO_ROUTE_SUM;
  sound_engine_set_stereo_route(route);
  /* The subwoofer plays a stereo source's mix below its crossover; a
   * 5.1/7.1 LFE plays direct (sound_engine skips the crossover for it).
   * Every other role plays its full range. */
  const uint32_t lowpass =
      role == AAC_SPEAKER_LFE ? (uint32_t)s_lowpass_hz : 0U;
  sound_engine_set_lfe_lowpass_hz(lowpass);
  const uint32_t lfe_gain =
      role == AAC_SPEAKER_LFE && !measure ? (uint32_t)s_lfe_gain_db : 0U;
  sound_engine_set_lfe_gain_db(lfe_gain);
  sound_engine_set_front_highpass_hz(front_highpass_hz());
  static const char *const names[] = {
      "left and right", "left", "right", "mono mix", "silent", "L+R (REW mode)",
      "right on the left output, left on the right"};
  if (role == AAC_SPEAKER_LFE) {
    char hz[16];
    AP_LOGI(TAG, "stereo sources: %s (role %s), crossover %s, LFE gain +%" PRIu32
                 " dB (5.1/7.1)",
            names[route], aac_speaker_name(role),
            lowpass_text(lowpass, hz, sizeof(hz)), lfe_gain);
  } else if (front_highpass_hz() != 0U) {
    AP_LOGI(TAG, "stereo sources: %s (role %s), high-pass %" PRIu32 " Hz",
            names[route], aac_speaker_name(role), front_highpass_hz());
  } else {
    AP_LOGI(TAG, "stereo sources: %s (role %s)", names[route],
            aac_speaker_name(role));
  }
}

/* The outputs drive a woofer and a tweeter: as set, also while the change
 * still waits for the next audio. */
static bool biamp_set(void) {
  audio_eq_outputs_t o;
  audio_eq_get_outputs(&o);
  return o.biamp;
}

static bool two_speakers(void) { return aac_decoder_get_second() != AAC_SPEAKER_NONE; }

/* The amplifier has one channel (TAS5805M in PBTL): no second speaker. */
static bool one_channel_amp(void) {
#if CONFIG_SPK_AMP_TAS5805M
  return amp_tas5805m_pbtl();
#else
  return false;
#endif
}

static void apply_volume(void) {
  const int32_t second = two_speakers() ? s_second_trim_db10 : s_trim_db10;
  const double left = pow(10.0, (double)s_trim_db10 / 200.0);
  const double right = pow(10.0, (double)second / 200.0);
  sound_engine_set_volumes_q15((int32_t)lround(s_sender_volume_q15 * left),
                               (int32_t)lround(s_sender_volume_q15 * right));
  /* Loudness follows the sender's volume, not the trim in it. */
  audio_loudness_set_trims_db10(s_trim_db10, second);
}

/* One speaker or two, with the level and delay of each output. */
static esp_err_t apply_outputs(void) {
  const bool two = two_speakers();
  sound_engine_set_two_speakers(two);
  apply_volume();
  return sound_engine_set_extra_delays_us(s_delay_us, two ? s_second_delay_us : s_delay_us);
}

#if defined(SURROUND_PROTO_MEASURE)
/* REW mode as s_measure says: who plays, which driver, the EQ and the
 * tweeter's polarity; (all off) brings everything back. */
static void apply_measure(const char *why) {
  const surround_measure_t *m = &s_measure;
  const int tweeter = audio_eq_tweeter_output();
  uint32_t mute = 0U;
  if (m->active) {
    if (!m->play) {
      mute = 3U;
    } else if (tweeter >= 0 && m->way == SURROUND_MEASURE_WAY_WOOFER) {
      mute = 1U << tweeter;
    } else if (tweeter >= 0 && m->way == SURROUND_MEASURE_WAY_TWEETER) {
      mute = 3U & ~(1U << tweeter);
    } else if (two_speakers()) { /* the other output's speaker is silent */
      mute = m->way == SURROUND_MEASURE_WAY_RIGHT ? 1U : 2U;
    }
  }
  sound_engine_set_measure(m->active != 0U, mute);
  audio_eq_set_measure(m->active && !m->eq_on,
                       m->active && m->invert_tweeter && tweeter >= 0);
  apply_stereo_route();
  if (!m->active) {
    AP_LOGI(TAG, "REW mode off (%s): roles, EQ, polarity, loudness and LFE gain as before",
            why);
    return;
  }
  static const char *const ways[] = {"whole speaker", "woofer", "tweeter",
                                     "left output", "right output"};
  const bool biamp = tweeter >= 0;
  AP_LOGI(TAG, "REW mode (%s): %s%s, EQ %s%s", why,
          m->play ? "plays " : "silent",
          m->play ? (biamp || two_speakers() ? ways[m->way] : "whole speaker") : "",
          m->eq_on ? "on" : "off",
          m->invert_tweeter && biamp ? ", tweeter inverted" : "");
  if (m->play && !biamp && (m->way == SURROUND_MEASURE_WAY_WOOFER ||
                            m->way == SURROUND_MEASURE_WAY_TWEETER))
    AP_LOGW(TAG, "REW mode: %s asked, but the outputs are not bi-amp", ways[m->way]);
}
#endif

static void send_config(int fd) {
  const surround_config_t c = {
      .channel = (int8_t)aac_decoder_get_speaker(),
      .trim_db10 = (int16_t)s_trim_db10,
      .delay_us = s_delay_us,
#if defined(CONFIG_AIRPLAY_MULTICHANNEL) && CONFIG_AIRPLAY_MULTICHANNEL
      .multichannel = 1,
#endif
      .lowpass_hz = (uint16_t)s_lowpass_hz,
      .lfe_gain_db = (uint8_t)s_lfe_gain_db,
      .invert = s_invert ? 1U : 0U,
      .highpass_hz = (uint16_t)front_highpass_hz(),
  };
  (void)send_msg(fd, SURROUND_MSG_CONFIG, &c, sizeof(c));
#if defined(CONFIG_AIRPLAY_MULTICHANNEL) && CONFIG_AIRPLAY_MULTICHANNEL
  audio_eq_outputs_t eq;
  audio_eq_get_outputs(&eq);
  const surround_outputs_t o = {
      .second = (int8_t)aac_decoder_get_second(),
      .trim_db10 = (int16_t)s_second_trim_db10,
      .delay_us = s_second_delay_us,
      .flags = SURROUND_OUTPUTS_EACH | (eq.biamp ? SURROUND_OUTPUTS_BIAMP : 0U) |
               (eq.silent ? SURROUND_OUTPUTS_SILENT : 0U) |
               (eq.eq_lost ? SURROUND_OUTPUTS_EQ_LOST : 0U) |
               (one_channel_amp() ? SURROUND_OUTPUTS_PBTL : 0U),
  };
  (void)send_msg(fd, SURROUND_MSG_OUTPUTS, &o, sizeof(o));
#endif
}

/* ---- Saving the Streamer's settings ----
 * A flash write stalls both cores for a moment (the I2S output rides it out
 * on its DMA queue, about 80 ms). The link task, next to the I2S side, never
 * waits for one: it notes what changed and this task saves it about 1 s
 * after the last change, so a burst (the Bass window's Save: crossover, LFE
 * gain and polarity together) is one write. A restart saves what is still
 * waiting first (esp_register_shutdown_handler). */
enum {
  SAVE_LOWPASS = 1U << 0,
  SAVE_LFE_GAIN = 1U << 1,
  SAVE_INVERT = 1U << 2,
  SAVE_CHANNEL = 1U << 3,
  SAVE_TUNING = 1U << 4,
  SAVE_SECOND = 1U << 5,
  SAVE_EQ_MOVED = 1U << 6, /* audio_eq_save_moved() */
};
typedef struct {
  uint32_t what; /* SAVE_* still to write */
  int32_t lowpass_hz;
  int32_t lfe_gain_db;
  bool invert;
  int32_t channel;
  int32_t trim_db10;
  int32_t delay_us;
  int32_t second;
  int32_t second_trim_db10;
  int32_t second_delay_us;
} save_t;
static save_t s_save;
static portMUX_TYPE s_save_mux = portMUX_INITIALIZER_UNLOCKED;
static TaskHandle_t s_save_task;

/* Writes what is waiting. The save task, a restart, or the link task when
 * the save task could not be created. */
static void save_now(void) {
  taskENTER_CRITICAL(&s_save_mux);
  const save_t v = s_save;
  s_save.what = 0U;
  taskEXIT_CRITICAL(&s_save_mux);
  if (!v.what) return;
  esp_err_t err = ESP_OK, e;
  if ((v.what & SAVE_LOWPASS) && (e = settings_set_lfe_lowpass(v.lowpass_hz)) != ESP_OK) err = e;
  if ((v.what & SAVE_LFE_GAIN) && (e = settings_set_lfe_gain(v.lfe_gain_db)) != ESP_OK) err = e;
  if ((v.what & SAVE_INVERT) && (e = settings_set_invert(v.invert)) != ESP_OK) err = e;
  if ((v.what & SAVE_CHANNEL) && (e = settings_set_mc_speaker(v.channel)) != ESP_OK) err = e;
  if ((v.what & SAVE_TUNING) &&
      (e = settings_set_surround_tuning(v.trim_db10, v.delay_us)) != ESP_OK)
    err = e;
  if ((v.what & SAVE_SECOND) &&
      (e = settings_set_second_speaker(v.second, v.second_trim_db10,
                                       v.second_delay_us)) != ESP_OK)
    err = e;
  if ((v.what & SAVE_EQ_MOVED) && (e = audio_eq_save_moved()) != ESP_OK) err = e;
  if (err != ESP_OK) {
    ESP_LOGW(TAG, "saving the Streamer's settings (0x%02" PRIx32 "): %s", v.what,
             esp_err_to_name(err));
  } else {
    ESP_LOGI(TAG, "Streamer's settings saved (0x%02" PRIx32 ")", v.what);
  }
}

static void save_task(void *arg) {
  (void)arg;
  for (;;) {
    (void)ulTaskNotifyTake(pdTRUE, portMAX_DELAY);
    /* Until nothing changed for SPK_SAVE_DELAY_MS. */
    while (ulTaskNotifyTake(pdTRUE, pdMS_TO_TICKS(SPK_SAVE_DELAY_MS)) > 0) {
    }
    save_now();
  }
}

/* Link task: the values now (in RAM, already in use) are saved soon. */
static void save_later(uint32_t what) {
  const int32_t channel = aac_decoder_get_speaker();
  const int32_t second = aac_decoder_get_second();
  taskENTER_CRITICAL(&s_save_mux);
  s_save.what |= what;
  s_save.lowpass_hz = s_lowpass_hz;
  s_save.lfe_gain_db = s_lfe_gain_db;
  s_save.invert = s_invert;
  s_save.channel = channel;
  s_save.trim_db10 = s_trim_db10;
  s_save.delay_us = s_delay_us;
  s_save.second = second;
  s_save.second_trim_db10 = s_second_trim_db10;
  s_save.second_delay_us = s_second_delay_us;
  taskEXIT_CRITICAL(&s_save_mux);
  if (s_save_task) {
    xTaskNotifyGive(s_save_task);
  } else {
    save_now();
  }
}

/* The output whose EQ the speaker with this role has now; a role that was not
 * here takes over the EQ of its output. */
static int eq_from(int role, int out, int speaker, int second) {
  return role == speaker ? 0 : role == second ? 1 : out;
}

void spk_link_eq_follow(int speaker, int second) {
  if (second == AAC_SPEAKER_NONE) return; /* one speaker: one EQ on both */
  const int left = aac_decoder_get_speaker(), right = aac_decoder_get_second();
  const int l = eq_from(left, 0, speaker, second);
  const int r = right == AAC_SPEAKER_NONE ? l : eq_from(right, 1, speaker, second);
  if (l == 0 && r == 1) return;
  const esp_err_t err = audio_eq_move_outputs(l, r);
  if (err != ESP_OK) {
    ESP_LOGW(TAG, "the EQ did not follow its speaker: %s", esp_err_to_name(err));
    return;
  }
  save_later(SAVE_EQ_MOVED);
  AP_LOGI(TAG, "EQ: left output takes the %s one's, right output the %s one's",
          l ? "right" : "left", r ? "right" : "left");
}

/* The level and delay of the right output's speaker (SURROUND_SET_RIGHT). */
static void set_right_tuning(const surround_set_config_t *m) {
  if (!two_speakers()) {
    AP_LOGW(TAG, "CMD set_config: no second speaker on the right output");
    return;
  }
  const bool trim = (m->fields & SURROUND_SET_TRIM) != 0U;
  const bool delay = (m->fields & SURROUND_SET_DELAY) != 0U;
  if ((trim && (m->trim_db10 < SURROUND_TRIM_MIN_DB10 || m->trim_db10 > SURROUND_TRIM_MAX_DB10)) ||
      (delay && (m->delay_us < SURROUND_DELAY_MIN_US || m->delay_us > SURROUND_DELAY_MAX_US))) {
    AP_LOGW(TAG, "CMD set_config: right output, level or delay out of range");
    return;
  }
  if (trim) {
    s_second_trim_db10 = m->trim_db10;
    apply_volume();
  }
  if (delay) {
    if (sound_engine_set_extra_delays_us(s_delay_us, m->delay_us) == ESP_OK)
      s_second_delay_us = m->delay_us;
    else
      AP_LOGW(TAG, "CMD set_config: right output's delay not set");
  }
  save_later(SAVE_SECOND);
  AP_LOGI(TAG, "CMD set_config right output: %.1f dB, %" PRId32 " us",
          s_second_trim_db10 / 10.0, s_second_delay_us);
}

static void set_config(int fd, const surround_set_config_t *m) {
  /* The role and the crossover both decide the route and the filter:
   * applied once below, after both are known. */
  bool route = false;
  if (m->fields & SURROUND_SET_LOWPASS) {
    if (lowpass_valid(m->lowpass_hz)) {
      if (m->lowpass_hz != s_lowpass_hz) {
        s_lowpass_hz = m->lowpass_hz;
        save_later(SAVE_LOWPASS);
        route = true;
      }
      char hz[16];
      AP_LOGI(TAG, "CMD set_config crossover %s",
              lowpass_text((uint32_t)s_lowpass_hz, hz, sizeof(hz)));
    } else {
      AP_LOGW(TAG, "CMD set_config: crossover %u Hz out of range",
              (unsigned)m->lowpass_hz);
    }
  }
  if (m->fields & SURROUND_SET_LFE_GAIN) {
    if (m->lfe_gain_db <= SURROUND_LFE_GAIN_MAX_DB) {
      if (m->lfe_gain_db != s_lfe_gain_db) {
        s_lfe_gain_db = m->lfe_gain_db;
        save_later(SAVE_LFE_GAIN);
        route = true;
      }
      AP_LOGI(TAG, "CMD set_config LFE gain +%d dB", (int)s_lfe_gain_db);
    } else {
      AP_LOGW(TAG, "CMD set_config: LFE gain %u dB out of range",
              (unsigned)m->lfe_gain_db);
    }
  }
  if (m->fields & SURROUND_SET_HIGHPASS) {
    if (lowpass_valid(m->highpass_hz)) {
      if (m->highpass_hz != s_highpass_hz) {
        s_highpass_hz = m->highpass_hz;
        route = true;
      }
      char hz[16];
      AP_LOGI(TAG, "CMD set_config front high-pass %s",
              lowpass_text((uint32_t)s_highpass_hz, hz, sizeof(hz)));
    } else {
      AP_LOGW(TAG, "CMD set_config: high-pass %u Hz out of range",
              (unsigned)m->highpass_hz);
    }
  }
  if (m->fields & SURROUND_SET_INVERT) {
    const bool invert = m->invert != 0U;
    if (invert != s_invert) {
      s_invert = invert;
      sound_engine_set_invert(s_invert);
      save_later(SAVE_INVERT);
    }
    AP_LOGI(TAG, "CMD set_config polarity %s", s_invert ? "180" : "0");
  }
  if (m->fields & SURROUND_SET_CHANNEL) {
    if (m->channel >= AAC_SPEAKER_MIX && m->channel < AAC_SPEAKER_COUNT) {
      const bool was_two = two_speakers();
      const int was = aac_decoder_get_speaker(), was_second = aac_decoder_get_second();
      aac_decoder_set_speaker(m->channel);
      spk_link_eq_follow(was, was_second);
      if (was_two) (void)apply_outputs();
      save_later(was_two ? SAVE_CHANNEL | SAVE_SECOND : SAVE_CHANNEL);
      route = true;
      AP_LOGI(TAG, "CMD set_config channel %d (%s)", (int)m->channel,
              aac_speaker_name(m->channel));
    } else {
      AP_LOGW(TAG, "CMD set_config: channel %d out of range", (int)m->channel);
    }
  }
  if (m->fields & SURROUND_SET_RIGHT) {
    set_right_tuning(m);
    if (route) apply_stereo_route();
    send_config(fd);
    return;
  }
  bool tuning = false;
  if (m->fields & SURROUND_SET_TRIM) {
    if (m->trim_db10 >= SURROUND_TRIM_MIN_DB10 &&
        m->trim_db10 <= SURROUND_TRIM_MAX_DB10) {
      s_trim_db10 = m->trim_db10;
      apply_volume();
      tuning = true;
      AP_LOGI(TAG, "CMD set_config trim %.1f dB", s_trim_db10 / 10.0);
    } else {
      AP_LOGW(TAG, "CMD set_config: trim %d/10 dB out of range",
              (int)m->trim_db10);
    }
  }
  if (m->fields & SURROUND_SET_DELAY) {
    if (m->delay_us >= SURROUND_DELAY_MIN_US &&
        m->delay_us <= SURROUND_DELAY_MAX_US &&
        sound_engine_set_extra_delays_us(
            m->delay_us, two_speakers() ? s_second_delay_us : m->delay_us) == ESP_OK) {
      s_delay_us = m->delay_us;
      tuning = true;
      AP_LOGI(TAG, "CMD set_config delay %" PRId32 " us", s_delay_us);
    } else {
      AP_LOGW(TAG, "CMD set_config: delay %" PRId32 " us out of range",
              m->delay_us);
    }
  }
  if (tuning) save_later(SAVE_TUNING);
  if (route) apply_stereo_route();
  send_config(fd);
}

/* Two speakers on this board, one per amplifier output. */
static void set_outputs(int fd, const surround_set_outputs_t *m) {
  const bool range = m->trim_db10 >= SURROUND_TRIM_MIN_DB10 &&
                     m->trim_db10 <= SURROUND_TRIM_MAX_DB10 &&
                     m->second_trim_db10 >= SURROUND_TRIM_MIN_DB10 &&
                     m->second_trim_db10 <= SURROUND_TRIM_MAX_DB10 &&
                     m->delay_us >= SURROUND_DELAY_MIN_US &&
                     m->delay_us <= SURROUND_DELAY_MAX_US &&
                     m->second_delay_us >= SURROUND_DELAY_MIN_US &&
                     m->second_delay_us <= SURROUND_DELAY_MAX_US;
  if (!range || !aac_speaker_pair_valid(m->channel, m->second)) {
    AP_LOGW(TAG, "CMD set_outputs: %d + %d refused%s", (int)m->channel, (int)m->second,
            range ? ", not a pair" : ", level or delay out of range");
  } else if (biamp_set()) {
    AP_LOGW(TAG, "CMD set_outputs refused: the outputs are bi-amp (woofer and tweeter)");
  } else if (one_channel_amp()) {
    AP_LOGW(TAG, "CMD set_outputs refused: the amplifier is in PBTL (one channel)");
  } else {
    const int was = aac_decoder_get_speaker(), was_second = aac_decoder_get_second();
    aac_decoder_set_speakers(m->channel, m->second);
    spk_link_eq_follow(was, was_second);
    s_trim_db10 = m->trim_db10;
    s_delay_us = m->delay_us;
    s_second_trim_db10 = m->second_trim_db10;
    s_second_delay_us = m->second_delay_us;
    if (apply_outputs() != ESP_OK)
      ESP_LOGW(TAG, "no memory for the delay of one output: both play with the same delay");
    apply_stereo_route();
    save_later(SAVE_CHANNEL | SAVE_TUNING | SAVE_SECOND);
    AP_LOGI(TAG, "CMD set_outputs: left %s, %.1f dB, %" PRId32 " us; right %s, %.1f dB, %" PRId32 " us",
            aac_speaker_name(m->channel), s_trim_db10 / 10.0, s_delay_us,
            aac_speaker_name(m->second), s_second_trim_db10 / 10.0, s_second_delay_us);
  }
  send_config(fd);
}

/* Two free UDP ports for the realtime receiver, which binds exactly the
 * ports it is given (as RTSP SETUP does it). */
static bool pick_udp_ports(uint16_t *data_port, uint16_t *control_port) {
  const int a = socket_utils_bind_udp(0, 0, 0, data_port);
  const int b = socket_utils_bind_udp(0, 0, 0, control_port);
  if (a >= 0) close(a);
  if (b >= 0) close(b);
  return a >= 0 && b >= 0 && *data_port && *control_port &&
         *data_port != *control_port;
}

static void send_status(int fd) {
  sound_engine_playback_info_t pi;
  sound_engine_get_playback_info(&pi);
  surround_status_t st = {
      .stream_type = (uint8_t)pi.stream_type,
      .sample_rate = pi.format.sample_rate > 0 ? (uint32_t)pi.format.sample_rate : 0U,
      .bits = (uint8_t)pi.format.bits_per_sample,
      .stream_channels = (uint8_t)pi.format.channels,
      .output_channel = -1,
      .sync_us = pi.sync_us,
      .servo_ppm = (int16_t)pi.servo_ppm,
      .fifo_used_kib = (uint16_t)(pi.fifo_used_kib > 0xffffU ? 0xffffU : pi.fifo_used_kib),
      .fifo_capacity_kib =
          (uint16_t)(pi.fifo_capacity_kib > 0xffffU ? 0xffffU : pi.fifo_capacity_kib),
  };
  strlcpy(st.codec, pi.format.codec, sizeof(st.codec));
  if (pi.active) st.flags |= SURROUND_STATUS_ACTIVE;
  if (pi.playing) st.flags |= SURROUND_STATUS_PLAYING;
  if (pi.sync_valid) st.flags |= SURROUND_STATUS_SYNC;
  /* The SETUP format says 2 channels for 5.1/7.1 too; the decoder knows. */
  int channel = -1, channels = 0;
  if (pi.active && aac_decoder_get_mc_status(&channel, &channels, st.label,
                                             sizeof(st.label))) {
    st.flags |= SURROUND_STATUS_MC;
    st.output_channel = (int8_t)channel;
    if (channels > 0) st.stream_channels = (uint8_t)channels;
  }
  uint32_t rms_ns = 0;
  if (spk_time_status(&rms_ns)) st.flags |= SURROUND_STATUS_TIME;
  const uint8_t amp = amp_control_alerts();
  if (amp & AMP_ALERT_FAULT) st.flags |= SURROUND_STATUS_AMP_FAULT;
  if (amp & AMP_ALERT_WARN) st.flags |= SURROUND_STATUS_AMP_WARN;
  st.tsf_rms_ns10 = (uint16_t)(rms_ns / 10U > 0xffffU ? 0xffffU : rms_ns / 10U);
  /* The driver's last value: no scan, nothing sent */
  int rssi = 0;
  if (esp_wifi_sta_get_rssi(&rssi) == ESP_OK && rssi < 0)
    st.rssi_dbm = (int8_t)(rssi < -127 ? -127 : rssi);
#if defined(SURROUND_PROTO_MEASURE)
  float peak = 0.0f;
  const uint32_t clips = sound_engine_take_measure_clips(&peak);
  if (clips) {
    const float db = 20.0f * log10f(peak);
    st.measure_clips = (uint16_t)(clips > 0xffffU ? 0xffffU : clips);
    st.measure_peak_db10 = (uint16_t)lroundf(db > 0.0f ? db * 10.0f : 0.0f);
    AP_LOGW(TAG, "REW mode: %" PRIu32 " samples clipped, peak +%.1f dBFS: turn the level down",
            clips, (double)db);
  }
#endif
  (void)send_msg(fd, SURROUND_MSG_STATUS, &st, sizeof(st));
}

static void stream_ended(void) {
  if (!s_stream_started) return;
  s_stream_started = false;
  amp_control_session_disconnected();
}

/* One forwarded call: the same sound_engine call RTSP made on the Streamer,
 * plus the amplifier and LED events RTSP would raise around it. */
/* Set by CAL_PLAY when its play ends: the link timeout counts from then,
 * as the Streamer sends nothing meanwhile (protocol 17). */
static bool s_link_rx_now;

static void dispatch(int fd, uint8_t type, const uint8_t *p, size_t len) {
#define PAYLOAD(T, v)                                                    \
  T v;                                                                   \
  if (len != sizeof(v)) {                                                \
    AP_LOGW(TAG, "message 0x%02x: %u bytes, expected %u", type,          \
            (unsigned)len, (unsigned)sizeof(v));                         \
    return;                                                              \
  }                                                                      \
  memcpy(&v, p, sizeof(v))

  /* While a firmware installs, this speaker sits out the stream: only the
   * link itself (PING, TIME) and its settings are handled. */
  if (spk_update_running() && type != SURROUND_MSG_PING &&
      type != SURROUND_MSG_TIME && type != SURROUND_MSG_SET_CONFIG &&
      type != SURROUND_MSG_SET_OUTPUTS)
    return;

  switch (type) {
    case SURROUND_MSG_PING:
      spk_update_confirm(); /* only an accepted speaker gets PING and TIME */
      (void)send_msg(fd, SURROUND_MSG_PONG, NULL, 0);
      break;
    case SURROUND_MSG_TIME: {
      PAYLOAD(surround_time_t, m);
      spk_update_confirm();
      spk_time_handle(&m); /* 8 per second: not logged */
      break;
    }
    case SURROUND_MSG_SET_CONFIG: {
      PAYLOAD(surround_set_config_t, m);
      set_config(fd, &m);
      break;
    }
    case SURROUND_MSG_SET_OUTPUTS: {
      PAYLOAD(surround_set_outputs_t, m);
      set_outputs(fd, &m);
      break;
    }
    case SURROUND_MSG_SET_STREAM_TYPE: {
      PAYLOAD(surround_stream_type_t, m);
      AP_LOGI(TAG, "CMD set_stream_type %u", (unsigned)m.stream_type);
      sound_engine_set_stream_type((sound_stream_t)m.stream_type);
      break;
    }
    case SURROUND_MSG_SET_FORMAT: {
      PAYLOAD(surround_format_t, m);
      sound_format_t f = {
          .sample_rate = m.sample_rate,
          .channels = m.channels,
          .bits_per_sample = m.bits_per_sample,
          .frame_size = m.frame_size,
      };
      m.codec[sizeof(m.codec) - 1] = '\0';
      strlcpy(f.codec, m.codec, sizeof(f.codec));
      AP_LOGI(TAG, "CMD set_format %s %d Hz %d ch %d bit %d frames", f.codec,
              f.sample_rate, f.channels, f.bits_per_sample, f.frame_size);
      sound_engine_set_format(&f);
      break;
    }
    case SURROUND_MSG_SET_ENCRYPTION: {
      PAYLOAD(surround_encryption_t, m);
      sound_cipher_t e = {
          .type = (sound_cipher_kind_t)m.type,
          .key_len = m.key_len <= sizeof(e.key) ? m.key_len : 0U,
      };
      memcpy(e.key, m.key, sizeof(e.key));
      memcpy(e.iv, m.iv, sizeof(e.iv));
      AP_LOGI(TAG, "CMD set_encryption type=%u key_len=%u", (unsigned)m.type,
              (unsigned)e.key_len);
      sound_engine_set_encryption(&e);
      break;
    }
    case SURROUND_MSG_START_BUFFERED: {
      const esp_err_t err = sound_engine_start_buffered(0);
      const surround_start_result_t r = {
          .err = err,
          .port = err == ESP_OK ? sound_engine_get_buffered_port() : 0,
      };
      AP_LOGI(TAG, "CMD start_buffered: %s, audio port %u",
              esp_err_to_name(err), (unsigned)r.port);
      if (err == ESP_OK && !s_stream_started) {
        s_stream_started = true;
        amp_control_session_connected();
      }
      (void)send_msg(fd, SURROUND_MSG_START_RESULT, &r, sizeof(r));
      break;
    }
    case SURROUND_MSG_START_STREAM: {
      surround_start_result_t r = {.err = ESP_FAIL};
      uint16_t data_port = 0, control_port = 0;
      if (pick_udp_ports(&data_port, &control_port)) {
        r.err = sound_engine_start_stream(data_port, control_port, 0);
        if (r.err == ESP_OK) {
          r.rt_data_port = data_port;
          r.rt_control_port = control_port;
        }
      }
      AP_LOGI(TAG, "CMD start_stream realtime: %s, ports %u/%u",
              esp_err_to_name(r.err), (unsigned)r.rt_data_port,
              (unsigned)r.rt_control_port);
      if (r.err == ESP_OK && !s_stream_started) {
        s_stream_started = true;
        amp_control_session_connected();
      }
      (void)send_msg(fd, SURROUND_MSG_START_RESULT, &r, sizeof(r));
      break;
    }
    case SURROUND_MSG_SET_CLIENT_CONTROL: {
      PAYLOAD(surround_client_control_t, m);
      AP_LOGI(TAG, "CMD set_client_control: NACKs to the Streamer port %u",
              (unsigned)m.port);
      sound_engine_set_client_control(s_streamer_ip, m.port);
      break;
    }
    case SURROUND_MSG_REALTIME_FLUSH_TO_RTP: {
      PAYLOAD(surround_realtime_flush_t, m);
      AP_LOGI(TAG, "CMD realtime_flush_to_rtp %" PRIu32, m.rtp);
      sound_engine_realtime_flush_to_rtp(m.rtp);
      break;
    }
    case SURROUND_MSG_REALTIME_FLUSH_WAIT_ANCHOR:
      AP_LOGI(TAG, "CMD realtime_flush_wait_sender_anchor");
      sound_engine_realtime_flush_wait_sender_anchor();
      break;
    case SURROUND_MSG_REALTIME_ANCHOR: {
      PAYLOAD(surround_realtime_anchor_t, m);
      /* Same conversion RTSP on the Streamer makes for SETRATEANCHORTIME,
       * with this speaker's clock. */
      ptp_realtime_snapshot_t ps = {0};
      ptp_clock_get_realtime_snapshot(&ps);
      uint64_t local_ns = 0;
      if (ptp_clock_realtime_snapshot_to_local(&ps, m.clock_id, m.remote_ptp_ns,
                                               &local_ns)) {
        sound_realtime_anchor_result_t res = {0};
        const bool published = sound_engine_set_realtime_anchor_local(
            m.clock_id, ps.gm_change_count, ps.mastership_age_ms,
            m.remote_ptp_ns, local_ns, m.rtp_time, &res);
        AP_LOGI(TAG, "CMD realtime anchor clock=%016" PRIx64 " rtp=%" PRIu32
                     ": %s",
                m.clock_id, m.rtp_time, published ? "published" : "deferred");
      } else {
        AP_LOGI(TAG, "CMD realtime anchor clock=%016" PRIx64 " rtp=%" PRIu32
                     ": no realtime sender time yet (ready=%d gm=%016" PRIx64 ")",
                m.clock_id, m.rtp_time, ps.master_ready, ps.master_clock_id);
      }
      break;
    }
    case SURROUND_MSG_CAL_PLAY: {
      PAYLOAD(surround_cal_play_t, m);
      surround_cal_result_t r = {.seq = m.seq, .err = ESP_ERR_INVALID_STATE};
      int bursts = m.bursts;
      if (bursts < 1) bursts = 1;
      if (bursts > SURROUND_CAL_BURSTS_MAX) bursts = SURROUND_CAL_BURSTS_MAX;
      AP_LOGI(TAG, "CMD cal_play %s, %d dBFS, %d chirps, flags 0x%02x",
              cal_chirp_name(cal_chirp_kind(m.kind)), (int)m.level_db, bursts,
              (unsigned)m.flags);
      /* The link task plays them itself (a few seconds): forwarded calls
       * and TIME wait in the socket meanwhile. Never during a stream. */
      cal_play_spec_t spec = {0};
#if defined(SURROUND_PROTO_ROOMEQ)
      /* Room EQ as REW: a sweep of the length, range and RMS level asked
       * (its peak 3 dB above), or the pink noise of Check levels. */
      const cal_chirp_kind_t ck = cal_chirp_kind(m.kind);
      const float rms = powf(10.0f, (float)m.level_rms_db10 / 200.0f);
      if (ck == CAL_NOISE_PINK) {
        spec.custom = m.level_rms_db10 <= 0;
        spec.gain = rms;
      } else if (cal_chirp_is_sweep(ck) && m.sweep_ms) {
        spec.custom = m.level_rms_db10 <= 0 &&
                      cal_sweep_custom(m.sweep_ms, m.lo_hz, m.hi_hz, &spec.def);
        spec.gain = rms * (float)M_SQRT2;
        if (!spec.custom) {
          AP_LOGW(TAG, "CMD cal_play: sweep %u ms, %u-%u Hz, %.1f dBFS RMS not possible",
                  (unsigned)m.sweep_ms, (unsigned)m.lo_hz, (unsigned)m.hi_hz,
                  m.level_rms_db10 / 10.0);
        }
      }
      if (spec.custom) {
        AP_LOGI(TAG, "CMD cal_play: Room EQ %s, %u ms, %u-%u Hz, %.1f dBFS RMS, %d x",
                cal_chirp_name(ck), (unsigned)m.sweep_ms, (unsigned)m.lo_hz,
                (unsigned)m.hi_hz, m.level_rms_db10 / 10.0, bursts);
      }
#endif
      if (!s_stream_started) {
        int64_t emit_us[SURROUND_CAL_BURSTS_MAX] = {0};
        int n = 0;
        esp_err_t err = sound_engine_play_cal_chirps(m.kind, m.level_db,
                                                       bursts, m.flags,
                                                       spec.custom ? &spec : NULL,
                                                       emit_us, r.way, &n);
        /* The sound leaves the speaker the output latency later. */
        const int64_t out_ns =
            (int64_t)sound_engine_get_output_latency_us() * 1000LL;
        for (int i = 0; err == ESP_OK && i < n; ++i) {
          int64_t tsf = 0;
          if (!spk_time_tsf_at(emit_us[i] * 1000LL + out_ns, &tsf)) {
            err = ESP_ERR_INVALID_STATE; /* no TSF fit yet */
            break;
          }
          r.emit_tsf_ns[i] = tsf;
        }
        r.err = (int16_t)err;
        r.n = err == ESP_OK ? (uint8_t)n : 0U;
      }
      (void)send_msg(fd, SURROUND_MSG_CAL_RESULT, &r, sizeof(r));
      s_link_rx_now = true;
      break;
    }
#if defined(SURROUND_PROTO_MEASURE)
    case SURROUND_MSG_SET_MEASURE: {
      PAYLOAD(surround_measure_t, m);
      if (m.way > SURROUND_MEASURE_WAY_RIGHT) {
        AP_LOGW(TAG, "CMD set_measure: way %u out of range", (unsigned)m.way);
        break;
      }
      if (!m.active) memset(&m, 0, sizeof(m));
      if (memcmp(&m, &s_measure, sizeof(m)) == 0) break;
      s_measure = m;
      apply_measure("Streamer");
      break;
    }
#endif
    case SURROUND_MSG_FW_UPDATE: {
      PAYLOAD(surround_fw_update_t, m);
      AP_LOGI(TAG, "CMD fw_update: %u bytes from the Streamer", (unsigned)m.size);
      if (s_stream_started) {
        /* The update does not wait: this speaker leaves the stream. */
        AP_LOGI(TAG, "stopping the stream for the firmware update");
        sound_engine_set_playing(false);
        sound_engine_stop();
        stream_ended();
      }
      spk_update_start(s_streamer_ip, &m);
      break;
    }
    case SURROUND_MSG_STOP:
      AP_LOGI(TAG, "CMD stop");
      sound_engine_stop();
      stream_ended();
      break;
    case SURROUND_MSG_SET_VOLUME: {
      PAYLOAD(surround_volume_t, m);
      AP_LOGI(TAG, "CMD set_volume_q15 %" PRId32 " (trim %.1f dB)",
              m.volume_q15, s_trim_db10 / 10.0);
      /* The same range sound_engine_set_volume_q15() accepts. */
      s_sender_volume_q15 = m.volume_q15 < 0 ? 0
                            : m.volume_q15 > 32768 ? 32768 : m.volume_q15;
      apply_volume();
      break;
    }
    case SURROUND_MSG_SEEK_FLUSH:
      AP_LOGI(TAG, "CMD seek_flush");
      sound_engine_seek_flush();
      break;
    case SURROUND_MSG_DEFERRED_FLUSH: {
      PAYLOAD(surround_deferred_flush_t, m);
      AP_LOGI(TAG,
              "CMD set_deferred_flush_range from %" PRIu32 "/%" PRIu32
              " until %" PRIu32 "/%" PRIu32 " ts_valid=%u",
              m.from_seq, m.from_ts, m.until_seq, m.until_ts,
              (unsigned)m.timestamps_valid);
      (void)sound_engine_set_deferred_flush_range(
          m.from_seq, m.from_ts, m.until_seq, m.until_ts,
          m.timestamps_valid != 0U);
      break;
    }
    case SURROUND_MSG_IMMEDIATE_FLUSH: {
      PAYLOAD(surround_immediate_flush_t, m);
      AP_LOGI(TAG, "CMD set_immediate_flush until %" PRIu32 "/%" PRIu32,
              m.until_seq, m.until_ts);
      sound_engine_set_immediate_flush(m.until_seq, m.until_ts);
      break;
    }
    case SURROUND_MSG_PAUSE:
      AP_LOGI(TAG, "CMD pause");
      sound_engine_pause();
      rtsp_events_emit(RTSP_EVENT_PAUSED);
      break;
    case SURROUND_MSG_SET_PLAYING: {
      PAYLOAD(surround_playing_t, m);
      AP_LOGI(TAG, "CMD set_playing %u", (unsigned)m.playing);
      sound_engine_set_playing(m.playing != 0U);
      rtsp_events_emit(m.playing ? RTSP_EVENT_PLAYING : RTSP_EVENT_PAUSED);
      break;
    }
    case SURROUND_MSG_SET_ANCHOR: {
      PAYLOAD(surround_anchor_t, m);
      AP_LOGI(TAG, "CMD set_anchor_time clock=%016" PRIx64 " ptp=%" PRIu64
                   " rtp=%" PRIu32,
              m.clock_id, m.network_time_ns, m.rtp_time);
      sound_engine_set_anchor_time(m.clock_id, m.network_time_ns,
                                     m.rtp_time);
      break;
    }
    case SURROUND_MSG_SET_PLAYOUT_LATENCY: {
      PAYLOAD(surround_playout_latency_t, m);
      AP_LOGI(TAG, "CMD set_playout_latency_samples %" PRIu32,
              m.latency_samples);
      sound_engine_set_playout_latency_samples(m.latency_samples);
      break;
    }
#if defined(CONFIG_AIRPLAY_SURROUND_PLAYER_STREAMS) && CONFIG_AIRPLAY_SURROUND_PLAYER_STREAMS
    case SURROUND_MSG_SET_ALAC_CONFIG: {
      PAYLOAD(surround_alac_config_t, m);
      AP_LOGI(TAG, "CMD set_alac_config %u bit, %u ch, pb/mb/kb %u/%u/%u",
              m.config[5], m.config[9], m.config[6], m.config[7], m.config[8]);
      alac_decoder_set_player_config(m.config);
      break;
    }
#endif
    default:
      AP_LOGW(TAG, "unknown message 0x%02x (%u bytes)", type, (unsigned)len);
      break;
  }
#undef PAYLOAD
}

/* Runs one connected link until it drops. */
static void run_link(int fd) {
  uint8_t rx[3U + SURROUND_MAX_PAYLOAD];
  size_t have = 0;
  int64_t last_rx_us = esp_timer_get_time();
  int64_t last_status_us = 0;
  bool quiet_logged = false;
  for (;;) {
    const int r = recv(fd, rx + have, sizeof(rx) - have, 0);
    const int64_t now_us = esp_timer_get_time();
    if (r == 0) {
      ESP_LOGW(TAG, "Streamer closed the link");
      return;
    }
    if (r < 0) {
      if (errno != EAGAIN && errno != EWOULDBLOCK && errno != EINTR) {
        ESP_LOGW(TAG, "link recv errno=%d", errno);
        return;
      }
      /* During a stream a dropout is ridden out on the buffer and the last
       * timeline (SURROUND_LINK_TIMEOUT_STREAM_MS). */
      const uint32_t timeout_ms = s_stream_started ? SURROUND_LINK_TIMEOUT_STREAM_MS
                                                   : SURROUND_LINK_TIMEOUT_MS;
      if (now_us - last_rx_us > (int64_t)timeout_ms * 1000LL) {
        ESP_LOGW(TAG, "no PING from the Streamer for %u ms", (unsigned)timeout_ms);
        return;
      }
      if (s_stream_started && !quiet_logged &&
          now_us - last_rx_us > (int64_t)SURROUND_LINK_TIMEOUT_MS * 1000LL) {
        quiet_logged = true;
        AP_LOGW(TAG, "Streamer silent for %u ms: playing on, waiting up to %u ms",
                (unsigned)SURROUND_LINK_TIMEOUT_MS,
                (unsigned)SURROUND_LINK_TIMEOUT_STREAM_MS);
      }
      continue;
    }
    if (quiet_logged) {
      quiet_logged = false;
      AP_LOGI(TAG, "Streamer back after %u ms without a message",
              (unsigned)((now_us - last_rx_us) / 1000));
    }
    last_rx_us = now_us;
    if (now_us - last_status_us >= (int64_t)SURROUND_STATUS_MS * 1000LL) {
      last_status_us = now_us;
      send_status(fd);
    }
    if (s_config_dirty) {
      s_config_dirty = false;
      apply_stereo_route(); /* the role may have changed */
      send_config(fd);
    }
    have += (size_t)r;
    while (have >= 2U) {
      const size_t body = ((size_t)rx[0] << 8) | rx[1];
      if (body < 1U || body > 1U + SURROUND_MAX_PAYLOAD) {
        ESP_LOGE(TAG, "invalid frame length %u from the Streamer",
                 (unsigned)body);
        return;
      }
      if (have < 2U + body) break;
      dispatch(fd, rx[2], rx + 3, body - 1U);
      if (s_link_rx_now) {
        s_link_rx_now = false;
        last_rx_us = esp_timer_get_time();
      }
      have -= 2U + body;
      memmove(rx, rx + 2U + body, have);
    }
  }
}

static void link_task(void *arg) {
  (void)arg;
  for (;;) {
    if (s_suspend) {
      vTaskDelay(pdMS_TO_TICKS(100));
      continue;
    }
    struct sockaddr_in strm;
    if (!find_streamer(&strm)) {
      AP_LOGI(TAG, "no Streamer found (%s.%s); retrying", SURROUND_MDNS_SERVICE,
              SURROUND_MDNS_PROTO);
      vTaskDelay(pdMS_TO_TICKS(SPK_LINK_RETRY_MS));
      continue;
    }
    char ip[16];
    inet_ntoa_r(strm.sin_addr, ip, sizeof(ip));
    const int fd = socket(AF_INET, SOCK_STREAM, IPPROTO_IP);
    if (fd < 0) {
      ESP_LOGE(TAG, "socket errno=%d", errno);
      vTaskDelay(pdMS_TO_TICKS(SPK_LINK_RETRY_MS));
      continue;
    }
    if (connect(fd, (struct sockaddr *)&strm, sizeof(strm)) != 0) {
      AP_LOGW(TAG, "connect to Streamer %s:%u failed errno=%d", ip,
              (unsigned)ntohs(strm.sin_port), errno);
      close(fd);
      vTaskDelay(pdMS_TO_TICKS(SPK_LINK_RETRY_MS));
      continue;
    }
    const int one = 1;
    (void)setsockopt(fd, IPPROTO_TCP, TCP_NODELAY, &one, sizeof(one));
    const struct timeval tv = {.tv_sec = 0,
                               .tv_usec = SPK_LINK_RX_POLL_MS * 1000};
    (void)setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv));
    const struct timeval tx_tv = {.tv_sec = SPK_LINK_TX_TIMEOUT_MS / 1000,
                                  .tv_usec = (SPK_LINK_TX_TIMEOUT_MS % 1000) * 1000};
    (void)setsockopt(fd, SOL_SOCKET, SO_SNDTIMEO, &tx_tv, sizeof(tx_tv));

    ESP_LOGI(TAG, "connected to Streamer %s:%u", ip,
             (unsigned)ntohs(strm.sin_port));
    s_streamer_ip = strm.sin_addr.s_addr;
    s_idle = false;
    s_link_fd = fd;
    if (s_suspend) shutdown(fd, SHUT_RDWR); /* raced with spk_link_suspend() */
    send_hello(fd);
    send_config(fd);
    rtsp_events_emit(RTSP_EVENT_CLIENT_CONNECTED);
    run_link(fd);
    s_link_fd = -1;
    close(fd);
    spk_time_reset();
#if defined(SURROUND_PROTO_MEASURE)
    if (s_measure.active) {
      memset(&s_measure, 0, sizeof(s_measure));
      apply_measure("link lost");
    }
#endif

    /* Without the Streamer the stream cannot go on: stop it, so the next
     * link starts from a clean receiver like a new AirPlay session. */
    if (s_stream_started) {
      AP_LOGI(TAG, "link lost during a stream: stopping it");
      sound_engine_set_playing(false);
      sound_engine_stop();
      stream_ended();
    }
    s_idle = true;
    rtsp_events_emit(RTSP_EVENT_DISCONNECTED);
    vTaskDelay(pdMS_TO_TICKS(SPK_LINK_RETRY_MS));
  }
}

esp_err_t spk_link_suspend(void) {
  s_suspend = true;
  const int fd = s_link_fd;
  if (fd >= 0) shutdown(fd, SHUT_RDWR); /* run_link returns at once */
  /* The link task stops the stream when the link ends; wait for that. */
  for (int i = 0; !s_idle && i < 300; ++i) vTaskDelay(pdMS_TO_TICKS(10));
  if (s_idle) return ESP_OK;
  ESP_LOGW(TAG, "link task did not settle within 3 s");
  return ESP_ERR_TIMEOUT;
}

bool spk_link_idle(void) { return s_idle; }

void spk_link_resume(void) {
  s_suspend = false;
}

void spk_link_config_changed(void) {
  (void)apply_outputs(); /* a role set there means one speaker again */
  s_config_dirty = true;
}

esp_err_t spk_link_start(void) {
  int32_t trim = 0, delay = 0;
  (void)settings_get_surround_tuning(&trim, &delay);
  if (trim >= SURROUND_TRIM_MIN_DB10 && trim <= SURROUND_TRIM_MAX_DB10)
    s_trim_db10 = trim;
  if (delay >= SURROUND_DELAY_MIN_US && delay <= SURROUND_DELAY_MAX_US)
    s_delay_us = delay;
  int32_t second = AAC_SPEAKER_NONE;
  (void)settings_get_second_speaker(&second, &trim, &delay, AAC_SPEAKER_NONE);
  if (trim >= SURROUND_TRIM_MIN_DB10 && trim <= SURROUND_TRIM_MAX_DB10)
    s_second_trim_db10 = trim;
  if (delay >= SURROUND_DELAY_MIN_US && delay <= SURROUND_DELAY_MAX_US)
    s_second_delay_us = delay;
  if (second != AAC_SPEAKER_NONE) {
    if (biamp_set())
      ESP_LOGW(TAG, "two speakers are set, but the outputs are bi-amp: one speaker");
    else if (one_channel_amp())
      ESP_LOGW(TAG, "two speakers are set, but the amplifier is in PBTL: only the left one plays");
    else
      aac_decoder_set_speakers(aac_decoder_get_speaker(), (int)second);
  }
  int32_t lowpass = SURROUND_LOWPASS_DEFAULT_HZ;
  (void)settings_get_lfe_lowpass(&lowpass, SURROUND_LOWPASS_DEFAULT_HZ);
  if (lowpass_valid(lowpass)) s_lowpass_hz = lowpass;
  int32_t lfe_gain = SURROUND_LFE_GAIN_DEFAULT_DB;
  (void)settings_get_lfe_gain(&lfe_gain, SURROUND_LFE_GAIN_DEFAULT_DB);
  if (lfe_gain >= 0 && lfe_gain <= SURROUND_LFE_GAIN_MAX_DB)
    s_lfe_gain_db = lfe_gain;
  (void)settings_get_invert(&s_invert);
  sound_engine_set_invert(s_invert);
  if (apply_outputs() != ESP_OK)
    ESP_LOGW(TAG, "no memory for the delay of one output: both play with the same delay");
  apply_stereo_route();
  ESP_LOGI(TAG, "Surround tuning: trim %.1f dB, delay %" PRId32 " us",
           s_trim_db10 / 10.0, s_delay_us);
  if (two_speakers())
    ESP_LOGI(TAG, "two speakers: left output %s; right output %s, trim %.1f dB, delay %" PRId32 " us",
             aac_speaker_name(aac_decoder_get_speaker()),
             aac_speaker_name(aac_decoder_get_second()),
             s_second_trim_db10 / 10.0, s_second_delay_us);

  if (xTaskCreatePinnedToCore(save_task, "spk_save", SPK_SAVE_STACK, NULL,
                              SPK_SAVE_PRIORITY, &s_save_task,
                              SPK_SAVE_CORE) != pdPASS) {
    s_save_task = NULL; /* save_later() then writes at once */
    ESP_LOGW(TAG, "settings task not created: settings are saved at once");
  }
  (void)esp_register_shutdown_handler(save_now);

  /* mDNS is only a client here: a speaker is not an AirPlay receiver and is
   * not advertised to AirPlay senders. */
  esp_err_t err = mdns_init();
  if (err != ESP_OK && err != ESP_ERR_INVALID_STATE) {
    ESP_LOGE(TAG, "mdns_init failed: %s", esp_err_to_name(err));
  }
  if (xTaskCreatePinnedToCore(link_task, "spk_link", SPK_LINK_STACK, NULL,
                              SPK_LINK_PRIORITY, NULL,
                              SPK_LINK_CORE) != pdPASS) {
    return ESP_ERR_NO_MEM;
  }
  ESP_LOGI(TAG, "looking for the Streamer");
  return ESP_OK;
}
