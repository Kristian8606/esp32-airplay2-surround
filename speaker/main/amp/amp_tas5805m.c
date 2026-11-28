/* Amplifier backend: TI TAS5805M over I2C (ROADMAP_TAS5805M.md, phase 2).
 *
 * Written from TI's datasheet SLASEH5D only; tas5805m_regs.h names the
 * section of every register and timing. The ESP stays the only DSP: the
 * TAS only amplifies, with a fixed analog gain (the level "pot"), BTL or
 * PBTL, its protections and its power states.
 *
 * Everything here runs in the amp_ctrl task (amp_backend.h). The audio
 * path only reports the I2S clocks through amp_control. */

#include "amp_backend.h"

#include "sdkconfig.h"

#include <math.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>

#include "driver/gpio.h"
#include "driver/i2c_master.h"
#include "esp_log.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "settings.h"
#include "tas5805m_regs.h"

static const char *TAG = "amp_tas5805m";

#define TAS_PDN_GPIO      ((gpio_num_t)CONFIG_AIRPLAY_AMP_GPIO)
#define TAS_I2C_TIMEOUT_MS 20
#define TAS_ATTEMPTS      3U
#define TAS_ATTEMPT_GAP_MS 300U
#define TAS_POLL_MS       1000U

/* NVS values (settings_get_amp). */
#define TAS_KIND_TAS      0
#define TAS_KIND_GPIO     1

static i2c_master_bus_handle_t s_bus;
static i2c_master_dev_handle_t s_dev;
static uint8_t s_addr;
static bool s_found;       /* answered at start-up */
static bool s_failed;      /* did not answer: PDN low, nothing played */
static bool s_configured;  /* configuration written after the first clocks */
static bool s_clocks;      /* I2S clocks running (last event) */
static bool s_powered;     /* a session needs the amplifier */
static bool s_pbtl;
static uint8_t s_mod;
static uint8_t s_again;
static uint8_t s_dig_vol;
static int s_level_half_db; /* the level in 0.5 dB steps (negative) */
static int32_t s_level_pct;
static uint8_t s_faults[4]; /* 0x70..0x73 as last seen */

/* ---- I2C (7.5.2) ---- */

static esp_err_t tas_write(uint8_t reg, uint8_t value) {
  const uint8_t buf[2] = {reg, value};
  return i2c_master_transmit(s_dev, buf, sizeof(buf), TAS_I2C_TIMEOUT_MS);
}

static esp_err_t tas_read(uint8_t reg, uint8_t *out, size_t len) {
  return i2c_master_transmit_receive(s_dev, &reg, 1, out, len,
                                     TAS_I2C_TIMEOUT_MS);
}

/* 7.5.2.5: to change the book, go to page 0 first, write the book to 0x7F,
 * then select the page. */
static esp_err_t tas_select(uint8_t book, uint8_t page) {
  esp_err_t err = tas_write(TAS_REG_PAGE, 0x00);
  if (err == ESP_OK) err = tas_write(TAS_REG_BOOK, book);
  if (err == ESP_OK) err = tas_write(TAS_REG_PAGE, page);
  return err;
}

static esp_err_t tas_set_state(uint8_t state) {
  /* DIS_DSP stays 0 once the DSP is enabled (7.6.1.3). */
  return tas_write(TAS_REG_DEVICE_CTRL_2, state);
}

static const char *state_name(uint8_t state) {
  switch (state) {
    case TAS_STATE_DEEP_SLEEP: return "Deep sleep";
    case TAS_STATE_SLEEP: return "Sleep";
    case TAS_STATE_HIZ: return "Hi-Z";
    case TAS_STATE_PLAY: return "Play";
    default: return "?";
  }
}

/* ---- the level "pot" (ROADMAP phase 4a) ---- */

