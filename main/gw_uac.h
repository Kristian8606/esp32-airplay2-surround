#pragma once

/* The USB sound card (ROADMAP_USB_AUDIO.md, docs/usb-audio-design.md;
 * CONFIG_GATEWAY_USB_AUDIO). The drive's USB port is either the USB
 * player's drive (the default) or a UAC2 sound card for a computer, saved
 * in NVS; the Gateway restarts into the other. The card: 48 kHz, stereo out
 * (24 and 16 bits on the P4, 16 on the S3) with an asynchronous feedback
 * endpoint, so the Gateway's clock sets the rate, and stereo in (24 and 16
 * bits), with mute and volume.
 *
 * Phase 1: the computer sees the card; what it plays is taken at the
 * Gateway's rate and dropped, and the input sends silence. */

#include <stdbool.h>
#include <stdint.h>

#include "esp_err.h"

typedef enum {
  GW_USB_PORT_DRIVE = 0,
  GW_USB_PORT_CARD = 1,
} gw_usb_port_t;

/* What the port is in this boot (read once from NVS). */
gw_usb_port_t gw_usb_port_mode(void);
const char *gw_usb_port_name(gw_usb_port_t mode);
bool gw_usb_port_from_name(const char *name, gw_usb_port_t *out);
/* Saves the mode and, if it differs from this boot's, restarts the Gateway
 * into it about a second later (so the web answer still goes out).
 * *restarting says whether it will. */
esp_err_t gw_usb_port_set(gw_usb_port_t mode, bool *restarting);

/* Once at boot, instead of gw_usb_start(), when the port is the card. */
esp_err_t gw_uac_start(void);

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
} gw_uac_status_t;

void gw_uac_status(gw_uac_status_t *out);
