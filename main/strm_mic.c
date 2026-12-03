#include "strm_mic.h"

#include "sdkconfig.h"

#if defined(CONFIG_AIRPLAY_SURROUND_CAL_MIC) && CONFIG_AIRPLAY_SURROUND_CAL_MIC

#include <string.h>

#include "driver/i2s_std.h"
#if CONFIG_AIRPLAY_SURROUND_CAL_MIC_PDM
#include "driver/i2s_pdm.h"
#include "soc/soc_caps.h"
#endif
#if CONFIG_AIRPLAY_SURROUND_CAL_MIC_ES8311
#include "driver/i2c_master.h"
#include "es8311_codec.h"
#include "esp_codec_dev_defaults.h"
#endif
#include "esp_attr.h"
#include "esp_heap_caps.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

static const char *TAG = "strm_mic";

#define MIC_DMA_DESC      6U
/* 16-bit samples from the PDM-to-PCM filter or the ES8311's ADC; 24 bits in
 * a 32-bit slot from the INMP441. */
#if CONFIG_AIRPLAY_SURROUND_CAL_MIC_PDM || CONFIG_AIRPLAY_SURROUND_CAL_MIC_ES8311
#define MIC_16BIT 1
#else
#define MIC_16BIT 0
#endif
#if MIC_16BIT
/* 16-bit frames: the driver wants DMA buffers in multiples of 64 bytes. */
#define MIC_DMA_FRAMES    256U  /* 5.3 ms per DMA buffer */
#else
#define MIC_DMA_FRAMES    240U  /* 5 ms per DMA buffer */
#endif
#define MIC_READ_SAMPLES  512U
#define MIC_MAX_STAMPS    2048U /* DMA completions: 10 s */
#define MIC_TASK_STACK    3072U
#define MIC_TASK_PRIORITY 6
/* INMP441: 24 bits in a 32-bit I2S slot. PDM: 16-bit PCM from the I2S
 * PDM-to-PCM filter (the only width it gives). ES8311: its ADC at 16 bits. */
#if MIC_16BIT
typedef int16_t mic_raw_t;
#else
typedef int32_t mic_raw_t;
#endif

static i2s_chan_handle_t s_rx;
static TaskHandle_t s_task;
static volatile bool s_running;
static int16_t *s_samples;  /* PSRAM, STRM_MIC_FULL_SCALE */
static uint32_t s_capacity;
static volatile uint32_t s_count;
/* Written by the receive interrupt: samples received so far and when. */
static uint32_t *s_stamp_count;
static int64_t *s_stamp_us;
static volatile uint32_t s_stamps;
static volatile uint32_t s_dma_samples;
/* DMA buffers the driver dropped because the reader was behind: the
 * recording no longer matches its DMA times. */
static volatile uint32_t s_overflows;
/* Sample time line of the last recording: t_us = a + b * (index + 1). */
static double s_a_us, s_b_us;
static bool s_line_valid;

static bool IRAM_ATTR on_recv(i2s_chan_handle_t handle, i2s_event_data_t *event,
                              void *ctx) {
  (void)handle;
  (void)ctx;
  s_dma_samples += (uint32_t)(event->size / sizeof(mic_raw_t));
  const uint32_t n = s_stamps;
  if (n < MIC_MAX_STAMPS) {
    s_stamp_count[n] = s_dma_samples;
    s_stamp_us[n] = esp_timer_get_time();
    s_stamps = n + 1U;
  }
  return false;
}

static bool IRAM_ATTR on_recv_q_ovf(i2s_chan_handle_t handle,
                                    i2s_event_data_t *event, void *ctx) {
  (void)handle;
  (void)event;
  (void)ctx;
  s_overflows++;
  return false;
}

static void reader_task(void *arg) {
  (void)arg;
  static mic_raw_t chunk[MIC_READ_SAMPLES];
  while (s_running) {
    size_t got = 0;
    /* The timeout is in milliseconds, not ticks. On a timeout the samples
     * read so far are still kept: every sample the DMA counted must be in
     * the recording, or its times no longer match. */
    const esp_err_t err =
        i2s_channel_read(s_rx, chunk, sizeof(chunk), &got, 100);
    if (err != ESP_OK && err != ESP_ERR_TIMEOUT) continue;
    const uint32_t n = (uint32_t)(got / sizeof(mic_raw_t));
    for (uint32_t i = 0; i < n && s_count < s_capacity; ++i) {
#if MIC_16BIT
      s_samples[s_count++] = chunk[i];
#else
      /* INMP441: 24 bits in a 32-bit slot, rounded to signed 16 bits. */
      const int32_t v = ((chunk[i] >> 15) + 1) >> 1;
      s_samples[s_count++] = (int16_t)(v > 32767 ? 32767 : v);
#endif
    }
  }
  s_task = NULL;
  vTaskDelete(NULL);
}