/* 100 % = the loudest clean output PVDD allows:
 * 20*log10(PVDD / 29.5 V), rounded down to 0.5 dB. The level is that plus
 * 20*log10(pct / 100), rounded down to 0.5 dB. AGAIN takes the first
 * -15.5 dB (7.6.1.21); the rest is a fixed DIG_VOL_CTL (7.6.1.15). */
static void tas_level_compute(int32_t pvdd_mv, int32_t pct) {
  if (pct < 1) pct = 1;
  if (pct > 100) pct = 100;
  if (pvdd_mv < 1000) pvdd_mv = 1000;
  int max_half = (int)floor(2.0 * 20.0 * log10((double)pvdd_mv /
                                               (double)TAS_FULL_SCALE_MV));
  if (max_half > 0) max_half = 0;
  const double set_db = (double)max_half / 2.0 + 20.0 * log10((double)pct / 100.0);
  int half = (int)floor(set_db * 2.0 + 1e-9);
  if (half > 0) half = 0;
  const unsigned att = (unsigned)(-half);
  if (att <= TAS_AGAIN_MAX_STEPS) {
    s_again = (uint8_t)att;
    s_dig_vol = TAS_DIG_VOL_0DB;
  } else {
    s_again = TAS_AGAIN_MAX_STEPS;
    unsigned dig = TAS_DIG_VOL_0DB + (att - TAS_AGAIN_MAX_STEPS);
    if (dig > TAS_DIG_VOL_MIN) dig = TAS_DIG_VOL_MIN;
    s_dig_vol = (uint8_t)dig;
  }
  s_level_half_db = half;
  s_level_pct = pct;
}

/* ---- start-up: find the TAS (3 attempts) ---- */

static void tas_pdn(bool high) {
  gpio_set_level(TAS_PDN_GPIO, high ? 1 : 0);
}

static bool tas_find(void) {
  for (uint8_t a = TAS_I2C_ADDR_FIRST; a <= TAS_I2C_ADDR_LAST; ++a) {
    if (i2c_master_probe(s_bus, a, TAS_I2C_TIMEOUT_MS) == ESP_OK) {
      s_addr = a;
      return true;
    }
  }
  return false;
}

static esp_err_t tas_bus_init(void) {
  i2c_master_bus_config_t bus = {
      .i2c_port = -1, /* any free port */
      .sda_io_num = (gpio_num_t)CONFIG_SPK_TAS5805M_SDA_GPIO,
      .scl_io_num = (gpio_num_t)CONFIG_SPK_TAS5805M_SCL_GPIO,
      .clk_source = I2C_CLK_SRC_DEFAULT,
      .glitch_ignore_cnt = 7,
      /* External 4.7 kOhm pull-ups are the proper fix (docs/tas5805m.md);
       * the ESP's weak internal ones only with their option. */
#if CONFIG_SPK_TAS5805M_I2C_INTERNAL_PULLUP
      .flags.enable_internal_pullup = true,
#else
      .flags.enable_internal_pullup = false,
#endif
  };
  return i2c_new_master_bus(&bus, &s_bus);
}

