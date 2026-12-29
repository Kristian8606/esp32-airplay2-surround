/* The Streamer's own pages and APIs: the speakers page, and play/pause and
 * volume of the current AirPlay sender. */
#include "web_server_internal.h"
#include "homekit_reset.h"

#include <inttypes.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "airplay_identity.h"
#include "airplay_log.h"
#include "cJSON.h"
#include "esp_http_client.h"
#include "esp_http_server.h"
#include "mdns.h"
#include "cal_chirp.h"
#if CONFIG_STREAMER_AIRPLAY_ARTWORK
#include "strm_airplay_artwork.h"
#endif
#if CONFIG_STREAMER_AIRPLAY_TITLE
#include "strm_airplay_title.h"
#endif
#include "strm_calib.h"
#include "strm_mic.h"
#include "strm_fw.h"
#include "strm_radio.h"
#include "strm_rew.h"
#include "strm_roomeq_store.h"
#if CONFIG_STREAMER_USB_PLAYER
#include "strm_player.h"
#endif
#include "strm_speakers.h"
#include "surround_route.h"
#include "settings.h"
#ifdef CONFIG_ESP_HOSTED_HOST
#include "strm_c6_fw.h"
#endif
#include "sound_engine.h"
#include "rtsp_remote.h"
#include "rtsp_server.h"

extern const uint8_t web_speakers_start[] asm("_binary_web_speakers_html_start");
extern const uint8_t web_speakers_end[] asm("_binary_web_speakers_html_end");
extern const uint8_t web_roomeq_start[] asm("_binary_web_roomeq_html_start");
extern const uint8_t web_roomeq_end[] asm("_binary_web_roomeq_html_end");

static esp_err_t speakers_page_handler(httpd_req_t *req) {
  return web_serve_page(req, web_speakers_start, web_speakers_end);
}

/* The speakers page is the Streamer's home page; /speakers keeps working. */
esp_err_t web_role_home(httpd_req_t *req) { return speakers_page_handler(req); }

static esp_err_t roomeq_page_handler(httpd_req_t *req) {
  return web_serve_page(req, web_roomeq_start, web_roomeq_end);
}
/* ---- Streamer: the Surround speakers and their own settings ---- */
/* What the last applied Calibrate measured of the speaker with this id, whether
 * its EQ was saved since (Room EQ's Step 2), and where that EQ came from
 * (Room EQ, REW, cleared) and when. */
static void speaker_kept_json(cJSON *o, const uint8_t id[6]) {
  float dist = 0.0f;
  bool eq_after = false;
  if (strm_calib_speaker_cal(id, &dist, &eq_after)) {
    cJSON_AddNumberToObject(o, "distance_m", roundf(dist * 100.0f) / 100.0f);
    cJSON_AddBoolToObject(o, "eq_after_cal", eq_after);
  }
  uint8_t eq_src = STRM_EQ_SRC_NONE;
  int64_t eq_t = 0;
  if (strm_calib_eq_source(id, &eq_src, &eq_t)) {
    static const char *const names[] = {"", "roomeq", "rew", "cleared"};
    cJSON_AddStringToObject(o, "eq_src", names[eq_src <= STRM_EQ_SRC_CLEARED ? eq_src : 0]);
    if (eq_t > 0) cJSON_AddNumberToObject(o, "eq_t", (double)eq_t);
  }
}

static esp_err_t speakers_get_handler(httpd_req_t *req) {
  static strm_speaker_info_t list[SURROUND_MAX_SPEAKERS]; /* httpd task only */
  const size_t n = strm_speakers_list(list);
  cJSON *r = cJSON_CreateObject();
  cJSON_AddBoolToObject(r, "success", true);
  /* the subwoofer's Front speakers setting (strm_speakers.h) */
  cJSON_AddBoolToObject(r, "front_hp", strm_speakers_front_hp());
  /* the subwoofer's alignment from Room EQ, kept by Calibrate */
  int32_t align_us = 0;
  if (strm_speakers_sub_align(&align_us))
    cJSON_AddNumberToObject(r, "sub_align_ms", align_us / 1000.0);
  cJSON *arr = cJSON_AddArrayToObject(r, "speakers");
  for (size_t i = 0; arr && i < n; ++i) {
    const strm_speaker_info_t *sp = &list[i];
    strm_calib_follow_roles(sp);
    cJSON *o = cJSON_CreateObject();
    char mac[18];
    snprintf(mac, sizeof(mac), "%02x:%02x:%02x:%02x:%02x:%02x", sp->mac[0],
             sp->mac[1], sp->mac[2], sp->mac[3], sp->mac[4], sp->mac[5]);
    cJSON_AddStringToObject(o, "name", sp->name);
    cJSON_AddStringToObject(o, "ip", sp->ip);
    cJSON_AddStringToObject(o, "mac", mac);
    cJSON_AddStringToObject(o, "firmware", sp->firmware);
    if (sp->fw_update) cJSON_AddStringToObject(o, "fw_update", sp->fw_update);
    cJSON_AddStringToObject(o, "state", sp->state);
    cJSON_AddBoolToObject(o, "audio", sp->audio);
    if (sp->config_valid) {
      cJSON_AddNumberToObject(o, "channel", sp->config.channel);
      cJSON_AddNumberToObject(o, "trim_db", sp->config.trim_db10 / 10.0);
      cJSON_AddNumberToObject(o, "delay_ms", sp->config.delay_us / 1000.0);
      cJSON_AddBoolToObject(o, "multichannel", sp->config.multichannel != 0U);
      cJSON_AddNumberToObject(o, "lowpass_hz", sp->config.lowpass_hz);
      cJSON_AddNumberToObject(o, "lfe_gain_db", sp->config.lfe_gain_db);
      cJSON_AddBoolToObject(o, "invert", sp->config.invert != 0U);
      cJSON_AddNumberToObject(o, "highpass_hz", sp->config.highpass_hz);
    }
    /* Two speakers on one board: "pairs" = this firmware can, "second" = the
     * right output's own role, level and delay (the ones above: the left's). */
    const bool pair = sp->outputs_valid && sp->outputs.second != SURROUND_ROLE_NONE;
    if (sp->outputs_valid) {
      cJSON_AddBoolToObject(o, "pairs", true);
      cJSON_AddBoolToObject(o, "biamp", (sp->outputs.flags & SURROUND_OUTPUTS_BIAMP) != 0U);
      if (sp->outputs.flags & SURROUND_OUTPUTS_SILENT)
        cJSON_AddBoolToObject(o, "outputs_silent", true);
      if (sp->outputs.flags & SURROUND_OUTPUTS_EQ_LOST) cJSON_AddBoolToObject(o, "eq_lost", true);
      if (sp->outputs.flags & SURROUND_OUTPUTS_PBTL) cJSON_AddBoolToObject(o, "pbtl", true);
    }
    if (pair) {
      cJSON_AddNumberToObject(o, "second", sp->outputs.second);
      cJSON_AddNumberToObject(o, "second_trim_db", sp->outputs.trim_db10 / 10.0);
      cJSON_AddNumberToObject(o, "second_delay_ms", sp->outputs.delay_us / 1000.0);
    }
    speaker_kept_json(o, sp->mac);
    /* Each of the two by itself, for calibration, Room EQ and REW: "mac" is
     * the speaker's id there (strm_speakers.h). */
    if (strm_info_pair(sp)) {
      cJSON *each = cJSON_AddArrayToObject(o, "each");
      for (int k = 0; each && k < 2; ++k) {
        cJSON *e = cJSON_CreateObject();
        uint8_t id[6];
        strm_info_id(sp, k, id);
        snprintf(mac, sizeof(mac), "%02x:%02x:%02x:%02x:%02x:%02x", id[0], id[1], id[2], id[3],
                 id[4], id[5]);
        cJSON_AddStringToObject(e, "mac", mac);
        cJSON_AddStringToObject(e, "out", k ? "R" : "L");
        cJSON_AddNumberToObject(e, "channel", k ? sp->outputs.second : sp->config.channel);
        cJSON_AddNumberToObject(e, "trim_db",
                                (k ? sp->outputs.trim_db10 : sp->config.trim_db10) / 10.0);
        cJSON_AddNumberToObject(e, "delay_ms",
                                (k ? sp->outputs.delay_us : sp->config.delay_us) / 1000.0);
        speaker_kept_json(e, id);
        cJSON_AddItemToArray(each, e);
      }
    }
    if (sp->status_valid) {
      const surround_status_t *st = &sp->status;
      /* The speaker's amplifier (TAS5805M builds): silent with an error,
       * a warning; its own page (#amp) has the details. */
      if (st->flags & SURROUND_STATUS_AMP_FAULT) cJSON_AddBoolToObject(o, "amp_fault", true);
      if (st->flags & SURROUND_STATUS_AMP_WARN) cJSON_AddBoolToObject(o, "amp_warn", true);
      if (st->rssi_dbm < 0) cJSON_AddNumberToObject(o, "rssi", st->rssi_dbm);
      cJSON *pb = cJSON_AddObjectToObject(o, "playback");
      cJSON_AddBoolToObject(pb, "active", (st->flags & SURROUND_STATUS_ACTIVE) != 0U);
      cJSON_AddBoolToObject(pb, "playing", (st->flags & SURROUND_STATUS_PLAYING) != 0U);
      cJSON_AddBoolToObject(pb, "time", (st->flags & SURROUND_STATUS_TIME) != 0U);
      cJSON_AddStringToObject(pb, "stream",
                              st->stream_type == SURROUND_STREAM_REALTIME ? "realtime"
                              : st->stream_type == SURROUND_STREAM_BUFFERED ? "buffered"
                                                                            : "none");
      cJSON_AddStringToObject(pb, "codec", st->codec);
      cJSON_AddNumberToObject(pb, "sample_rate", st->sample_rate);
      cJSON_AddNumberToObject(pb, "bits", st->bits);
      cJSON_AddNumberToObject(pb, "channels", st->stream_channels);
      if (st->flags & SURROUND_STATUS_MC) {
        cJSON_AddNumberToObject(pb, "output_channel", st->output_channel);
        cJSON_AddStringToObject(pb, "label", st->label);
      }
#if CONFIG_STREAMER_USB_PLAYER
      /* the Streamer's player: the channels of a 5.1/7.1 file the board's lane carries */
      else if (sp->config_valid && (st->flags & SURROUND_STATUS_ACTIVE)) {
        int ch = 0, oc = -1;
        char lb[24];
        if (strm_player_lane_status(sp->config.channel,
                                    pair ? sp->outputs.second : SURROUND_ROLE_NONE, &ch, &oc, lb,
                                    sizeof(lb))) {
          cJSON_ReplaceItemInObject(pb, "channels", cJSON_CreateNumber(ch));
          cJSON_AddNumberToObject(pb, "output_channel", oc);
          cJSON_AddStringToObject(pb, "label", lb);
        }
      }
#endif
      if (st->flags & SURROUND_STATUS_SYNC) {
        cJSON_AddNumberToObject(pb, "sync_ms", st->sync_us / 1000.0);
        cJSON_AddNumberToObject(pb, "i2s_ppm", st->servo_ppm);
      }
      if (st->fifo_capacity_kib) {
        cJSON_AddNumberToObject(pb, "fifo_kib", st->fifo_used_kib);
        cJSON_AddNumberToObject(pb, "fifo_capacity_kib", st->fifo_capacity_kib);
      }
      cJSON_AddNumberToObject(pb, "tsf_rms_us", st->tsf_rms_ns10 / 100.0);
    }
    cJSON_AddItemToArray(arr, o);
  }
  web_send_json(req, r);
  return ESP_OK;
}
static bool parse_mac(const char *s, uint8_t mac[6]) {
  unsigned v[6];
  if (!s || sscanf(s, "%2x:%2x:%2x:%2x:%2x:%2x", &v[0], &v[1], &v[2], &v[3],
                   &v[4], &v[5]) != 6)
    return false;
  for (int i = 0; i < 6; ++i) mac[i] = (uint8_t)v[i];
  return true;
}
/* A level or delay of the page, in the protocol's units; false = out of range. */
static bool parse_trim(const cJSON *v, int16_t *db10) {
  const double d = cJSON_IsNumber(v) ? v->valuedouble : 1.0;
  if (!(d >= SURROUND_TRIM_MIN_DB10 / 10.0 && d <= SURROUND_TRIM_MAX_DB10 / 10.0)) return false;
  *db10 = (int16_t)lround(d * 10.0);
  return true;
}
static bool parse_delay(const cJSON *v, int32_t *us) {
  const double d = cJSON_IsNumber(v) ? v->valuedouble : -1.0;
  if (!(d >= SURROUND_DELAY_MIN_US / 1000.0 && d <= SURROUND_DELAY_MAX_US / 1000.0)) return false;
  *us = (int32_t)lround(d * 1000.0);
  return true;
}
/* Two speakers on one board: "second" with every value of both outputs.
 * Returns what is wrong, or NULL; *e is the result to report. */
