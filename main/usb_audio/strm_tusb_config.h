#pragma once

/* TinyUSB's configuration for the USB sound card (strm_uac.c,
 * CONFIG_STREAMER_USB_AUDIO): esp_tinyusb's own, plus the audio class it
 * leaves out. main/CMakeLists.txt makes TinyUSB read this file
 * (CFG_TUSB_CONFIG_FILE). */

#include "tusb_config.h" /* esp_tinyusb's */

#define CFG_TUD_AUDIO 1

/* One rate (docs/usb-audio-design.md, Formats): 44.1 kHz, the rate of the
 * realtime AirPlay stream the card's sound goes to the speakers in (UDP,
 * ALAC 44.1 kHz / 16 bit, strm_uac_src.c). */
#define STRM_UAC_RATE_HZ 44100

/* The microphone as the card's input (for REW over USB): off. On the
 * P4, with the input on, about 5 of the output's 8000 packets a second
 * were lost (a jump in a sine from the Mac, a crackle):
 * every microframe also carried the input's packet. The card plays only. */
#define STRM_UAC_MIC 0

/* The output's widest sample: 16 bits only, the realtime stream's depth, so
 * the computer's samples reach the speakers unchanged. (24 bits would also
 * fit on the P4, and on the S3 without the microphone: its USB controller
 * has 256 words of FIFO RAM for every endpoint, dcd_dwc2.c.) */
#define STRM_UAC_OUT_24 0

/* The largest packet: a full-speed frame (1 ms) of the rate plus one sample,
 * as TUD_AUDIO_EP_SIZE() (usbd.h) computes it. A high-speed microframe
 * (125 us) is smaller, so this covers both. */
#define STRM_UAC_FS_EP_SZ(bytes) ((((STRM_UAC_RATE_HZ) + 999) / 1000 + 1) * (bytes) * 2)
#define STRM_UAC_HS_EP_SZ(bytes) ((((STRM_UAC_RATE_HZ) + 7999) / 8000 + 1) * (bytes) * 2)

#define CFG_TUD_AUDIO_ENABLE_EP_OUT 1
#define CFG_TUD_AUDIO_ENABLE_EP_IN STRM_UAC_MIC
#define CFG_TUD_AUDIO_ENABLE_FEEDBACK_EP 1

#define CFG_TUD_AUDIO_FUNC_1_EP_OUT_SZ_MAX STRM_UAC_FS_EP_SZ(STRM_UAC_OUT_24 ? 3 : 2)
#if STRM_UAC_MIC
#define CFG_TUD_AUDIO_FUNC_1_EP_IN_SZ_MAX STRM_UAC_FS_EP_SZ(3)
#endif
/* TinyUSB's FIFOs: 32 ms each. The feedback keeps the output's at half. */
#define CFG_TUD_AUDIO_FUNC_1_EP_OUT_SW_BUF_SZ ((STRM_UAC_RATE_HZ / 1000) * 32 * (STRM_UAC_OUT_24 ? 3 : 2) * 2)
#if STRM_UAC_MIC
#define CFG_TUD_AUDIO_FUNC_1_EP_IN_SW_BUF_SZ ((STRM_UAC_RATE_HZ / 1000) * 32 * 3 * 2)
#endif