static void tas_start(void) {
  int32_t kind = TAS_KIND_TAS, pbtl = 0, pct = 70, mod = 0;
  (void)settings_get_amp(&kind, &pbtl, &pct, &mod);
  s_pbtl = pbtl != 0;
  s_mod = mod == 1 ? TAS_DAMP_MOD_1SPW : TAS_DAMP_MOD_BD;
  tas_level_compute(CONFIG_SPK_TAS5805M_PVDD_MV, pct);

  /* Before the I2C driver takes the pins: both lines must idle high on
   * their pull-ups to 3.3 V. They are read with the ESP's weak internal
   * pull-down on, so a line with no pull-up (floating) reads 0 instead of
   * a random level; a 4.7 kOhm pull-up still reads 1. A 0 means no
   * pull-up, a broken wire, a short, or a TAS without DVDD. */
  {
    const gpio_config_t in = {
        .pin_bit_mask = (1ULL << CONFIG_SPK_TAS5805M_SDA_GPIO) |
                        (1ULL << CONFIG_SPK_TAS5805M_SCL_GPIO),
        .mode = GPIO_MODE_INPUT,
#if CONFIG_SPK_TAS5805M_I2C_INTERNAL_PULLUP
        /* With the internal pull-ups a 0 still shows a line held down. */
        .pull_up_en = GPIO_PULLUP_ENABLE,
        .pull_down_en = GPIO_PULLDOWN_DISABLE,
#else
        .pull_up_en = GPIO_PULLUP_DISABLE,
        .pull_down_en = GPIO_PULLDOWN_ENABLE,
#endif
        .intr_type = GPIO_INTR_DISABLE,
    };
    (void)gpio_config(&in);
    tas_pdn(true);
    vTaskDelay(pdMS_TO_TICKS(TAS_PDN_SETTLE_MS + 5U));
    const int sda = gpio_get_level((gpio_num_t)CONFIG_SPK_TAS5805M_SDA_GPIO);
    const int scl = gpio_get_level((gpio_num_t)CONFIG_SPK_TAS5805M_SCL_GPIO);
    /* The I2C driver gets the pins without the pull-down. */
    gpio_pulldown_dis((gpio_num_t)CONFIG_SPK_TAS5805M_SDA_GPIO);
    gpio_pulldown_dis((gpio_num_t)CONFIG_SPK_TAS5805M_SCL_GPIO);
    if (sda && scl) {
#if CONFIG_SPK_TAS5805M_I2C_INTERNAL_PULLUP
      ESP_LOGI(TAG, "I2C idle: SDA=1 SCL=1 (internal pull-ups, %d Hz)",
               CONFIG_SPK_TAS5805M_I2C_HZ);
#else
      ESP_LOGI(TAG, "I2C idle: SDA=1 SCL=1 (pull-ups present)");
#endif
    } else {
      ESP_LOGE(TAG, "I2C idle: SDA=%d SCL=%d, both must be 1. Check the "
               "pull-ups to 3.3 V, the wiring, DVDD of the TAS and the "
               "common ground", sda, scl);
    }
  }

  esp_err_t err = tas_bus_init();
  if (err != ESP_OK) {
    ESP_LOGE(TAG, "I2C SDA=%d SCL=%d not available: %s",
             CONFIG_SPK_TAS5805M_SDA_GPIO, CONFIG_SPK_TAS5805M_SCL_GPIO,
             esp_err_to_name(err));
  }

  for (unsigned i = 1; err == ESP_OK && i <= TAS_ATTEMPTS && !s_found; ++i) {
    /* PDN low resets every register (7.4.5); high, then at least 5 ms
     * before talking to it (7.5.3.1). */
    tas_pdn(false);
    vTaskDelay(pdMS_TO_TICKS(10));
    tas_pdn(true);
    vTaskDelay(pdMS_TO_TICKS(TAS_PDN_SETTLE_MS + 5U));
    if (tas_find()) {
      s_found = true;
      break;
    }
    ESP_LOGW(TAG, "attempt %u/%u: no TAS5805M at 0x%02X-0x%02X", i,
             TAS_ATTEMPTS, TAS_I2C_ADDR_FIRST, TAS_I2C_ADDR_LAST);
    if (i < TAS_ATTEMPTS) vTaskDelay(pdMS_TO_TICKS(TAS_ATTEMPT_GAP_MS));
  }

  if (s_found) {
    i2c_device_config_t dev = {
        .dev_addr_length = I2C_ADDR_BIT_LEN_7,
        .device_address = s_addr,
        .scl_speed_hz = CONFIG_SPK_TAS5805M_I2C_HZ,
    };
    err = i2c_master_bus_add_device(s_bus, &dev, &s_dev);
    uint8_t id = 0, state = 0;
    if (err == ESP_OK) err = tas_select(0x00, 0x00);
    if (err == ESP_OK) err = tas_read(TAS_REG_DIE_ID, &id, 1);
    if (err == ESP_OK) err = tas_read(TAS_REG_POWER_STATE, &state, 1);
    if (err != ESP_OK) {
      ESP_LOGE(TAG, "TAS5805M at 0x%02X answered but reads failed: %s",
               s_addr, esp_err_to_name(err));
      s_found = false;
    } else {
      ESP_LOGI(TAG, "TAS5805M found at 0x%02X, die id 0x%02X, state %s; "
               "waiting for the I2S clocks", s_addr, id, state_name(state));
    }
  }

  if (!s_found) {
    /* No fallback: PDN stays low, nothing is played to the amplifier. */
    tas_pdn(false);
    s_failed = true;
    ESP_LOGE(TAG, "TAS5805M did not answer after %u attempts "
             "(I2C SDA=%d SCL=%d, PDN=%d). If this speaker has a DAC + "
             "amplifier, choose it on the speaker page.",
             TAS_ATTEMPTS, CONFIG_SPK_TAS5805M_SDA_GPIO,
             CONFIG_SPK_TAS5805M_SCL_GPIO, CONFIG_AIRPLAY_AMP_GPIO);
    return;
  }
  (void)kind;
}

