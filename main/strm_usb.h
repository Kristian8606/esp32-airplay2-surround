#pragma once

/* The Streamer's USB host (docs/player-design.md;
 * CONFIG_STREAMER_USB_PLAYER_USB). One place installs the USB host library
 * and runs its events, so other classes (a UMIK-1 microphone)
 * can join as clients later; hubs are on. The first client is mass storage:
 * a FAT32 drive is mounted at /usb when it is plugged in and let go when it
 * is pulled out, while the Streamer runs. */

#include <stdbool.h>
#include <stdint.h>

#include "esp_err.h"

#define STRM_USB_MOUNT "/usb"

typedef struct {
  const char *state;  /* "starting", "no drive", "mounting", "ready", "not FAT32", "error",
                         "sound card" */
  char message[96];
  uint16_t vid, pid;
  uint64_t size_bytes, free_bytes;
} strm_usb_status_t;

/* Once at boot: the USB host on the native port. */
esp_err_t strm_usb_start(void);
/* Instead of strm_usb_start() when the port is the USB sound card (strm_uac.h):
 * no host; the state says "sound card". */
void strm_usb_set_card(void);

/* A drive is mounted at STRM_USB_MOUNT. */
bool strm_usb_ready(void);

/* Zero if no drive is mounted; a new value for each mount. A background
 * reader can hold that mount until it has closed its own descriptor. */
uint32_t strm_usb_media_id(void);
bool strm_usb_acquire_media(uint32_t id);
void strm_usb_release_media(void);

void strm_usb_status(strm_usb_status_t *out);