/* A line through the DMA completion times. The interrupt is only ever late,
 * so the line moves down to its lower envelope (as latency_cal.c does). */
static void fit_line(void) {
  s_line_valid = false;
  const uint32_t n = s_stamps;
  if (n < 10U) return;
  double sx = 0, sy = 0, sxx = 0, sxy = 0;
  const double c0 = (double)s_stamp_count[0], t0 = (double)s_stamp_us[0];
  for (uint32_t k = 0; k < n; ++k) {
    const double x = (double)s_stamp_count[k] - c0;
    const double y = (double)s_stamp_us[k] - t0;
    sx += x;
    sy += y;
    sxx += x * x;
    sxy += x * y;
  }
  const double den = (double)n * sxx - sx * sx;
  if (den <= 0.0) return;
  const double b = ((double)n * sxy - sx * sy) / den;
  double a = t0 + (sy - b * sx) / (double)n - b * c0;
  double min_res = 0.0;
  for (uint32_t k = 0; k < n; ++k) {
    const double r = (double)s_stamp_us[k] - (a + b * (double)s_stamp_count[k]);
    if (k == 0 || r < min_res) min_res = r;
  }
  s_a_us = a + min_res;
  s_b_us = b;
  s_line_valid = b > 0.0;
}

#if CONFIG_AIRPLAY_SURROUND_CAL_MIC_ES8311
/* The ES8311 over I2C (esp_codec_dev): set up once, then started for each
 * recording once the I2S clocks run (it takes MCLK from the Streamer) and
 * suspended after it. */
static i2c_master_bus_handle_t s_i2c;
static const audio_codec_if_t *s_codec;

static esp_err_t codec_open(void) {
  if (s_codec) return ESP_OK;
  if (!s_i2c) {
    const i2c_master_bus_config_t bus = {
        .i2c_port = -1,
        .sda_io_num = CONFIG_AIRPLAY_SURROUND_CAL_MIC_ES8311_SDA_GPIO,
        .scl_io_num = CONFIG_AIRPLAY_SURROUND_CAL_MIC_ES8311_SCL_GPIO,
        .clk_source = I2C_CLK_SRC_DEFAULT,
        .glitch_ignore_cnt = 7,
        .flags.enable_internal_pullup = true,
    };
    const esp_err_t err = i2c_new_master_bus(&bus, &s_i2c);
    if (err != ESP_OK) {
      ESP_LOGE(TAG, "ES8311: I2C bus failed: %s", esp_err_to_name(err));
      return err;
    }
  }
  audio_codec_i2c_cfg_t i2c_cfg = {
      .port = 0,
      .addr = ES8311_CODEC_DEFAULT_ADDR,
      .bus_handle = s_i2c,
  };
  const audio_codec_ctrl_if_t *ctrl = audio_codec_new_i2c_ctrl(&i2c_cfg);
  const audio_codec_gpio_if_t *gpio = audio_codec_new_gpio();
  if (!ctrl || !gpio) return ESP_ERR_NO_MEM;
  es8311_codec_cfg_t cfg = {
      .ctrl_if = ctrl,
      .gpio_if = gpio,
      .codec_mode = ESP_CODEC_DEV_WORK_MODE_ADC,
      .pa_pin = -1,          /* the board's speaker amplifier stays off */
      .master_mode = false,  /* the Streamer gives MCLK, SCLK and LRCK */
      .use_mclk = true,
      .digital_mic = false,  /* an analog microphone on MIC1P/N */
      .no_dac_ref = true,    /* nothing of the DAC in the right slot */
  };
  s_codec = es8311_codec_new(&cfg);
  if (!s_codec) {
    ESP_LOGE(TAG, "ES8311 not found at I2C 0x%02x (SDA %d, SCL %d)",
             ES8311_CODEC_DEFAULT_ADDR >> 1, CONFIG_AIRPLAY_SURROUND_CAL_MIC_ES8311_SDA_GPIO,
             CONFIG_AIRPLAY_SURROUND_CAL_MIC_ES8311_SCL_GPIO);
    return ESP_ERR_NOT_FOUND;
  }
  return ESP_OK;
}