static const char *set_outputs(const cJSON *j, const uint8_t mac[6], esp_err_t *e) {
  const cJSON *ch = cJSON_GetObjectItem(j, "channel");
  const cJSON *second = cJSON_GetObjectItem(j, "second");
  int16_t trim = 0, trim2 = 0;
  int32_t delay = 0, delay2 = 0;
  if (!cJSON_IsNumber(ch) || !cJSON_IsNumber(second) || ch->valueint < 0 ||
      ch->valueint > 7 || second->valueint < 0 || second->valueint > 7)
    return "channel, second: 0 .. 7";
  if (!parse_trim(cJSON_GetObjectItem(j, "trim_db"), &trim) ||
      !parse_trim(cJSON_GetObjectItem(j, "second_trim_db"), &trim2))
    return "trim_db, second_trim_db: -30 .. 0";
  if (!parse_delay(cJSON_GetObjectItem(j, "delay_ms"), &delay) ||
      !parse_delay(cJSON_GetObjectItem(j, "second_delay_ms"), &delay2))
    return "delay_ms, second_delay_ms: 0 .. 50";
  const surround_set_outputs_t m = {
      .channel = (int8_t)ch->valueint,
      .second = (int8_t)second->valueint,
      .trim_db10 = trim,
      .second_trim_db10 = trim2,
      .delay_us = delay,
      .second_delay_us = delay2,
  };
  if (!surround_pair_valid(m.channel, m.second))
    return "two speakers: both fronts, both surrounds, or a surround and the top of its side";
  *e = strm_speakers_set_outputs(mac, &m);
  return *e == ESP_OK                  ? NULL
         : *e == ESP_ERR_NOT_FOUND     ? "speaker not connected"
         : *e == ESP_ERR_NOT_SUPPORTED ? "This speaker's firmware is too old for two speakers"
         : *e == ESP_ERR_NOT_ALLOWED   ? "This speaker is set to Bi-amp"
         : *e == ESP_ERR_INVALID_STATE
             ? "This speaker's amplifier is set to PBTL (one channel): set it to BTL first"
                                       : esp_err_to_name(*e);
}
static esp_err_t speakers_post_handler(httpd_req_t *req) {
  if (!web_admin_ok(req)) return ESP_OK;
  char b[256];
  if (web_recv_json(req, b, sizeof(b)) != ESP_OK) {
    httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST, "Invalid body");
    return ESP_FAIL;
  }
  cJSON *j = cJSON_Parse(b);
  cJSON *mac_j = j ? cJSON_GetObjectItem(j, "mac") : NULL;
  cJSON *ch = j ? cJSON_GetObjectItem(j, "channel") : NULL;
  cJSON *trim = j ? cJSON_GetObjectItem(j, "trim_db") : NULL;
  cJSON *delay = j ? cJSON_GetObjectItem(j, "delay_ms") : NULL;
  cJSON *lowpass = j ? cJSON_GetObjectItem(j, "lowpass_hz") : NULL;
  cJSON *lfe_gain = j ? cJSON_GetObjectItem(j, "lfe_gain_db") : NULL;
  cJSON *invert = j ? cJSON_GetObjectItem(j, "invert") : NULL;
  cJSON *front_hp = j ? cJSON_GetObjectItem(j, "front_hp") : NULL;
  cJSON *sub_align = j ? cJSON_GetObjectItem(j, "sub_align_ms") : NULL;
  surround_set_config_t cfg = {0};
  uint8_t mac[6];
  const char *error = NULL;
  if (!cJSON_IsString(mac_j) || !parse_mac(mac_j->valuestring, mac)) {
    error = "expected \"mac\": \"aa:bb:cc:dd:ee:ff\"";
  }
  if (!error && cJSON_GetObjectItem(j, "second")) {
    esp_err_t pe = ESP_ERR_INVALID_ARG;
    surround_config_t before = {0};
    const bool was_lfe = strm_speakers_config_of(mac, &before) &&
                         before.channel == SURROUND_ROLE_LFE;
    error = set_outputs(j, mac, &pe);
    if (!error && was_lfe && strm_speakers_sub_align(NULL)) {
      AP_LOGI("web_streamer", "subwoofer alignment ends: a speaker stopped being the subwoofer");
      (void)strm_speakers_set_sub_align(false, 0);
    }
    cJSON_Delete(j);
    cJSON *r = cJSON_CreateObject();
    cJSON_AddBoolToObject(r, "success", error == NULL);
    if (error) cJSON_AddStringToObject(r, "error", error);
    web_send_json(req, r);
    return ESP_OK;
  }
  if (!error && ch) {
    if (cJSON_IsNumber(ch) && ch->valueint >= -1 && ch->valueint <= 7) {
      cfg.fields |= SURROUND_SET_CHANNEL;
      cfg.channel = (int8_t)ch->valueint;
    } else {
      error = "channel: -1 (mono mix) .. 7";
    }
  }
  if (!error && trim) {
    /* Range-checked as a double first: lround() of a huge value is
     * undefined. */
    const double d = cJSON_IsNumber(trim) ? trim->valuedouble : 1.0;
    const long v = d >= -100.0 && d <= 100.0 ? lround(d * 10.0) : 1;
    if (v >= SURROUND_TRIM_MIN_DB10 && v <= SURROUND_TRIM_MAX_DB10) {
      cfg.fields |= SURROUND_SET_TRIM;
      cfg.trim_db10 = (int16_t)v;
    } else {
      error = "trim_db: -30 .. 0";
    }
  }
  if (!error && delay) {
    const double d = cJSON_IsNumber(delay) ? delay->valuedouble : -1.0;
    const long v = d >= 0.0 && d <= 1000.0 ? lround(d * 1000.0) : -1;
    if (v >= SURROUND_DELAY_MIN_US && v <= SURROUND_DELAY_MAX_US) {
      cfg.fields |= SURROUND_SET_DELAY;
      cfg.delay_us = (int32_t)v;
    } else {
      error = "delay_ms: 0 .. 50";
    }
  }
  if (!error && lowpass) {
    const double d = cJSON_IsNumber(lowpass) ? lowpass->valuedouble : -1.0;
    const long v = d >= 0.0 && d <= 1000.0 ? lround(d) : -1;
    if (v == SURROUND_LOWPASS_OFF ||
        (v >= SURROUND_LOWPASS_MIN_HZ && v <= SURROUND_LOWPASS_MAX_HZ)) {
      cfg.fields |= SURROUND_SET_LOWPASS;
      cfg.lowpass_hz = (uint16_t)v;
    } else {
      error = "lowpass_hz: 0 (off) or 40 .. 250";
    }
  }
  if (!error && lfe_gain) {
    const double d = cJSON_IsNumber(lfe_gain) ? lfe_gain->valuedouble : -1.0;
    const long v = d >= 0.0 && d <= 100.0 ? lround(d) : -1;
    if (v >= 0 && v <= SURROUND_LFE_GAIN_MAX_DB) {
      cfg.fields |= SURROUND_SET_LFE_GAIN;
      cfg.lfe_gain_db = (uint8_t)v;
    } else {
      error = "lfe_gain_db: 0 .. 10";
    }
  }
  if (!error && invert) {
    if (cJSON_IsBool(invert)) {
      cfg.fields |= SURROUND_SET_INVERT;
      cfg.invert = cJSON_IsTrue(invert) ? 1U : 0U;
    } else {
      error = "invert: true or false";
    }
  }
  if (!error && front_hp && !cJSON_IsBool(front_hp)) error = "front_hp: true or false";
  /* Room EQ's subwoofer alignment: its offset to the fronts, or false. */
  long align_us = 0;
  if (!error && sub_align) {
    const double d = cJSON_IsNumber(sub_align) ? sub_align->valuedouble : 1e9;
    if (cJSON_IsFalse(sub_align)) {
      align_us = 0;
    } else if (d >= -50.0 && d <= 50.0) {
      align_us = lround(d * 1000.0);
    } else {
      error = "sub_align_ms: -50 .. 50, or false";
    }
  }
  if (!error && cfg.fields == 0U && !front_hp && !sub_align) error = "nothing to set";
  esp_err_t e = ESP_ERR_INVALID_ARG;
  /* The speaker's settings before this request: what ends the subwoofer's
   * alignment is a change, not a value sent again as it was. */
  surround_config_t was = {0};
  const bool known = !error && strm_speakers_config_of(mac, &was);
  const bool was_sub = known && was.channel == SURROUND_ROLE_LFE;
  const bool front_hp_was = strm_speakers_front_hp();
  if (!error && sub_align && !cJSON_IsFalse(sub_align) && !was_sub)
    error = "sub_align_ms: for the subwoofer only";
  /* "role": the level or delay of one of two speakers, by its id. */
  const cJSON *role = j ? cJSON_GetObjectItem(j, "role") : NULL;
  if (!error && role && (!cJSON_IsNumber(role) || role->valueint < 0 || role->valueint > 7 ||
                         (cfg.fields & ~(SURROUND_SET_TRIM | SURROUND_SET_DELAY)) != 0U))
    error = "role: 0 .. 7, with trim_db and delay_ms only";
  if (!error && cfg.fields != 0U) {
    e = role ? strm_speakers_set_speaker(mac, (int8_t)role->valueint, &cfg)
             : strm_speakers_set_config(mac, &cfg);
    if (e == ESP_ERR_NOT_FOUND) error = "speaker not connected";
    else if (e != ESP_OK) error = esp_err_to_name(e);
  }
  /* The Front speakers setting belongs to the Streamer: saved here, sent to
   * the fronts by strm_speakers.c. */
  if (!error && front_hp) {
    e = strm_speakers_set_front_hp(cJSON_IsTrue(front_hp));
    if (e != ESP_OK) error = esp_err_to_name(e);
  }
  /* Saved with the delay Room EQ sets. What the alignment was measured
   * with ends it when it changes, and Calibrate then measures the subwoofer
   * by its chirp as before: its delay or polarity set by hand, its
   * crossover, the front speakers' setting, or which speaker is the
   * subwoofer. Room EQ's Apply timing sends the polarity with sub_align_ms,
   * so it never ends here. */
  if (!error && sub_align) {
    e = strm_speakers_set_sub_align(!cJSON_IsFalse(sub_align), (int32_t)align_us);
    if (e != ESP_OK) error = esp_err_to_name(e);
  } else if (!error && strm_speakers_sub_align(NULL)) {
    const char *why = NULL;
    if (was_sub && (cfg.fields & SURROUND_SET_DELAY) && cfg.delay_us != was.delay_us) {
      why = "its delay was set by hand";
    } else if (was_sub && (cfg.fields & SURROUND_SET_INVERT) &&
               (cfg.invert != 0U) != (was.invert != 0U)) {
      why = "its polarity was set by hand";
    } else if (was_sub && (cfg.fields & SURROUND_SET_LOWPASS) &&
               cfg.lowpass_hz != was.lowpass_hz) {
      why = "its crossover changed";
    } else if (front_hp && cJSON_IsTrue(front_hp) != front_hp_was) {
      why = "the front speakers' setting changed";
    } else if (known && (cfg.fields & SURROUND_SET_CHANNEL) &&
               (cfg.channel == SURROUND_ROLE_LFE) != was_sub) {
      why = "a speaker became or stopped being the subwoofer";
    }
    if (why) {
      AP_LOGI("web_streamer", "subwoofer alignment ends: %s", why);
      (void)strm_speakers_set_sub_align(false, 0);
    }
  }
  if (j) cJSON_Delete(j);
  cJSON *r = cJSON_CreateObject();
  cJSON_AddBoolToObject(r, "success", e == ESP_OK);
  if (error) cJSON_AddStringToObject(r, "error", error);
  web_send_json(req, r);
  return ESP_OK;
}