/* ---- configuration, on the first "clocks started" ---- */

static esp_err_t tas_configure(void) {
  /* 7.5.3.1 steps 4-5: I2S stable, then Hi-Z with the DSP enabled, wait at
   * least 5 ms, then the configuration. */
  esp_err_t err = tas_select(0x00, 0x00);
  if (err == ESP_OK) err = tas_set_state(TAS_STATE_HIZ);
  if (err != ESP_OK) return err;
  vTaskDelay(pdMS_TO_TICKS(TAS_DSP_SETTLE_MS + 1U));

  /* 7.6.1.9: Philips I2S, 32-bit words: audio_playout sends 32-bit
   * samples in 32-bit slots, 64 BCLK per frame (Table 7-1). */
  err = tas_write(TAS_REG_SAP_CTRL1, TAS_SAP_I2S_32BIT);
  /* 7.6.1.2: 768 kHz (the reset value), BTL or PBTL, BD or 1SPW. Hybrid
   * needs PVDD from PPC3 and its own sequence (7.4.6.3), not used. The
   * 10 uH + 0.68 uF filter is within Table 8-2 for both at 768 kHz. */
  if (err == ESP_OK)
    err = tas_write(TAS_REG_DEVICE_CTRL_1,
                    TAS_FSW_768K | (s_pbtl ? TAS_DAMP_PBTL : 0U) | s_mod);
  /* 7.6.1.20: 175 kHz loop bandwidth with Fsw = 768 kHz (Table 7-3). */
  if (err == ESP_OK) err = tas_write(TAS_REG_ANA_CTRL, TAS_ANA_BW_175K);
  /* 7.6.1.21 / 7.6.1.15: the level "pot". */
  if (err == ESP_OK) err = tas_write(TAS_REG_AGAIN, s_again);
  if (err == ESP_OK) err = tas_write(TAS_REG_DIG_VOL, s_dig_vol);
  /* 7.6.1.26: EQ and DRC bypassed; the ESP does all the processing. */
  if (err == ESP_OK)
    err = tas_write(TAS_REG_DSP_MISC, TAS_DSP_BYPASS_EQ | TAS_DSP_BYPASS_DRC);
  /* 7.5.3.3.3 / 7.6.1.42: over-temperature shutdown recovers by itself.
   * Clock halt recovers by itself without a setting (7.3.4). */
  if (err == ESP_OK) err = tas_write(TAS_REG_MISC_CONTROL, TAS_OTSD_AUTO_REC_EN);
#if CONFIG_SPK_TAS5805M_FAULT_GPIO >= 0
  /* 7.6.1.24 / 7.6.1.25: ADR/FAULT as the FAULTZ output. */
  if (err == ESP_OK) err = tas_write(TAS_REG_ADR_PIN_CTRL, TAS_ADR_OE);
  if (err == ESP_OK) err = tas_write(TAS_REG_ADR_PIN_CONFIG, TAS_ADR_AS_FAULTZ);
#endif
  /* 7.6.1.43: clear what the boot left (the clocks were absent). */
  if (err == ESP_OK) err = tas_write(TAS_REG_FAULT_CLEAR, TAS_ANALOG_FAULT_CLEAR);
  if (err == ESP_OK)
    err = tas_set_state(s_powered ? TAS_STATE_PLAY : TAS_STATE_SLEEP);
  if (err == ESP_OK) {
    ESP_LOGI(TAG, "configured: I2S 32-bit, %s, %s, 768 kHz/175 kHz, level "
             "%d%% = %.1f dB (AGAIN %u, DIG_VOL 0x%02X) at PVDD %d mV, "
             "EQ/DRC bypassed; %s",
             s_pbtl ? "PBTL" : "BTL", s_mod == TAS_DAMP_MOD_1SPW ? "1SPW" : "BD",
             (int)s_level_pct, (double)s_level_half_db / 2.0, s_again,
             s_dig_vol, CONFIG_SPK_TAS5805M_PVDD_MV,
             s_powered ? "Play" : "Sleep");
  }
  return err;
}

