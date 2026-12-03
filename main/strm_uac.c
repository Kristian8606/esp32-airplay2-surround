/* The USB sound card. See strm_uac.h and docs/usb-audio-design.md. */

#include "strm_uac.h"

#include <inttypes.h>
#include <stdio.h>
#include <string.h>

#include "esp_log.h"
#include "esp_mac.h"
#include "esp_system.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "nvs.h"
#include "settings.h"
#include "esp_heap_caps.h"
#include "strm_uac_src.h"
#include "tinyusb.h"
#include "tusb.h"

/* TinyUSB's own (device/usbd_pvt.h, not in esp_tinyusb's public include). */
bool usbd_edpt_xfer(uint8_t rhport, uint8_t ep_addr, uint8_t *buffer, uint16_t total_bytes, bool is_isr);
bool usbd_edpt_busy(uint8_t rhport, uint8_t ep_addr);

static const char *TAG = "strm_uac";

#define UAC_NVS_NS  "strm_usb"
#define UAC_NVS_KEY "port"

#define UAC_TASK_STACK    4096
#define UAC_TASK_PRIORITY 6
#define UAC_TASK_CORE     0
/* The FIFO level in the log. 60 s, not 10: a crackle came every ~10 s, and
 * the log is the only thing of the card's on that period (a test). */
#define UAC_LOG_US        (60LL * 1000000LL)

/* ---- the port mode ---- */

static strm_usb_port_t s_boot_mode;
static bool s_boot_mode_read;

strm_usb_port_t strm_usb_port_mode(void) {
  if (!s_boot_mode_read) {
    s_boot_mode_read = true;
    s_boot_mode = STRM_USB_PORT_DRIVE;
    nvs_handle_t h;
    if (nvs_open(UAC_NVS_NS, NVS_READONLY, &h) == ESP_OK) {
      uint8_t v = 0;
      if (nvs_get_u8(h, UAC_NVS_KEY, &v) == ESP_OK && v == STRM_USB_PORT_CARD) s_boot_mode = STRM_USB_PORT_CARD;
      nvs_close(h);
    }
  }
  return s_boot_mode;
}

const char *strm_usb_port_name(strm_usb_port_t mode) { return mode == STRM_USB_PORT_CARD ? "card" : "drive"; }

bool strm_usb_port_from_name(const char *name, strm_usb_port_t *out) {
  if (!name || !out) return false;
  if (strcmp(name, "drive") == 0) *out = STRM_USB_PORT_DRIVE;
  else if (strcmp(name, "card") == 0) *out = STRM_USB_PORT_CARD;
  else return false;
  return true;
}

static void restart_cb(void *arg) {
  (void)arg;
  esp_restart();
}

esp_err_t strm_usb_port_set(strm_usb_port_t mode, bool *restarting) {
  if (restarting) *restarting = false;
  if (mode != STRM_USB_PORT_DRIVE && mode != STRM_USB_PORT_CARD) return ESP_ERR_INVALID_ARG;
  nvs_handle_t h;
  esp_err_t err = nvs_open(UAC_NVS_NS, NVS_READWRITE, &h);
  if (err != ESP_OK) return err;
  err = nvs_set_u8(h, UAC_NVS_KEY, (uint8_t)mode);
  if (err == ESP_OK) err = nvs_commit(h);
  nvs_close(h);
  if (err != ESP_OK) return err;
  if (mode == strm_usb_port_mode()) return ESP_OK;
  ESP_LOGW(TAG, "USB port: %s from the next start; restarting in 1 s", strm_usb_port_name(mode));
  static esp_timer_handle_t t;
  const esp_timer_create_args_t a = {.callback = restart_cb, .name = "usb_port"};
  if (!t && esp_timer_create(&a, &t) != ESP_OK) return ESP_ERR_NO_MEM;
  (void)esp_timer_start_once(t, 1000000);
  if (restarting) *restarting = true;
  return ESP_OK;
}

/* ---- the descriptors ---- */

#if STRM_UAC_MIC
enum { ITF_AC = 0, ITF_SPK, ITF_MIC, ITF_COUNT };
#else
enum { ITF_AC = 0, ITF_SPK, ITF_COUNT };
#endif
/* Clock, the speaker's path (USB in, feature unit, speaker out) and the
 * microphone's (mic in, USB out). */
enum {
  ID_SPK_IT = 0x01,
  ID_SPK_FU = 0x02,
  ID_SPK_OT = 0x03,
  ID_CLK = 0x04,
  ID_MIC_IT = 0x11,
  ID_MIC_OT = 0x13,
};
#define EP_SPK_OUT 0x01
#define EP_SPK_FB  0x81
#define EP_MIC_IN  0x82

enum { STR_LANG = 0, STR_MANUF, STR_PRODUCT, STR_SERIAL, STR_COUNT };

#define CH_LR (AUDIO20_CHANNEL_CONFIG_FRONT_LEFT | AUDIO20_CHANNEL_CONFIG_FRONT_RIGHT)
#define ISO_ASYNC_DATA \
  (uint8_t)((uint8_t)TUSB_XFER_ISOCHRONOUS | (uint8_t)TUSB_ISO_EP_ATT_ASYNCHRONOUS | (uint8_t)TUSB_ISO_EP_ATT_DATA)

