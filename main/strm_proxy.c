/* Streamer build: the sound_engine.h API without a decoder or I2S output.
 *
 * RTSP (rtsp_handlers.c, rtsp_server.c, rtsp_conn.c) is built unchanged and
 * calls these functions exactly as on a speaker. Each call keeps the state
 * the Streamer must answer RTSP from by itself (port, idle, sample rate,
 * volume), is logged with a "FWD" prefix and is forwarded with the same
 * arguments to the speakers (strm_speakers.c), which make the same call.
 * The buffered audio stream is accepted by strm_relay.c, the realtime UDP
 * stream by strm_rt_relay.c; both copy it unchanged to every speaker.
 *
 * The web radio (strm_radio.c) makes the same calls. Every call starts with
 * strm_radio_yield(): a call of an AirPlay sender while the radio plays stops
 * the radio first, so AirPlay always takes the speakers. */

#include "sound_engine.h"

#include <inttypes.h>
#include <math.h>
#include <string.h>

#include "airplay_audio_formats.h"
#include "airplay_log.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "strm_local_src.h"
#include "strm_radio.h"
#include "strm_relay.h"
#include "strm_rt_relay.h"
#include "strm_speakers.h"
#include "apple_clock.h"

static const char *TAG = "strm_proxy";

/* The key is copied between these two structs byte for byte. */
static_assert(sizeof(((sound_cipher_t *)0)->key) ==
                  sizeof(((surround_encryption_t *)0)->key),
              "key size");
static_assert(sizeof(((sound_cipher_t *)0)->iv) ==
                  sizeof(((surround_encryption_t *)0)->iv),
              "iv size");

static portMUX_TYPE s_mux = portMUX_INITIALIZER_UNLOCKED;
static struct {
  bool initialized;
  bool started; /* a stream was started and not stopped yet */
  bool session; /* the speakers hold stream state (format or start) */
  bool playing;
  sound_stream_t stream_type;
  sound_format_t format;
  sound_cipher_t encrypt;
  int32_t volume_q15;
  uint16_t buffered_port;
} s = {.volume_q15 = 32768};

static const char *stream_type_name(sound_stream_t t) {
  switch (t) {
    case SOUND_STREAM_BUFFERED: return "buffered";
    case SOUND_STREAM_REALTIME: return "realtime";
    default: return "none";
  }
}

esp_err_t sound_engine_init(void) {
  taskENTER_CRITICAL(&s_mux);
  s.initialized = true;
  taskEXIT_CRITICAL(&s_mux);
  (void)strm_relay_reserve(); /* logged; the first stream tries again */
  ESP_LOGI(TAG, "Streamer proxy ready: no decoder, no I2S; sound_engine "
                "calls are logged as FWD");
  return ESP_OK;
}

bool sound_engine_is_initialized(void) { return s.initialized; }

bool sound_engine_is_idle(void) {
  return !s.started && strm_relay_is_idle() && strm_rt_relay_is_idle();
}

esp_err_t sound_engine_release_for_wifi_scan(void) {
  sound_engine_stop();
  taskENTER_CRITICAL(&s_mux);
  s.initialized = false;
  taskEXIT_CRITICAL(&s_mux);
  return strm_relay_is_idle() && strm_rt_relay_is_idle() ? ESP_OK : ESP_ERR_TIMEOUT;
}

void sound_engine_set_format(const sound_format_t *format) {
  strm_local_src_yield();
  if (!format) return;
  taskENTER_CRITICAL(&s_mux);
  s.format = *format;
  s.session = true;
  taskEXIT_CRITICAL(&s_mux);
  AP_LOGI(TAG, "FWD set_format %s %d Hz %d ch %d bit %d frames",
          format->codec, format->sample_rate, format->channels,
          format->bits_per_sample, format->frame_size);
  surround_format_t m = {
      .sample_rate = format->sample_rate,
      .channels = format->channels,
      .bits_per_sample = format->bits_per_sample,
      .frame_size = format->frame_size,
  };
  strlcpy(m.codec, format->codec, sizeof(m.codec));
  strm_speakers_send(SURROUND_MSG_SET_FORMAT, &m, sizeof(m));
}

uint32_t sound_engine_get_sample_rate(void) {
  const int rate = s.format.sample_rate;
  return rate > 0 ? (uint32_t)rate : SOUND_PIPELINE_RATE_HZ;
}

