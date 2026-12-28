/* Amplifier backend: TI TAS5805M over I2C (docs/tas5805m-amplifier.md).
 *
 * Written from TI's datasheet SLASEH5D only; tas5805m_regs.h names the
 * section of every register and timing. The ESP stays the only DSP: the
 * TAS only amplifies, with a fixed analog gain (the level "pot"), BTL or
 * PBTL, its protections and its power states.
 *
 * Everything that touches the TAS runs in the amp_ctrl task
 * (amp_backend.h). The audio path only reports the I2S clocks through
 * amp_control; the page (amp_tas5805m.h) only queues requests and reads a
 * copy of the state. */

#include "amp_tas5805m.h"

#include "amp_backend.h"
#include "amp_control.h"

#include "sdkconfig.h"

#include <math.h>
#include <stdatomic.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include "driver/gpio.h"
#include "driver/i2c_master.h"
#include "esp_attr.h"
#include "esp_log.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "settings.h"
#include "tas5805m_regs.h"

static const char *TAG = "amp_tas5805m";

#define TAS_PDN_GPIO       ((gpio_num_t)CONFIG_AIRPLAY_AMP_GPIO)
#define TAS_I2C_TIMEOUT_MS 20
#define TAS_ATTEMPTS       3U
#define TAS_ATTEMPT_GAP_MS 300U
#define TAS_POLL_MS        1000U
/* Bad fault reads in a row (one per poll) before the page and the
 * Streamer show the TAS as not answering. */
#define TAS_BAD_READS_ALERT 3U
/* Polls in a row in another state while it should play. */
#define TAS_NOT_PLAYING_ALERT 2U
/* The digital volume ramps to mute (7.6.1.15): with the reset ramp
 * (7.6.1.16, 0.5 dB per sample) 0 dB to mute takes about 5 ms at 44.1 kHz. */
#define TAS_MUTE_RAMP_MS   10U
#define TAS_DIG_VOL_MUTE   0xFFU
/* 7.5.3.1 step 4: "once I2S clocks are stable". The clocks are started by
 * the ESP just before; this long after, the TAS's PLL has locked. */
#define TAS_CLOCK_SETTLE_MS 30U
#define TAS_LEVEL_DEFAULT  70
/* When it does not play and no fault says why: set up again, this many
 * times. The count starts over at a new playback, or after this many polls
 * in Play, so a TAS that keeps losing its supply is not started for ever. */
#define TAS_RECOVERS       3U
#define TAS_RECOVER_POLLS  30U

/* NVS values (settings_get_amp). */
#define TAS_KIND_TAS       0
#define TAS_KIND_GPIO      1

/* Requests from the page or the FAULT interrupt, done by the amp task. */
#define REQ_REFRESH  (1U << 0)
#define REQ_LEVEL    (1U << 1)
#define REQ_RETRY    (1U << 2)
#define REQ_CLEAR    (1U << 3)
#define REQ_CHECK    (1U << 4)
static atomic_uint s_req;

/* ---- state, written by the amp task only ---- */

static i2c_master_bus_handle_t s_bus;
static i2c_master_dev_handle_t s_dev;
static uint8_t s_addr;
static bool s_found;      /* answered */
static bool s_failed;     /* did not answer: PDN low, nothing played */
static bool s_retrying;
static bool s_configured; /* configuration written after the first clocks */
static bool s_clocks;     /* I2S clocks running (last event) */
static bool s_powered;    /* a session needs the amplifier */
static bool s_pbtl;
static uint8_t s_mod;
static uint8_t s_again;
static uint8_t s_dig_vol;
static int s_level_half_db;
static int s_max_half_db;
static int32_t s_level_pct = TAS_LEVEL_DEFAULT;
static int32_t s_pvdd_mv = CONFIG_SPK_TAS5805M_PVDD_MV;
static bool s_pvdd_saved;
static bool s_full; /* full gain: 100 % is AGAIN 0 dB, PVDD not used */
static uint8_t s_state = 0xFF;
static uint8_t s_faults[4];   /* 0x70..0x73, confirmed (see below) */
static uint8_t s_prev_raw[4]; /* the read before, for the confirmation */
static unsigned s_bad_reads;  /* reads failed or rejected in a row */
static bool s_seen[AMP_TAS_COUNT_N];
static uint16_t s_count[AMP_TAS_COUNT_N];
static unsigned s_clk_strikes; /* clock fault while the clocks run */
static bool s_error;
static bool s_warning;
static bool s_cfg_failed;          /* the last configuration was not written */
static unsigned s_not_play_strikes; /* polls not in Play while it should be */
static unsigned s_recovers;         /* set up again by itself (TAS_RECOVERS) */
static unsigned s_play_polls;       /* polls in Play since the last of them */
static bool s_clk_stale; /* the clock fault of a pause, behind another fault */

/* The copy the page reads, and the alerts for STATUS. */
static portMUX_TYPE s_info_mux = portMUX_INITIALIZER_UNLOCKED;
static amp_tas_info_t s_info;
static atomic_uint s_alerts;

