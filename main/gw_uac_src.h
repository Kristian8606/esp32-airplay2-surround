#pragma once

/* The USB sound card's audio to the speakers (ROADMAP_USB_AUDIO.md, phase 2;
 * CONFIG_GATEWAY_USB_AUDIO). A local sender like the web radio: what the
 * computer plays goes to the speakers as a buffered AirPlay stream inside the
 * Gateway (ALAC 48 kHz / 24 bit, stereo, each speaker plays its role from
 * it), on the Gateway's own clock, a fixed 2 s ahead.
 *
 * It starts when the computer plays sound (not silence) and nothing took the
 * speakers from it since the computer opened its output or since 2 s of
 * silence; it ends after 30 s of silence, 2 s after the computer closes its
 * output, or when AirPlay, the web radio, the USB player or a calibration
 * takes the speakers. Started, it stops the radio or the player itself:
 * the last one started plays. */

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "apple_clock.h"
#include "esp_err.h"

/* Once, from gw_uac_start(). */
esp_err_t gw_uac_src_init(void);

/* gw_uac.c's task, at the Gateway's 48 kHz: the output's samples as the
 * computer sent them (16 or 24 bits, little-endian, stereo), or NULL for
 * frames that did not come (silence in their place). */
void gw_uac_src_feed(const uint8_t *pcm, size_t frames, uint8_t bits);
/* The computer opened or closed its output. */
void gw_uac_src_output(bool on);

/* As the radio's (gw_local_src.h): holds the speakers; AirPlay's calls
 * stop it; the TIME line while it holds them; stop and wait. */
bool gw_uac_src_active(void);
void gw_uac_src_yield(void);
bool gw_uac_src_clock_line(apple_clock_line_t *out);
void gw_uac_src_stop(void);

typedef struct {
  const char *state; /* "idle", "starting", "playing", "stopping" */
  bool speakers;     /* holds the speakers */
  int lead_ms;
  char message[80];
} gw_uac_src_status_t;

void gw_uac_src_status(gw_uac_src_status_t *out);