void sound_engine_set_encryption(const sound_cipher_t *encrypt) {
  strm_local_src_yield();
  sound_cipher_t next = {0};
  if (encrypt) next = *encrypt;
  taskENTER_CRITICAL(&s_mux);
  s.encrypt = next;
  taskEXIT_CRITICAL(&s_mux);
  /* The key itself is never logged. */
  AP_LOGI(TAG, "FWD set_encryption type=%d key_len=%u", (int)next.type,
          (unsigned)next.key_len);
  surround_encryption_t m = {
      .type = (uint8_t)next.type,
      .key_len = (uint8_t)(next.key_len <= sizeof(m.key) ? next.key_len : 0U),
  };
  memcpy(m.key, next.key, sizeof(m.key));
  memcpy(m.iv, next.iv, sizeof(m.iv));
  strm_speakers_send(SURROUND_MSG_SET_ENCRYPTION, &m, sizeof(m));
}

void sound_engine_set_stream_type(sound_stream_t type) {
  strm_local_src_yield();
  taskENTER_CRITICAL(&s_mux);
  s.stream_type = type;
  taskEXIT_CRITICAL(&s_mux);
  AP_LOGI(TAG, "FWD set_stream_type %s (%d)", stream_type_name(type), (int)type);
  const surround_stream_type_t m = {.stream_type = (uint8_t)type};
  strm_speakers_send(SURROUND_MSG_SET_STREAM_TYPE, &m, sizeof(m));
}

esp_err_t sound_engine_start_buffered(uint16_t tcp_port) {
  strm_local_src_yield();
  const sound_format_t f = s.format;
  /* Accept and refuse the same formats as the speaker's receiver. */
  const int codec_type = strcmp(f.codec, "AAC") == 0 ? 4 :
      strcmp(f.codec, "ALAC") == 0 ? 2 : -1;
  if (!airplay_audio_format_resolve(SOUND_STREAM_BUFFERED, 0, codec_type,
                                    f.sample_rate, f.frame_size,
                                    f.bits_per_sample, f.channels)) {
    ESP_LOGE(TAG,
             "Buffered format rejected codec=%s sr=%d ch=%d bits=%d frame=%d",
             f.codec, f.sample_rate, f.channels, f.bits_per_sample,
             f.frame_size);
    return ESP_ERR_NOT_SUPPORTED;
  }
  uint16_t bound = tcp_port;
  esp_err_t err = strm_relay_start(tcp_port, &bound);
  if (err != ESP_OK) return err;
  taskENTER_CRITICAL(&s_mux);
  const bool was_started = s.started;
  s.started = true;
  s.session = true;
  s.buffered_port = bound;
  taskEXIT_CRITICAL(&s_mux);
  if (!was_started) {
    AP_LOGI(TAG, "FWD start_buffered (Streamer listens on port %u)",
            (unsigned)bound);
    strm_speakers_send(SURROUND_MSG_START_BUFFERED, NULL, 0);
  }
  return ESP_OK;
}

esp_err_t sound_engine_start_stream(uint16_t data_port, uint16_t control_port,
                                      uint16_t tcp_port) {
  strm_local_src_yield();
  if (s.stream_type == SOUND_STREAM_BUFFERED) {
    return sound_engine_start_buffered(tcp_port);
  }
  if (s.stream_type == SOUND_STREAM_REALTIME) {
    /* The speaker's realtime receiver takes exactly this format. */
    const sound_format_t f = s.format;
    if (strcmp(f.codec, "ALAC") != 0 || f.sample_rate != 44100 ||
        f.channels != 2 || f.bits_per_sample != 16 || f.frame_size != 352) {
      ESP_LOGE(TAG,
               "Realtime format rejected codec=%s sr=%d ch=%d bits=%d frame=%d",
               f.codec, f.sample_rate, f.channels, f.bits_per_sample,
               f.frame_size);
      return ESP_ERR_NOT_SUPPORTED;
    }
    esp_err_t err = strm_rt_relay_start(data_port, control_port);
    if (err != ESP_OK) return err;
    taskENTER_CRITICAL(&s_mux);
    const bool was_started = s.started;
    s.started = true;
    s.session = true;
    taskEXIT_CRITICAL(&s_mux);
    if (!was_started) {
      AP_LOGI(TAG, "FWD start_stream realtime (Streamer data %u control %u)",
              (unsigned)data_port, (unsigned)control_port);
      strm_speakers_send(SURROUND_MSG_START_STREAM, NULL, 0);
    }
    return ESP_OK;
  }
  return ESP_ERR_NOT_SUPPORTED;
}