/* After the I2S channel runs: the sample format, then the ADC on. */
static esp_err_t codec_start(void) {
  esp_codec_dev_sample_info_t fs = {
      .bits_per_sample = 16,
      .channel = 1,
      .channel_mask = 0,
      .sample_rate = STRM_MIC_RATE_HZ,
      .mclk_multiple = 256,
  };
  if (s_codec->set_fs(s_codec, &fs) != ESP_CODEC_DEV_OK ||
      s_codec->enable(s_codec, true) != ESP_CODEC_DEV_OK) {
    ESP_LOGE(TAG, "ES8311: start failed");
    return ESP_FAIL;
  }
  if (s_codec->set_mic_gain(s_codec, (float)CONFIG_AIRPLAY_SURROUND_CAL_MIC_ES8311_GAIN_DB) !=
      ESP_CODEC_DEV_OK) {
    ESP_LOGW(TAG, "ES8311: microphone gain not set");
  }
  return ESP_OK;
}
#endif

esp_err_t strm_mic_start(uint32_t min_seconds, uint32_t max_seconds) {
  if (s_running || s_task) return ESP_ERR_INVALID_STATE;
  if (min_seconds > max_seconds) min_seconds = max_seconds;
  const uint32_t capacity = max_seconds * STRM_MIC_RATE_HZ;
  const uint32_t least = min_seconds * STRM_MIC_RATE_HZ;
  if (capacity > s_capacity) {
    const uint32_t caps = MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT;
    heap_caps_free(s_samples);
    s_samples = heap_caps_malloc(capacity * sizeof(s_samples[0]), caps);
    s_capacity = s_samples ? capacity : 0U;
    if (!s_samples) {
      /* One block of PSRAM: the longest recording that fits, when it is
       * long enough; what comes after it is not recorded. */
      const size_t block = heap_caps_get_largest_free_block(caps);
      const uint32_t fit =
          block > 16384U ? (uint32_t)((block - 16384U) / sizeof(s_samples[0])) : 0U;
      if (fit >= least) {
        s_samples = heap_caps_malloc(fit * sizeof(s_samples[0]), caps);
        s_capacity = s_samples ? fit : 0U;
      }
      if (!s_samples) {
        ESP_LOGE(TAG, "no PSRAM for %u s of recording: largest block %u KiB of %u KiB free",
                 (unsigned)min_seconds, (unsigned)(block / 1024U),
                 (unsigned)(heap_caps_get_free_size(caps) / 1024U));
        return ESP_ERR_NO_MEM;
      }
      ESP_LOGW(TAG, "recording limited to %.1f s (largest PSRAM block %u KiB)",
               (double)fit / STRM_MIC_RATE_HZ, (unsigned)(block / 1024U));
    }
  }
  if (!s_stamp_count) {
    uint32_t *count = heap_caps_malloc(MIC_MAX_STAMPS * sizeof(uint32_t),
                                       MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT);
    int64_t *us = heap_caps_malloc(MIC_MAX_STAMPS * sizeof(int64_t),
                                   MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT);
    if (!count || !us) {
      heap_caps_free(count);
      heap_caps_free(us);
      return ESP_ERR_NO_MEM;
    }
    s_stamp_count = count;
    s_stamp_us = us;
  }
  s_count = 0;
  s_stamps = 0;
  s_dma_samples = 0;
  s_overflows = 0;
  s_line_valid = false;

#if CONFIG_AIRPLAY_SURROUND_CAL_MIC_ES8311
  {
    const esp_err_t cerr = codec_open();
    if (cerr != ESP_OK) return cerr;
  }
#endif
#if CONFIG_AIRPLAY_SURROUND_CAL_MIC_PDM
  /* PDM RX is on I2S0 only. */
  i2s_chan_config_t chan = I2S_CHANNEL_DEFAULT_CONFIG(I2S_NUM_0, I2S_ROLE_MASTER);
#else
  i2s_chan_config_t chan = I2S_CHANNEL_DEFAULT_CONFIG(I2S_NUM_AUTO, I2S_ROLE_MASTER);
#endif
  chan.dma_desc_num = MIC_DMA_DESC;
  chan.dma_frame_num = MIC_DMA_FRAMES;
  esp_err_t err = i2s_new_channel(&chan, NULL, &s_rx);
  if (err != ESP_OK) return err;
#if CONFIG_AIRPLAY_SURROUND_CAL_MIC_PDM
  i2s_pdm_rx_config_t pdm = {
      .clk_cfg = I2S_PDM_RX_CLK_DEFAULT_CONFIG(STRM_MIC_RATE_HZ),
      .slot_cfg = I2S_PDM_RX_SLOT_PCM_FMT_DEFAULT_CONFIG(I2S_DATA_BIT_WIDTH_16BIT,
                                                          I2S_SLOT_MODE_MONO),
      .gpio_cfg = {
          .clk = CONFIG_AIRPLAY_SURROUND_CAL_MIC_PDM_CLK_GPIO,
          .din = CONFIG_AIRPLAY_SURROUND_CAL_MIC_PDM_DATA_GPIO,
      },
  };
#if SOC_I2S_SUPPORTS_APLL
  /* PDM at 48 kHz needs MCLK 24.576 MHz from a source of at least twice
   * that. On the ESP32-P4 below v3.0 the default source is XTAL (40 MHz,
   * hal/i2s_ll.h); the audio PLL gives the exact clock. */
  pdm.clk_cfg.clk_src = I2S_CLK_SRC_APLL;
#endif
  const i2s_event_callbacks_t cbs = {.on_recv = on_recv,
                                     .on_recv_q_ovf = on_recv_q_ovf};
  err = i2s_channel_init_pdm_rx_mode(s_rx, &pdm);
#elif CONFIG_AIRPLAY_SURROUND_CAL_MIC_ES8311
  /* The ES8311's ADC in I2S (Philips) format, 16 bits, the microphone in
   * the left slot; MCLK 256 x 48 kHz for the codec. */
  i2s_std_config_t std = {
      .clk_cfg = I2S_STD_CLK_DEFAULT_CONFIG(STRM_MIC_RATE_HZ),
      .slot_cfg = I2S_STD_PHILIPS_SLOT_DEFAULT_CONFIG(I2S_DATA_BIT_WIDTH_16BIT,
                                                      I2S_SLOT_MODE_MONO),
      .gpio_cfg = {
          .mclk = CONFIG_AIRPLAY_SURROUND_CAL_MIC_ES8311_MCLK_GPIO,
          .bclk = CONFIG_AIRPLAY_SURROUND_CAL_MIC_ES8311_SCLK_GPIO,
          .ws = CONFIG_AIRPLAY_SURROUND_CAL_MIC_ES8311_LRCK_GPIO,
          .dout = I2S_GPIO_UNUSED,
          .din = CONFIG_AIRPLAY_SURROUND_CAL_MIC_ES8311_ASDOUT_GPIO,
      },
  };
  std.clk_cfg.mclk_multiple = I2S_MCLK_MULTIPLE_256;
  std.slot_cfg.slot_mask = I2S_STD_SLOT_LEFT;
  const i2s_event_callbacks_t cbs = {.on_recv = on_recv,
                                     .on_recv_q_ovf = on_recv_q_ovf};
  err = i2s_channel_init_std_mode(s_rx, &std);
#else
  i2s_std_config_t std = {
      .clk_cfg = I2S_STD_CLK_DEFAULT_CONFIG(STRM_MIC_RATE_HZ),
      .slot_cfg = I2S_STD_PHILIPS_SLOT_DEFAULT_CONFIG(I2S_DATA_BIT_WIDTH_32BIT,
                                                      I2S_SLOT_MODE_MONO),
      .gpio_cfg = {
          .mclk = I2S_GPIO_UNUSED,
          .bclk = CONFIG_AIRPLAY_SURROUND_CAL_MIC_SCK_GPIO,
          .ws = CONFIG_AIRPLAY_SURROUND_CAL_MIC_WS_GPIO,
          .dout = I2S_GPIO_UNUSED,
          .din = CONFIG_AIRPLAY_SURROUND_CAL_MIC_SD_GPIO,
      },
  };
  std.slot_cfg.slot_mask = I2S_STD_SLOT_LEFT; /* L/R pin to GND */
  const i2s_event_callbacks_t cbs = {.on_recv = on_recv,
                                     .on_recv_q_ovf = on_recv_q_ovf};
  err = i2s_channel_init_std_mode(s_rx, &std);
#endif
  if (err == ESP_OK) err = i2s_channel_register_event_callback(s_rx, &cbs, NULL);
  if (err == ESP_OK) err = i2s_channel_enable(s_rx);
#if CONFIG_AIRPLAY_SURROUND_CAL_MIC_ES8311
  if (err == ESP_OK) err = codec_start();
#endif
  if (err != ESP_OK) {
    ESP_LOGE(TAG, "microphone start failed: %s", esp_err_to_name(err));
    i2s_del_channel(s_rx);
    s_rx = NULL;
    return err;
  }
  s_running = true;
  if (xTaskCreatePinnedToCore(reader_task, "strm_mic", MIC_TASK_STACK, NULL,
                              MIC_TASK_PRIORITY, &s_task, 1) != pdPASS) {
    s_running = false;
    i2s_channel_disable(s_rx);
    i2s_del_channel(s_rx);
    s_rx = NULL;
    return ESP_ERR_NO_MEM;
  }
  return ESP_OK;
}