/* ---- faults (7.5.3.3, 7.6.1.36-39) ---- */

static void tas_log_faults(const uint8_t f[4]) {
  ESP_LOGW(TAG, "faults: chan 0x%02X global1 0x%02X global2 0x%02X "
           "otw 0x%02X:%s%s%s%s%s%s%s%s%s",
           f[0], f[1], f[2], f[3],
           (f[0] & (TAS_CHAN_FAULT_DC_L | TAS_CHAN_FAULT_DC_R)) ? " DC" : "",
           (f[0] & (TAS_CHAN_FAULT_OC_L | TAS_CHAN_FAULT_OC_R)) ? " over-current" : "",
           (f[1] & TAS_GLOBAL1_CLK) ? " clock" : "",
           (f[1] & TAS_GLOBAL1_PVDD_OV) ? " PVDD-over" : "",
           (f[1] & TAS_GLOBAL1_PVDD_UV) ? " PVDD-under" : "",
           (f[1] & TAS_GLOBAL1_BQ_WR) ? " BQ-write" : "",
           (f[1] & TAS_GLOBAL1_OTP_CRC) ? " OTP-CRC" : "",
           (f[2] & TAS_GLOBAL2_OTSD) ? " over-temperature" : "",
           (f[3] & TAS_OTW) ? " temperature-warning" : "");
}

static void tas_check_faults(bool clear) {
  uint8_t f[4] = {0};
  if (tas_read(TAS_REG_CHAN_FAULT, f, sizeof(f)) != ESP_OK) {
    ESP_LOGW(TAG, "fault registers not readable");
    return;
  }
  const bool any = (f[0] | f[1] | f[2] | f[3]) != 0U;
  if (f[0] != s_faults[0] || f[1] != s_faults[1] || f[2] != s_faults[2] ||
      f[3] != s_faults[3]) {
    if (any) {
      tas_log_faults(f);
    } else {
      ESP_LOGI(TAG, "no faults");
    }
    for (int i = 0; i < 4; ++i) s_faults[i] = f[i];
  }
  if (clear && any) {
    (void)tas_write(TAS_REG_FAULT_CLEAR, TAS_ANALOG_FAULT_CLEAR);
  }
}

/* ---- backend steps ---- */