void sound_engine_stop(void) {
  strm_local_src_yield();
  strm_relay_stop();
  strm_rt_relay_stop();
  taskENTER_CRITICAL(&s_mux);
  /* Also after a SETUP whose stream never started: the speakers got its
   * format, and a speaker joining later must not wait for a FLUSH of a
   * stream that does not exist. Repeated stops are not forwarded. */
  const bool had_session = s.session;
  s.started = false;
  s.session = false;
  s.playing = false;
  s.buffered_port = 0;
  taskEXIT_CRITICAL(&s_mux);
  strm_relay_set_playing(false);
  if (had_session) {
    AP_LOGI(TAG, "FWD stop");
    strm_speakers_send(SURROUND_MSG_STOP, NULL, 0);
  }
}

uint16_t sound_engine_get_buffered_port(void) { return s.buffered_port; }

/* RTSP calls this inside a critical section (rtsp_conn.c volume_lock), where
 * a speaker only stores an atomic. So does the Streamer: no log, lock or
 * socket here; the speakers task forwards it (strm_speakers_post_volume). */
void sound_engine_set_volume_q15(int32_t volume_q15) {
  if (volume_q15 < 0) volume_q15 = 0;
  if (volume_q15 > 32768) volume_q15 = 32768;
  __atomic_store_n(&s.volume_q15, volume_q15, __ATOMIC_RELEASE);
  strm_speakers_post_volume(volume_q15);
}

int32_t sound_engine_get_volume_q15(void) {
  return __atomic_load_n(&s.volume_q15, __ATOMIC_ACQUIRE);
}

void sound_engine_seek_flush(void) {
  strm_local_src_yield();
  AP_LOGI(TAG, "FWD seek_flush");
  strm_speakers_send(SURROUND_MSG_SEEK_FLUSH, NULL, 0);
}

void sound_engine_realtime_flush_to_rtp(uint32_t flush_rtp) {
  strm_local_src_yield();
  AP_LOGI(TAG, "FWD realtime_flush_to_rtp rtp=%" PRIu32, flush_rtp);
  const surround_realtime_flush_t m = {.rtp = flush_rtp};
  strm_speakers_send(SURROUND_MSG_REALTIME_FLUSH_TO_RTP, &m, sizeof(m));
}

void sound_engine_realtime_flush_wait_sender_anchor(void) {
  strm_local_src_yield();
  AP_LOGI(TAG, "FWD realtime_flush_wait_sender_anchor");
  strm_speakers_send(SURROUND_MSG_REALTIME_FLUSH_WAIT_ANCHOR, NULL, 0);
}

esp_err_t sound_engine_set_deferred_flush_range(uint32_t from_seq,
                                                   uint32_t from_ts,
                                                   uint32_t until_seq,
                                                   uint32_t until_ts,
                                                   bool timestamps_valid) {
  strm_local_src_yield();
  AP_LOGI(TAG,
          "FWD set_deferred_flush_range from %" PRIu32 "/%" PRIu32
          " until %" PRIu32 "/%" PRIu32 " ts_valid=%d",
          from_seq, from_ts, until_seq, until_ts, timestamps_valid ? 1 : 0);
  const surround_deferred_flush_t m = {
      .from_seq = from_seq,
      .from_ts = from_ts,
      .until_seq = until_seq,
      .until_ts = until_ts,
      .timestamps_valid = timestamps_valid ? 1U : 0U,
  };
  strm_speakers_send(SURROUND_MSG_DEFERRED_FLUSH, &m, sizeof(m));
  strm_relay_deferred_flush(from_seq);
  return ESP_OK;
}

void sound_engine_set_immediate_flush(uint32_t until_seq, uint32_t until_ts) {
  strm_local_src_yield();
  AP_LOGI(TAG, "FWD set_immediate_flush until %" PRIu32 "/%" PRIu32, until_seq,
          until_ts);
  const surround_immediate_flush_t m = {.until_seq = until_seq,
                                        .until_ts = until_ts};
  strm_speakers_send(SURROUND_MSG_IMMEDIATE_FLUSH, &m, sizeof(m));
  /* The old track waiting in the Streamer's buffer is not sent at all. */
  strm_relay_flush(until_seq);
}

void sound_engine_pause(void) {
  strm_local_src_yield();
  taskENTER_CRITICAL(&s_mux);
  s.playing = false;
  taskEXIT_CRITICAL(&s_mux);
  strm_relay_set_playing(false);
  AP_LOGI(TAG, "FWD pause");
  strm_speakers_send(SURROUND_MSG_PAUSE, NULL, 0);
}

