#include "strm_fw.h"
#include "strm_roomeq_store.h"

#include <stdio.h>
#include <string.h>
#include <sys/socket.h>

#include "airplay_log.h"
#include "esp_app_desc.h"
#include "esp_app_format.h"
#include "esp_heap_caps.h"
#include "esp_log.h"
#include "esp_partition.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "freertos/task.h"
#include "nvs.h"
#include "sodium.h"

static const char *TAG = "strm_fw";

#define STRM_FW_PARTITION   "storage"
#define STRM_FW_NVS_NS      "strm_fw"
#define STRM_FW_NVS_KEY     "image"
#define STRM_FW_NVS_HALT    "halt" /* name of the speaker that stopped it */
#define STRM_FW_NVS_MAGIC   0x47574657U /* "GWFW" */
#define STRM_FW_BUF         4096U
#define STRM_FW_ERASE_BLOCK (64U * 1024U)
#define STRM_FW_IDLE_US     (15LL * 1000000LL)
#define STRM_FW_SEND_STALLS 50 /* send timeouts in a row before giving up */
/* The sending task reads flash, so its stack is internal RAM. That is scarce on
 * an ESP32-S3 Streamer: with less than this left, the web server sends. */
#define STRM_FW_SEND_STACK    4096U
#define STRM_FW_SEND_PRIORITY 2
#define STRM_FW_SEND_RESERVE  (24U * 1024U)
#define STRM_FW_STOP_MS       7000 /* longer than one send timeout (5 s) */
/* Only a speaker image is stored: its project name starts with this. */
#define STRM_FW_PROJECT     "airplay-speaker"

typedef struct {
  uint32_t magic;
  uint32_t size;
  uint8_t sha256[32];
  char id[24];
} strm_fw_record_t;

static const esp_partition_t *s_part;
static size_t s_cap; /* how much of s_part an image may use */
static SemaphoreHandle_t s_lock;
static strm_fw_image_t s_img;
static strm_fw_progress_t s_tx; /* under s_lock */
static volatile bool s_tx_stop;

static void save_record(const strm_fw_image_t *img) {
  nvs_handle_t h;
  if (nvs_open(STRM_FW_NVS_NS, NVS_READWRITE, &h) != ESP_OK) return;
  if (img) {
    strm_fw_record_t r = {.magic = STRM_FW_NVS_MAGIC, .size = img->size};
    memcpy(r.sha256, img->sha256, sizeof(r.sha256));
    memcpy(r.id, img->id, sizeof(r.id));
    (void)nvs_set_blob(h, STRM_FW_NVS_KEY, &r, sizeof(r));
  } else {
    (void)nvs_erase_key(h, STRM_FW_NVS_KEY);
  }
  (void)nvs_commit(h);
  nvs_close(h);
}

static void save_halt(const char *name) {
  nvs_handle_t h;
  if (nvs_open(STRM_FW_NVS_NS, NVS_READWRITE, &h) != ESP_OK) return;
  if (name) (void)nvs_set_str(h, STRM_FW_NVS_HALT, name);
  else (void)nvs_erase_key(h, STRM_FW_NVS_HALT);
  (void)nvs_commit(h);
  nvs_close(h);
}

void strm_fw_halt(const char *speaker_name) {
  if (!s_lock) return;
  char name[sizeof(s_img.halted_by)];
  strlcpy(name, speaker_name && speaker_name[0] ? speaker_name : "?", sizeof(name));
  xSemaphoreTake(s_lock, portMAX_DELAY);
  s_img.halted = true;
  memcpy(s_img.halted_by, name, sizeof(name));
  xSemaphoreGive(s_lock);
  save_halt(name);
  ESP_LOGE(TAG, "speaker firmware %s held back: %s did not come back with it; "
                "press Try again on the speakers page to continue",
           s_img.id, name);
}