/* A silence the fault bits do not explain. Bad reads first: then the
 * state and the faults are old copies. A fault in Hi-Z is not counted
 * twice. */
static amp_tas_problem_t tas_problem(void) {
  if (!s_found) return AMP_TAS_PROBLEM_NONE;
  if (s_bad_reads >= TAS_BAD_READS_ALERT) return AMP_TAS_PROBLEM_I2C;
  if (s_cfg_failed) return AMP_TAS_PROBLEM_CONFIG;
  if (s_not_play_strikes >= TAS_NOT_PLAYING_ALERT && !s_error &&
      (s_faults[0] | s_faults[1] | s_faults[2]) == 0U)
    return AMP_TAS_PROBLEM_NOT_PLAYING;
  return AMP_TAS_PROBLEM_NONE;
}

static void tas_publish(void) {
  const amp_tas_problem_t problem = tas_problem();
  const bool error = s_error || problem != AMP_TAS_PROBLEM_NONE;
  amp_tas_info_t i = {
      .found = s_found,
      .failed = s_failed,
      .retrying = s_retrying,
      .configured = s_configured,
      .clocks = s_clocks,
      .powered = s_powered,
      .addr = s_addr,
      .state = s_state,
      .level_pct = s_level_pct,
      .level_half_db = s_level_half_db,
      .max_half_db = s_max_half_db,
      .again = s_again,
      .dig_vol = s_dig_vol,
      .pvdd_mv = s_pvdd_mv,
      .pvdd_build_mv = CONFIG_SPK_TAS5805M_PVDD_MV,
      .pvdd_saved = s_pvdd_saved,
      .full_gain = s_full,
      .pbtl = s_pbtl,
      .modulation = s_mod == TAS_DAMP_MOD_1SPW ? 1U : 0U,
      .error = error,
      .problem = problem,
      .warning = s_warning,
#if CONFIG_SPK_TAS5805M_FAULT_GPIO >= 0
      .fault_pin = gpio_get_level((gpio_num_t)CONFIG_SPK_TAS5805M_FAULT_GPIO),
#else
      .fault_pin = -1,
#endif
  };
  memcpy(i.faults, s_faults, sizeof(i.faults));
  memcpy(i.count, s_count, sizeof(i.count));
  portENTER_CRITICAL(&s_info_mux);
  s_info = i;
  portEXIT_CRITICAL(&s_info_mux);
  atomic_store(&s_alerts, ((s_failed || error) ? AMP_ALERT_FAULT : 0U) |
                              (s_warning ? AMP_ALERT_WARN : 0U));
}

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
  /* DIS_DSP stays 0 once the DSP is enabled, MUTE 0 (7.6.1.3). */
  return tas_write(TAS_REG_DEVICE_CTRL_2, state);
}