static esp_err_t tas_probe(void) {
  /* Boot: PDN low (the TAS off; the board also has a pull-down) until the
   * settings say which amplifier this is. */
  gpio_config_t io = {
      .pin_bit_mask = 1ULL << CONFIG_AIRPLAY_AMP_GPIO,
      .mode = GPIO_MODE_OUTPUT,
      .pull_up_en = GPIO_PULLUP_DISABLE,
      .pull_down_en = GPIO_PULLDOWN_DISABLE,
      .intr_type = GPIO_INTR_DISABLE,
  };
  esp_err_t err = gpio_config(&io);
  if (err != ESP_OK) return err;
  tas_pdn(false);
  return ESP_OK;
}

static void tas_play(void) {
  s_clocks = true;
  if (!s_found) return;
  if (!s_configured) {
    const esp_err_t err = tas_configure();
    if (err != ESP_OK) {
      ESP_LOGE(TAG, "configuration failed: %s (next try at the next clock "
               "start)", esp_err_to_name(err));
      return;
    }
    s_configured = true;
    tas_check_faults(false);
    return;
  }
  /* The clocks came back: the TAS left Hi-Z by itself (7.3.4); the clock
   * fault stays latched until cleared (7.5.3.3.5). */
  tas_check_faults(true);
  if (s_powered) (void)tas_set_state(TAS_STATE_PLAY);
  uint8_t state = 0;
  if (tas_read(TAS_REG_POWER_STATE, &state, 1) == ESP_OK) {
    ESP_LOGI(TAG, "clocks running, state %s", state_name(state));
  }
}

static void tas_idle(void) {
  s_clocks = false;
  /* Nothing to write: with the clocks halted the TAS goes Hi-Z by itself
   * and reports a clock fault (7.3.4). */
  if (s_found) ESP_LOGI(TAG, "clocks stopped");
}

static void tas_power_on(unsigned sessions) {
  s_powered = true;
  if (s_failed) {
    ESP_LOGW(TAG, "Amplifier ON requested, but the TAS5805M did not answer: "
             "silent");
    return;
  }
  if (s_configured && s_clocks) (void)tas_set_state(TAS_STATE_PLAY);
  ESP_LOGI(TAG, "Amplifier ON TAS5805M 0x%02X sessions=%u%s", s_addr,
           sessions, s_configured ? "" : " (Play after the first clocks)");
}

static void tas_power_off(void) {
  s_powered = false;
  if (!s_configured) return;
  /* 7.5.3.2: Hi-Z, at least 6 ms, then Sleep (7.4.5), not PDN low: PDN low
   * clears every register. */
  (void)tas_set_state(TAS_STATE_HIZ);
  vTaskDelay(pdMS_TO_TICKS(TAS_HIZ_BEFORE_STOP_MS + 4U));
  (void)tas_set_state(TAS_STATE_SLEEP);
  ESP_LOGI(TAG, "Amplifier OFF TAS5805M 0x%02X (Sleep)", s_addr);
}

static void tas_poll(void) {
  if (s_configured) tas_check_faults(false);
}

static void tas_describe(char *buf, size_t len) {
  snprintf(buf, len, "TAS5805M PDN=%d SDA=%d SCL=%d", CONFIG_AIRPLAY_AMP_GPIO,
           CONFIG_SPK_TAS5805M_SDA_GPIO, CONFIG_SPK_TAS5805M_SCL_GPIO);
}

bool amp_tas5805m_selected(void) {
  int32_t kind = TAS_KIND_TAS, pbtl = 0, pct = 70, mod = 0;
  (void)settings_get_amp(&kind, &pbtl, &pct, &mod);
  return kind != TAS_KIND_GPIO;
}

const amp_backend_t amp_tas5805m_backend = {
    .probe = tas_probe,
    .start = tas_start,
    .power_on = tas_power_on,
    .play = tas_play,
    .idle = tas_idle,
    .power_off = tas_power_off,
    .poll = tas_poll,
    .poll_ms = TAS_POLL_MS,
    .describe = tas_describe,
};