esp_err_t strm_fw_retry(void) {
  if (!s_lock) return ESP_ERR_NOT_FOUND;
  xSemaphoreTake(s_lock, portMAX_DELAY);
  const bool valid = s_img.valid;
  const bool halted = s_img.halted;
  if (valid) {
    s_img.generation++;
    s_img.halted = false;
    s_img.halted_by[0] = '\0';
  }
  xSemaphoreGive(s_lock);
  if (!valid) return ESP_ERR_NOT_FOUND;
  if (halted) save_halt(NULL);
  AP_LOGI(TAG, "speaker firmware: starting over with the speakers that run "
               "another build");
  return ESP_OK;
}

esp_err_t strm_fw_init(void) {
  s_lock = xSemaphoreCreateMutex();
  if (!s_lock) return ESP_ERR_NO_MEM;
  s_part = esp_partition_find_first(ESP_PARTITION_TYPE_DATA,
                                    ESP_PARTITION_SUBTYPE_ANY, STRM_FW_PARTITION);
  if (!s_part) {
    ESP_LOGW(TAG, "no \"%s\" partition: speakers cannot update from the Streamer",
             STRM_FW_PARTITION);
    return ESP_ERR_NOT_FOUND;
  }
  /* The speaker cards may keep the end of the partition (strm_roomeq_store.h). */
  s_cap = strm_roomeq_store_start_in(s_part);
  nvs_handle_t h;
  strm_fw_record_t r = {0};
  size_t len = sizeof(r);
  if (nvs_open(STRM_FW_NVS_NS, NVS_READONLY, &h) == ESP_OK) {
    if (nvs_get_blob(h, STRM_FW_NVS_KEY, &r, &len) == ESP_OK && len == sizeof(r) &&
        r.magic == STRM_FW_NVS_MAGIC && r.size > 0 && r.size <= s_cap) {
      s_img.valid = true;
      s_img.size = r.size;
      memcpy(s_img.sha256, r.sha256, sizeof(s_img.sha256));
      memcpy(s_img.id, r.id, sizeof(s_img.id));
      s_img.id[sizeof(s_img.id) - 1] = '\0';
      s_img.generation = 1;
    }
    size_t nlen = sizeof(s_img.halted_by);
    if (nvs_get_str(h, STRM_FW_NVS_HALT, s_img.halted_by, &nlen) == ESP_OK) {
      s_img.halted = true;
    }
    nvs_close(h);
  }
  if (s_img.valid && s_img.halted) {
    AP_LOGW(TAG, "speaker firmware %s held back since %s did not come back with it",
            s_img.id, s_img.halted_by);
  } else if (s_img.valid) {
    AP_LOGI(TAG, "speaker firmware %s (%u bytes) ready for the speakers", s_img.id,
            (unsigned)s_img.size);
  } else {
    AP_LOGI(TAG, "no speaker firmware stored (%u KiB available)",
            (unsigned)(s_cap / 1024U));
  }
  return ESP_OK;
}

void strm_fw_get(strm_fw_image_t *out) {
  memset(out, 0, sizeof(*out));
  if (!s_lock) return;
  xSemaphoreTake(s_lock, portMAX_DELAY);
  *out = s_img;
  xSemaphoreGive(s_lock);
}

size_t strm_fw_capacity(void) { return s_part ? s_cap : 0U; }

void strm_fw_progress(strm_fw_progress_t *out) {
  memset(out, 0, sizeof(*out));
  if (!s_lock) return;
  xSemaphoreTake(s_lock, portMAX_DELAY);
  *out = s_tx;
  xSemaphoreGive(s_lock);
}

void strm_fw_progress_clear(void) {
  if (!s_lock) return;
  xSemaphoreTake(s_lock, portMAX_DELAY);
  s_tx.ip = 0; /* one still running goes on, for nobody */
  xSemaphoreGive(s_lock);
}

/* End a running transfer, before the image changes or another speaker takes
 * it. False when it does not end in time. */
static bool stop_sending(void) {
  strm_fw_progress_t p;
  strm_fw_progress(&p);
  if (!p.active) return true;
  s_tx_stop = true;
  for (int ms = 0; ms < STRM_FW_STOP_MS; ms += 50) {
    vTaskDelay(pdMS_TO_TICKS(50));
    strm_fw_progress(&p);
    if (!p.active) return true;
  }
  return false;
}