void strm_mic_stop(void) {
  if (!s_rx) return;
  s_running = false;
  /* The channel is deleted only once the reader is gone: deleting it under a
   * read in progress frees the handle the read still uses. A read returns
   * within its 100 ms timeout, so this wait ends. */
  for (uint32_t waited_ms = 0; s_task; waited_ms += 10U) {
    if (waited_ms > 0U && waited_ms % 1000U == 0U) {
      ESP_LOGW(TAG, "reader still running after %u ms", (unsigned)waited_ms);
    }
    vTaskDelay(pdMS_TO_TICKS(10));
  }
#if CONFIG_AIRPLAY_SURROUND_CAL_MIC_ES8311
  if (s_codec) (void)s_codec->enable(s_codec, false);
#endif
  i2s_channel_disable(s_rx);
  i2s_del_channel(s_rx);
  s_rx = NULL;
  fit_line();
  if (s_overflows) {
    ESP_LOGW(TAG, "recording lost %u DMA buffers (reader too slow): no "
                  "usable timing", (unsigned)s_overflows);
    s_line_valid = false;
  }
  if (s_line_valid) {
    ESP_LOGI(TAG, "recorded %u samples, %u DMA stamps, %.3f us/sample",
             (unsigned)s_count, (unsigned)s_stamps, s_b_us);
  } else {
    ESP_LOGW(TAG, "recorded %u samples but no usable timing", (unsigned)s_count);
  }
}