static void tas_read_state(void) {
  uint8_t state = 0xFF;
  if (tas_read(TAS_REG_POWER_STATE, &state, 1) == ESP_OK) s_state = state;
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

/* ---- the level "pot" ---- */

/* The level in 0.5 dB steps (<= 0) for pct of the maximum, and the
 * maximum itself (*max_half, may be NULL). The maximum: in full gain the
 * TAS's 0 dB (29.5 V peak, 7.3.8.1), the supply cutting what is above it;
 * otherwise the loudest clean output PVDD allows, 20*log10(PVDD / 29.5 V)
 * rounded down to 0.5 dB. The level is the maximum plus
 * 20*log10(pct / 100), rounded down to 0.5 dB. */
static int tas_level_half(int32_t pvdd_mv, int32_t pct, bool full, int *max_half) {
  if (pct < 1) pct = 1;
  if (pct > 100) pct = 100;
  if (pvdd_mv < 1000) pvdd_mv = 1000;
  int max = full ? 0 : (int)floor(2.0 * 20.0 * log10((double)pvdd_mv /
                                                     (double)TAS_FULL_SCALE_MV));
  if (max > 0) max = 0;
  if (max_half) *max_half = max;
  const double set_db = (double)max / 2.0 + 20.0 * log10((double)pct / 100.0);
  int half = (int)floor(set_db * 2.0 + 1e-9);
  return half > 0 ? 0 : half;
}

/* AGAIN takes the first -15.5 dB (7.6.1.21); the rest is a fixed
 * DIG_VOL_CTL (7.6.1.15). */
static void tas_level_compute(int32_t pvdd_mv, int32_t pct, bool full) {
  if (pct < 1) pct = 1;
  if (pct > 100) pct = 100;
  int max_half = 0;
  const int half = tas_level_half(pvdd_mv, pct, full, &max_half);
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
  s_max_half_db = max_half;
  s_level_pct = pct;
}

/* The settings, read from NVS by amp_tas5805m_load_settings() (main task)
 * and the page's setters (web server task): the amp task has its stack in
 * PSRAM and must not touch the flash, NVS reads included. */
typedef struct {
  bool pbtl;
  uint8_t mod;
  int32_t pct;
  int32_t pvdd_mv; /* 0 = the build's */
  bool full;       /* full gain */
} tas_cfg_t;
static portMUX_TYPE s_cfg_mux = portMUX_INITIALIZER_UNLOCKED;
static tas_cfg_t s_cfg = {.pct = TAS_LEVEL_DEFAULT};
/* The TAS is used, in PBTL: set once, by amp_tas5805m_load_settings(). */
static bool s_one_channel;

static void tas_load_settings(void) {
  portENTER_CRITICAL(&s_cfg_mux);
  const tas_cfg_t c = s_cfg;
  portEXIT_CRITICAL(&s_cfg_mux);
  s_pbtl = c.pbtl;
  s_mod = c.mod == 1U ? TAS_DAMP_MOD_1SPW : TAS_DAMP_MOD_BD;
  s_pvdd_saved = c.pvdd_mv > 0;
  s_pvdd_mv = s_pvdd_saved ? c.pvdd_mv : CONFIG_SPK_TAS5805M_PVDD_MV;
  s_full = c.full;
  tas_level_compute(s_pvdd_mv, c.pct, c.full);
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

static void tas_count(amp_tas_count_t k, bool now) {
  if (now && !s_seen[k] && s_count[k] < UINT16_MAX) s_count[k]++;
  s_seen[k] = now;
}

/* Reads the fault registers, counts new faults and sets the error and
 * warning. A clock fault alone is normal after the clocks stopped
 * (7.3.4): it counts, and is an error, only when it is still there with
 * the clocks running on two reads in a row. clear_clock: clear it when it
 * is the only fault (the clocks just came back). An over-current or DC
 * fault stays until Clear: it keeps the outputs in Hi-Z on purpose
 * (7.5.3.3.1-2). */
/* A read is believed only when no reserved bit is set (7.6.1.36-39 give
 * them as 0): on a weak or disturbed bus a read can come back as 0xFF.
 * And a fault counts only when two reads in a row show it, so one bad
 * read never shows a fault on the page or the Streamer. */
static void tas_bad_read(const char *why) {
  if (s_bad_reads++ == 0U) ESP_LOGW(TAG, "fault registers: %s", why);
}

/* The supply, over-temperature and clock faults end by themselves
 * (7.5.3.3.3-5, 7.3.4), only their bits stay latched. Once it plays again
 * they are cleared; true when they did not come straight back. */
static bool tas_clear_ended(void) {
  uint8_t now[4] = {0};
  if (tas_write(TAS_REG_FAULT_CLEAR, TAS_ANALOG_FAULT_CLEAR) != ESP_OK ||
      tas_read(TAS_REG_CHAN_FAULT, now, sizeof(now)) != ESP_OK ||
      (now[1] & (TAS_GLOBAL1_CLK | TAS_GLOBAL1_PVDD_OV | TAS_GLOBAL1_PVDD_UV)) != 0U ||
      (now[2] & TAS_GLOBAL2_OTSD) != 0U)
    return false;
  s_prev_raw[1] = s_prev_raw[2] = 0U;
  s_faults[1] = s_faults[2] = 0U;
  s_clk_strikes = 0U;
  ESP_LOGI(TAG, "it plays again; the fault is over");
  return true;
}

static void tas_check_faults(bool clear_clock) {
  uint8_t raw[4] = {0};
  if (tas_read(TAS_REG_CHAN_FAULT, raw, sizeof(raw)) != ESP_OK) {
    tas_bad_read("not readable (I2C), kept as they were");
    return;
  }
  if ((raw[0] & (uint8_t)~TAS_CHAN_FAULT_VALID) != 0U ||
      (raw[1] & (uint8_t)~TAS_GLOBAL1_VALID) != 0U ||
      (raw[2] & (uint8_t)~TAS_GLOBAL2_VALID) != 0U ||
      (raw[3] & (uint8_t)~TAS_OTW_VALID) != 0U) {
    tas_bad_read("an impossible read (reserved bits set), ignored");
    return;
  }
  if (s_bad_reads > 0U) {
    ESP_LOGI(TAG, "fault registers readable again after %u bad reads", s_bad_reads);
    s_bad_reads = 0U;
  }
  uint8_t f[4];
  for (int i = 0; i < 4; ++i) {
    f[i] = raw[i] & s_prev_raw[i];
    s_prev_raw[i] = raw[i];
  }
  if (s_clk_stale) f[1] &= (uint8_t)~TAS_GLOBAL1_CLK;
  const bool clk = (f[1] & TAS_GLOBAL1_CLK) != 0U;
  s_clk_strikes = (clk && s_clocks) ? s_clk_strikes + 1U : 0U;
  tas_count(AMP_TAS_COUNT_DC,
            (f[0] & (TAS_CHAN_FAULT_DC_L | TAS_CHAN_FAULT_DC_R)) != 0U);
  tas_count(AMP_TAS_COUNT_OC,
            (f[0] & (TAS_CHAN_FAULT_OC_L | TAS_CHAN_FAULT_OC_R)) != 0U);
  tas_count(AMP_TAS_COUNT_CLOCK, s_clk_strikes >= 2U);
  tas_count(AMP_TAS_COUNT_PVDD_OV, (f[1] & TAS_GLOBAL1_PVDD_OV) != 0U);
  tas_count(AMP_TAS_COUNT_PVDD_UV, (f[1] & TAS_GLOBAL1_PVDD_UV) != 0U);
  tas_count(AMP_TAS_COUNT_OTSD, (f[2] & TAS_GLOBAL2_OTSD) != 0U);
  tas_count(AMP_TAS_COUNT_OTW, (f[3] & TAS_OTW) != 0U);

  if (memcmp(f, s_faults, sizeof(f)) != 0) {
    if ((f[0] | f[1] | f[2] | f[3]) != 0U) {
      tas_log_faults(f);
    } else {
      ESP_LOGI(TAG, "no faults");
    }
    memcpy(s_faults, f, sizeof(f));
  }
  /* The clock fault the halt left is cleared from this read alone (it is
   * expected, not a fault to confirm). */
  const bool raw_clk = (raw[1] & TAS_GLOBAL1_CLK) != 0U;
  const bool others = raw[0] != 0U || (raw[1] & (uint8_t)~TAS_GLOBAL1_CLK) != 0U ||
                      raw[2] != 0U;
  if (!raw_clk) s_clk_stale = false;
  if (clear_clock && raw_clk && others) s_clk_stale = true;
  if (clear_clock && raw_clk && !others) {
    s_prev_raw[1] &= (uint8_t)~TAS_GLOBAL1_CLK;
    (void)tas_write(TAS_REG_FAULT_CLEAR, TAS_ANALOG_FAULT_CLEAR);
    s_faults[1] &= (uint8_t)~TAS_GLOBAL1_CLK;
    s_clk_strikes = 0U;
  }
  bool ends = (f[1] & (TAS_GLOBAL1_PVDD_OV | TAS_GLOBAL1_PVDD_UV)) != 0U ||
              (f[2] & TAS_GLOBAL2_OTSD) != 0U || s_clk_strikes >= 2U;
  if (ends && raw[0] == 0U && s_state == TAS_STATE_PLAY && tas_clear_ended())
    ends = false;
  s_error = (f[0] & 0x0FU) != 0U || ends;
  s_warning = (f[3] & TAS_OTW) != 0U;
}

/* ---- finding the TAS (3 attempts) ---- */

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
      /* External 4.7 kOhm pull-ups are the proper fix (docs/tas5805m-amplifier.md);
       * the ESP's weak internal ones only with their option. */
#if CONFIG_SPK_TAS5805M_I2C_INTERNAL_PULLUP
      .flags.enable_internal_pullup = true,
#else
      .flags.enable_internal_pullup = false,
#endif
  };
  return i2c_new_master_bus(&bus, &s_bus);
}

