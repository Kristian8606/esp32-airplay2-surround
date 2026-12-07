#include "strm_roomeq_store.h"

#include <assert.h>
#include <inttypes.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "airplay_log.h"
#include "cJSON.h"
#include "esp_heap_caps.h"
#include "esp_log.h"
#include "esp_rom_crc.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "freertos/task.h"
#include "surround_proto.h"
#include "web_server_internal.h"

static const char *TAG = "roomeq_store";

#define SLOTS         SURROUND_MAX_SPEAKERS
#define HDR_BYTES     64U
#define CARD_MAX      (STRM_ROOMEQ_SLOT_BYTES - HDR_BYTES)
#define SECTOR        4096U
#define MAGIC         0x31535152U /* "RQS1" */
#define VERSION       1U
#define PAUSE_MS      20          /* between two sectors: the audio tasks run */
#define TASK_STACK    4096U       /* internal RAM: a flash write needs it */
#define TASK_PRIORITY 2
#define RECV_TRIES    20
#define FLAG_SAVED    0x0001U     /* the page saved this speaker's EQ on it (saved=1) */

typedef struct __attribute__((packed)) {
  uint32_t magic;
  uint16_t version;
  uint16_t header_bytes;
  uint8_t mac[6];
  uint16_t flags;  /* FLAG_SAVED; 0 in a header written before it */
  uint32_t length; /* of the card after the header */
  uint32_t crc;    /* esp_rom_crc32_le(0, card, length) */
  int64_t t;       /* ms since 1970, from the page */
  uint8_t pad[HDR_BYTES - 32U];
} slot_hdr_t;
static_assert(sizeof(slot_hdr_t) == HDR_BYTES, "slot header");
static_assert(STRM_ROOMEQ_SLOT_BYTES % SECTOR == 0U, "whole sectors");

/* A card on its way to flash (or a delete), per slot. */
typedef struct {
  bool on, del;
  uint8_t mac[6];
  uint16_t flags;
  int64_t t;
  uint8_t *buf; /* PSRAM */
  uint32_t len;
} job_t;

static const esp_partition_t *s_part;
static size_t s_base;
static bool s_located, s_scanned;
static SemaphoreHandle_t s_lock;
static slot_hdr_t s_hdr[SLOTS]; /* valid where s_ok */
static bool s_ok[SLOTS];
static job_t s_job[SLOTS];      /* waiting for the task */
static job_t s_writing;         /* the one the task writes now (served from memory) */
static int s_writing_slot = -1;
static TaskHandle_t s_task;

/* ---- where ---- */

static void locate(void) {
  if (s_located) return;
  s_located = true;
  const size_t need = (size_t)SLOTS * STRM_ROOMEQ_SLOT_BYTES;
  const esp_partition_t *p =
      esp_partition_find_first(ESP_PARTITION_TYPE_DATA, ESP_PARTITION_SUBTYPE_ANY, "userdata");
  if (p && p->size >= need) {
    s_part = p;
    s_base = 0;
  } else {
    p = esp_partition_find_first(ESP_PARTITION_TYPE_DATA, ESP_PARTITION_SUBTYPE_ANY, "storage");
    if (p && p->size >= STRM_ROOMEQ_FW_MAX + need) {
      s_part = p;
      s_base = STRM_ROOMEQ_FW_MAX;
    }
  }
  if (s_part) {
    AP_LOGI(TAG, "speaker cards: %u slots of %u KB in \"%s\" from 0x%x",
            (unsigned)SLOTS, (unsigned)(STRM_ROOMEQ_SLOT_BYTES / 1024U), s_part->label,
            (unsigned)s_base);
  } else {
    AP_LOGI(TAG, "speaker cards: no room on this flash, the page keeps them in the browser");
  }
}

bool strm_roomeq_store_available(void) {
  locate();
  return s_part != NULL;
}

size_t strm_roomeq_store_start_in(const esp_partition_t *p) {
  locate();
  if (!p) return 0;
  return s_part && p->address == s_part->address ? s_base : p->size;
}

