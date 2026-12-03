#pragma once

/* The USB sound card's audio to the speakers (docs/usb-audio-design.md;
 * CONFIG_STREAMER_USB_AUDIO). A local sender like the web radio: what the
 * computer plays goes to the speakers as a realtime AirPlay stream inside
 * the Streamer (UDP, ALAC 44.1 kHz / 16 bit, stereo, each speaker plays its
 * role from it; a lost packet is sent again when a speaker asks), on the
 * Streamer's own clock, a fixed 1 s ahead.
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

/* Once, from strm_uac_start(). */
esp_err_t strm_uac_src_init(void);

/* strm_uac.c's task, at the card's 44.1 kHz on the Streamer's clock: the
 * output's samples as the computer sent them (16 bits, or 24, of which the
 * top 16 are kept; little-endian, stereo), or NULL for
 * frames that did not come (silence in their place). */
void strm_uac_src_feed(const uint8_t *pcm, size_t frames, uint8_t bits);
/* The computer opened or closed its output. */
void strm_uac_src_output(bool on);

/* As the radio's (strm_local_src.h): holds the speakers; AirPlay's calls
 * stop it; the TIME line while it holds them; stop and wait. */
bool strm_uac_src_active(void);
void strm_uac_src_yield(void);
bool strm_uac_src_clock_line(apple_clock_line_t *out);
void strm_uac_src_stop(void);

typedef struct {
  const char *state; /* "idle", "starting", "playing", "stopping" */
  bool speakers;     /* holds the speakers */
  int lead_ms;
  char message[80];
} strm_uac_src_status_t;

void strm_uac_src_status(strm_uac_src_status_t *out);