#define AC_ENTITIES_LEN                                                                \
  (TUD_AUDIO20_DESC_CLK_SRC_LEN + (1 + STRM_UAC_MIC) * TUD_AUDIO20_DESC_INPUT_TERM_LEN + \
   (1 + STRM_UAC_MIC) * TUD_AUDIO20_DESC_OUTPUT_TERM_LEN + TUD_AUDIO20_DESC_FEATURE_UNIT_LEN(2))
#define OUT_ALT_LEN                                                                    \
  (TUD_AUDIO20_DESC_STD_AS_LEN + TUD_AUDIO20_DESC_CS_AS_INT_LEN + TUD_AUDIO20_DESC_TYPE_I_FORMAT_LEN + \
   TUD_AUDIO20_DESC_STD_AS_ISO_EP_LEN + TUD_AUDIO20_DESC_CS_AS_ISO_EP_LEN + TUD_AUDIO20_DESC_STD_AS_ISO_FB_EP_LEN)
#define IN_ALT_LEN                                                                     \
  (TUD_AUDIO20_DESC_STD_AS_LEN + TUD_AUDIO20_DESC_CS_AS_INT_LEN + TUD_AUDIO20_DESC_TYPE_I_FORMAT_LEN + \
   TUD_AUDIO20_DESC_STD_AS_ISO_EP_LEN + TUD_AUDIO20_DESC_CS_AS_ISO_EP_LEN)
/* Output alternate settings: 16 bits; with STRM_UAC_OUT_24, 24 then 16. */
#define OUT_ALTS (STRM_UAC_OUT_24 ? 2 : 1)
#define CONFIG_LEN                                                                     \
  (TUD_CONFIG_DESC_LEN + TUD_AUDIO20_DESC_IAD_LEN + TUD_AUDIO20_DESC_STD_AC_LEN +      \
   TUD_AUDIO20_DESC_CS_AC_LEN + AC_ENTITIES_LEN + TUD_AUDIO20_DESC_STD_AS_LEN +        \
   OUT_ALTS * OUT_ALT_LEN + STRM_UAC_MIC * (TUD_AUDIO20_DESC_STD_AS_LEN + 2 * IN_ALT_LEN))

/* The feedback endpoint every 1 ms: bInterval 1 at full speed, 4 (2^3
 * microframes) at high speed, as TinyUSB's uac2_speaker_fb example has it
 * ("tested to work with Windows, macOS and Linux"). Every microframe (1),
 * as first written, macOS took no feedback on the P4. */
#define OUT_ALT(_alt, _bytes, _epsz, _fbi)                                             \
  TUD_AUDIO20_DESC_STD_AS_INT(ITF_SPK, _alt, 0x02, 0x00),                              \
  TUD_AUDIO20_DESC_CS_AS_INT(ID_SPK_IT, AUDIO20_CTRL_NONE, AUDIO20_FORMAT_TYPE_I,     \
                             AUDIO20_DATA_FORMAT_TYPE_I_PCM, 0x02, CH_LR, 0x00),       \
  TUD_AUDIO20_DESC_TYPE_I_FORMAT(_bytes, (_bytes) * 8),                                \
  TUD_AUDIO20_DESC_STD_AS_ISO_EP(EP_SPK_OUT, ISO_ASYNC_DATA, _epsz, 0x01),             \
  TUD_AUDIO20_DESC_CS_AS_ISO_EP(AUDIO20_CS_AS_ISO_DATA_EP_ATT_NON_MAX_PACKETS_OK,      \
                                AUDIO20_CTRL_NONE,                                     \
                                AUDIO20_CS_AS_ISO_DATA_EP_LOCK_DELAY_UNIT_UNDEFINED, 0x0000), \
  TUD_AUDIO20_DESC_STD_AS_ISO_FB_EP(EP_SPK_FB, 4, _fbi)

#define IN_ALT(_alt, _bytes, _epsz)                                                    \
  TUD_AUDIO20_DESC_STD_AS_INT(ITF_MIC, _alt, 0x01, 0x00),                              \
  TUD_AUDIO20_DESC_CS_AS_INT(ID_MIC_OT, AUDIO20_CTRL_NONE, AUDIO20_FORMAT_TYPE_I,     \
                             AUDIO20_DATA_FORMAT_TYPE_I_PCM, 0x02, CH_LR, 0x00),       \
  TUD_AUDIO20_DESC_TYPE_I_FORMAT(_bytes, (_bytes) * 8),                                \
  TUD_AUDIO20_DESC_STD_AS_ISO_EP(EP_MIC_IN, ISO_ASYNC_DATA, _epsz, 0x01),              \
  TUD_AUDIO20_DESC_CS_AS_ISO_EP(AUDIO20_CS_AS_ISO_DATA_EP_ATT_NON_MAX_PACKETS_OK,      \
                                AUDIO20_CTRL_NONE,                                     \
                                AUDIO20_CS_AS_ISO_DATA_EP_LOCK_DELAY_UNIT_UNDEFINED, 0x0000)