/* Receive up to `want` bytes; false on an error or a stalled sender. */
static bool recv_some(httpd_req_t *req, uint8_t *buf, size_t want, size_t *got) {
  const int64_t deadline = esp_timer_get_time() + STRM_FW_IDLE_US;
  for (;;) {
    const int n = httpd_req_recv(req, (char *)buf, want);
    if (n > 0) {
      *got = (size_t)n;
      return true;
    }
    if (n != HTTPD_SOCK_ERR_TIMEOUT || esp_timer_get_time() >= deadline) return false;
  }
}

/* The build id the speaker will report: version and the first 4 bytes of the
 * ELF SHA-256 (firmware_id.c). Checks that it is a speaker image. */
static bool image_id(const uint8_t *head, size_t len, char *id, size_t id_len,
                     const char **why) {
  const size_t desc_off = sizeof(esp_image_header_t) + sizeof(esp_image_segment_header_t);
  const esp_image_header_t *ih = (const esp_image_header_t *)head;
  if (len < desc_off + sizeof(esp_app_desc_t) || ih->magic != ESP_IMAGE_HEADER_MAGIC) {
    *why = "Not an ESP32 firmware image";
    return false;
  }
  esp_app_desc_t d;
  memcpy(&d, head + desc_off, sizeof(d));
  if (d.magic_word != ESP_APP_DESC_MAGIC_WORD) {
    *why = "Not an ESP32 firmware image";
    return false;
  }
  d.project_name[sizeof(d.project_name) - 1] = '\0';
  d.version[sizeof(d.version) - 1] = '\0';
  if (strncmp(d.project_name, STRM_FW_PROJECT, strlen(STRM_FW_PROJECT)) != 0) {
    *why = strncmp(d.project_name, "airplay-streamer_", 17) == 0
               ? "This is the Streamer firmware: choose it in the Streamer row of the Firmware panel"
               : "Not a speaker firmware (airplay-speaker_*.bin)";
    return false;
  }
  /* Cut at id_len like the speaker's own HELLO, so the two compare equal. */
  char full[sizeof(d.version) + 16];
  snprintf(full, sizeof(full), "%s %02x%02x%02x%02x", d.version, d.app_elf_sha256[0],
           d.app_elf_sha256[1], d.app_elf_sha256[2], d.app_elf_sha256[3]);
  strlcpy(id, full, id_len);
  return true;
}