static size_t slot_at(int k) { return s_base + (size_t)k * STRM_ROOMEQ_SLOT_BYTES; }

/* ---- reading ---- */

/* The CRC of a card in flash, read a sector at a time. */
static bool crc_ok(int k, const slot_hdr_t *h) {
  uint8_t *b = heap_caps_malloc(SECTOR, MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT);
  if (!b) return false;
  uint32_t crc = 0, done = 0;
  bool ok = true;
  while (ok && done < h->length) {
    const uint32_t n = h->length - done < SECTOR ? h->length - done : SECTOR;
    ok = esp_partition_read(s_part, slot_at(k) + HDR_BYTES + done, b, n) == ESP_OK;
    if (ok) crc = esp_rom_crc32_le(crc, b, n);
    done += n;
  }
  free(b);
  return ok && crc == h->crc;
}

/* Every slot's header, checked once (the first request). Caller holds s_lock. */
static void scan(void) {
  if (s_scanned || !s_part) return;
  s_scanned = true;
  int valid = 0;
  for (int k = 0; k < SLOTS; ++k) {
    slot_hdr_t h;
    s_ok[k] = esp_partition_read(s_part, slot_at(k), &h, sizeof(h)) == ESP_OK &&
              h.magic == MAGIC && h.version == VERSION && h.header_bytes == HDR_BYTES &&
              h.length > 0U && h.length <= CARD_MAX && crc_ok(k, &h);
    if (s_ok[k]) {
      s_hdr[k] = h;
      valid++;
    }
  }
  AP_LOGI(TAG, "speaker cards: %d kept", valid);
}

static bool init_once(void) {
  locate();
  if (!s_part) return false;
  if (!s_lock) s_lock = xSemaphoreCreateMutex();
  if (!s_lock) return false;
  xSemaphoreTake(s_lock, portMAX_DELAY);
  scan();
  xSemaphoreGive(s_lock);
  return true;
}

/* The slot that holds mac (kept, waiting or being written), or -1. Caller
 * holds s_lock. */
static int slot_of(const uint8_t mac[6]) {
  for (int k = 0; k < SLOTS; ++k) {
    if (s_job[k].on && memcmp(s_job[k].mac, mac, 6) == 0) return k;
    if (k == s_writing_slot && memcmp(s_writing.mac, mac, 6) == 0) return k;
    if (s_ok[k] && memcmp(s_hdr[k].mac, mac, 6) == 0) return k;
  }
  return -1;
}

/* ---- writing (the task) ---- */

static esp_err_t write_slot(int k, const job_t *j) {
  const size_t at = slot_at(k);
  if (j->del) return esp_partition_erase_range(s_part, at, SECTOR); /* the header goes */
  const uint32_t sectors = (HDR_BYTES + j->len + SECTOR - 1U) / SECTOR;
  esp_err_t err = ESP_OK;
  for (uint32_t s = 0; s < sectors && err == ESP_OK; ++s) {
    err = esp_partition_erase_range(s_part, at + (size_t)s * SECTOR, SECTOR);
    vTaskDelay(pdMS_TO_TICKS(PAUSE_MS));
  }
  /* The card through an internal buffer (the flash cannot read PSRAM while
   * it writes), then the header. */
  uint8_t *b = err == ESP_OK ? heap_caps_malloc(SECTOR, MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT)
                             : NULL;
  if (err == ESP_OK && !b) err = ESP_ERR_NO_MEM;
  for (uint32_t done = 0; err == ESP_OK && done < j->len;) {
    const uint32_t n = j->len - done < SECTOR ? j->len - done : SECTOR;
    memcpy(b, j->buf + done, n);
    err = esp_partition_write(s_part, at + HDR_BYTES + done, b, n);
    done += n;
    vTaskDelay(pdMS_TO_TICKS(PAUSE_MS));
  }
  if (err == ESP_OK) {
    slot_hdr_t h = {.magic = MAGIC, .version = VERSION, .header_bytes = HDR_BYTES,
                    .flags = j->flags, .length = j->len,
                    .crc = esp_rom_crc32_le(0, j->buf, j->len), .t = j->t};
    memcpy(h.mac, j->mac, 6);
    memcpy(b, &h, sizeof(h));
    err = esp_partition_write(s_part, at, b, sizeof(h));
  }
  free(b);
  return err;
}