/* The microphone's entities and interface, with a comma in front (none
 * without it). */
#if STRM_UAC_MIC
#define MIC_ENTITIES_DESC                                                              \
  , TUD_AUDIO20_DESC_INPUT_TERM(ID_MIC_IT, AUDIO_TERM_TYPE_IN_GENERIC_MIC, 0x00, ID_CLK, 0x02, CH_LR, \
                                0x00, 0x0000, 0x00),                                   \
  TUD_AUDIO20_DESC_OUTPUT_TERM(ID_MIC_OT, AUDIO_TERM_TYPE_USB_STREAMING, 0x00, ID_MIC_IT, ID_CLK, \
                               0x0000, 0x00)
#define MIC_AS_DESC(SZ)                                                                \
  , TUD_AUDIO20_DESC_STD_AS_INT(ITF_MIC, 0x00, 0x00, 0x00), IN_ALT(0x01, 3, SZ(3)), IN_ALT(0x02, 2, SZ(2))
#define FUNC_CATEGORY AUDIO20_FUNC_IO_BOX
#else
#define MIC_ENTITIES_DESC
#define MIC_AS_DESC(SZ)
#define FUNC_CATEGORY AUDIO20_FUNC_DESKTOP_SPEAKER
#endif

#if STRM_UAC_OUT_24
#define OUT_ALTS_DESC(SZ, FBI) OUT_ALT(0x01, 3, SZ(3), FBI), OUT_ALT(0x02, 2, SZ(2), FBI)
#else
#define OUT_ALTS_DESC(SZ, FBI) OUT_ALT(0x01, 2, SZ(2), FBI)
#endif

#define CONFIG_DESC(SZ, FBI)                                                           \
  TUD_CONFIG_DESCRIPTOR(1, ITF_COUNT, 0, CONFIG_LEN, TUSB_DESC_CONFIG_ATT_SELF_POWERED, 100), \
  TUD_AUDIO20_DESC_IAD(ITF_AC, ITF_COUNT, 0x00),                                       \
  TUD_AUDIO20_DESC_STD_AC(ITF_AC, 0x00, STR_PRODUCT),                                  \
  TUD_AUDIO20_DESC_CS_AC(0x0200, FUNC_CATEGORY, AC_ENTITIES_LEN, 0x00),                \
  TUD_AUDIO20_DESC_CLK_SRC(ID_CLK, AUDIO20_CLOCK_SOURCE_ATT_INT_FIX_CLK,               \
                           (AUDIO20_CTRL_R << AUDIO20_CLOCK_SOURCE_CTRL_CLK_FRQ_POS) | \
                               (AUDIO20_CTRL_R << AUDIO20_CLOCK_SOURCE_CTRL_CLK_VAL_POS), \
                           0x00, 0x00),                                                \
  TUD_AUDIO20_DESC_INPUT_TERM(ID_SPK_IT, AUDIO_TERM_TYPE_USB_STREAMING, 0x00, ID_CLK, 0x02, CH_LR, \
                              0x00, 0x0000, 0x00),                                     \
  TUD_AUDIO20_DESC_FEATURE_UNIT(ID_SPK_FU, ID_SPK_IT, 0x00,                            \
                                AUDIO20_CTRL_RW << AUDIO20_FEATURE_UNIT_CTRL_MUTE_POS |  \
                                    AUDIO20_CTRL_RW << AUDIO20_FEATURE_UNIT_CTRL_VOLUME_POS, \
                                0x00, 0x00),                                           \
  TUD_AUDIO20_DESC_OUTPUT_TERM(ID_SPK_OT, AUDIO_TERM_TYPE_OUT_GENERIC_SPEAKER, 0x00, ID_SPK_FU, \
                               ID_CLK, 0x0000, 0x00)                                   \
  MIC_ENTITIES_DESC,                                                                   \
  TUD_AUDIO20_DESC_STD_AS_INT(ITF_SPK, 0x00, 0x00, 0x00),                              \
  OUT_ALTS_DESC(SZ, FBI)                                                               \
  MIC_AS_DESC(SZ)

static const uint8_t k_config_fs[] = {CONFIG_DESC(STRM_UAC_FS_EP_SZ, 1)};
_Static_assert(sizeof(k_config_fs) == CONFIG_LEN, "configuration descriptor length");
#if CFG_TUD_MAX_SPEED == OPT_MODE_HIGH_SPEED
static const uint8_t k_config_hs[] = {CONFIG_DESC(STRM_UAC_HS_EP_SZ, 4)};
#endif