static void remote_to_json(cJSON *root, const rtsp_remote_status_t *status) {
  cJSON_AddBoolToObject(root, "connected", status->connected);
  cJSON_AddNumberToObject(root, "id", status->id);
  cJSON_AddNumberToObject(root, "command", status->command);
  cJSON_AddStringToObject(root, "result", rtsp_remote_result_name(status->result));
  cJSON_AddNumberToObject(root, "rtsp_status", status->response_code);
}

static esp_err_t remote_get_handler(httpd_req_t *req) {
  rtsp_remote_status_t status;
  rtsp_remote_get_status(&status);
  cJSON *root = cJSON_CreateObject();
  if (!root) return httpd_resp_send_err(req, HTTPD_500_INTERNAL_SERVER_ERROR, "Out of memory");
  remote_to_json(root, &status);
#if CONFIG_STREAMER_AIRPLAY_TITLE
  strm_airplay_title_t text;
  if (strm_airplay_title_get(&text)) {
    cJSON_AddStringToObject(root, "title", text.title);
    if (text.artist[0]) cJSON_AddStringToObject(root, "artist", text.artist);
    if (text.album[0]) cJSON_AddStringToObject(root, "album", text.album);
  }
#endif
#if CONFIG_STREAMER_AIRPLAY_ARTWORK
  /* "" = none now; without the field this Streamer shows no covers. */
  const uint32_t cover = strm_airplay_artwork_id();
  char url[48] = "";
  if (cover) snprintf(url, sizeof(url), "/api/audio/airplay-cover?id=%" PRIu32, cover);
  cJSON_AddStringToObject(root, "cover", url);
#endif
  httpd_resp_set_hdr(req, "Cache-Control", "no-store");
  web_send_json(req, root);
  return ESP_OK;
}

