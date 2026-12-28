/* SPDX-License-Identifier: Apache-2.0 */

#pragma once

/* Between the shared web server (web_server.c) and each firmware's own pages
 * and APIs (main/web_streamer.c, speaker/main/web_speaker.c). */

#include <stdbool.h>
#include <stdint.h>

#include "cJSON.h"
#include "esp_err.h"
#include "esp_http_server.h"

/* ---- Helpers of the shared web server ---- */

/* A page embedded in the firmware image, sent in chunks. */
esp_err_t web_serve_page(httpd_req_t *req, const uint8_t *start,
                         const uint8_t *end);
/* A JSON body of at most cap - 1 bytes, NUL-terminated. */
esp_err_t web_recv_json(httpd_req_t *req, char *buf, size_t cap);
/* Sends r and frees it. */
void web_send_json(httpd_req_t *req, cJSON *r);
/* A JSON number as an integer: round(value * scale) into *out when the
 * value is a finite number and the result is within min..max; false (and
 * *out untouched) otherwise. Casting an out-of-range double straight to an
 * integer type is undefined in C; this is the checked way. */
bool web_json_int(const cJSON *v, double scale, long min, long max, long *out);
/* The admin password check (menuconfig); on false a 401 has been sent. */
bool web_admin_ok(httpd_req_t *req);
void web_log_memory(const char *where);

/* Maintenance that needs the audio memory (Wi-Fi scan, latency test): stop
 * the audio source and release the engine. *paused is false when nothing
 * was running. Not ESP_OK: a response has been sent; return from the
 * handler. */
esp_err_t web_audio_pause(httpd_req_t *req, const char *what, bool *paused);
/* After web_role_source_stop(): waits up to 30 s for the source to be idle. */
bool web_source_wait_idle(void);
/* Undo web_audio_pause(). Not ESP_OK: a response has been sent and the ESP
 * reboots. */
esp_err_t web_audio_resume(httpd_req_t *req, const char *what);

/* ---- Implemented by each firmware ---- */

/* "streamer" or "speaker", for the page (/api/system/info). */
const char *web_role_name(void);
/* The name it answers to on mDNS ("name.local"), for the page; false when
 * it has none (a speaker only looks for the Streamer on mDNS). */
bool web_role_local_name(char *out, size_t len);
/* For the heading of its pages (web/board.js, GET /api/board): role, outputs,
 * detail. The Streamer adds nothing and has no heading. */
void web_role_board(cJSON *root);
/* Its own pages and APIs. */
void web_role_register(httpd_handle_t server);
/* The page at "/" while the device is on Wi-Fi (before that, "/" is the
 * settings page with the Wi-Fi setup). The settings page is always at
 * "/settings" too. */
esp_err_t web_role_home(httpd_req_t *req);
/* The settings page (index.html), for web_role_home(). */
esp_err_t web_serve_settings(httpd_req_t *req);
/* What feeds the audio engine (the Streamer's RTSP server, a speaker's link
 * to the Streamer), stopped before maintenance or OTA and started again. */
esp_err_t web_role_source_stop(void);
bool web_role_source_idle(void);
esp_err_t web_role_source_start(void);