static void store_task(void *arg) {
  (void)arg;
  for (;;) {
    (void)ulTaskNotifyTake(pdTRUE, portMAX_DELAY);
    for (;;) {
      int k = -1;
      xSemaphoreTake(s_lock, portMAX_DELAY);
      for (int i = 0; i < SLOTS && k < 0; ++i) {
        if (s_job[i].on) k = i;
      }
      if (k >= 0) {
        s_writing = s_job[k];
        s_writing_slot = k;
        s_job[k] = (job_t){0};
        s_ok[k] = false; /* the slot is being rewritten */
      }
      xSemaphoreGive(s_lock);
      if (k < 0) break;
      const esp_err_t err = write_slot(k, &s_writing);
      xSemaphoreTake(s_lock, portMAX_DELAY);
      if (err == ESP_OK && !s_writing.del) {
        slot_hdr_t *h = &s_hdr[k];
        memset(h, 0, sizeof(*h));
        h->magic = MAGIC;
        h->version = VERSION;
        h->header_bytes = HDR_BYTES;
        memcpy(h->mac, s_writing.mac, 6);
        h->flags = s_writing.flags;
        h->length = s_writing.len;
        h->crc = esp_rom_crc32_le(0, s_writing.buf, s_writing.len);
        h->t = s_writing.t;
        s_ok[k] = true;
      }
      const uint8_t *m = s_writing.mac;
      AP_LOGI(TAG, "card %02x:%02x:%02x:%02x:%02x:%02x %s slot %d (%" PRIu32 " bytes): %s", m[0],
              m[1], m[2], m[3], m[4], m[5], s_writing.del ? "deleted from" : "written to", k,
              s_writing.len, esp_err_to_name(err));
      heap_caps_free(s_writing.buf);
      s_writing = (job_t){0};
      s_writing_slot = -1;
      xSemaphoreGive(s_lock);
    }
  }
}

/* Caller holds s_lock. False when the task cannot start. */
static bool task_once(void) {
  if (s_task) return true;
  return xTaskCreatePinnedToCore(store_task, "roomeq_store", TASK_STACK, NULL, TASK_PRIORITY,
                                 &s_task, 0) == pdPASS;
}

/* ---- web ---- */

static bool query_mac(httpd_req_t *req, uint8_t mac[6], char *action, size_t alen,
                      int64_t *t, uint16_t *flags) {
  char q[128], v[40];
  if (action && alen) action[0] = '\0';
  if (t) *t = 0;
  if (flags) *flags = 0;
  if (httpd_req_get_url_query_str(req, q, sizeof(q)) != ESP_OK) return false;
  if (action && httpd_query_key_value(q, "action", v, sizeof(v)) == ESP_OK)
    strlcpy(action, v, alen);
  if (t && httpd_query_key_value(q, "t", v, sizeof(v)) == ESP_OK) *t = strtoll(v, NULL, 10);
  if (flags && httpd_query_key_value(q, "saved", v, sizeof(v)) == ESP_OK && strcmp(v, "1") == 0)
    *flags |= FLAG_SAVED;
  if (httpd_query_key_value(q, "mac", v, sizeof(v)) != ESP_OK) return false;
  /* The query is not URL-decoded: a ':' may come as %3A. */
  char s[18];
  size_t w = 0;
  for (const char *r = v; *r && w < sizeof(s) - 1U; ++r) {
    if (r[0] == '%' && r[1] == '3' && (r[2] == 'A' || r[2] == 'a')) {
      s[w++] = ':';
      r += 2;
    } else {
      s[w++] = *r;
    }
  }
  s[w] = '\0';
  unsigned m[6];
  if (sscanf(s, "%2x:%2x:%2x:%2x:%2x:%2x", &m[0], &m[1], &m[2], &m[3], &m[4], &m[5]) != 6)
    return false;
  for (int i = 0; i < 6; ++i) mac[i] = (uint8_t)m[i];
  return true;
}