/* Before the I2C driver takes the pins: both lines must idle high on their
 * pull-ups to 3.3 V. Without the internal pull-ups they are read with the
 * ESP's weak pull-down on, so a floating line reads 0 instead of a random
 * level; a 4.7 kOhm pull-up still reads 1. A 0 means no pull-up, a broken
 * wire, a short, or a TAS without DVDD. */
static void tas_check_lines(void) {
  const gpio_config_t in = {
      .pin_bit_mask = (1ULL << CONFIG_SPK_TAS5805M_SDA_GPIO) |
                      (1ULL << CONFIG_SPK_TAS5805M_SCL_GPIO),
      .mode = GPIO_MODE_INPUT,
#if CONFIG_SPK_TAS5805M_I2C_INTERNAL_PULLUP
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

static esp_err_t tas_configure(void);

/* The attempts: PDN low resets every register (7.4.5); high, then at least
 * 5 ms before talking to it (7.5.3.1). */
static void tas_detect(void) {
  esp_err_t err = ESP_OK;
  if (!s_bus) {
    err = tas_bus_init();
    if (err != ESP_OK) {
      ESP_LOGE(TAG, "I2C SDA=%d SCL=%d not available: %s",
               CONFIG_SPK_TAS5805M_SDA_GPIO, CONFIG_SPK_TAS5805M_SCL_GPIO,
               esp_err_to_name(err));
    }
  }
  bool found = false;
  for (unsigned i = 1; err == ESP_OK && i <= TAS_ATTEMPTS; ++i) {
    tas_pdn(false);
    vTaskDelay(pdMS_TO_TICKS(10));
    tas_pdn(true);
    vTaskDelay(pdMS_TO_TICKS(TAS_PDN_SETTLE_MS + 5U));
    if (tas_find()) {
      found = true;
      break;
    }
    ESP_LOGW(TAG, "attempt %u/%u: no TAS5805M at 0x%02X-0x%02X", i,
             TAS_ATTEMPTS, TAS_I2C_ADDR_FIRST, TAS_I2C_ADDR_LAST);
    if (i < TAS_ATTEMPTS) vTaskDelay(pdMS_TO_TICKS(TAS_ATTEMPT_GAP_MS));
  }

  if (found) {
    if (!s_dev) {
      i2c_device_config_t dev = {
          .dev_addr_length = I2C_ADDR_BIT_LEN_7,
          .device_address = s_addr,
          .scl_speed_hz = CONFIG_SPK_TAS5805M_I2C_HZ,
      };
      err = i2c_master_bus_add_device(s_bus, &dev, &s_dev);
    }
    uint8_t id = 0;
    if (err == ESP_OK) err = tas_select(0x00, 0x00);
    if (err == ESP_OK) err = tas_read(TAS_REG_DIE_ID, &id, 1);
    if (err == ESP_OK) tas_read_state();
    if (err != ESP_OK) {
      ESP_LOGE(TAG, "TAS5805M at 0x%02X answered but reads failed: %s",
               s_addr, esp_err_to_name(err));
      found = false;
    } else {
      ESP_LOGI(TAG, "TAS5805M found at 0x%02X, die id 0x%02X, state %s; "
               "waiting for the I2S clocks", s_addr, id, state_name(s_state));
    }
  }

  if (!found && err == ESP_OK) {
    /* For the diagnosis: does anything answer anywhere on the bus? */
    char seen[96] = "";
    size_t at = 0;
    for (uint8_t a = 0x08; a < 0x78 && at + 6 < sizeof(seen); ++a) {
      if (i2c_master_probe(s_bus, a, TAS_I2C_TIMEOUT_MS) == ESP_OK)
        at += (size_t)snprintf(seen + at, sizeof(seen) - at, " 0x%02X", a);
    }
    ESP_LOGW(TAG, "I2C scan 0x08-0x77:%s", at ? seen : " nothing answers");
  }

  s_found = found;
  s_failed = !found;
  s_configured = false;
  s_cfg_failed = false;
  s_bad_reads = 0U;
  s_not_play_strikes = 0U;
  if (!found) {
    /* No fallback: PDN stays low, nothing is played to the amplifier. */
    tas_pdn(false);
    s_state = 0xFF;
    ESP_LOGE(TAG, "TAS5805M did not answer after %u attempts "
             "(I2C SDA=%d SCL=%d, PDN=%d). If this speaker has a DAC + "
             "amplifier, choose it on the speaker page.",
             TAS_ATTEMPTS, CONFIG_SPK_TAS5805M_SDA_GPIO,
             CONFIG_SPK_TAS5805M_SCL_GPIO, CONFIG_AIRPLAY_AMP_GPIO);
  } else if (s_clocks) {
    /* Found again by "Try again" while the clocks run: configure now. */
    if (tas_configure() == ESP_OK) {
      s_configured = true;
      tas_check_faults(false);
    } else {
      s_cfg_failed = true;
    }
  }
  tas_publish();
}

#if CONFIG_SPK_TAS5805M_FAULT_GPIO >= 0
static void IRAM_ATTR tas_fault_isr(void *arg) {
  (void)arg;
  atomic_fetch_or(&s_req, REQ_CHECK);
  amp_control_request_from_isr();
}

/* ADR/FAULT pulls low on a fault once it is the FAULTZ output (7.6.1.25);
 * the board has its pull-up (it is also the address resistor, 7.5.2). */
static void tas_fault_pin_init(void) {
  const gpio_config_t io = {
      .pin_bit_mask = 1ULL << CONFIG_SPK_TAS5805M_FAULT_GPIO,
      .mode = GPIO_MODE_INPUT,
      .pull_up_en = GPIO_PULLUP_DISABLE,
      .pull_down_en = GPIO_PULLDOWN_DISABLE,
      .intr_type = GPIO_INTR_NEGEDGE,
  };
  esp_err_t err = gpio_config(&io);
  if (err == ESP_OK) {
    err = gpio_install_isr_service(0);
    if (err == ESP_ERR_INVALID_STATE) err = ESP_OK; /* already installed */
  }
  if (err == ESP_OK)
    err = gpio_isr_handler_add((gpio_num_t)CONFIG_SPK_TAS5805M_FAULT_GPIO,
                               tas_fault_isr, NULL);
  if (err != ESP_OK) {
    ESP_LOGW(TAG, "FAULT GPIO %d not watched (%s); faults are still polled",
             CONFIG_SPK_TAS5805M_FAULT_GPIO, esp_err_to_name(err));
  }
}
#endif

static void tas_start(void) {
  tas_load_settings();
  tas_check_lines();
#if CONFIG_SPK_TAS5805M_FAULT_GPIO >= 0
  tas_fault_pin_init();
#endif
  tas_detect();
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
  /* 7.6.1.43: clear what the boot or a pause left (the clocks were absent),
   * but not an over-current or DC fault: that one waits for Clear. */
  if (err == ESP_OK && (s_faults[0] | s_prev_raw[0]) == 0U)
    err = tas_write(TAS_REG_FAULT_CLEAR, TAS_ANALOG_FAULT_CLEAR);
  if (err == ESP_OK)
    err = tas_set_state(s_powered ? TAS_STATE_PLAY : TAS_STATE_SLEEP);
  if (err == ESP_OK) {
    tas_read_state();
    ESP_LOGI(TAG, "configured: I2S 32-bit, %s, %s, 768 kHz/175 kHz, level "
             "%d%% = %.1f dB (AGAIN %u, DIG_VOL 0x%02X), %s%d mV%s, "
             "EQ/DRC bypassed; %s",
             s_pbtl ? "PBTL" : "BTL", s_mod == TAS_DAMP_MOD_1SPW ? "1SPW" : "BD",
             (int)s_level_pct, (double)s_level_half_db / 2.0, s_again,
             s_dig_vol, s_full ? "full gain (PVDD " : "at PVDD ",
             (int)s_pvdd_mv, s_full ? " not used)" : "", state_name(s_state));
  }
  return err;
}

/* The only way to Play. The settings are written every time: a TAS that lost
 * DVDD or PDN for a moment is back at its reset values (BTL, 0 dB), and Play
 * with those would short a board wired for PBTL. */
static esp_err_t tas_set_up(void) {
  const esp_err_t err = tas_configure();
  s_configured = err == ESP_OK; /* else tas_poll() tries again */
  s_cfg_failed = err != ESP_OK;
  if (err != ESP_OK)
    ESP_LOGE(TAG, "configuration failed: %s", esp_err_to_name(err));
  tas_read_state();
  return err;
}

/* ---- requests from the page ---- */

/* The new level: under a soft mute when it plays, so the step is not heard
 * as a click. The mute is the digital volume, not the state register: no
 * Play is written here, so a TAS that was just reset stays in Deep sleep
 * until tas_poll() sets it up. */
static void tas_apply_level(void) {
  const uint8_t old_again = s_again, old_dig = s_dig_vol;
  tas_load_settings();
  if (!s_configured) return; /* written by tas_configure() */
  if (s_again == old_again && s_dig_vol == old_dig) return;
  const bool playing = s_powered && s_clocks && s_state == TAS_STATE_PLAY;
  esp_err_t err = ESP_OK;
  if (playing) {
    (void)tas_write(TAS_REG_DIG_VOL, TAS_DIG_VOL_MUTE);
    vTaskDelay(pdMS_TO_TICKS(TAS_MUTE_RAMP_MS));
  }
  for (int i = 0; i < 2; ++i) { /* once more after an I2C error */
    err = tas_write(TAS_REG_AGAIN, s_again);
    if (err == ESP_OK) err = tas_write(TAS_REG_DIG_VOL, s_dig_vol);
    if (err == ESP_OK) break;
  }
  if (err != ESP_OK) s_configured = false; /* all of it again: tas_poll() */
  if (err == ESP_OK) {
    ESP_LOGI(TAG, "level %d%% = %.1f dB (AGAIN %u, DIG_VOL 0x%02X), %s%d mV%s",
             (int)s_level_pct, (double)s_level_half_db / 2.0, s_again, s_dig_vol,
             s_full ? "full gain (PVDD " : "at PVDD ", (int)s_pvdd_mv,
             s_full ? " not used)" : "");
  } else {
    ESP_LOGE(TAG, "level not written: %s", esp_err_to_name(err));
  }
}

static void tas_request(void) {
  const unsigned req = atomic_exchange(&s_req, 0U);
  if (req & REQ_RETRY) {
    if (s_failed) {
      s_retrying = true;
      tas_publish();
      ESP_LOGI(TAG, "trying the TAS5805M again");
      tas_detect();
      s_retrying = false;
    }
  }
  if (req & REQ_LEVEL) {
    tas_apply_level();
  }
  if (s_found && (req & REQ_CLEAR)) {
    /* 7.6.1.43; a DC or over-current fault leaves Hi-Z only now
     * (7.5.3.3.1-2). */
    (void)tas_write(TAS_REG_FAULT_CLEAR, TAS_ANALOG_FAULT_CLEAR);
    memset(s_count, 0, sizeof(s_count));
    memset(s_seen, 0, sizeof(s_seen));
    memset(s_prev_raw, 0, sizeof(s_prev_raw));
    memset(s_faults, 0, sizeof(s_faults));
    s_clk_strikes = 0U;
    s_clk_stale = false;
    s_recovers = 0U;
    s_not_play_strikes = 0U;
    if (s_powered && s_clocks) (void)tas_set_up();
    ESP_LOGI(TAG, "faults cleared");
  }
  if (s_found && (req & (REQ_REFRESH | REQ_CLEAR | REQ_CHECK))) {
    tas_read_state();
    if (s_configured) tas_check_faults(false);
  }
  tas_publish();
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
  s_recovers = 0U;
  if (!s_found) {
    tas_publish();
    return;
  }
  /* The clocks have just started: let them settle first (7.5.3.1). */
  vTaskDelay(pdMS_TO_TICKS(TAS_CLOCK_SETTLE_MS));
  if (!s_configured) {
    if (tas_set_up() == ESP_OK) tas_check_faults(false);
    tas_publish();
    return;
  }
  /* The clocks came back (after a sleep or a rate change); the clock fault
   * they left stays latched until cleared (7.5.3.3.5). */
  tas_check_faults(true);
  if (s_powered) (void)tas_set_up();
  else tas_read_state();
  ESP_LOGI(TAG, "clocks running, state %s", state_name(s_state));
  tas_publish();
}

static void tas_idle(void) {
  s_clocks = false;
  s_clk_strikes = 0U;
  s_not_play_strikes = 0U;
  /* Nothing to write: with the clocks halted the TAS goes Hi-Z by itself
   * and reports a clock fault (7.3.4). */
  if (s_found) ESP_LOGI(TAG, "clocks stopped");
  tas_publish();
}

static void tas_power_on(unsigned sessions) {
  s_powered = true;
  if (s_failed) {
    ESP_LOGW(TAG, "Amplifier ON requested, but the TAS5805M did not answer: "
             "silent");
    tas_publish();
    return;
  }
  s_recovers = 0U;
  /* Out of Sleep with the clocks already running. */
  if (s_found && s_clocks) (void)tas_set_up();
  ESP_LOGI(TAG, "Amplifier ON TAS5805M 0x%02X sessions=%u%s", s_addr,
           sessions, s_configured ? "" : " (Play after the first clocks)");
  tas_publish();
}

static void tas_power_off(void) {
  s_powered = false;
  /* Also when its settings could not be written while it played. */
  if (s_configured || (s_found && s_state != TAS_STATE_DEEP_SLEEP)) {
    /* 7.5.3.2: Hi-Z, at least 6 ms, then Sleep (7.4.5), not PDN low: PDN
     * low clears every register. */
    (void)tas_set_state(TAS_STATE_HIZ);
    vTaskDelay(pdMS_TO_TICKS(TAS_HIZ_BEFORE_STOP_MS + 4U));
    (void)tas_set_state(TAS_STATE_SLEEP);
    tas_read_state();
    ESP_LOGI(TAG, "Amplifier OFF TAS5805M 0x%02X (Sleep)", s_addr);
  }
  tas_publish();
}

/* Counts the polls that find it out of Play while a session plays to it.
 * Only with a fresh state read. */
static void tas_check_playing(bool state_read) {
  const bool should = s_configured && s_powered && s_clocks;
  if (!should || (state_read && s_state == TAS_STATE_PLAY)) {
    s_not_play_strikes = 0U;
    return;
  }
  if (!state_read) return;
  if (++s_not_play_strikes == TAS_NOT_PLAYING_ALERT)
    ESP_LOGW(TAG, "should play, but the TAS is in %s", state_name(s_state));
}

/* It should play and does not, and no fault keeps it so: a write was lost, or
 * the TAS was reset. A clock fault alone may be what a pause left. */
static void tas_recover(void) {
  if (s_recovers >= TAS_RECOVERS || s_bad_reads != 0U || s_prev_raw[0] != 0U ||
      (s_prev_raw[1] & (TAS_GLOBAL1_PVDD_OV | TAS_GLOBAL1_PVDD_UV)) != 0U ||
      (s_prev_raw[2] & TAS_GLOBAL2_OTSD) != 0U)
    return;
  s_recovers++;
  s_play_polls = 0U;
  ESP_LOGW(TAG, "%s: set up again (%u/%u)",
           !s_configured ? "the settings were not written"
           : s_state == TAS_STATE_DEEP_SLEEP
               ? "the TAS was reset (did DVDD or PDN drop?)"
               : "it should play, but does not",
           s_recovers, TAS_RECOVERS);
  (void)tas_set_up();
}

static void tas_poll(void) {
  if (!s_configured) {
    if (s_found && s_powered && s_clocks) {
      tas_check_faults(false);
      tas_recover();
      tas_publish();
    }
    return;
  }
  const uint8_t before = s_state;
  s_state = 0xFF;
  tas_read_state();
  const bool state_read = s_state != 0xFF;
  if (!state_read) s_state = before;
  tas_check_faults(false);
  if (state_read && s_powered && s_clocks) {
    if (s_state != TAS_STATE_PLAY) {
      tas_recover();
    } else if (s_recovers > 0U && ++s_play_polls >= TAS_RECOVER_POLLS) {
      s_recovers = 0U;
    }
  }
  tas_check_playing(state_read);
  tas_publish();
}

static uint8_t tas_alerts(void) { return (uint8_t)atomic_load(&s_alerts); }

static void tas_describe(char *buf, size_t len) {
  snprintf(buf, len, "TAS5805M PDN=%d SDA=%d SCL=%d", CONFIG_AIRPLAY_AMP_GPIO,
           CONFIG_SPK_TAS5805M_SDA_GPIO, CONFIG_SPK_TAS5805M_SCL_GPIO);
}

void amp_tas5805m_load_settings(void) {
  int32_t kind = TAS_KIND_TAS, pbtl = 0, pct = TAS_LEVEL_DEFAULT, mod = 0;
  (void)settings_get_amp(&kind, &pbtl, &pct, &mod);
  int32_t pvdd = 0, full = 0;
  (void)settings_get_amp_pvdd_mv(&pvdd);
  (void)settings_get_amp_full(&full);
  const tas_cfg_t c = {.pbtl = pbtl != 0, .mod = mod == 1 ? 1U : 0U,
                       .pct = pct, .pvdd_mv = pvdd > 0 ? pvdd : 0, .full = full == 1};
  portENTER_CRITICAL(&s_cfg_mux);
  s_cfg = c;
  portEXIT_CRITICAL(&s_cfg_mux);
  s_one_channel = kind != TAS_KIND_GPIO && c.pbtl;
}

bool amp_tas5805m_pbtl(void) { return s_one_channel; }

bool amp_tas5805m_saved_pbtl(void) {
  int32_t kind = TAS_KIND_TAS, pbtl = 0, pct = TAS_LEVEL_DEFAULT, mod = 0;
  (void)settings_get_amp(&kind, &pbtl, &pct, &mod);
  return pbtl != 0;
}

bool amp_tas5805m_selected(void) {
  int32_t kind = TAS_KIND_TAS, pbtl = 0, pct = TAS_LEVEL_DEFAULT, mod = 0;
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
    .request = tas_request,
    .alerts = tas_alerts,
    .describe = tas_describe,
};

/* ---- the page's API (amp_tas5805m.h): any task ---- */

static void request(unsigned what) {
  atomic_fetch_or(&s_req, what);
  amp_control_request();
}

void amp_tas5805m_info(amp_tas_info_t *out) {
  portENTER_CRITICAL(&s_info_mux);
  *out = s_info;
  portEXIT_CRITICAL(&s_info_mux);
  request(REQ_REFRESH);
}

esp_err_t amp_tas5805m_set_level(int32_t pct) {
  if (pct < 1 || pct > 100) return ESP_ERR_INVALID_ARG;
  int32_t kind = TAS_KIND_TAS, pbtl = 0, old = TAS_LEVEL_DEFAULT, mod = 0;
  (void)settings_get_amp(&kind, &pbtl, &old, &mod);
  esp_err_t err = settings_set_amp(kind, pbtl, pct, mod);
  if (err == ESP_OK) {
    portENTER_CRITICAL(&s_cfg_mux);
    s_cfg.pct = pct;
    portEXIT_CRITICAL(&s_cfg_mux);
    request(REQ_LEVEL);
  }
  return err;
}

esp_err_t amp_tas5805m_set_pvdd(int32_t mv) {
  if (mv != 0 && (mv < 4500 || mv > 26400)) return ESP_ERR_INVALID_ARG;
  esp_err_t err = settings_set_amp_pvdd_mv(mv);
  if (err == ESP_OK) {
    portENTER_CRITICAL(&s_cfg_mux);
    s_cfg.pvdd_mv = mv;
    portEXIT_CRITICAL(&s_cfg_mux);
    request(REQ_LEVEL);
  }
  return err;
}

esp_err_t amp_tas5805m_set_full_gain(bool full) {
  portENTER_CRITICAL(&s_cfg_mux);
  const tas_cfg_t c = s_cfg;
  portEXIT_CRITICAL(&s_cfg_mux);
  if (c.full == full) return ESP_OK;
  /* The same loudness in the other mode, or the next quieter step: the
   * highest percentage whose level is not above the one now. Full gain
   * 0 dB at 100 % may be more than normal allows: then normal's 100 %.
   * 1 % at the least: full gain's 1 % (-40 dB, 0.3 V peak) is above a few
   * of normal's lowest percentages. */
  const int32_t pvdd = c.pvdd_mv > 0 ? c.pvdd_mv : CONFIG_SPK_TAS5805M_PVDD_MV;
  const int now = tas_level_half(pvdd, c.pct, c.full, NULL);
  int32_t pct = 100;
  while (pct > 1 && tas_level_half(pvdd, pct, full, NULL) > now) pct--;
  const esp_err_t err = settings_set_amp_full(full ? 1 : 0, pct);
  if (err == ESP_OK) {
    portENTER_CRITICAL(&s_cfg_mux);
    s_cfg.full = full;
    s_cfg.pct = pct;
    portEXIT_CRITICAL(&s_cfg_mux);
    request(REQ_LEVEL);
  }
  return err;
}

esp_err_t amp_tas5805m_retry(void) {
  request(REQ_RETRY);
  return ESP_OK;
}

esp_err_t amp_tas5805m_clear_faults(void) {
  request(REQ_CLEAR);
  return ESP_OK;
}

esp_err_t amp_tas5805m_save_setup(bool tas, int pbtl, int modulation) {
  if (modulation > 1) return ESP_ERR_INVALID_ARG;
  int32_t kind = TAS_KIND_TAS, old_pbtl = 0, pct = TAS_LEVEL_DEFAULT, mod = 0;
  (void)settings_get_amp(&kind, &old_pbtl, &pct, &mod);
  return settings_set_amp(tas ? TAS_KIND_TAS : TAS_KIND_GPIO,
                          pbtl < 0 ? old_pbtl : (int32_t)(pbtl != 0), pct,
                          modulation < 0 ? mod : (int32_t)modulation);
}
