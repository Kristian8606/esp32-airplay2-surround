/* /api/amp: the speaker page's Amplifier card (docs/tas5805m-amplifier.md). Only in builds with CONFIG_SPK_AMP_TAS5805M; without it the
 * route does not exist and the page hides the card.
 *
 * GET: the amplifier's state. POST (admin), one action per request:
 *   {"amplifier":"tas"|"dac"}         save, then restart
 *   {"pbtl":true|false}               save, then restart
 *   {"modulation":"BD"|"1SPW"}        save, then restart
 *   {"level_pct":1..100}              save and apply
 *   {"pvdd_mv":0|4500..26400}         save and apply (0 = the build's)
 *   {"full_gain":true|false}          save and apply, the level kept as loud
 *   {"retry":true}                    three more attempts, no restart
 *   {"clear":true}                    clear the faults and the counts */

#include "web_amp.h"

#include <math.h>
#include <stdbool.h>
#include <stdio.h>
#include <string.h>

#include "aac_decoder.h"
#include "amp_backend.h"
#include "amp_tas5805m.h"
#include "audio_eq.h"
#include "cJSON.h"
#include "esp_log.h"
#include "esp_system.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "web_server_internal.h"

static const char *TAG = "web_amp";

#define RESTART_DELAY_MS 600

static const char *state_name(uint8_t s) {
  switch (s) {
    case 0: return "Deep sleep";
    case 1: return "Sleep";
    case 2: return "Hi-Z";
    case 3: return "Play";
    default: return "-";
  }
}

/* The silence the fault bits do not explain, and what to do. */
static void add_problem(cJSON *r, const amp_tas_info_t *i) {
  char text[112];
  switch (i->problem) {
    case AMP_TAS_PROBLEM_I2C:
      snprintf(text, sizeof(text), "It stopped answering on I2C. Check its "
               "wiring and supply, then restart the speaker.");
      break;
    case AMP_TAS_PROBLEM_CONFIG:
      snprintf(text, sizeof(text), "Its settings could not be written over "
               "I2C. It tries again when playback starts.");
      break;
    case AMP_TAS_PROBLEM_NOT_PLAYING:
      snprintf(text, sizeof(text), "It should play, but is in %s. Clear the "
               "faults, or restart the speaker.", state_name(i->state));
      break;
    default:
      return;
  }
  cJSON_AddStringToObject(r, "problem", text);
}

static void add_faults(cJSON *r, const amp_tas_info_t *i) {
  cJSON *a = cJSON_AddArrayToObject(r, "active");
  const uint8_t *f = i->faults;
  if (f[0] & 0x0CU) cJSON_AddItemToArray(a, cJSON_CreateString("DC on the output"));
  if (f[0] & 0x03U) cJSON_AddItemToArray(a, cJSON_CreateString("Over-current"));
  if ((f[1] & 0x04U) && i->clocks) cJSON_AddItemToArray(a, cJSON_CreateString("Clock error"));
  if (f[1] & 0x02U) cJSON_AddItemToArray(a, cJSON_CreateString("PVDD over-voltage"));
  if (f[1] & 0x01U) cJSON_AddItemToArray(a, cJSON_CreateString("PVDD under-voltage"));
  if (f[2] & 0x01U) cJSON_AddItemToArray(a, cJSON_CreateString("Over-temperature shutdown"));
  if (f[3] & 0x04U) cJSON_AddItemToArray(a, cJSON_CreateString("Over-temperature warning"));
  cJSON *c = cJSON_AddObjectToObject(r, "counts");
  cJSON_AddNumberToObject(c, "dc", i->count[AMP_TAS_COUNT_DC]);
  cJSON_AddNumberToObject(c, "over_current", i->count[AMP_TAS_COUNT_OC]);
  cJSON_AddNumberToObject(c, "clock", i->count[AMP_TAS_COUNT_CLOCK]);
  cJSON_AddNumberToObject(c, "pvdd_over", i->count[AMP_TAS_COUNT_PVDD_OV]);
  cJSON_AddNumberToObject(c, "pvdd_under", i->count[AMP_TAS_COUNT_PVDD_UV]);
  cJSON_AddNumberToObject(c, "over_temperature", i->count[AMP_TAS_COUNT_OTSD]);
  cJSON_AddNumberToObject(c, "temperature_warning", i->count[AMP_TAS_COUNT_OTW]);
}