static void mac_text(const uint8_t m[6], char out[18]) {
  snprintf(out, 18, "%02x:%02x:%02x:%02x:%02x:%02x", m[0], m[1], m[2], m[3], m[4], m[5]);
}

static esp_err_t send_error(httpd_req_t *req, const char *status, const char *error) {
  httpd_resp_set_status(req, status);
  cJSON *r = cJSON_CreateObject();
  cJSON_AddBoolToObject(r, "success", false);
  cJSON_AddStringToObject(r, "error", error);
  web_send_json(req, r);
  return ESP_OK;
}

static esp_err_t store_get_handler(httpd_req_t *req) {
  uint8_t mac[6];
  const bool one = query_mac(req, mac, NULL, 0, NULL, NULL);
  const bool on = init_once();
  if (!one) {
    cJSON *r = cJSON_CreateObject();
    cJSON_AddBoolToObject(r, "available", on);
    cJSON_AddNumberToObject(r, "slot_bytes", on ? CARD_MAX : 0);
    cJSON_AddNumberToObject(r, "slots", on ? SLOTS : 0);
    cJSON *items = cJSON_AddArrayToObject(r, "items");
    if (on) {
      xSemaphoreTake(s_lock, portMAX_DELAY);
      for (int k = 0; k < SLOTS; ++k) {
        const job_t *j = s_job[k].on ? &s_job[k] : k == s_writing_slot ? &s_writing : NULL;
        if (j && j->del) continue;
        if (!j && !s_ok[k]) continue;
        char m[18];
        mac_text(j ? j->mac : s_hdr[k].mac, m);
        cJSON *it = cJSON_CreateObject();
        cJSON_AddStringToObject(it, "mac", m);
        cJSON_AddNumberToObject(it, "bytes", j ? j->len : s_hdr[k].length);
        cJSON_AddNumberToObject(it, "t", (double)(j ? j->t : s_hdr[k].t));
        if ((j ? j->flags : s_hdr[k].flags) & FLAG_SAVED) cJSON_AddBoolToObject(it, "saved", true);
        cJSON_AddItemToArray(items, it);
      }
      xSemaphoreGive(s_lock);
    }
    web_send_json(req, r);
    return ESP_OK;
  }
  if (!on) return send_error(req, "404 Not Found", "no speaker cards on this Streamer");
  /* From memory while it waits or is written; else from flash. */
  xSemaphoreTake(s_lock, portMAX_DELAY);
  const int k = slot_of(mac);
  const job_t *j = k < 0 ? NULL : s_job[k].on ? &s_job[k] : k == s_writing_slot ? &s_writing : NULL;
  if (k < 0 || (j && j->del) || (!j && !s_ok[k])) {
    xSemaphoreGive(s_lock);
    return send_error(req, "404 Not Found", "no card for this speaker");
  }
  uint8_t *copy = NULL;
  uint32_t len = j ? j->len : s_hdr[k].length;
  if (j) {
    copy = heap_caps_malloc(len, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    if (copy) memcpy(copy, j->buf, len);
  }
  xSemaphoreGive(s_lock);
  httpd_resp_set_type(req, "application/json");
  httpd_resp_set_hdr(req, "Cache-Control", "no-store");
  if (j) {
    if (!copy) return send_error(req, "500 Internal Server Error", "out of memory");
    const esp_err_t err = httpd_resp_send(req, (const char *)copy, (ssize_t)len);
    heap_caps_free(copy);
    return err;
  }
  uint8_t *b = heap_caps_malloc(SECTOR, MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT);
  if (!b) return send_error(req, "500 Internal Server Error", "out of memory");
  esp_err_t err = ESP_OK;
  for (uint32_t done = 0; err == ESP_OK && done < len;) {
    const uint32_t n = len - done < SECTOR ? len - done : SECTOR;
    err = esp_partition_read(s_part, slot_at(k) + HDR_BYTES + done, b, n);
    if (err == ESP_OK) err = httpd_resp_send_chunk(req, (const char *)b, (ssize_t)n);
    done += n;
  }
  free(b);
  if (err != ESP_OK) return err;
  return httpd_resp_send_chunk(req, NULL, 0);
}

static esp_err_t store_post_handler(httpd_req_t *req) {
  if (!web_admin_ok(req)) return ESP_OK;
  uint8_t mac[6];
  char action[12];
  int64_t t = 0;
  uint16_t flags = 0;
  if (!query_mac(req, mac, action, sizeof(action), &t, &flags))
    return send_error(req, "400 Bad Request", "mac: the speaker's MAC");
  if (!init_once()) return send_error(req, "404 Not Found", "no speaker cards on this Streamer");
  const bool del = strcmp(action, "delete") == 0;
  if (action[0] && !del) return send_error(req, "400 Bad Request", "action: delete, or none");
  uint8_t *buf = NULL;
  uint32_t len = 0;
  if (!del) {
    if (req->content_len <= 0) return send_error(req, "400 Bad Request", "the card is the body");
    if (req->content_len > CARD_MAX)
      return send_error(req, "413 Payload Too Large", "the card is larger than its slot");
    len = (uint32_t)req->content_len;
    buf = heap_caps_malloc(len, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    if (!buf) return send_error(req, "500 Internal Server Error", "out of memory");
    for (uint32_t got = 0, tries = 0; got < len;) {
      const int r = httpd_req_recv(req, (char *)buf + got, len - got);
      if (r == HTTPD_SOCK_ERR_TIMEOUT && ++tries < RECV_TRIES) continue;
      if (r <= 0) {
        heap_caps_free(buf);
        return send_error(req, "400 Bad Request", "the card did not arrive");
      }
      got += (uint32_t)r;
    }
  }
  xSemaphoreTake(s_lock, portMAX_DELAY);
  int k = slot_of(mac);
  if (k < 0 && del) {
    xSemaphoreGive(s_lock);
    cJSON *r = cJSON_CreateObject();
    cJSON_AddBoolToObject(r, "success", true);
    web_send_json(req, r);
    return ESP_OK;
  }
  /* A new speaker: an empty slot, else the oldest. */
  for (int i = 0; i < SLOTS && k < 0; ++i) {
    if (!s_ok[i] && !s_job[i].on && i != s_writing_slot) k = i;
  }
  if (k < 0) {
    int old = -1;
    for (int i = 0; i < SLOTS; ++i) {
      if (s_job[i].on || i == s_writing_slot) continue;
      if (old < 0 || s_hdr[i].t < s_hdr[old].t) old = i;
    }
    k = old;
  }
  if (k < 0 || !task_once()) {
    xSemaphoreGive(s_lock);
    heap_caps_free(buf);
    return send_error(req, "503 Service Unavailable", "busy: try again");
  }
  if (s_job[k].on) heap_caps_free(s_job[k].buf); /* a newer card for the same speaker */
  s_job[k] = (job_t){.on = true, .del = del, .flags = flags, .t = t, .buf = buf, .len = len};
  memcpy(s_job[k].mac, mac, 6);
  if (del) s_ok[k] = false;
  xSemaphoreGive(s_lock);
  xTaskNotifyGive(s_task);
  cJSON *r = cJSON_CreateObject();
  cJSON_AddBoolToObject(r, "success", true);
  if (!del) cJSON_AddNumberToObject(r, "bytes", len);
  web_send_json(req, r);
  return ESP_OK;
}

void strm_roomeq_store_register_web(httpd_handle_t server) {
  const httpd_uri_t get = {.uri = "/api/roomeq/store", .method = HTTP_GET,
                           .handler = store_get_handler};
  const httpd_uri_t post = {.uri = "/api/roomeq/store", .method = HTTP_POST,
                            .handler = store_post_handler};
  if (httpd_register_uri_handler(server, &get) != ESP_OK ||
      httpd_register_uri_handler(server, &post) != ESP_OK) {
    ESP_LOGW(TAG, "web handlers not registered");
  }
}