#if CONFIG_STREAMER_AIRPLAY_ARTWORK
static esp_err_t airplay_cover_get_handler(httpd_req_t *req) {
  char query[24], id[12], *end;
  httpd_resp_set_hdr(req, "Cache-Control", "no-store");
  if (httpd_req_get_url_query_str(req, query, sizeof(query)) != ESP_OK ||
      httpd_query_key_value(query, "id", id, sizeof(id)) != ESP_OK ||
      id[0] < '0' || id[0] > '9')
    return httpd_resp_send_404(req);
  const unsigned long long revision = strtoull(id, &end, 10);
  if (*end || revision == 0 || revision > UINT32_MAX)
    return httpd_resp_send_404(req);
  strm_airplay_artwork_t *artwork = strm_airplay_artwork_retain((uint32_t)revision);
  if (!artwork) return httpd_resp_send_404(req);
  httpd_resp_set_type(req, artwork->mime);
  httpd_resp_set_hdr(req, "X-Content-Type-Options", "nosniff");
  const esp_err_t result = httpd_resp_send(req, (const char *)artwork->data, artwork->size);
  strm_airplay_artwork_release(artwork);
  return result;
}
#endif

#if CONFIG_AIRPLAY_MULTICHANNEL
static esp_err_t airplay_formats_get_handler(httpd_req_t *req) {
  cJSON *root = cJSON_CreateObject();
  if (!root) return httpd_resp_send_err(req, HTTPD_500_INTERNAL_SERVER_ERROR, "Out of memory");
  cJSON_AddBoolToObject(root, "allow_71", settings_airplay_71_enabled());
  web_send_json(req, root);
  return ESP_OK;
}

static esp_err_t airplay_formats_post_handler(httpd_req_t *req) {
  char body[64];
  if (web_recv_json(req, body, sizeof(body)) != ESP_OK)
    return httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST, "Invalid AirPlay format setting");
  cJSON *root = cJSON_ParseWithOpts(body, NULL, true);
  const cJSON *value = cJSON_GetObjectItemCaseSensitive(root, "allow_71");
  const bool valid = cJSON_IsBool(value);
  const bool enabled = cJSON_IsTrue(value);
  cJSON_Delete(root);
  if (!valid)
    return httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST, "Expected an allow_71 boolean");
  if (enabled != settings_airplay_71_enabled()) {
    if (settings_set_airplay_71_enabled(enabled) != ESP_OK)
      return httpd_resp_send_err(req, HTTPD_500_INTERNAL_SERVER_ERROR, "Could not save AirPlay format setting");
    airplay_streamer_disconnect_sender();
  }
  return airplay_formats_get_handler(req);
}
#endif

static esp_err_t remote_post_handler(httpd_req_t *req) {
  char body[96];
  if (web_recv_json(req, body, sizeof(body)) != ESP_OK)
    return httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST, "Invalid command");
  cJSON *root = cJSON_Parse(body);
  const cJSON *value = cJSON_GetObjectItemCaseSensitive(root, "command");
  static const char *const names[] = {"play", "pause", "toggle", "stop", "next", "previous", "volume_down", "volume_up"};
  int command = -1;
  if (cJSON_IsObject(root) && cJSON_IsString(value)) {
    for (unsigned i = 0; i < sizeof(names) / sizeof(names[0]); i++)
      if (strcmp(value->valuestring, names[i]) == 0) command = (int)i;
  }
  cJSON_Delete(root);
  if (command < 0) return httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST, "Unknown command");
  root = cJSON_CreateObject();
  if (!root) return httpd_resp_send_err(req, HTTPD_500_INTERNAL_SERVER_ERROR, "Out of memory");
  uint32_t id;
  esp_err_t err = rtsp_remote_enqueue((uint8_t)command, &id);
  if (err != ESP_OK) {
    cJSON_Delete(root);
    httpd_resp_set_status(req, err == ESP_ERR_INVALID_STATE ? "409 Conflict" : "503 Service Unavailable");
    httpd_resp_set_type(req, "text/plain");
    return httpd_resp_sendstr(req, err == ESP_ERR_INVALID_STATE ?
        "Too many commands waiting" : "No AirPlay session. Start AirPlay first.");
  }
  cJSON_AddNumberToObject(root, "id", id);
  cJSON_AddStringToObject(root, "result", "queued");
  httpd_resp_set_status(req, "202 Accepted");
  web_send_json(req, root);
  return ESP_OK;
}

/* ---- Room calibration (strm_calib.c) ---- */
static const char *cal_state_name(strm_cal_state_t st) {
  switch (st) {
    case STRM_CAL_BUSY: return "busy";
    case STRM_CAL_DONE: return "done";
    case STRM_CAL_FAILED: return "failed";
    default: return "idle";
  }
}

static void mac_str(const uint8_t m[6], char out[18]) {
  snprintf(out, 18, "%02x:%02x:%02x:%02x:%02x:%02x", m[0], m[1], m[2], m[3], m[4], m[5]);
}

/* What the Room EQ page needs to deconvolve the recording: the sweep's
 * definition (cal_chirp.h) and where each one starts in it. */
static void add_sweep_json(cJSON *r, const strm_cal_sweep_t *sw) {
  cJSON *j = cJSON_AddObjectToObject(r, "sweep");
  if (!j) return;
  char mac[18];
  mac_str(sw->mac, mac);
  const cal_sweep_def_t d = sw->def; /* as played */
  cJSON_AddNumberToObject(j, "id", sw->id);
  cJSON_AddStringToObject(j, "mac", mac);
  cJSON_AddStringToObject(j, "name", sw->name);
  cJSON_AddNumberToObject(j, "channel", sw->channel);
  cJSON_AddStringToObject(j, "kind", cal_chirp_name((cal_chirp_kind_t)sw->kind));
  cJSON_AddBoolToObject(j, "raw", sw->raw);
  if (sw->together) cJSON_AddBoolToObject(j, "together", true);
  cJSON_AddNumberToObject(j, "level_db", roundf(sw->level_db * 100.0f) / 100.0f);
  cJSON_AddNumberToObject(j, "level_rms_db", roundf(sw->level_rms_db * 10.0f) / 10.0f);
  cJSON_AddNumberToObject(j, "lo_hz", sw->lo_hz);
  cJSON_AddNumberToObject(j, "hi_hz", sw->hi_hz);
  cJSON_AddNumberToObject(j, "repeats", sw->repeats);
  cJSON_AddNumberToObject(j, "rate", STRM_MIC_RATE_HZ);
  cJSON_AddNumberToObject(j, "count", sw->count);
  cJSON_AddNumberToObject(j, "scale", sw->scale);
  cJSON_AddNumberToObject(j, "peak_dbfs", roundf(sw->peak_dbfs * 10.0f) / 10.0f);
  cJSON_AddNumberToObject(j, "f0_hz", d.f0_hz);
  cJSON_AddNumberToObject(j, "f1_hz", d.f1_hz);
  cJSON_AddNumberToObject(j, "length_s", d.length_s);
  cJSON_AddNumberToObject(j, "fade_in_s", d.fade_in_s);
  cJSON_AddNumberToObject(j, "fade_out_s", d.fade_out_s);
  cJSON_AddNumberToObject(j, "period_s", d.period_s);
  cJSON *arr = cJSON_AddArrayToObject(j, "bursts");
  for (int k = 0; arr && k < sw->n; ++k) {
    cJSON *b = cJSON_CreateObject();
    const uint8_t w = sw->way[k];
    const bool tw = w & SURROUND_CAL_WAY_TWEETER, wf = w & SURROUND_CAL_WAY_WOOFER;
    cJSON_AddNumberToObject(b, "start", round(sw->start[k] * 100.0) / 100.0);
    cJSON_AddStringToObject(b, "way", tw && !wf ? "tweeter" : wf && !tw ? "woofer"
                                                 : tw ? "both" : "full");
    const bool l = w & SURROUND_CAL_WAY_LEFT, rr = w & SURROUND_CAL_WAY_RIGHT;
    cJSON_AddStringToObject(b, "outputs", l && rr ? "both" : l ? "left" : rr ? "right" : "none");
    cJSON_AddNumberToObject(b, "snr_db", roundf(sw->snr_db[k] * 10.0f) / 10.0f);
    cJSON_AddItemToArray(arr, b);
  }
}

/* The sweep recording as 16-bit PCM (little endian, mono, `rate`), scaled
 * by `scale` (its peak just under full scale). */
static esp_err_t calibration_sweep_handler(httpd_req_t *req) {
  char q[32], v[20];
  uint64_t id = 0;
  if (httpd_req_get_url_query_str(req, q, sizeof(q)) == ESP_OK &&
      httpd_query_key_value(q, "id", v, sizeof(v)) == ESP_OK) {
    char *end;
    const uint64_t parsed = strtoull(v, &end, 10);
    if (*end == '\0') id = parsed;
  }
  const int16_t *x = NULL;
  strm_cal_sweep_t sw;
  if (!strm_calib_sweep_samples(id, &x, &sw)) {
    httpd_resp_set_status(req, "409 Conflict");
    return httpd_resp_sendstr(req, "No such sweep recording");
  }
  httpd_resp_set_type(req, "application/octet-stream");
  httpd_resp_set_hdr(req, "Cache-Control", "no-store");
  int16_t buf[1024];
  esp_err_t err = ESP_OK;
  for (uint32_t i = 0; i < sw.count && err == ESP_OK;) {
    const uint32_t m = sw.count - i < 1024U ? sw.count - i : 1024U;
    for (uint32_t k = 0; k < m; ++k) {
      float f = (float)x[i + k] * (sw.scale * 32767.0f / STRM_MIC_FULL_SCALE);
      if (f > 32767.0f) f = 32767.0f;
      if (f < -32768.0f) f = -32768.0f;
      buf[k] = (int16_t)lrintf(f);
    }
    if (httpd_resp_send_chunk(req, (const char *)buf, (ssize_t)(m * sizeof(int16_t))) != ESP_OK)
      err = ESP_FAIL;
    i += m;
  }
  strm_calib_sweep_done(); /* the samples may go now */
  if (err != ESP_OK) return err;
  return httpd_resp_send_chunk(req, NULL, 0);
}

