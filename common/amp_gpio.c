/* Amplifier backend: one enable/standby GPIO (an analog amplifier such as a
 * TPA3116/TPA3255 behind a PCM5102A, or a MAX98357A's SD pin). This is the
 * code amp_control.c had before the backends, unchanged in what it does and
 * logs. It ignores the I2S clock events. */

#include "amp_backend.h"

#include "sdkconfig.h"

#if CONFIG_AIRPLAY_AMP_CONTROL

#include <stdbool.h>
#include <stdio.h>

#include "driver/gpio.h"
#include "esp_log.h"
#include "airplay_log.h"

/* The same tag as before, so the log reads as it did. */
static const char *TAG = "amp_control";

static inline int amp_active_level(void) {
#if CONFIG_AIRPLAY_AMP_ACTIVE_HIGH
  return 1;
#else
  return 0;
#endif
}

static inline int amp_inactive_level(void) {
  return amp_active_level() ? 0 : 1;
}

static void amp_set_output(bool active) {
  gpio_set_level((gpio_num_t)CONFIG_AIRPLAY_AMP_GPIO,
                 active ? amp_active_level() : amp_inactive_level());
}

static esp_err_t gpio_probe(void) {
  gpio_config_t io = {
      .pin_bit_mask = 1ULL << CONFIG_AIRPLAY_AMP_GPIO,
      .mode = GPIO_MODE_OUTPUT,
      .pull_up_en = GPIO_PULLUP_DISABLE,
      .pull_down_en = GPIO_PULLDOWN_DISABLE,
      .intr_type = GPIO_INTR_DISABLE,
  };
  esp_err_t err = gpio_config(&io);
  if (err != ESP_OK) return err;

  amp_set_output(false);
  return ESP_OK;
}

static void gpio_power_on(unsigned sessions) {
  amp_set_output(true);
  AP_LOGI(TAG, "Amplifier ON GPIO=%d active=%s sessions=%u",
           CONFIG_AIRPLAY_AMP_GPIO,
           amp_active_level() ? "HIGH" : "LOW", sessions);
}

static void gpio_power_off(void) {
  amp_set_output(false);
  AP_LOGI(TAG, "Amplifier OFF GPIO=%d", CONFIG_AIRPLAY_AMP_GPIO);
}

static void gpio_describe(char *buf, size_t len) {
  snprintf(buf, len, "GPIO=%d active=%s", CONFIG_AIRPLAY_AMP_GPIO,
           amp_active_level() ? "HIGH" : "LOW");
}

const amp_backend_t amp_gpio_backend = {
    .probe = gpio_probe,
    .start = NULL,
    .power_on = gpio_power_on,
    .play = NULL,
    .idle = NULL,
    .power_off = gpio_power_off,
    .poll = NULL,
    .poll_ms = 0U,
    .request = NULL,
    .alerts = NULL,
    .describe = gpio_describe,
};

#endif