const int16_t *strm_mic_samples(uint32_t *count) {
  if (count) *count = s_count;
  return s_samples;
}

void strm_mic_release(void) {
  if (s_running || s_task) return;
  heap_caps_free(s_samples);
  s_samples = NULL;
  s_capacity = 0U;
  s_count = 0U;
}

bool strm_mic_sample_time_ns(double index, int64_t *local_ns) {
  if (!s_line_valid) return false;
  *local_ns = (int64_t)((s_a_us + s_b_us * (index + 1.0)) * 1000.0);
  return true;
}

bool strm_mic_sample_at(int64_t local_ns, double *index) {
  if (!s_line_valid) return false;
  *index = ((double)local_ns / 1000.0 - s_a_us) / s_b_us - 1.0;
  return true;
}

#else

esp_err_t strm_mic_start(uint32_t min_seconds, uint32_t max_seconds) {
  (void)min_seconds;
  (void)max_seconds;
  return ESP_ERR_NOT_SUPPORTED;
}
void strm_mic_stop(void) {}
void strm_mic_release(void) {}
const int16_t *strm_mic_samples(uint32_t *count) {
  if (count) *count = 0;
  return NULL;
}
bool strm_mic_sample_time_ns(double index, int64_t *local_ns) {
  (void)index;
  (void)local_ns;
  return false;
}
bool strm_mic_sample_at(int64_t local_ns, double *index) {
  (void)local_ns;
  (void)index;
  return false;
}

#endif