static esp_err_t calibration_get_handler(httpd_req_t *req) {
  static strm_cal_status_t st; /* httpd task only */
  strm_calib_get(&st);
  cJSON *r = cJSON_CreateObject();
  cJSON_AddBoolToObject(r, "success", true);
  cJSON_AddBoolToObject(r, "mic_built", st.mic_built);
  /* Which microphone it was built with (menuconfig follows the board):
   * the page names it, and estimates dB SPL only for the INMP441. */
#if defined(CONFIG_AIRPLAY_SURROUND_CAL_MIC_PDM) && CONFIG_AIRPLAY_SURROUND_CAL_MIC_PDM
  cJSON_AddStringToObject(r, "mic", "pdm");
#elif defined(CONFIG_AIRPLAY_SURROUND_CAL_MIC_ES8311) && CONFIG_AIRPLAY_SURROUND_CAL_MIC_ES8311
  cJSON_AddStringToObject(r, "mic", "es8311");
#elif defined(CONFIG_AIRPLAY_SURROUND_CAL_MIC_INMP441) && CONFIG_AIRPLAY_SURROUND_CAL_MIC_INMP441
  cJSON_AddStringToObject(r, "mic", "inmp441");
#endif
  cJSON_AddStringToObject(r, "state", cal_state_name(st.state));
  cJSON_AddBoolToObject(r, "mic_test", st.mic_test);
  cJSON_AddStringToObject(r, "message", st.message);
  cJSON_AddNumberToObject(r, "step", st.step);
  cJSON_AddNumberToObject(r, "steps", st.steps);
  cJSON_AddBoolToObject(r, "stream_active", !sound_engine_is_idle());
  cJSON_AddBoolToObject(r, "sender_stopped", st.sender_stopped);
  const int64_t applied_t = strm_calib_applied_t();
  if (applied_t > 0) cJSON_AddNumberToObject(r, "applied_t", (double)applied_t);
  if (st.noise_valid) {
    cJSON_AddNumberToObject(r, "noise_dbfs", roundf(st.noise_dbfs * 10.0f) / 10.0f);
    cJSON_AddNumberToObject(r, "peak_dbfs", roundf(st.peak_dbfs * 10.0f) / 10.0f);
  }
  if (st.sweep_run) cJSON_AddBoolToObject(r, "sweep_run", true);
  if (st.levels_run && st.levels.valid) {
    cJSON *l = cJSON_AddObjectToObject(r, "levels");
    if (l) {
      char m[18];
      mac_str(st.levels.mac, m);
      cJSON_AddStringToObject(l, "mac", m);
      cJSON_AddStringToObject(l, "name", st.levels.name);
      cJSON_AddNumberToObject(l, "level_rms_db", roundf(st.levels.level_rms_db * 10.0f) / 10.0f);
      cJSON_AddNumberToObject(l, "rms_dbfs", roundf(st.levels.rms_dbfs * 10.0f) / 10.0f);
      cJSON_AddNumberToObject(l, "peak_dbfs", roundf(st.levels.peak_dbfs * 10.0f) / 10.0f);
      cJSON_AddNumberToObject(l, "noise_dbfs", roundf(st.levels.noise_dbfs * 10.0f) / 10.0f);
      cJSON_AddBoolToObject(l, "clipped", st.levels.clipped);
      if (st.levels.estimated) {
        cJSON_AddBoolToObject(l, "estimated", true);
        cJSON_AddNumberToObject(l, "played_rms_db", roundf(st.levels.played_rms_db * 10.0f) / 10.0f);
      }
    }
  }
  /* The Test level for all speakers (dBFS peak), and its default. */
  cJSON_AddNumberToObject(r, "test_level_db", strm_calib_test_get() / 10.0);
  cJSON_AddNumberToObject(r, "test_level_default_db", STRM_CAL_TEST_DEFAULT_DB10 / 10.0);
  /* Room EQ's level limit of every connected speaker (RMS, dBFS). */
  {
    strm_speaker_info_t *list = malloc(sizeof(strm_speaker_info_t) * SURROUND_MAX_SPEAKERS);
    cJSON *caps = list ? cJSON_AddObjectToObject(r, "caps") : NULL;
    const size_t n = list ? strm_speakers_list_each(list) : 0U;
    for (size_t i = 0; caps && i < n; ++i) {
      char m[18];
      mac_str(list[i].mac, m);
      cJSON_AddNumberToObject(caps, m, strm_calib_cap_get(list[i].mac) / 10.0);
    }
    free(list);
  }
  if (st.sweep_run && st.sweep.valid) add_sweep_json(r, &st.sweep);
  cJSON *arr = cJSON_AddArrayToObject(r, "speakers");
  for (int i = 0; arr && i < st.count; ++i) {
    const strm_cal_speaker_t *o = &st.spk[i];
    cJSON *j = cJSON_CreateObject();
    char mac[18];
    snprintf(mac, sizeof(mac), "%02x:%02x:%02x:%02x:%02x:%02x", o->mac[0],
             o->mac[1], o->mac[2], o->mac[3], o->mac[4], o->mac[5]);
    cJSON_AddStringToObject(j, "mac", mac);
    cJSON_AddStringToObject(j, "name", o->name);
    cJSON_AddNumberToObject(j, "channel", o->channel);
    cJSON_AddBoolToObject(j, "measured", o->measured);
    if (o->measured) {
      cJSON_AddNumberToObject(j, "distance_m", roundf(o->distance_m * 100.0f) / 100.0f);
      cJSON_AddNumberToObject(j, "tof_ms", roundf(o->tof_ms * 100.0f) / 100.0f);
      cJSON_AddNumberToObject(j, "level_db", roundf(o->level_db * 10.0f) / 10.0f);
      cJSON_AddNumberToObject(j, "level_spread_db",
                              roundf(o->level_spread_db * 10.0f) / 10.0f);
      cJSON_AddNumberToObject(j, "snr_db", roundf(o->snr_db * 10.0f) / 10.0f);
      cJSON_AddNumberToObject(j, "spread_ms", roundf(o->spread_ms * 100.0f) / 100.0f);
      cJSON_AddNumberToObject(j, "match", roundf(o->match * 100.0f) / 100.0f);
      if (o->inverted) cJSON_AddBoolToObject(j, "inverted", true);
    }
    if (o->silent) cJSON_AddBoolToObject(j, "silent", true);
    if (o->has_suggestion) cJSON_AddNumberToObject(j, "delay_ms", o->delay_ms);
    if (o->has_trim) cJSON_AddNumberToObject(j, "trim_db", o->trim_db);
    if (o->note[0]) cJSON_AddStringToObject(j, "note", o->note);
    cJSON_AddItemToArray(arr, j);
  }
  httpd_resp_set_hdr(req, "Cache-Control", "no-store");
  web_send_json(req, r);
  return ESP_OK;
}

/* An optional integer field: absent leaves *out; present must pass
 * web_json_int(). */
static bool opt_int(const cJSON *j, const char *name, double scale, long min,
                    long max, long *out) {
  const cJSON *v = cJSON_GetObjectItem(j, name);
  return !v || web_json_int(v, scale, min, max, out);
}

