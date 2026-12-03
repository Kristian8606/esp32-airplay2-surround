#pragma once

/* The USB sound card (docs/usb-audio-design.md;
 * CONFIG_STREAMER_USB_AUDIO). The drive's USB port is either the USB
 * player's drive (the default) or a UAC2 sound card for a computer, saved
 * in NVS; the Streamer restarts into the other. The card: 44.1 kHz, stereo
 * out (16 bits) with an asynchronous feedback endpoint, so the Streamer's
 * clock sets the rate, with mute and volume; no input (STRM_UAC_MIC,
 * usb_audio/strm_tusb_config.h). What the computer plays goes to the speakers
 * (strm_uac_src.h). */

#include <stdbool.h>
#include <stdint.h>

#include "esp_err.h"

typedef enum {
  STRM_USB_PORT_DRIVE = 0,
  STRM_USB_PORT_CARD = 1,
} strm_usb_port_t;

/* What the port is in this boot (read once from NVS). */
strm_usb_port_t strm_usb_port_mode(void);
const char *strm_usb_port_name(strm_usb_port_t mode);
bool strm_usb_port_from_name(const char *name, strm_usb_port_t *out);
/* Saves the mode and, if it differs from this boot's, restarts the Streamer
 * into it about a second later (so the web answer still goes out).
 * *restarting says whether it will. */
esp_err_t strm_usb_port_set(strm_usb_port_t mode, bool *restarting);

/* Once at boot, instead of strm_usb_start(), when the port is the card. */
esp_err_t strm_uac_start(void);

typedef struct {
  bool started;   /* TinyUSB runs */
  bool mounted;   /* a computer has configured the card */
  bool out_on;    /* the computer streams to the card */
  bool in_on;     /* the computer records from the card */
  uint8_t out_bits, in_bits;
  bool mute;
  float volume_db;
  uint64_t out_bytes; /* taken from the computer since the boot */
  uint32_t out_overruns, out_underruns; /* the FIFO full / empty at a read */
} strm_uac_status_t;

void strm_uac_status(strm_uac_status_t *out);