static cJSON *amp_json(void) {
  amp_tas_info_t i;
  amp_tas5805m_info(&i);
  cJSON *r = cJSON_CreateObject();
  cJSON_AddBoolToObject(r, "success", true);
  /* This route runs only with the TAS backend chosen; with "I2S DAC +
   * amplifier" saved the card still shows, to switch back. */
  cJSON_AddStringToObject(r, "amplifier", amp_tas5805m_selected() ? "tas" : "dac");
  cJSON_AddBoolToObject(r, "found", i.found);
  cJSON_AddBoolToObject(r, "failed", i.failed);
  cJSON_AddBoolToObject(r, "retrying", i.retrying);
  cJSON_AddBoolToObject(r, "configured", i.configured);
  cJSON_AddBoolToObject(r, "powered", i.powered);
  cJSON_AddBoolToObject(r, "clocks", i.clocks);
  if (i.found) {
    char addr[8];
    snprintf(addr, sizeof(addr), "0x%02X", i.addr);
    cJSON_AddStringToObject(r, "address", addr);
  }
  cJSON_AddStringToObject(r, "state", i.found ? state_name(i.state) : "-");
  cJSON_AddNumberToObject(r, "level_pct", i.level_pct);
  cJSON_AddNumberToObject(r, "level_db", i.level_half_db / 2.0);
  cJSON_AddNumberToObject(r, "max_db", i.max_half_db / 2.0);
  /* 0 dBFS at AGAIN 0 dB is 29.5 V peak (7.3.8.1). */
  cJSON_AddNumberToObject(r, "peak_v",
                          round(29.5 * pow(10.0, i.level_half_db / 40.0) * 100.0) / 100.0);
  cJSON_AddNumberToObject(r, "again", i.again);
  cJSON_AddNumberToObject(r, "dig_vol", i.dig_vol);
  cJSON_AddNumberToObject(r, "pvdd_mv", i.pvdd_mv);
  cJSON_AddNumberToObject(r, "pvdd_build_mv", i.pvdd_build_mv);
  cJSON_AddBoolToObject(r, "pvdd_saved", i.pvdd_saved);
  cJSON_AddBoolToObject(r, "full_gain", i.full_gain);
  cJSON_AddBoolToObject(r, "pbtl", i.pbtl);
  cJSON_AddStringToObject(r, "modulation", i.modulation ? "1SPW" : "BD");
  cJSON_AddBoolToObject(r, "error", i.error || i.failed);
  cJSON_AddBoolToObject(r, "warning", i.warning);
  if (i.fault_pin >= 0) cJSON_AddBoolToObject(r, "fault_pin_low", i.fault_pin == 0);
  add_problem(r, &i);
  add_faults(r, &i);
  return r;
}

static esp_err_t amp_get_handler(httpd_req_t *req) {
  web_send_json(req, amp_json());
  return ESP_OK;
}

/* PBTL plays one channel: not with two channels in use. NULL: it may. */
static const char *pbtl_refused(void) {
  audio_eq_outputs_t o;
  audio_eq_get_outputs(&o);
  if (o.biamp)
    return "The outputs drive a woofer and a tweeter (Bi-amp), and PBTL plays one channel";
  if (aac_decoder_get_second() != AAC_SPEAKER_NONE)
    return "The board drives two speakers, and PBTL plays one channel. "
           "Set one speaker on the Streamer's page first";
  return NULL;
}

