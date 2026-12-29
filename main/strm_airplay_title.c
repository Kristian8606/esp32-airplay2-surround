#include "strm_airplay_title.h"

#include <string.h>

#include "airplay_log.h"
#include "esp_heap_caps.h"
#include "freertos/FreeRTOS.h"

static const char *TAG = "strm_title";

/* In PSRAM (internal RAM is scarce on an ESP32-S3 Streamer), made with the
 * first title. The RTSP task writes, the web server reads. */
static portMUX_TYPE s_lock = portMUX_INITIALIZER_UNLOCKED;
static strm_airplay_title_t *s_text;

void strm_airplay_title_copy(char *out, size_t cap, const uint8_t *text, size_t len) {
  size_t n = len < cap - 1U ? len : cap - 1U;
  if (n < len) {
    while (n > 0 && (text[n] & 0xC0U) == 0x80U) --n;
  }
  for (size_t i = 0; i < n; ++i) out[i] = text[i] < 0x20U || text[i] == 0x7FU ? ' ' : (char)text[i];
  out[n] = '\0';
}

static uint32_t be32(const uint8_t *p) {
  return (uint32_t)p[0] << 24 | (uint32_t)p[1] << 16 | (uint32_t)p[2] << 8 | p[3];
}

/* DMAP: a 4-letter tag, a 4-byte length, the value; "mlit" holds the others.
 * False when a length runs past the end. */
static bool dmap_walk(const uint8_t *p, size_t len, strm_airplay_title_t *out,
                      unsigned *found, int depth) {
  while (len > 0) {
    if (len < 8U) return false;
    const size_t n = be32(p + 4);
    if (n > len - 8U) return false;
    const uint8_t *value = p + 8;
    if (memcmp(p, "mlit", 4) == 0) {
      if (depth > 0 && !dmap_walk(value, n, out, found, depth - 1)) return false;
    } else if (memcmp(p, "minm", 4) == 0) {
      strm_airplay_title_copy(out->title, sizeof(out->title), value, n);
      *found |= STRM_TITLE_TITLE;
    } else if (memcmp(p, "asar", 4) == 0) {
      strm_airplay_title_copy(out->artist, sizeof(out->artist), value, n);
      *found |= STRM_TITLE_ARTIST;
    } else if (memcmp(p, "asal", 4) == 0) {
      strm_airplay_title_copy(out->album, sizeof(out->album), value, n);
      *found |= STRM_TITLE_ALBUM;
    }
    p = value + n;
    len -= 8U + n;
  }
  return true;
}

static void store(const strm_airplay_title_t *text, unsigned found, bool replace,
                  const char *source) {
  if (!found && !replace) return;
  if (!s_text) { /* only the RTSP side comes here, one sender at a time */
    strm_airplay_title_t *t = heap_caps_calloc_prefer(
        1, sizeof(*t), 2, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT, MALLOC_CAP_8BIT);
    if (!t) return;
    taskENTER_CRITICAL(&s_lock);
    if (!s_text) {
      s_text = t;
      t = NULL;
    }
    taskEXIT_CRITICAL(&s_lock);
    heap_caps_free(t);
  }
  taskENTER_CRITICAL(&s_lock);
  strm_airplay_title_t next = *s_text;
  taskEXIT_CRITICAL(&s_lock);
  if (replace || (found & STRM_TITLE_TITLE)) strlcpy(next.title, text->title, sizeof(next.title));
  if (replace || (found & STRM_TITLE_ARTIST)) strlcpy(next.artist, text->artist, sizeof(next.artist));
  if (replace || (found & STRM_TITLE_ALBUM)) strlcpy(next.album, text->album, sizeof(next.album));
  taskENTER_CRITICAL(&s_lock);
  const bool changed = strcmp(s_text->title, next.title) != 0 ||
                       strcmp(s_text->artist, next.artist) != 0 ||
                       strcmp(s_text->album, next.album) != 0;
  if (changed) *s_text = next;
  taskEXIT_CRITICAL(&s_lock);
  /* Never the names themselves: people send their logs. */
  if (changed) {
    AP_LOGI(TAG, "track text via %s: title %u, artist %u, album %u bytes", source,
            (unsigned)strlen(next.title), (unsigned)strlen(next.artist),
            (unsigned)strlen(next.album));
  }
}

void strm_airplay_title_dmap(const uint8_t *body, size_t len) {
  if (!body) return;
  strm_airplay_title_t text = {0};
  unsigned found = 0;
  if (!dmap_walk(body, len, &text, &found, 3) || !found) return;
  store(&text, found, true, "SET_PARAMETER");
}

void strm_airplay_title_set(const strm_airplay_title_t *text, unsigned found, bool replace) {
  store(text, found, replace, "/command");
}

void strm_airplay_title_clear(void) {
  taskENTER_CRITICAL(&s_lock);
  if (s_text) memset(s_text, 0, sizeof(*s_text));
  taskEXIT_CRITICAL(&s_lock);
}

bool strm_airplay_title_get(strm_airplay_title_t *out) {
  memset(out, 0, sizeof(*out));
  taskENTER_CRITICAL(&s_lock);
  if (s_text) *out = *s_text;
  taskEXIT_CRITICAL(&s_lock);
  return out->title[0] != '\0';
}