esp_err_t strm_fw_receive(httpd_req_t *req, const char **why) {
  *why = "Upload failed";
  if (!s_part) {
    *why = "This Streamer has no storage partition";
    return ESP_ERR_NOT_FOUND;
  }
  const size_t total = req->content_len;
  if (total == 0 || total > s_cap) {
    *why = total ? "Firmware larger than the Streamer's storage partition"
                 : "No firmware uploaded";
    return ESP_ERR_INVALID_SIZE;
  }
  uint8_t *buf = heap_caps_malloc(STRM_FW_BUF, MALLOC_CAP_8BIT);
  if (!buf) return ESP_ERR_NO_MEM;

  /* The first block names the image before anything is erased. */
  size_t have = 0;
  while (have < STRM_FW_BUF && have < total) {
    size_t got = 0;
    if (!recv_some(req, buf + have, (STRM_FW_BUF < total ? STRM_FW_BUF : total) - have,
                   &got)) {
      heap_caps_free(buf);
      return ESP_FAIL;
    }
    have += got;
  }
  char id[24];
  if (!image_id(buf, have, id, sizeof(id), why)) {
    heap_caps_free(buf);
    return ESP_ERR_INVALID_STATE;
  }

  /* A speaker must not get a mix of the two. */
  if (!stop_sending()) {
    heap_caps_free(buf);
    *why = "The Streamer is still sending the old firmware to a speaker: try again in a minute";
    return ESP_ERR_INVALID_STATE;
  }

  /* From here the stored image is gone until this one is complete. */
  xSemaphoreTake(s_lock, portMAX_DELAY);
  s_img.valid = false;
  xSemaphoreGive(s_lock);
  save_record(NULL);
  AP_LOGI(TAG, "receiving speaker firmware %s (%u bytes)", id, (unsigned)total);

  crypto_hash_sha256_state sha;
  crypto_hash_sha256_init(&sha);
  size_t written = 0, erased = 0;
  esp_err_t err = ESP_OK;
  for (;;) {
    while (erased < written + have) {
      size_t n = STRM_FW_ERASE_BLOCK;
      if (erased + n > s_cap) n = s_cap - erased;
      err = esp_partition_erase_range(s_part, erased, n);
      if (err != ESP_OK) break;
      erased += n;
    }
    if (err == ESP_OK) err = esp_partition_write(s_part, written, buf, have);
    if (err != ESP_OK) {
      *why = "Writing the Streamer's flash failed";
      break;
    }
    crypto_hash_sha256_update(&sha, buf, have);
    written += have;
    if (written >= total) break;
    const size_t want = total - written < STRM_FW_BUF ? total - written : STRM_FW_BUF;
    if (!recv_some(req, buf, want, &have)) {
      err = ESP_FAIL;
      *why = "Upload interrupted";
      break;
    }
  }
  uint8_t digest[crypto_hash_sha256_BYTES];
  crypto_hash_sha256_final(&sha, digest);
  heap_caps_free(buf);
  if (err != ESP_OK) {
    ESP_LOGE(TAG, "speaker firmware upload failed: %s", *why);
    return err;
  }

  xSemaphoreTake(s_lock, portMAX_DELAY);
  s_img.valid = true;
  s_img.size = (uint32_t)total;
  memcpy(s_img.sha256, digest, sizeof(digest));
  memcpy(s_img.id, id, sizeof(s_img.id));
  s_img.generation++;
  s_img.halted = false; /* a new upload: the rollout starts over */
  s_img.halted_by[0] = '\0';
  const strm_fw_image_t img = s_img;
  xSemaphoreGive(s_lock);
  save_record(&img);
  save_halt(NULL);
  AP_LOGI(TAG, "speaker firmware %s stored: speakers with another build update "
               "one at a time, now",
          img.id);
  return ESP_OK;
}

/* httpd_send() may take part of a buffer. */
static esp_err_t send_raw(httpd_req_t *req, const void *data, size_t len) {
  const char *p = data;
  int stalls = 0;
  while (len > 0) {
    if (s_tx_stop) return ESP_ERR_INVALID_STATE;
    const int n = httpd_send(req, p, len);
    if (n == HTTPD_SOCK_ERR_TIMEOUT && ++stalls < STRM_FW_SEND_STALLS) continue;
    if (n <= 0) return ESP_FAIL;
    stalls = 0;
    p += n;
    len -= (size_t)n;
  }
  return ESP_OK;
}

/* A plain response with Content-Length, not chunked: the speaker reads it
 * with a few lines of socket code instead of a full HTTP client (about 100
 * KiB of firmware, which the storage partition cannot spare). */
static esp_err_t send_image(httpd_req_t *req, const strm_fw_image_t *img) {
  esp_err_t err = ESP_ERR_NO_MEM;
  uint8_t *buf = heap_caps_malloc(STRM_FW_BUF, MALLOC_CAP_8BIT);
  if (buf) {
    char hdr[160];
    const int hl = snprintf(hdr, sizeof(hdr),
                            "HTTP/1.1 200 OK\r\nContent-Type: application/octet-stream\r\n"
                            "Content-Length: %u\r\nConnection: close\r\n\r\n",
                            (unsigned)img->size);
    err = send_raw(req, hdr, (size_t)hl);
    for (size_t off = 0; err == ESP_OK && off < img->size;) {
      const size_t n = img->size - off < STRM_FW_BUF ? img->size - off : STRM_FW_BUF;
      err = esp_partition_read(s_part, off, buf, n);
      if (err == ESP_OK) err = send_raw(req, buf, n);
      if (err != ESP_OK) break;
      off += n;
      xSemaphoreTake(s_lock, portMAX_DELAY);
      s_tx.sent = (uint32_t)off;
      xSemaphoreGive(s_lock);
    }
    heap_caps_free(buf);
  }
  if (err != ESP_OK) ESP_LOGW(TAG, "sending speaker firmware stopped: %s", esp_err_to_name(err));
  return err;
}

