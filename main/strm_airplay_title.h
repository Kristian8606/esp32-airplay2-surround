#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

/* The title, artist and album the AirPlay sender sends with its music, for
 * the Now playing card. UTF-8, cut at a whole character; "" = not sent. */
typedef struct {
  char title[192];
  char artist[128];
  char album[128];
} strm_airplay_title_t;

/* SET_PARAMETER application/x-dmap-tagged. A broken body changes nothing. */
void strm_airplay_title_dmap(const uint8_t *body, size_t len);

/* POST /command updateMRNowPlayingInfo (components/ap2_core, bplist_parser.c).
 * True when it is one with text: `found` has STRM_TITLE_* for the fields it
 * carries, `replace` when it stands for the whole information. */
#define STRM_TITLE_TITLE  1U
#define STRM_TITLE_ARTIST 2U
#define STRM_TITLE_ALBUM  4U
bool strm_airplay_title_plist(const uint8_t *plist, size_t len, strm_airplay_title_t *out,
                              unsigned *found, bool *replace);
void strm_airplay_title_set(const strm_airplay_title_t *text, unsigned found, bool replace);

void strm_airplay_title_clear(void);
/* False when there is nothing to show. */
bool strm_airplay_title_get(strm_airplay_title_t *out);

/* Copies UTF-8 into out: at most cap - 1 bytes, no half character, control
 * characters as spaces. */
void strm_airplay_title_copy(char *out, size_t cap, const uint8_t *text, size_t len);
