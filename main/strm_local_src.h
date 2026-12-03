#pragma once

/* The Streamer's own senders (web radio, USB player): what strm_proxy.c,
 * strm_speakers.c and strm_calib.c ask of them, in one place
 * (docs/player-design.md, Senders). Without CONFIG_STREAMER_USB_PLAYER
 * these are the radio's own functions, inline: the build is as before.
 *
 * At most one of them holds the speakers: each stops the other before it
 * takes them, so neither ever waits in a yield for the other's task. */

#include <stdbool.h>

#include "apple_clock.h"
#include "strm_radio.h"
#include "sdkconfig.h"
#if CONFIG_STREAMER_USB_PLAYER
#include "strm_player.h"
#endif
#if CONFIG_STREAMER_USB_AUDIO
#include "strm_uac_src.h" /* the USB sound card's audio */
#endif

/* strm_proxy.c, at the start of every sound_engine call: an AirPlay sender's
 * call (or the other local sender's) stops the local sender that holds the
 * speakers first. */
static inline void strm_local_src_yield(void) {
  strm_radio_yield();
#if CONFIG_STREAMER_USB_PLAYER
  strm_player_yield();
#endif
#if CONFIG_STREAMER_USB_AUDIO
  strm_uac_src_yield();
#endif
}

/* strm_speakers.c: the clock line TIME carries while a local sender holds
 * the speakers (the Streamer's own clock); false otherwise. */
static inline bool strm_local_src_clock_line(apple_clock_line_t *out) {
  if (strm_radio_clock_line(out)) return true;
#if CONFIG_STREAMER_USB_PLAYER
  if (strm_player_clock_line(out)) return true;
#endif
#if CONFIG_STREAMER_USB_AUDIO
  if (strm_uac_src_clock_line(out)) return true;
#endif
  return false;
}

/* strm_calib.c: the room calibration needs the speakers free. */
static inline void strm_local_src_stop(void) {
  strm_radio_stop();
#if CONFIG_STREAMER_USB_PLAYER
  strm_player_stop();
#endif
#if CONFIG_STREAMER_USB_AUDIO
  strm_uac_src_stop();
#endif
}