static esp_err_t amp_post_handler(httpd_req_t *req) {
  if (!web_admin_ok(req)) return ESP_OK;
  char b[128];
  if (web_recv_json(req, b, sizeof(b)) != ESP_OK) {
    httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST, "Invalid body");
    return ESP_FAIL;
  }
  cJSON *j = cJSON_Parse(b);
  esp_err_t e = ESP_ERR_INVALID_ARG;
  bool restart = false;
  const char *what = "", *refused = NULL;
  cJSON *v;
  long n;
  if (j && (v = cJSON_GetObjectItem(j, "amplifier")) && cJSON_IsString(v)) {
    const bool tas = strcmp(v->valuestring, "tas") == 0;
    /* the TAS comes back as it was saved, which may be PBTL */
    if (tas && amp_tas5805m_saved_pbtl()) refused = pbtl_refused();
    if (!refused && (tas || strcmp(v->valuestring, "dac") == 0)) {
      e = amp_tas5805m_save_setup(tas, -1, -1);
      restart = true;
      what = tas ? "amplifier: TAS5805M" : "amplifier: I2S DAC + amplifier";
    }
  } else if (j && (v = cJSON_GetObjectItem(j, "pbtl")) && cJSON_IsBool(v)) {
    if (cJSON_IsTrue(v)) refused = pbtl_refused();
    if (!refused) {
      e = amp_tas5805m_save_setup(true, cJSON_IsTrue(v) ? 1 : 0, -1);
      restart = true;
      what = cJSON_IsTrue(v) ? "PBTL" : "BTL";
    }
  } else if (j && (v = cJSON_GetObjectItem(j, "modulation")) && cJSON_IsString(v)) {
    const bool spw = strcmp(v->valuestring, "1SPW") == 0;
    if (spw || strcmp(v->valuestring, "BD") == 0) {
      e = amp_tas5805m_save_setup(true, -1, spw ? 1 : 0);
      restart = true;
      what = spw ? "modulation 1SPW" : "modulation BD";
    }
  } else if (j && (v = cJSON_GetObjectItem(j, "level_pct")) &&
             web_json_int(v, 1.0, 1, 100, &n)) {
    e = amp_tas5805m_set_level((int32_t)n);
    what = "level";
  } else if (j && (v = cJSON_GetObjectItem(j, "pvdd_mv")) &&
             web_json_int(v, 1.0, 0, 26400, &n)) {
    e = amp_tas5805m_set_pvdd((int32_t)n);
    what = "PVDD";
  } else if (j && (v = cJSON_GetObjectItem(j, "full_gain")) && cJSON_IsBool(v)) {
    e = amp_tas5805m_set_full_gain(cJSON_IsTrue(v));
    what = cJSON_IsTrue(v) ? "full gain" : "normal gain";
  } else if (j && (v = cJSON_GetObjectItem(j, "retry")) && cJSON_IsTrue(v)) {
    e = amp_tas5805m_retry();
    what = "try again";
  } else if (j && (v = cJSON_GetObjectItem(j, "clear")) && cJSON_IsTrue(v)) {
    e = amp_tas5805m_clear_faults();
    what = "clear faults";
  }
  if (j) cJSON_Delete(j);

  cJSON *r = amp_json();
  cJSON_ReplaceItemInObject(r, "success", cJSON_CreateBool(e == ESP_OK));
  if (e != ESP_OK) {
    cJSON_AddStringToObject(r, "error", refused ? refused
                                        : e == ESP_ERR_INVALID_ARG
                                            ? "invalid value"
                                            : esp_err_to_name(e));
  }
  cJSON_AddBoolToObject(r, "restarting", e == ESP_OK && restart);
  web_send_json(req, r);
  if (e == ESP_OK) ESP_LOGI(TAG, "%s%s", what, restart ? "; restarting" : "");
  if (e == ESP_OK && restart) {
    vTaskDelay(pdMS_TO_TICKS(RESTART_DELAY_MS));
    esp_restart();
  }
  return ESP_OK;
}

void web_amp_register(httpd_handle_t server) {
  const httpd_uri_t get = {.uri = "/api/amp", .method = HTTP_GET,
                           .handler = amp_get_handler};
  const httpd_uri_t post = {.uri = "/api/amp", .method = HTTP_POST,
                            .handler = amp_post_handler};
  ESP_ERROR_CHECK(httpd_register_uri_handler(server, &get));
  ESP_ERROR_CHECK(httpd_register_uri_handler(server, &post));
}