static const tusb_desc_device_t k_device = {
    .bLength = sizeof(tusb_desc_device_t),
    .bDescriptorType = TUSB_DESC_DEVICE,
    .bcdUSB = 0x0200,
    /* An IAD: Miscellaneous, Common Class, Interface Association. */
    .bDeviceClass = TUSB_CLASS_MISC,
    .bDeviceSubClass = MISC_SUBCLASS_COMMON,
    .bDeviceProtocol = MISC_PROTOCOL_IAD,
    .bMaxPacketSize0 = CFG_TUD_ENDPOINT0_SIZE,
    .idVendor = TINYUSB_ESPRESSIF_VID,
    .idProduct = 0x4A55,
    .bcdDevice = 0x0103, /* 1.03: 44.1 kHz / 16 bit (hosts read the descriptors again) */
    .iManufacturer = STR_MANUF,
    .iProduct = STR_PRODUCT,
    .iSerialNumber = STR_SERIAL,
    .bNumConfigurations = 1,
};

#if CFG_TUD_MAX_SPEED == OPT_MODE_HIGH_SPEED
static const tusb_desc_device_qualifier_t k_qualifier = {
    .bLength = sizeof(tusb_desc_device_qualifier_t),
    .bDescriptorType = TUSB_DESC_DEVICE_QUALIFIER,
    .bcdUSB = 0x0200,
    .bDeviceClass = TUSB_CLASS_MISC,
    .bDeviceSubClass = MISC_SUBCLASS_COMMON,
    .bDeviceProtocol = MISC_PROTOCOL_IAD,
    .bMaxPacketSize0 = CFG_TUD_ENDPOINT0_SIZE,
    .bNumConfigurations = 1,
    .bReserved = 0,
};
#endif

static char s_product[48];
static char s_serial[16];
static const char *s_strings[STR_COUNT] = {
    [STR_LANG] = (const char[]){0x09, 0x04}, /* English (United States) */
    [STR_MANUF] = "AirPlay Streamer",
    [STR_PRODUCT] = s_product,
    [STR_SERIAL] = s_serial,
};

/* ---- the state ---- */

static portMUX_TYPE s_mux = portMUX_INITIALIZER_UNLOCKED;
static strm_uac_status_t s_st;
static volatile bool s_out_on, s_in_on;
static volatile uint8_t s_out_bits, s_in_bits;
static volatile int16_t s_volume = 0; /* 1/256 dB */
static volatile int8_t s_mute;
/* Diagnostics of the output: packets as TinyUSB took them into its
 * FIFO (tud_audio_rx_done_isr runs only after a packet went in). */
static volatile uint32_t s_rx_packets;
static volatile uint16_t s_rx_last, s_rx_min = 0xffff, s_rx_max;
static volatile uint16_t s_rx_peak; /* the FIFO's highest level */
static volatile int64_t s_rx_last_us;
static volatile uint8_t s_rhport;
/* The output's packets by size against a frame's: fewer samples, as many,
 * more (the feedback moves it by one sample now and then), or other. */
static volatile uint32_t s_rx_small, s_rx_nominal, s_rx_big, s_rx_zero;
static volatile uint32_t s_rearms; /* the output's endpoint armed again by uac_task */
static volatile uint32_t s_stream_gen; /* +1 at each open or close of the output */

#define VOL_MIN (-60 * 256)
#define VOL_MAX 0
#define VOL_RES 256

static uint8_t out_alt_bits(uint8_t alt) {
#if STRM_UAC_OUT_24
  return alt == 1 ? 24 : alt == 2 ? 16 : 0;
#else
  return alt == 1 ? 16 : 0;
#endif
}

#if STRM_UAC_MIC
static uint8_t in_alt_bits(uint8_t alt) { return alt == 1 ? 24 : alt == 2 ? 16 : 0; }
#endif

static void set_stream(uint8_t itf, uint8_t alt) {
  if (itf == ITF_SPK) {
    s_rx_packets = 0;
    s_rx_min = 0xffff;
    s_rx_max = 0;
    s_rx_peak = 0;
    s_rearms = 0;
    s_stream_gen++;
    s_rx_small = s_rx_nominal = s_rx_big = s_rx_zero = 0;
    s_rx_last_us = esp_timer_get_time();
    s_out_bits = out_alt_bits(alt);
    s_out_on = s_out_bits != 0;
    ESP_LOGI(TAG, "output %s%s", s_out_on ? "on, " : "off", s_out_on ? (s_out_bits == 24 ? "24 bits" : "16 bits") : "");
  }
#if STRM_UAC_MIC
  else if (itf == ITF_MIC) {
    s_in_bits = in_alt_bits(alt);
    s_in_on = s_in_bits != 0;
    ESP_LOGI(TAG, "input %s%s", s_in_on ? "on, " : "off", s_in_on ? (s_in_bits == 24 ? "24 bits" : "16 bits") : "");
  }
#endif
}