static esp_err_t calibration_post_handler(httpd_req_t *req) {
  if (!web_admin_ok(req)) return ESP_OK;
  char b[256];
  if (web_recv_json(req, b, sizeof(b)) != ESP_OK) {
    httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST, "Invalid body");
    return ESP_FAIL;
  }
  cJSON *j = cJSON_Parse(b);
  const cJSON *a = j ? cJSON_GetObjectItem(j, "action") : NULL;
  const char *action = cJSON_IsString(a) ? a->valuestring : "";
  esp_err_t e = ESP_ERR_INVALID_ARG;
  int applied = 0, remaining = 0;
  cJSON *pending = NULL;
  const char *error = NULL;
  const bool measuring = strcmp(action, "test") == 0 || strcmp(action, "start") == 0 ||
                         strcmp(action, "sweep") == 0 || strcmp(action, "levels") == 0 ||
                         strcmp(action, "together") == 0 || strcmp(action, "tone") == 0;
  if (measuring && strm_rew_active()) {
    e = ESP_ERR_INVALID_STATE;
    error = "the REW mode is on: end it first";
  } else if (strcmp(action, "test") == 0 || strcmp(action, "start") == 0) {
    e = strm_calib_start(strcmp(action, "test") == 0);
    if (e == ESP_ERR_NOT_SUPPORTED) error = "built without the calibration microphone";
    else if (e == ESP_ERR_INVALID_STATE) error = "a measurement is already running";
  } else if (strcmp(action, "sweep") == 0 || strcmp(action, "together") == 0) {
    /* together: the fronts and the subwoofer at once, as music (no mac) */
    const bool together = strcmp(action, "together") == 0;
    const cJSON *m = cJSON_GetObjectItem(j, "mac");
    const cJSON *raw = cJSON_GetObjectItem(j, "raw");
    const cJSON *per_way = cJSON_GetObjectItem(j, "per_way");
    uint8_t mac[6] = {0};
    if (!together && (!cJSON_IsString(m) || !parse_mac(m->valuestring, mac))) {
      error = "mac: the speaker's MAC";
    } else {
      /* As REW: length, range, RMS level and repeats; its defaults. */
      /* The level when none is given: the speaker's own for Room EQ. */
      const int16_t dflt = together ? STRM_CAL_TEST_NOISE_DB10(strm_calib_test_get())
                                    : strm_calib_cap_get(mac);
      strm_cal_sweep_opts_t o = {.sweep_ms = 5461, .lo_hz = 20, .hi_hz = 20000,
                               .level_db10 = dflt, .repeats = 1};
      /* Absent = REW's default; present = a number in its type's range, or
       * the range error below (strm_calib_sweep_start checks the real ranges). */
      long len = o.sweep_ms, lo = o.lo_hz, hi = o.hi_hz, lvl = o.level_db10, rep = o.repeats,
           xo = 0;
      const bool ok = opt_int(j, "length_ms", 1.0, 0, UINT16_MAX, &len) &&
                      opt_int(j, "lo_hz", 1.0, 0, UINT16_MAX, &lo) &&
                      opt_int(j, "hi_hz", 1.0, 0, UINT16_MAX, &hi) &&
                      opt_int(j, "level_db", 10.0, INT16_MIN, INT16_MAX, &lvl) &&
                      opt_int(j, "repeats", 1.0, 0, UINT8_MAX, &rep) &&
                      opt_int(j, "xo_hz", 1.0, 0, UINT16_MAX, &xo);
      o.sweep_ms = (uint16_t)len;
      /* A bi-amp speaker's crossover (800-8000 Hz on the speaker), only for
       * each driver's quiet check: anything else is left out. */
      o.xo_hz = xo >= 800 && xo <= 8000 ? (uint16_t)xo : 0U;
      o.lo_hz = (uint16_t)lo;
      o.hi_hz = (uint16_t)hi;
      o.level_db10 = (int16_t)lvl;
      o.repeats = (uint8_t)rep;
      o.all_ways = cJSON_IsTrue(cJSON_GetObjectItem(j, "all_ways"));
      e = !ok ? ESP_ERR_INVALID_ARG
          : together ? strm_calib_together_start(&o)
                     : strm_calib_sweep_start(mac, !cJSON_IsFalse(raw), !cJSON_IsFalse(per_way), &o);
      if (e == ESP_ERR_NOT_SUPPORTED) error = together ? "built without the calibration microphone or the player" : "built without the calibration microphone";
      else if (e == ESP_ERR_INVALID_STATE) error = "a measurement is already running";
      else if (e == ESP_ERR_NOT_FOUND) error = together ? "a front speaker and the subwoofer must be connected" : "the speaker is not connected";
      else if (e == ESP_ERR_INVALID_SIZE) error = "louder than the speaker's level (on its card), or longer than 30 s: lower the level, or use a shorter sweep or fewer repeats";
      else if (e == ESP_ERR_INVALID_ARG) error = "length 1-12 s, range 10 Hz - 20 kHz (an octave at least), level -40 to -3 dBFS RMS, repeats 1-4, and 6 sweeps at most in one run (a bi-amp speaker driver by driver plays 2 a repeat, with both together 3)";
    }
  } else if (strcmp(action, "levels") == 0) {
    const cJSON *m = cJSON_GetObjectItem(j, "mac");
    const cJSON *lv = cJSON_GetObjectItem(j, "level_db");
    uint8_t mac[6];
    long n;
    if (!cJSON_IsString(m) || !parse_mac(m->valuestring, mac) || !cJSON_IsNumber(lv)) {
      error = "mac and level_db (RMS)";
    } else {
      e = web_json_int(lv, 10.0, INT16_MIN, INT16_MAX, &n)
              ? strm_calib_levels_start(mac, (int16_t)n) : ESP_ERR_INVALID_ARG;
      if (e == ESP_ERR_NOT_SUPPORTED) error = "built without the calibration microphone";
      else if (e == ESP_ERR_INVALID_STATE) error = "a measurement is already running";
      else if (e == ESP_ERR_NOT_FOUND) error = "the speaker is not connected";
      else if (e == ESP_ERR_INVALID_SIZE) error = "louder than the speaker's level (on its card)";
      else if (e == ESP_ERR_INVALID_ARG) error = "level -40 to -3 dBFS RMS";
    }
  } else if (strcmp(action, "tone") == 0) {
    /* Test tone: Check levels' pink noise through the speaker's EQ and with
     * its Level; level_db (RMS) is optional */
    const cJSON *m = cJSON_GetObjectItem(j, "mac");
    const cJSON *lv = cJSON_GetObjectItem(j, "level_db");
    uint8_t mac[6];
    long n = INT16_MIN;
    if (!cJSON_IsString(m) || !parse_mac(m->valuestring, mac)) {
      error = "mac: the speaker's MAC";
    } else if (lv && !web_json_int(lv, 10.0, INT16_MIN + 1, INT16_MAX, &n)) {
      error = "level_db: RMS, -40 to -12 dBFS";
    } else {
      e = strm_calib_tone_start(mac, (int16_t)n);
      if (e == ESP_ERR_NOT_SUPPORTED) error = "built without the calibration microphone";
      else if (e == ESP_ERR_INVALID_STATE) error = "a measurement is already running";
      else if (e == ESP_ERR_NOT_FOUND) error = "the speaker is not connected";
      else if (e == ESP_ERR_INVALID_ARG) error = "level_db: RMS, -40 to -12 dBFS";
    }
  } else if (strcmp(action, "cap") == 0) {
    const cJSON *m = cJSON_GetObjectItem(j, "mac");
    const cJSON *cp = cJSON_GetObjectItem(j, "cap_db");
    uint8_t mac[6];
    long n;
    if (!cJSON_IsString(m) || !parse_mac(m->valuestring, mac) || !cJSON_IsNumber(cp)) {
      error = "mac and cap_db (RMS)";
    } else {
      e = web_json_int(cp, 10.0, INT16_MIN, INT16_MAX, &n)
              ? strm_calib_cap_set(mac, (int16_t)n) : ESP_ERR_INVALID_ARG;
      if (e == ESP_ERR_INVALID_ARG) error = "level -40 to -3 dBFS RMS";
    }
  } else if (strcmp(action, "test_level") == 0) {
    const cJSON *lv = cJSON_GetObjectItem(j, "level_db");
    long n;
    e = cJSON_IsNumber(lv) && web_json_int(lv, 10.0, INT16_MIN, INT16_MAX, &n)
            ? strm_calib_test_set((int16_t)n) : ESP_ERR_INVALID_ARG;
    if (e == ESP_ERR_INVALID_ARG) error = "level_db: the Test level, -40 to -6 dBFS peak";
  } else if (strcmp(action, "apply") == 0) {
    /* t: the page's clock (ms since 1970), kept as when it was applied */
    const cJSON *tj = cJSON_GetObjectItem(j, "t");
    const double t = cJSON_IsNumber(tj) && tj->valuedouble > 0.0 && tj->valuedouble < 1e15
                         ? tj->valuedouble : 0.0;
    e = strm_calib_apply(&applied, &remaining, (int64_t)t);
    if (e == ESP_ERR_INVALID_STATE) error = "no results to apply";
    else if (e == ESP_ERR_NOT_FOUND) error = remaining ? "No speaker took the settings."
                                                       : "No results to apply";
    /* The speakers still pending, each with why (its note): the page names
     * them. The status is too big for this stack: PSRAM. */
    strm_cal_status_t *st = remaining ? malloc(sizeof(*st)) : NULL;
    if (st) {
      strm_calib_get(st);
      pending = cJSON_CreateArray();
      for (int i = 0; pending && i < st->count; ++i) {
        const strm_cal_speaker_t *o = &st->spk[i];
        cJSON *p = o->has_suggestion ? cJSON_CreateObject() : NULL;
        if (!p) continue;
        cJSON_AddStringToObject(p, "name", o->name);
        cJSON_AddNumberToObject(p, "channel", o->channel);
        cJSON_AddStringToObject(p, "note", o->note);
        cJSON_AddItemToArray(pending, p);
      }
      free(st);
    }
  } else if (strcmp(action, "discard") == 0) {
    strm_calib_discard();
    e = ESP_OK;
  } else {
    error = "action: test, start, sweep, together, levels, tone, cap, test_level, apply or discard";
  }
  if (j) cJSON_Delete(j);
  cJSON *r = cJSON_CreateObject();
  cJSON_AddBoolToObject(r, "success", e == ESP_OK);
  if (e != ESP_OK) cJSON_AddStringToObject(r, "error", error ? error : esp_err_to_name(e));
  if (applied) cJSON_AddNumberToObject(r, "applied", applied);
  if (remaining) cJSON_AddNumberToObject(r, "remaining", remaining);
  if (pending && !cJSON_AddItemToObject(r, "pending", pending)) cJSON_Delete(pending);
  web_send_json(req, r);
  return ESP_OK;
}

