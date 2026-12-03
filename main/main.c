/* Surround Streamer firmware: the AirPlay receiver the Apple TV plays to. */
#include "sound_engine.h"
#include "homekit_reset.h"
#include "ap2_pairings.h"
#include "audio_diag.h"
#include "amp_control.h"
#include "strm_fw.h"
#include "strm_local_volume.h"
#if CONFIG_STREAMER_PLAYER_BENCH
#include "strm_bench.h"
#endif
#if CONFIG_STREAMER_USB_PLAYER_USB
#include "strm_usb.h"
#if CONFIG_STREAMER_USB_AUDIO
#include "strm_uac.h"
#endif
#endif
#include "apple_clock.h"
#include "strm_speakers.h"
#include "ap2_hap.h"
#include "log_stream.h"
#include "led.h"
#include "mdns_airplay.h"
#include "nvs_flash.h"
#include "rtsp_server.h"
#include "playback_buttons.h"
#include "settings.h"
#include "sync_pulse.h"
#include "web_server.h"
#include "wifi.h"
#ifdef CONFIG_ESP_HOSTED_HOST
#include "strm_c6_fw.h"
#include "strm_c6_time.h"
#endif
#include "esp_app_desc.h"
#include "esp_log.h"
#include "esp_heap_caps.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

static const char *TAG = "main";
#ifdef CONFIG_AIRPLAY_HOMEKIT
/* Runs under the RTSP lock (pairings change only through RTSP). The RTSP
 * server publishes the new status flags itself, after its reply. */
static void homekit_changed(bool paired) {
  ESP_LOGI(TAG, "HomeKit: %s a home", paired ? "added to" : "removed from");
}
#endif

static void log_memory_state(const char *where) {
  ESP_LOGI(TAG,
           "MEM %s internalFree=%u KiB internalLargest=%u KiB internalMin=%u KiB "
           "psramFree=%u KiB psramLargest=%u KiB psramMin=%u KiB",
           where,
           (unsigned)(heap_caps_get_free_size(MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT) / 1024U),
           (unsigned)(heap_caps_get_largest_free_block(MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT) / 1024U),
           (unsigned)(heap_caps_get_minimum_free_size(MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT) / 1024U),
           (unsigned)(heap_caps_get_free_size(MALLOC_CAP_SPIRAM) / 1024U),
           (unsigned)(heap_caps_get_largest_free_block(MALLOC_CAP_SPIRAM) / 1024U),
           (unsigned)(heap_caps_get_minimum_free_size(MALLOC_CAP_SPIRAM) / 1024U));
}
static void print_firmware_banner(void) {
  const esp_app_desc_t *app = esp_app_get_description();
  ESP_LOGI(TAG, "============================================================");
  ESP_LOGI(TAG, "FIRMWARE: %s", app ? app->project_name : "airplay-esp32");
  ESP_LOGI(TAG, "VERSION: %s", app ? app->version : "unknown");
  ESP_LOGI(TAG, "BUILD: %s %s", __DATE__, __TIME__);
  ESP_LOGI(TAG, "IDF: %s", app ? app->idf_ver : "unknown");
  ESP_LOGI(TAG, "ROLE: Surround Streamer (no decoder, no I2S output)");
  ESP_LOGI(TAG, "CORE PLAN: Core0=RTSP/PTP; Core1=WiFi/LwIP + buffered audio relay + status/LED/log");
  ESP_LOGI(TAG, "============================================================");
}

/* The PTP sockets join 224.0.1.129, which needs an interface with an
 * address: the station's, or the setup access point's (192.168.4.1). Where
 * the radio is a co-processor (P4 + C6) the access point comes up later, over
 * RPC, and may not be up yet here; so the start is tried again for up to 10 s
 * (a failed try leaves nothing behind). */
static esp_err_t apple_clock_start_when_ready(void) {
  esp_err_t err = apple_clock_start();
  for (int i = 0; err == ESP_FAIL && i < 40; i++) {
    vTaskDelay(pdMS_TO_TICKS(250));
    err = apple_clock_start();
  }
  return err;
}

