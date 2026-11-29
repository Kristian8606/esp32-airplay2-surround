#pragma once

/* TinyUSB's configuration for the USB sound card (gw_uac.c,
 * CONFIG_GATEWAY_USB_AUDIO): esp_tinyusb's own, plus the audio class it
 * leaves out. main/CMakeLists.txt makes TinyUSB read this file
 * (CFG_TUSB_CONFIG_FILE). */

#include "tusb_config.h" /* esp_tinyusb's */

#define CFG_TUD_AUDIO 1

/* One rate, as docs/usb-audio-design.md decides (decision 4). */
#define GW_UAC_RATE_HZ 48000

/* The microphone as the card's input (for REW over USB): off (Kristian,
 * 2026-11-29). On the P4, with the input on, about 5 of the output's 8000
 * packets a second were lost (a jump in a sine from the Mac, a crackle):
 * every microframe also carried the input's packet. The card plays only. */
#define GW_UAC_MIC 0

/* The output's widest sample. The S3's USB controller has 256 words of FIFO
 * RAM for every endpoint (dcd_dwc2.c): 24-bit stereo out (294-byte packets,
 * a 178-word RX FIFO) and the stereo microphone in do not fit together, so
 * with the microphone the S3 plays 16 bits. Without it, and on the P4 (1024
 * words), the output offers 24 and 16. */
#if CFG_TUD_MAX_SPEED == OPT_MODE_HIGH_SPEED || !GW_UAC_MIC
#define GW_UAC_OUT_24 1
#else
#define GW_UAC_OUT_24 0
#endif

/* The largest packet: a full-speed frame (1 ms) of the rate plus one sample,
 * as TUD_AUDIO_EP_SIZE() (usbd.h) computes it. A high-speed microframe
 * (125 us) is smaller, so this covers both. */
#define GW_UAC_FS_EP_SZ(bytes) ((((GW_UAC_RATE_HZ) + 999) / 1000 + 1) * (bytes) * 2)
#define GW_UAC_HS_EP_SZ(bytes) ((((GW_UAC_RATE_HZ) + 7999) / 8000 + 1) * (bytes) * 2)

#define CFG_TUD_AUDIO_ENABLE_EP_OUT 1
#define CFG_TUD_AUDIO_ENABLE_EP_IN GW_UAC_MIC
#define CFG_TUD_AUDIO_ENABLE_FEEDBACK_EP 1

#define CFG_TUD_AUDIO_FUNC_1_EP_OUT_SZ_MAX GW_UAC_FS_EP_SZ(GW_UAC_OUT_24 ? 3 : 2)
#if GW_UAC_MIC
#define CFG_TUD_AUDIO_FUNC_1_EP_IN_SZ_MAX GW_UAC_FS_EP_SZ(3)
#endif
/* TinyUSB's FIFOs: 32 ms each. The feedback keeps the output's at half. */
#define CFG_TUD_AUDIO_FUNC_1_EP_OUT_SW_BUF_SZ ((GW_UAC_RATE_HZ / 1000) * 32 * (GW_UAC_OUT_24 ? 3 : 2) * 2)
#if GW_UAC_MIC
#define CFG_TUD_AUDIO_FUNC_1_EP_IN_SW_BUF_SZ ((GW_UAC_RATE_HZ / 1000) * 32 * 3 * 2)
#endif