/* The output's packets, for the diagnostics above. */
bool tud_audio_rx_done_isr(uint8_t rhport, uint16_t n_bytes_received, uint8_t func_id, uint8_t ep_out,
                           uint8_t cur_alt_setting) {
  (void)rhport;
  (void)ep_out;
  (void)cur_alt_setting;
  s_rx_packets++;
  s_rx_last = n_bytes_received;
  {
    const uint16_t frame = (s_out_bits == 24 ? 3U : 2U) * 2U;
    const uint16_t nominal = (uint16_t)((tud_speed_get() == TUSB_SPEED_HIGH ? STRM_UAC_RATE_HZ / 8000 : STRM_UAC_RATE_HZ / 1000) * frame);
    if (n_bytes_received == 0) s_rx_zero++;
    else if (n_bytes_received < nominal) s_rx_small++;
    else if (n_bytes_received == nominal) s_rx_nominal++;
    else s_rx_big++;
  }
  if (n_bytes_received < s_rx_min) s_rx_min = n_bytes_received;
  if (n_bytes_received > s_rx_max) s_rx_max = n_bytes_received;
  const uint16_t lvl = tud_audio_n_available(func_id);
  if (lvl > s_rx_peak) s_rx_peak = lvl;
  s_rx_last_us = esp_timer_get_time();
  return true;
}

/* ---- TinyUSB's audio callbacks ---- */

bool tud_audio_set_itf_cb(uint8_t rhport, tusb_control_request_t const *r) {
  s_rhport = rhport;
  set_stream(TU_U16_LOW(r->wIndex), TU_U16_LOW(r->wValue));
  return true;
}

bool tud_audio_set_itf_close_ep_cb(uint8_t rhport, tusb_control_request_t const *r) {
  (void)rhport;
  set_stream(TU_U16_LOW(r->wIndex), 0);
  return true;
}

/* The output's feedback: TinyUSB keeps its FIFO at half by telling the
 * computer how fast to send (UAC2: 16.16 on both speeds, which Windows,
 * Linux and macOS take). The FIFO drains at the Streamer's rate (uac_task). */
void tud_audio_feedback_params_cb(uint8_t func_id, uint8_t alt_itf, audio_feedback_params_t *p) {
  (void)func_id;
  (void)alt_itf;
  p->method = AUDIO_FEEDBACK_METHOD_FIFO_COUNT;
  p->sample_freq = STRM_UAC_RATE_HZ;
}

bool tud_audio_get_req_entity_cb(uint8_t rhport, tusb_control_request_t const *r) {
  const uint8_t cs = TU_U16_HIGH(r->wValue);
  const uint8_t id = TU_U16_HIGH(r->wIndex);
  if (id == ID_CLK) {
    if (cs == AUDIO20_CS_CTRL_SAM_FREQ && r->bRequest == AUDIO20_CS_REQ_CUR) {
      audio20_control_cur_4_t v = {.bCur = (int32_t)tu_htole32(STRM_UAC_RATE_HZ)};
      return tud_audio_buffer_and_schedule_control_xfer(rhport, r, &v, sizeof(v));
    }
    if (cs == AUDIO20_CS_CTRL_SAM_FREQ && r->bRequest == AUDIO20_CS_REQ_RANGE) {
      audio20_control_range_4_n_t(1) v = {.wNumSubRanges = tu_htole16(1)};
      v.subrange[0].bMin = (int32_t)tu_htole32(STRM_UAC_RATE_HZ);
      v.subrange[0].bMax = (int32_t)tu_htole32(STRM_UAC_RATE_HZ);
      v.subrange[0].bRes = 0;
      return tud_audio_buffer_and_schedule_control_xfer(rhport, r, &v, sizeof(v));
    }
    if (cs == AUDIO20_CS_CTRL_CLK_VALID && r->bRequest == AUDIO20_CS_REQ_CUR) {
      audio20_control_cur_1_t v = {.bCur = 1};
      return tud_audio_buffer_and_schedule_control_xfer(rhport, r, &v, sizeof(v));
    }
    return false;
  }
  if (id == ID_SPK_FU) {
    if (cs == AUDIO20_FU_CTRL_MUTE && r->bRequest == AUDIO20_CS_REQ_CUR) {
      audio20_control_cur_1_t v = {.bCur = s_mute};
      return tud_audio_buffer_and_schedule_control_xfer(rhport, r, &v, sizeof(v));
    }
    if (cs == AUDIO20_FU_CTRL_VOLUME && r->bRequest == AUDIO20_CS_REQ_RANGE) {
      audio20_control_range_2_n_t(1) v = {.wNumSubRanges = tu_htole16(1)};
      v.subrange[0].bMin = (int16_t)tu_htole16(VOL_MIN);
      v.subrange[0].bMax = (int16_t)tu_htole16(VOL_MAX);
      v.subrange[0].bRes = tu_htole16(VOL_RES);
      return tud_audio_buffer_and_schedule_control_xfer(rhport, r, &v, sizeof(v));
    }
    if (cs == AUDIO20_FU_CTRL_VOLUME && r->bRequest == AUDIO20_CS_REQ_CUR) {
      audio20_control_cur_2_t v = {.bCur = (int16_t)tu_htole16(s_volume)};
      return tud_audio_buffer_and_schedule_control_xfer(rhport, r, &v, sizeof(v));
    }
  }
  return false;
}