/* ---- A speaker's own EQ through the Streamer (the Room EQ page) ----
 * POST /api/speakers/eq?mac=..&action=get|apply|both: get reads the
 * speaker's GET /api/eq, apply and both send the body to its POST /api/eq
 * (apply: now, not saved; both: now and saved). The answer is the speaker's,
 * passed through; the browser's Authorization goes along (the same admin
 * password on every board of one build). */
#define SPK_EQ_BODY_MAX 16384

static esp_err_t speaker_eq_handler(httpd_req_t *req) {
  if (!web_admin_ok(req)) return ESP_OK;
  char q[128], mac_s[40] = "", action[8] = "get", src_s[8] = "", t_s[20] = "";
  if (httpd_req_get_url_query_str(req, q, sizeof(q)) == ESP_OK) {
    (void)httpd_query_key_value(q, "mac", mac_s, sizeof(mac_s));
    (void)httpd_query_key_value(q, "action", action, sizeof(action));
    /* Saved from where (rew, roomeq, cleared) and when (the page's ms). */
    (void)httpd_query_key_value(q, "src", src_s, sizeof(src_s));
    (void)httpd_query_key_value(q, "t", t_s, sizeof(t_s));
  }
  /* The query is not URL-decoded: a ':' may come as %3A. */
  for (char *r = mac_s, *w = mac_s;; ++r, ++w) {
    if (r[0] == '%' && r[1] == '3' && (r[2] == 'A' || r[2] == 'a')) {
      *w = ':';
      r += 2;
    } else {
      *w = *r;
    }
    if (!*r) break;
  }
  uint8_t mac[6];
  const bool get = strcmp(action, "get") == 0;
  if (!parse_mac(mac_s, mac) ||
      (!get && strcmp(action, "apply") != 0 && strcmp(action, "both") != 0)) {
    httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST, "mac and action: get, apply or both");
    return ESP_FAIL;
  }
  strm_speaker_info_t *list = malloc(sizeof(strm_speaker_info_t) * SURROUND_MAX_SPEAKERS);
  char ip[16] = "", role[12] = ""; /* one of two speakers: the board finds it by its role */
  const size_t n = list ? strm_speakers_list(list) : 0U;
  for (size_t i = 0; i < n && !ip[0]; ++i) {
    if (!strm_same_board(list[i].mac, mac)) continue;
    const bool pair = strm_info_pair(&list[i]);
    if ((mac[0] & STRM_ID_SECOND) && !pair) break;
    strlcpy(ip, list[i].ip, sizeof(ip));
    if (pair) {
      const int a = list[i].config.channel, b = list[i].outputs.second;
      const int lo = a < b ? a : b, hi = a < b ? b : a;
      snprintf(role, sizeof(role), "&role=%d", (mac[0] & STRM_ID_SECOND) ? hi : lo);
    }
  }
  free(list);
  if (!ip[0]) {
    httpd_resp_set_status(req, "404 Not Found");
    return httpd_resp_sendstr(req, "The speaker is not connected");
  }
  if (!get && (req->content_len <= 0 || req->content_len > SPK_EQ_BODY_MAX)) {
    httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST, "Invalid EQ body");
    return ESP_FAIL;
  }
  char *buf = malloc(SPK_EQ_BODY_MAX + 1);
  if (!buf) {
    httpd_resp_send_err(req, HTTPD_500_INTERNAL_SERVER_ERROR, "Out of memory");
    return ESP_ERR_NO_MEM;
  }
  int len = 0;
  if (!get) {
    /* a bounded read: a client that stops sending must not hold the web
     * server's only task */
    if (web_recv_json(req, buf, SPK_EQ_BODY_MAX + 1) != ESP_OK) {
      free(buf);
      httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST, "Invalid EQ body");
      return ESP_FAIL;
    }
    len = (int)req->content_len;
  }
  char auth[160] = "";
  const size_t alen = httpd_req_get_hdr_value_len(req, "Authorization");
  if (alen > 0 && alen < sizeof(auth)) {
    (void)httpd_req_get_hdr_value_str(req, "Authorization", auth, sizeof(auth));
  }
  char url[64];
  snprintf(url, sizeof(url), "http://%s/api/eq?action=%s%s", ip, action, role);
  const esp_http_client_config_t cfg = {
      .url = url,
      .method = get ? HTTP_METHOD_GET : HTTP_METHOD_POST,
      /* the web server has one task: a speaker that does not answer holds
       * every other page and command meanwhile (a speaker answers in
       * well under a second) */
      .timeout_ms = 2000,
      .disable_auto_redirect = true,
  };
  esp_http_client_handle_t c = esp_http_client_init(&cfg);
  esp_err_t err = c ? ESP_OK : ESP_ERR_NO_MEM;
  int status = 0, got = 0;
  if (err == ESP_OK) {
    if (!get) esp_http_client_set_header(c, "Content-Type", "application/json");
    if (auth[0]) esp_http_client_set_header(c, "Authorization", auth);
    err = esp_http_client_open(c, get ? 0 : len);
  }
  if (err == ESP_OK && !get && esp_http_client_write(c, buf, len) != len) err = ESP_FAIL;
  if (err == ESP_OK && esp_http_client_fetch_headers(c) < 0) err = ESP_FAIL;
  if (err == ESP_OK) {
    status = esp_http_client_get_status_code(c);
    while (got < SPK_EQ_BODY_MAX) {
      const int r = esp_http_client_read(c, buf + got, SPK_EQ_BODY_MAX - got);
      if (r <= 0) break;
      got += r;
    }
  }
  if (c) esp_http_client_cleanup(c);
  if (err != ESP_OK) {
    free(buf);
    AP_LOGW("web_streamer", "EQ of %s: %s", ip, esp_err_to_name(err));
    httpd_resp_set_status(req, "502 Bad Gateway");
    return httpd_resp_sendstr(req, "The speaker did not answer");
  }
  /* Saved: the levels Calibrate set may be out of date for this speaker,
   * and where its EQ came from. */
  if (status == 200 && strcmp(action, "both") == 0) {
    strm_calib_note_eq_saved(mac);
    const uint8_t src = strcmp(src_s, "rew") == 0       ? STRM_EQ_SRC_REW
                        : strcmp(src_s, "roomeq") == 0  ? STRM_EQ_SRC_ROOMEQ
                        : strcmp(src_s, "cleared") == 0 ? STRM_EQ_SRC_CLEARED
                                                        : STRM_EQ_SRC_NONE;
    if (src != STRM_EQ_SRC_NONE) strm_calib_note_eq_source(mac, src, strtoll(t_s, NULL, 10));
  }
  char st[40];
  snprintf(st, sizeof(st), "%d %s", status, status == 200 ? "OK" : "Speaker");
  httpd_resp_set_status(req, st);
  httpd_resp_set_type(req, status == 200 ? "application/json" : "text/plain");
  httpd_resp_set_hdr(req, "Cache-Control", "no-store");
  const esp_err_t send = httpd_resp_send(req, buf, got);
  free(buf);
  return send;
}

const char *web_role_name(void) { return "streamer"; }

void web_role_board(cJSON *root) { (void)root; } /* a speaker's heading only */

/* The host name mDNS answers to now (set from the name at start). */
bool web_role_local_name(char *out, size_t len) {
  char host[MDNS_NAME_BUF_LEN] = "";
  if (!out || len == 0 || mdns_hostname_get(host) != ESP_OK || !host[0]) return false;
  return snprintf(out, len, "%s.local", host) < (int)len;
}

esp_err_t web_role_source_stop(void) {
  rtsp_server_stop();
  return ESP_OK;
}

bool web_role_source_idle(void) { return rtsp_server_is_idle(); }

esp_err_t web_role_source_start(void) { return rtsp_server_start(); }