static void sending_ended(void) {
  xSemaphoreTake(s_lock, portMAX_DELAY);
  s_tx.active = false;
  s_tx.ended_us = esp_timer_get_time();
  xSemaphoreGive(s_lock);
}

typedef struct {
  httpd_req_t *req;
  strm_fw_image_t img;
} send_job_t;

static void send_task(void *arg) {
  send_job_t *job = arg;
  const esp_err_t err = send_image(job->req, &job->img);
  AP_LOGI(TAG, "transfer ended: %u bytes of its stack unused, %u KiB internal RAM free",
          (unsigned)uxTaskGetStackHighWaterMark(NULL),
          (unsigned)(heap_caps_get_free_size(MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT) / 1024U));
  /* Connection: close, as announced. The web server closes the socket once it
   * reads the end of it. */
  (void)shutdown(httpd_req_to_sockfd(job->req), err == ESP_OK ? SHUT_WR : SHUT_RDWR);
  httpd_req_async_handler_complete(job->req);
  free(job);
  sending_ended();
  vTaskDelete(NULL);
}

/* The transfer in its own task; false: no memory for it. */
static bool send_in_task(httpd_req_t *req, const strm_fw_image_t *img) {
  if (heap_caps_get_free_size(MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT) <
      STRM_FW_SEND_STACK + STRM_FW_SEND_RESERVE) {
    return false;
  }
  send_job_t *job = malloc(sizeof(*job));
  if (!job) return false;
  job->img = *img;
  if (httpd_req_async_handler_begin(req, &job->req) != ESP_OK) {
    free(job);
    return false;
  }
  if (xTaskCreate(send_task, "strm_fw_send", STRM_FW_SEND_STACK, job,
                  STRM_FW_SEND_PRIORITY, NULL) == pdPASS) {
    return true;
  }
  httpd_req_async_handler_complete(job->req);
  free(job);
  return false;
}

static uint32_t peer_ip(int fd) {
  struct sockaddr_storage a;
  socklen_t len = sizeof(a);
  if (getpeername(fd, (struct sockaddr *)&a, &len) != 0) return 0;
  if (a.ss_family == AF_INET) return ((struct sockaddr_in *)&a)->sin_addr.s_addr;
#if CONFIG_LWIP_IPV6
  if (a.ss_family == AF_INET6) /* the web server listens on both: ::ffff:a.b.c.d */
    return ((struct sockaddr_in6 *)&a)->sin6_addr.un.u32_addr[3];
#endif
  return 0;
}

esp_err_t strm_fw_serve(httpd_req_t *req) {
  if (!s_part || !stop_sending()) {
    httpd_resp_set_status(req, "503 Service Unavailable");
    httpd_resp_sendstr(req, "Busy with another speaker");
    return ESP_FAIL;
  }
  strm_fw_image_t img;
  strm_fw_get(&img);
  if (!img.valid) {
    httpd_resp_send_err(req, HTTPD_404_NOT_FOUND, "No speaker firmware stored");
    return ESP_FAIL;
  }
  const uint32_t ip = peer_ip(httpd_req_to_sockfd(req));
  xSemaphoreTake(s_lock, portMAX_DELAY);
  s_tx = (strm_fw_progress_t){.ip = ip, .size = img.size, .active = true};
  xSemaphoreGive(s_lock);
  s_tx_stop = false;
  AP_LOGI(TAG, "sending speaker firmware %s", img.id);
  if (send_in_task(req, &img)) return ESP_OK;
  AP_LOGI(TAG, "little internal RAM: the pages wait until the speaker has it");
  const esp_err_t err = send_image(req, &img);
  sending_ended();
  (void)httpd_sess_trigger_close(req->handle, httpd_req_to_sockfd(req));
  return err;
}