bool tud_audio_set_req_entity_cb(uint8_t rhport, tusb_control_request_t const *r, uint8_t *buf) {
  (void)rhport;
  const uint8_t cs = TU_U16_HIGH(r->wValue);
  const uint8_t id = TU_U16_HIGH(r->wIndex);
  if (r->bRequest != AUDIO20_CS_REQ_CUR) return false;
  if (id == ID_CLK && cs == AUDIO20_CS_CTRL_SAM_FREQ && r->wLength >= 4) {
    uint32_t f;
    memcpy(&f, buf, sizeof(f));
    return tu_le32toh(f) == STRM_UAC_RATE_HZ; /* one rate */
  }
  if (id == ID_SPK_FU && cs == AUDIO20_FU_CTRL_MUTE && r->wLength >= 1) {
    s_mute = (int8_t)buf[0];
    ESP_LOGI(TAG, "mute %s (from the computer)", s_mute ? "on" : "off");
    return true;
  }
  if (id == ID_SPK_FU && cs == AUDIO20_FU_CTRL_VOLUME && r->wLength >= 2) {
    int16_t v;
    memcpy(&v, buf, sizeof(v));
    v = (int16_t)tu_le16toh((uint16_t)v);
    s_volume = v < VOL_MIN ? VOL_MIN : v > VOL_MAX ? VOL_MAX : v;
    ESP_LOGI(TAG, "volume %.1f dB (from the computer)", s_volume / 256.0);
    return true;
  }
  return false;
}

/* ---- the Streamer's side ----
 * the output is taken at the card's rate on the Streamer's clock (esp_timer) and
 * dropped, so the feedback has a real consumer to follow; the input gets
 * silence, kept near half its FIFO. */