/* ---- Speaker firmware the Streamer hands out (strm_fw.c) ---- */
static void fw_other_json(cJSON *o, const strm_fw_other_t *sp) {
  char mac[18];
  snprintf(mac, sizeof(mac), "%02x:%02x:%02x:%02x:%02x:%02x", sp->mac[0], sp->mac[1],
           sp->mac[2], sp->mac[3], sp->mac[4], sp->mac[5]);
  cJSON_AddStringToObject(o, "mac", mac);
  cJSON_AddStringToObject(o, "name", sp->name);
  cJSON_AddStringToObject(o, "ip", sp->ip);
  cJSON_AddStringToObject(o, "firmware", sp->firmware);
  cJSON_AddNumberToObject(o, "channel", sp->channel);
  if (sp->state) cJSON_AddStringToObject(o, "fw_update", sp->state);
}
/* In PSRAM for the moment: internal RAM is scarce on an ESP32-S3 Streamer. */
static strm_fw_busy_t *fw_busy_get(void) {
  strm_fw_busy_t *b = heap_caps_malloc_prefer(sizeof(*b), 2, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT,
                                              MALLOC_CAP_8BIT);
  if (b) strm_speakers_fw_busy(b);
  return b;
}
static esp_err_t speaker_fw_get_handler(httpd_req_t *req) {
  strm_fw_image_t img;
  strm_fw_get(&img);
  strm_fw_busy_t *busy = fw_busy_get();
  if (!busy) return httpd_resp_send_500(req);
  cJSON *r = cJSON_CreateObject();
  cJSON_AddBoolToObject(r, "success", true);
  cJSON_AddBoolToObject(r, "stored", img.valid);
  cJSON_AddNumberToObject(r, "capacity", (double)strm_fw_capacity());
  if (img.valid) {
    cJSON_AddStringToObject(r, "build", img.id);
    cJSON_AddNumberToObject(r, "size", img.size);
  }
  if (img.valid && img.halted) cJSON_AddStringToObject(r, "halted_by", img.halted_by);
  if (busy->active) {
    cJSON *b = cJSON_AddObjectToObject(r, "updating");
    fw_other_json(b, &busy->speaker);
    cJSON_AddNumberToObject(b, "seconds", busy->seconds);
    cJSON_AddStringToObject(b, "phase", busy->phase);
    cJSON_AddNumberToObject(b, "percent", busy->percent);
  }
  if (busy->other_count) {
    cJSON *a = cJSON_AddArrayToObject(r, "others");
    for (int i = 0; i < busy->other_count; ++i) {
      cJSON *o = cJSON_CreateObject();
      fw_other_json(o, &busy->others[i]);
      cJSON_AddItemToArray(a, o);
    }
  }
  if (busy->failed_count) {
    cJSON *f = cJSON_AddArrayToObject(r, "failed");
    for (int i = 0; i < busy->failed_count; ++i)
      cJSON_AddItemToArray(f, cJSON_CreateString(busy->failed[i]));
  }
  free(busy);
  web_send_json(req, r);
  return ESP_OK;
}
static esp_err_t speaker_fw_post_handler(httpd_req_t *req) {
  if (!web_admin_ok(req)) return ESP_OK;
  const char *why = NULL;
  const esp_err_t err = strm_fw_receive(req, &why);
  cJSON *r = cJSON_CreateObject();
  cJSON_AddBoolToObject(r, "success", err == ESP_OK);
  if (err != ESP_OK) cJSON_AddStringToObject(r, "error", why ? why : esp_err_to_name(err));
  strm_fw_image_t img;
  strm_fw_get(&img);
  if (img.valid) cJSON_AddStringToObject(r, "build", img.id);
  web_send_json(req, r);
  return ESP_OK;
}
/* Try again: the stored image, without another upload. */
static esp_err_t speaker_fw_retry_handler(httpd_req_t *req) {
  if (!web_admin_ok(req)) return ESP_OK;
  strm_fw_busy_t *busy = fw_busy_get();
  if (!busy) return httpd_resp_send_500(req);
  const bool updating = busy->active;
  free(busy);
  const char *why = updating ? "A speaker is updating now"
                    : strm_fw_retry() != ESP_OK ? "The Streamer holds no speaker firmware" : NULL;
  cJSON *r = cJSON_CreateObject();
  cJSON_AddBoolToObject(r, "success", why == NULL);
  if (why) cJSON_AddStringToObject(r, "error", why);
  web_send_json(req, r);
  return ESP_OK;
}
static esp_err_t speaker_fw_bin_handler(httpd_req_t *req) { return strm_fw_serve(req); }

#ifdef CONFIG_ESP_HOSTED_HOST
/* ---- Streamer on a P4: the firmware of its C6 Wi-Fi chip (System card) ---- */
static const char *c6_state_name(strm_c6_fw_state_t st) {
  switch (st) {
    case STRM_C6_FW_CHECKING: return "checking";
    case STRM_C6_FW_CURRENT: return "current";
    case STRM_C6_FW_UPDATING: return "updating";
    case STRM_C6_FW_GAVE_UP: return "gave_up";
    case STRM_C6_FW_FAILED: return "failed";
  }
  return "unknown";
}
static esp_err_t c6_get_handler(httpd_req_t *req) {
  strm_c6_fw_status_t st;
  strm_c6_fw_get_status(&st);
  cJSON *r = cJSON_CreateObject();
  cJSON_AddBoolToObject(r, "success", true);
  cJSON_AddStringToObject(r, "state", c6_state_name(st.state));
  cJSON_AddStringToObject(r, "c6_version", st.c6_version);
  cJSON_AddStringToObject(r, "image_version", st.image_version);
  cJSON_AddNumberToObject(r, "percent", st.percent);
  cJSON_AddStringToObject(r, "message", st.message);
  web_send_json(req, r);
  return ESP_OK;
}
/* {"action":"update"}: installs the Streamer's C6 image now; the Streamer
 * restarts after it (about 15 s). */
static esp_err_t c6_post_handler(httpd_req_t *req) {
  if (!web_admin_ok(req)) return ESP_OK;
  char b[64];
  if (web_recv_json(req, b, sizeof(b)) != ESP_OK) {
    httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST, "Invalid body");
    return ESP_FAIL;
  }
  cJSON *j = cJSON_Parse(b);
  cJSON *a = j ? cJSON_GetObjectItem(j, "action") : NULL;
  const bool update = cJSON_IsString(a) && strcmp(a->valuestring, "update") == 0;
  cJSON_Delete(j);
  if (!update) {
    httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST, "Unknown action");
    return ESP_FAIL;
  }
  const esp_err_t err = strm_c6_fw_update();
  cJSON *r = cJSON_CreateObject();
  cJSON_AddBoolToObject(r, "success", err == ESP_OK);
  if (err != ESP_OK) cJSON_AddStringToObject(r, "error", err == ESP_ERR_INVALID_STATE ? "An update is already running" : esp_err_to_name(err));
  web_send_json(req, r);
  return ESP_OK;
}
#endif

void web_role_register(httpd_handle_t server) {
  ESP_ERROR_CHECK(homekit_reset_register(server));
#define REG(U, M, H)                                                     \
  do {                                                                   \
    httpd_uri_t x = {.uri = U, .method = M, .handler = H};               \
    ESP_ERROR_CHECK(httpd_register_uri_handler(server, &x));             \
  } while (0)
  REG("/speakers", HTTP_GET, speakers_page_handler);
  REG("/api/speakers", HTTP_GET, speakers_get_handler);
  REG("/api/speakers", HTTP_POST, speakers_post_handler);
#if CONFIG_AIRPLAY_MULTICHANNEL
  REG("/api/airplay/formats", HTTP_GET, airplay_formats_get_handler);
  REG("/api/airplay/formats", HTTP_POST, airplay_formats_post_handler);
#endif
  REG("/api/audio/remote", HTTP_GET, remote_get_handler);
  REG("/api/audio/remote", HTTP_POST, remote_post_handler);
#if CONFIG_STREAMER_AIRPLAY_ARTWORK
  REG("/api/audio/airplay-cover", HTTP_GET, airplay_cover_get_handler);
#endif
  REG("/api/calibration", HTTP_GET, calibration_get_handler);
  REG("/api/calibration", HTTP_POST, calibration_post_handler);
  REG("/api/calibration/sweep", HTTP_GET, calibration_sweep_handler);
  REG("/roomeq", HTTP_GET, roomeq_page_handler);
  REG("/api/speakers/eq", HTTP_POST, speaker_eq_handler);
  REG("/api/speakers/firmware", HTTP_GET, speaker_fw_get_handler);
  REG("/api/speakers/firmware", HTTP_POST, speaker_fw_post_handler);
  REG("/api/speakers/firmware/retry", HTTP_POST, speaker_fw_retry_handler);
  REG(SURROUND_FW_PATH, HTTP_GET, speaker_fw_bin_handler);
#ifdef CONFIG_ESP_HOSTED_HOST
  REG("/api/c6", HTTP_GET, c6_get_handler);
  REG("/api/c6", HTTP_POST, c6_post_handler);
#endif
#undef REG
  strm_radio_register_web(server);
  strm_rew_register_web(server);
  strm_roomeq_store_register_web(server);
#if CONFIG_STREAMER_USB_PLAYER
  strm_player_register_web(server);
#endif
}
