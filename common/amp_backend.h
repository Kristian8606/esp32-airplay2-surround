#pragma once

/*
 * Amplifier backends behind amp_control. Private to amp_control.c and the
 * backend files: nothing else includes this header.
 *
 * Every function runs in the amp_ctrl task only, never in the audio path.
 * A NULL function means the backend does not use that step.
 */

#include <stddef.h>
#include <stdint.h>

#include "esp_err.h"

typedef struct {
  /* Boot, once: take the pins and leave the amplifier off (silent). */
  esp_err_t (*probe)(void);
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
  /* For the start-up log line, e.g. "GPIO=21 active=HIGH". */
  void (*describe)(char *buf, size_t len);
} amp_backend_t;

/* The enable/standby GPIO of an analog amplifier (amp_gpio.c). */
extern const amp_backend_t amp_gpio_backend;
