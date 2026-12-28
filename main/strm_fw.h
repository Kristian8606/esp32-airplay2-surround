#pragma once

/* Streamer: the speaker firmware it hands out.
 *
 * The speakers page uploads a speaker .bin once; the Streamer keeps it in the
 * "storage" partition (otherwise unused) with its size, SHA-256 and build id
 * in NVS. strm_speakers.c then sends FW_UPDATE to every speaker whose HELLO
 * shows another build, one at a time and at once (a speaker in a stream
 * stops playing for it), and the speaker fetches the image from
 * strm_fw_serve(). */

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "esp_err.h"
#include "esp_http_server.h"

typedef struct {
  bool valid;
  char id[24];          /* "v4.5.9 1a2b3c4d", as firmware_id() on a speaker */
  uint32_t size;
  uint8_t sha256[32];
  uint32_t generation;  /* changes with every upload and strm_fw_retry() */
  /* The rollout stopped because this speaker did not come back with the
   * image (strm_fw_halt); the next upload or strm_fw_retry() clears it. Kept
   * across restarts. */
  bool halted;
  char halted_by[24];
} strm_fw_image_t;

esp_err_t strm_fw_init(void);
void strm_fw_get(strm_fw_image_t *out);
/* The partition's size: the largest image that fits. */
size_t strm_fw_capacity(void);

/* Stop handing out the stored image: a speaker that installed it did not
 * come back with it, so it may not start. Until the next upload or
 * strm_fw_retry(). */
void strm_fw_halt(const char *speaker_name);
/* Start over with the stored image: no stop, new tries for every speaker with
 * another build. ESP_ERR_NOT_FOUND when none is stored. */
esp_err_t strm_fw_retry(void);

/* POST body: a speaker .bin. On failure *why says what was wrong. */
esp_err_t strm_fw_receive(httpd_req_t *req, const char **why);
/* GET: the stored image (404 when there is none). Sent by a task of its own,
 * so the web pages answer meanwhile; without memory for it, by the web server
 * itself, whose pages then wait. */
esp_err_t strm_fw_serve(httpd_req_t *req);

/* The last or running transfer of the image. */
typedef struct {
  uint32_t ip;      /* who fetches it, network byte order; 0 = none yet */
  uint32_t sent, size;
  bool active;
  int64_t ended_us; /* esp_timer, 0 while active */
} strm_fw_progress_t;
void strm_fw_progress(strm_fw_progress_t *out);
/* A new FW_UPDATE goes out: forget the transfer before it. */
void strm_fw_progress_clear(void);