static void uac_task(void *arg) {
  (void)arg;
  static uint8_t buf[1024];
  bool out_run = false, out_was = false, in_was = false, quiet_logged = false;
  int64_t log_us = esp_timer_get_time();
  /* One clock for the sender, whether the computer's output is open or not:
   * every tick hands over the frames due at the card's rate, from the
   * computer or as silence, so a closed or reopened output (a new track on
   * macOS) leaves no gap in the time the speakers play. */
  const int64_t t_base = log_us;
  uint64_t fed_total = 0;
  memset(buf, 0, sizeof(buf));
  for (;;) {
    vTaskDelay(1);
    const int64_t now = esp_timer_get_time();
    const bool out_on = s_out_on;
    if (out_on != out_was) strm_uac_src_output(out_on);
    out_was = out_on;
    /* TinyUSB 0.21 stops receiving after a zero-length packet: its
     * audiod_rx_xfer_isr() returns before arming the endpoint again
     * (TinyUSB's master re-arms it). macOS sends one now and then. Arm it
     * again here: that one packet lands in rearm_buf, and TinyUSB copies its
     * previous packet once instead (0.5 ms at most); from the next, all is
     * as before. */
    /* With PTI (sdkconfig.defaults.streamer) a packet the controller dropped
     * (a CRC error) also ends as an empty transfer and stops it the same way:
     * armed again at the next tick. */
    if (out_on && now - s_rx_last_us > 2000 && !usbd_edpt_busy(s_rhport, EP_SPK_OUT)) {
      static uint8_t *rearm_buf;
      if (!rearm_buf)
        rearm_buf = heap_caps_aligned_alloc(64, (CFG_TUD_AUDIO_FUNC_1_EP_OUT_SZ_MAX + 63) & ~63,
                                            MALLOC_CAP_DMA | MALLOC_CAP_INTERNAL);
      const uint16_t bytes = s_out_bits == 24 ? 3 : 2;
      const uint16_t sz = tud_speed_get() == TUSB_SPEED_HIGH ? STRM_UAC_HS_EP_SZ(bytes) : STRM_UAC_FS_EP_SZ(bytes);
      if (rearm_buf && usbd_edpt_xfer(s_rhport, EP_SPK_OUT, rearm_buf, sz, false)) {
        s_rearms++;
        s_rx_last_us = now;
      }
    }
    /* The output stopped coming in: say once how it ended. */
    if (out_on && now - s_rx_last_us > 50000) {
      if (!quiet_logged)
        ESP_LOGW(TAG, "output: no packet for %lld ms after %" PRIu32 " packets (%u..%u B, last %u B), FIFO peak %u of %u B",
                 (long long)((now - s_rx_last_us) / 1000), s_rx_packets, (unsigned)(s_rx_min == 0xffff ? 0 : s_rx_min),
                 (unsigned)s_rx_max, (unsigned)s_rx_last, (unsigned)s_rx_peak,
                 (unsigned)CFG_TUD_AUDIO_FUNC_1_EP_OUT_SW_BUF_SZ);
      quiet_logged = true;
    } else if (now - s_rx_last_us <= 50000) {
      quiet_logged = false;
    }
    const uint32_t out_frame = (s_out_bits == 24 ? 3U : 2U) * 2U;
    const uint64_t due_total = (uint64_t)((now - t_base) * (int64_t)STRM_UAC_RATE_HZ / 1000000LL);
    uint32_t due_frames = (uint32_t)(due_total - fed_total);
    fed_total = due_total;
    if (due_frames > STRM_UAC_RATE_HZ) due_frames = STRM_UAC_RATE_HZ; /* a stalled task: 1 s at most */
    if (!out_on) {
      strm_uac_src_feed(NULL, due_frames, 16);
      if (out_run) tud_audio_clear_ep_out_ff();
      out_run = false;
      /* TinyUSB 0.21 queues the first feedback packet when the computer
       * opens the output, before it has computed any value, and after a
       * close it has cleared the value to 0. A feedback of 0 samples makes
       * the computer send empty packets, and an empty packet stops
       * TinyUSB's receiving for good (audiod_rx_xfer_isr): the output died
       * after 512 packets (64 ms) on the P4. So while the output is closed
       * the value waits at the nominal rate, 16.16 samples per (micro)frame. */
      if (tud_mounted()) {
        const uint32_t per = tud_speed_get() == TUSB_SPEED_HIGH ? 8000U : 1000U;
        (void)tud_audio_n_fb_set(0, ((uint32_t)(STRM_UAC_RATE_HZ / 100U) << 16) / (per / 100U));
      }
    } else if (!out_run) {
      /* Start once the FIFO is at half, where the feedback holds it. */
      if (tud_audio_available() >= CFG_TUD_AUDIO_FUNC_1_EP_OUT_SW_BUF_SZ / 2) out_run = true;
      strm_uac_src_feed(NULL, due_frames, s_out_bits);
    } else {
      const uint32_t due_bytes = due_frames * out_frame;
      uint32_t want = due_bytes;
      const uint16_t have = tud_audio_available();
      if (have < want) {
        taskENTER_CRITICAL(&s_mux);
        s_st.out_underruns++;
        taskEXIT_CRITICAL(&s_mux);
        want = have - have % out_frame;
      }
      /* Whole frames to the sender (strm_uac_src.c), at the Streamer's rate;
       * what did not come is sent as silence, so the time stays right. */
      const uint16_t chunk = (uint16_t)(sizeof(buf) - sizeof(buf) % out_frame);
      uint32_t got = 0;
      while (got < want) {
        const uint16_t n = (uint16_t)(want - got < chunk ? want - got : chunk);
        const uint16_t r = tud_audio_read(buf, n);
        if (r == 0) break;
        got += r;
        strm_uac_src_feed(buf, r / out_frame, s_out_bits);
      }
      if (got < due_bytes) strm_uac_src_feed(NULL, (due_bytes - got) / out_frame, s_out_bits);
      taskENTER_CRITICAL(&s_mux);
      s_st.out_bytes += got;
      if (tud_audio_available() >= CFG_TUD_AUDIO_FUNC_1_EP_OUT_SW_BUF_SZ - CFG_TUD_AUDIO_FUNC_1_EP_OUT_SZ_MAX)
        s_st.out_overruns++;
      taskEXIT_CRITICAL(&s_mux);
      memset(buf, 0, sizeof(buf));
    }
    /* The input: silence up to half the FIFO. */
#if STRM_UAC_MIC
    const bool in_on = s_in_on;
    if (in_on && !in_was) tud_audio_clear_ep_in_ff();
    in_was = in_on;
    if (in_on) {
      tu_fifo_t *ff = tud_audio_get_ep_in_ff();
      const uint16_t half = CFG_TUD_AUDIO_FUNC_1_EP_IN_SW_BUF_SZ / 2;
      const uint16_t frame = (s_in_bits == 24 ? 3U : 2U) * 2U;
      uint16_t level = ff ? tu_fifo_count(ff) : half;
      while (level + frame <= half) {
        uint16_t n = half - level;
        n -= n % frame;
        if (n > sizeof(buf)) n = sizeof(buf) - sizeof(buf) % frame;
        const uint16_t w = tud_audio_write(buf, n);
        if (w == 0) break;
        level += w;
      }
    }
#else
    (void)in_was;
#endif
    if (now - log_us >= UAC_LOG_US) {
      log_us = now;
      strm_uac_status_t st;
      strm_uac_status(&st);
      if (st.out_on || st.in_on) {
        /* Packets lost since the last log: the host sends one every
         * (micro)frame, so the count should grow by 8000 (1000) a second. */
        static uint32_t last_packets, last_gen;
        static int64_t last_packets_us;
        const uint32_t pk = s_rx_packets, gen = s_stream_gen;
        if (last_packets_us && gen != last_gen) {
          ESP_LOGI(TAG, "packets: the output was closed or opened in the last minute, no count");
        } else if (last_packets_us && pk >= last_packets) {
          const double secs = (double)(now - last_packets_us) / 1e6;
          const double per_s = tud_speed_get() == TUSB_SPEED_HIGH ? 8000.0 : 1000.0;
          const double lost = secs * per_s - (double)(pk - last_packets);
          ESP_LOGI(TAG, "packets in the last %.0f s: %" PRIu32 " of about %.0f, so %.1f lost a second",
                   secs, pk - last_packets, secs * per_s, lost > 0 ? lost / secs : 0.0);
        }
        last_packets = pk;
        last_gen = gen;
        last_packets_us = now;
        ESP_LOGI(TAG, "packets by size: %" PRIu32 " smaller, %" PRIu32 " nominal, %" PRIu32 " bigger, %" PRIu32 " empty",
                 s_rx_small, s_rx_nominal, s_rx_big, s_rx_zero);
        ESP_LOGI(TAG, "out %s %u bits, %" PRIu32 " packets (%u..%u B), %" PRIu32 " re-armed, FIFO %u (peak %u) of %u B, %" PRIu64
                      " B taken, %" PRIu32 " under, %" PRIu32 " over; in %s; volume %.1f dB%s",
                 st.out_on ? "on" : "off", (unsigned)st.out_bits, s_rx_packets,
                 (unsigned)(s_rx_min == 0xffff ? 0 : s_rx_min), (unsigned)s_rx_max, s_rearms, (unsigned)tud_audio_available(),
                 (unsigned)s_rx_peak,
                 (unsigned)CFG_TUD_AUDIO_FUNC_1_EP_OUT_SW_BUF_SZ, st.out_bytes, st.out_underruns,
                 st.out_overruns, st.in_on ? "on" : "off", (double)st.volume_db, st.mute ? ", muted" : "");
      }
    }
  }
}