void sound_engine_set_playing(bool playing) {
  strm_local_src_yield();
  taskENTER_CRITICAL(&s_mux);
  s.playing = playing;
  taskEXIT_CRITICAL(&s_mux);
  strm_relay_set_playing(playing);
  AP_LOGI(TAG, "FWD set_playing %d", playing ? 1 : 0);
  const surround_playing_t m = {.playing = playing ? 1U : 0U};
  strm_speakers_send(SURROUND_MSG_SET_PLAYING, &m, sizeof(m));
}

void sound_engine_set_anchor_time(uint64_t clock_id, uint64_t network_time_ns,
                                    uint32_t rtp_time) {
  strm_local_src_yield();
  apple_clock_line_t ps = {0};
  apple_clock_get(&ps);
  uint64_t local_ns = 0;
  if (apple_clock_to_local(&ps, clock_id, network_time_ns, &local_ns)) {
    const int64_t in_ms =
        ((int64_t)local_ns - (int64_t)esp_timer_get_time() * 1000LL) / 1000000LL;
    AP_LOGI(TAG,
            "FWD set_anchor_time clock=%016" PRIx64 " ptp=%" PRIu64
            " rtp=%" PRIu32 " (Streamer apple_clock ready=%d: anchor %+" PRId64
            " ms from now)",
            clock_id, network_time_ns, rtp_time, ps.ready ? 1 : 0, in_ms);
  } else {
    AP_LOGI(TAG,
            "FWD set_anchor_time clock=%016" PRIx64 " ptp=%" PRIu64
            " rtp=%" PRIu32 " (Streamer apple_clock not ready)",
            clock_id, network_time_ns, rtp_time);
  }
  const surround_anchor_t m = {.clock_id = clock_id,
                               .network_time_ns = network_time_ns,
                               .rtp_time = rtp_time};
  strm_speakers_send(SURROUND_MSG_SET_ANCHOR, &m, sizeof(m));
  strm_relay_set_anchor(clock_id, network_time_ns, rtp_time);
}

bool sound_engine_set_realtime_anchor_local(
    uint64_t clock_id, uint32_t gm_epoch, uint32_t mastership_age_ms,
    uint64_t remote_ptp_ns, uint64_t candidate_local_ns, uint32_t rtp_time,
    sound_realtime_anchor_result_t *result) {
  strm_local_src_yield();
  /* RTSP converted the anchor with the Streamer's clock; each speaker
   * converts the sender time again with its own. */
  AP_LOGI(TAG,
          "FWD set_realtime_anchor_local clock=%016" PRIx64 " epoch=%" PRIu32
          " age=%" PRIu32 " ms ptp=%" PRIu64 " rtp=%" PRIu32,
          clock_id, gm_epoch, mastership_age_ms, remote_ptp_ns, rtp_time);
  const surround_realtime_anchor_t m = {.clock_id = clock_id,
                                        .remote_ptp_ns = remote_ptp_ns,
                                        .rtp_time = rtp_time};
  strm_speakers_send(SURROUND_MSG_REALTIME_ANCHOR, &m, sizeof(m));
  if (result) {
    memset(result, 0, sizeof(*result));
    result->effective_local_ns = candidate_local_ns;
  }
  return true;
}

void sound_engine_set_client_control(uint32_t client_ip,
                                       uint16_t client_control_port) {
  strm_local_src_yield();
  /* The speakers send their NACKs to the Streamer, which passes them on. */
  strm_rt_relay_set_sender_control(client_ip, client_control_port);
  const surround_client_control_t m = {.port = strm_rt_relay_control_port()};
  AP_LOGI(TAG,
          "FWD set_client_control sender %u.%u.%u.%u:%u, speakers -> Streamer "
          "port %u",
          (unsigned)(client_ip & 0xffU), (unsigned)((client_ip >> 8) & 0xffU),
          (unsigned)((client_ip >> 16) & 0xffU),
          (unsigned)((client_ip >> 24) & 0xffU), (unsigned)client_control_port,
          (unsigned)m.port);
  if (m.port) strm_speakers_send(SURROUND_MSG_SET_CLIENT_CONTROL, &m, sizeof(m));
}

void sound_engine_set_playout_latency_samples(uint32_t latency_samples) {
  strm_local_src_yield();
  AP_LOGI(TAG, "FWD set_playout_latency_samples %" PRIu32, latency_samples);
  const surround_playout_latency_t m = {.latency_samples = latency_samples};
  strm_speakers_send(SURROUND_MSG_SET_PLAYOUT_LATENCY, &m, sizeof(m));
}