void app_main(void) {
#ifdef CONFIG_ESP_HOSTED_HOST
  /* First: the C6 (reset as ESP-Hosted starts) must not send its first time
   * pulse edge before the capture is set up. Without it the Streamer runs,
   * the speakers just get no TIME. The Apple clock then takes each Sync's
   * time from the C6's record of it, where there is one. */
  if (strm_c6_time_start() == ESP_OK) apple_clock_set_rx_time_hook(strm_c6_time_ptp_rx);
#endif
  print_firmware_banner();
  log_memory_state("boot");
  ESP_ERROR_CHECK(amp_control_init());

  esp_err_t e = nvs_flash_init();
  if (e == ESP_ERR_NVS_NO_FREE_PAGES || e == ESP_ERR_NVS_NEW_VERSION_FOUND) {
    ESP_ERROR_CHECK(nvs_flash_erase());
    e = nvs_flash_init();
  }
  ESP_ERROR_CHECK(e);
#ifdef CONFIG_ESP_HOSTED_HOST
  /* Does the C6 run the firmware this build carries? If not, it is
   * installed, and the Streamer restarts with the C6. */
  (void)strm_c6_fw_start();
#endif
  ESP_ERROR_CHECK(settings_init());
  strm_local_volume_init();
  ESP_ERROR_CHECK(log_stream_init());

  const bool provisioning_only = !settings_has_wifi_credentials();

  wifi_init_apsta(NULL, NULL);
  ESP_ERROR_CHECK(web_server_start(80));

  if (provisioning_only || !wifi_wait_connected(30000)) {
    ESP_LOGW(TAG,
             "STA not connected; captive WiFi setup remains available at 192.168.4.1");
  } else {
    ESP_LOGI(TAG, "WiFi connected");
  }
  log_memory_state("post-wifi");

  /* Optional diagnostics must exist before PTP/audio init so category-owned
   * startup events are captured by the low-priority worker. This is a no-op
   * when diagnostics are disabled or no category is selected. */
  (void)AUDIO_DIAG_INIT();
  ESP_ERROR_CHECK(apple_clock_start_when_ready());
  e = ap2_hap_identity_init();
  if (e != ESP_OK) {
    ESP_LOGE(TAG, "AirPlay identity/pairings unavailable (%s); web HomeKit reset remains available",
             esp_err_to_name(e));
    homekit_reset_mark_ready();
    return;
  }
  led_init();

  if (provisioning_only) {
    /* First-time setup needs Wi-Fi scan headroom, not a dormant 6 MiB audio
     * FIFO. Saving Wi-Fi already restarts the ESP, so defer the entire AirPlay
     * runtime until that normal connected boot. */
    ESP_LOGI(TAG,
             "WiFi provisioning mode: audio engine deferred until credentials are saved and device restarts");
    log_memory_state("setup-ready");
  } else {
    ESP_ERROR_CHECK(sound_engine_init());
    log_memory_state("post-audio-init");
    /* Sync test pulse (off unless enabled in menuconfig). */
    esp_err_t pulse_err = sync_pulse_start();
    if (pulse_err != ESP_OK) {
      ESP_LOGW(TAG, "Sync test pulse unavailable: %s", esp_err_to_name(pulse_err));
    }
    mdns_airplay_init();
#ifdef CONFIG_AIRPLAY_HOMEKIT
    ap2_pairings_set_changed_cb(homekit_changed);
#endif
    ESP_ERROR_CHECK(rtsp_server_start());
    /* Speaker firmware to hand out; without it speakers update by hand. */
    (void)strm_fw_init();
    /* Without the listener AirPlay still works; speakers just cannot join. */
#if CONFIG_STREAMER_PLAYER_BENCH
    strm_bench_start(); /* the player's measurements, off by default */
#endif
#if CONFIG_STREAMER_USB_PLAYER_USB
#if CONFIG_STREAMER_USB_AUDIO
    /* The port is the drive's or the sound card's, as saved (strm_uac.h). */
    if (strm_usb_port_mode() == STRM_USB_PORT_CARD) {
      strm_usb_set_card();
      if (strm_uac_start() != ESP_OK) ESP_LOGE(TAG, "USB sound card unavailable");
    } else
#endif
    if (strm_usb_start() != ESP_OK) ESP_LOGE(TAG, "USB host unavailable: the player has no drive");
#endif
    esp_err_t strm_err = strm_speakers_start();
    if (strm_err != ESP_OK) {
      ESP_LOGE(TAG, "Speaker control link unavailable: %s", esp_err_to_name(strm_err));
    }
    esp_err_t buttons_err = playback_buttons_init();
    if (buttons_err != ESP_OK) {
      ESP_LOGW(TAG, "Playback buttons unavailable: %s", esp_err_to_name(buttons_err));
    }
  }

  const esp_app_desc_t *app = esp_app_get_description();
  const char *fw_version = app ? app->version : "unknown";
  char ip[32] = {0};
  if (wifi_get_ip_str(ip, sizeof(ip)) == ESP_OK) {
    ESP_LOGI(TAG, "Surround Streamer %s ready; Web UI / WiFi scan / logs / OTA: http://%s/",
             fw_version, ip);
  } else {
    ESP_LOGI(TAG, "Surround Streamer %s ready; setup UI: http://192.168.4.1/",
             fw_version);
  }

  homekit_reset_mark_ready();

  /* All services own their workers. Return so IDF frees the main stack. */
}