static void event_cb(tinyusb_event_t *e, void *arg) {
  (void)arg;
  if (e->id == TINYUSB_EVENT_ATTACHED || e->id == TINYUSB_EVENT_DETACHED) {
    const bool on = e->id == TINYUSB_EVENT_ATTACHED;
    taskENTER_CRITICAL(&s_mux);
    s_st.mounted = on;
    taskEXIT_CRITICAL(&s_mux);
    if (!on) {
      s_out_on = false;
      s_in_on = false;
    }
    ESP_LOGI(TAG, "%s", on ? "a computer configured the sound card" : "the computer let go of the sound card");
  }
}

esp_err_t strm_uac_start(void) {
  if (settings_get_device_name(s_product, sizeof(s_product)) != ESP_OK || !s_product[0])
    strlcpy(s_product, "AirPlay Streamer", sizeof(s_product));
  uint8_t mac[6] = {0};
  (void)esp_read_mac(mac, ESP_MAC_BASE);
  snprintf(s_serial, sizeof(s_serial), "%02X%02X%02X%02X%02X%02X", mac[0], mac[1], mac[2], mac[3], mac[4],
           mac[5]);
  tinyusb_config_t cfg = {
#if CFG_TUD_MAX_SPEED == OPT_MODE_HIGH_SPEED
      .port = TINYUSB_PORT_HIGH_SPEED_0,
#else
      .port = TINYUSB_PORT_FULL_SPEED_0,
#endif
      .phy = {.skip_setup = false, .self_powered = false, .vbus_monitor_io = -1},
      /* Core 1, as esp_tinyusb has it by default: TinyUSB's interrupt is
       * allocated on the core its task starts on, and at high speed it must
       * arm the output endpoint again within 125 us. On core 0, beside the
       * Wi-Fi (SDIO), the relay and the encoder, about 5 packets a second
       * were lost: a sine from the Mac arrived with jumps, a crackle. */
      .task = {.size = 4096, .priority = 5, .xCoreID = 1},
      .descriptor =
          {
              .device = &k_device,
              .string = s_strings,
              .string_count = STR_COUNT,
              .full_speed_config = k_config_fs,
#if CFG_TUD_MAX_SPEED == OPT_MODE_HIGH_SPEED
              .qualifier = &k_qualifier,
              .high_speed_config = k_config_hs,
#endif
          },
      .event_cb = event_cb,
  };
  esp_err_t err = strm_uac_src_init();
  if (err != ESP_OK) {
    ESP_LOGE(TAG, "the sender to the speakers did not start: %s", esp_err_to_name(err));
    return err;
  }
  err = tinyusb_driver_install(&cfg);
  if (err != ESP_OK) {
    ESP_LOGE(TAG, "TinyUSB did not start: %s", esp_err_to_name(err));
    return err;
  }
  if (xTaskCreatePinnedToCore(uac_task, "usb_card", UAC_TASK_STACK, NULL, UAC_TASK_PRIORITY, NULL,
                              UAC_TASK_CORE) != pdPASS)
    return ESP_ERR_NO_MEM;
  taskENTER_CRITICAL(&s_mux);
  s_st.started = true;
  taskEXIT_CRITICAL(&s_mux);
  ESP_LOGI(TAG, "USB sound card \"%s\": %u Hz, out %s, %s", s_product, (unsigned)STRM_UAC_RATE_HZ,
           STRM_UAC_OUT_24 ? "24/16 bits" : "16 bits", STRM_UAC_MIC ? "in 24/16 bits" : "no input");
  return ESP_OK;
}

void strm_uac_status(strm_uac_status_t *out) {
  taskENTER_CRITICAL(&s_mux);
  *out = s_st;
  taskEXIT_CRITICAL(&s_mux);
  out->out_on = s_out_on;
  out->in_on = s_in_on;
  out->out_bits = s_out_bits;
  out->in_bits = s_in_bits;
  out->mute = s_mute != 0;
  out->volume_db = (float)s_volume / 256.0f;
}
