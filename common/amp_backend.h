#pragma once

/*
 * Amplifier backends behind amp_control. Private to amp_control.c and the
 * backend files: nothing else includes this header.
 *
 * Every function runs in the amp_ctrl task only, never in the audio path.
 * A NULL function means the backend does not use that step.
 */

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "esp_err.h"
#include "sdkconfig.h"

typedef struct {
  /* Boot, once, in amp_control_init(): take the pins and leave the
   * amplifier off (silent). Fast: no waits. */
  esp_err_t (*probe)(void);
  /* Once, in the amp_ctrl task, after amp_control_start() (the settings
   * are readable then): find and start the amplifier. */
  void (*start)(void);
  /* A session needs the amplifier. `sessions` is for the log only. */
  void (*power_on)(unsigned sessions);
  /* The I2S clocks started. Called whether or not the amplifier is on. */
  void (*play)(void);
  /* The I2S clocks stopped (disabled). Called whether or not it is on. */
  void (*idle)(void);
  /* No session after the grace delay: amplifier off. */
  void (*power_off)(void);
  /* Every `poll_ms` while the amplifier is on. */
  void (*poll)(void);
  uint32_t poll_ms; /* 0: never polled */
  /* After amp_control_request(): work the backend's own API queued. */
  void (*request)(void);
  /* AMP_ALERT_* now. Any task; must not block. */
  uint8_t (*alerts)(void);
  /* For the start-up log line, e.g. "GPIO=21 active=HIGH". */
  void (*describe)(char *buf, size_t len);
} amp_backend_t;

/* The enable/standby GPIO of an analog amplifier (amp_gpio.c). */
extern const amp_backend_t amp_gpio_backend;

#if CONFIG_SPK_AMP_TAS5805M
/* TI TAS5805M over I2C (speaker/main/amp/amp_tas5805m.c), only in builds
 * with CONFIG_SPK_AMP_TAS5805M. */
extern const amp_backend_t amp_tas5805m_backend;
/* False when the speaker's settings say "I2S DAC + amplifier". Reads
 * NVS: not from the amp task (its stack is in PSRAM). */
bool amp_tas5805m_selected(void);
/* Reads the TAS settings from NVS for the amp task (same rule). */
void amp_tas5805m_load_settings(void);
#endif
