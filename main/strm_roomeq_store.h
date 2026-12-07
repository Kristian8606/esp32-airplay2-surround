#pragma once

/* Room EQ's speaker cards kept on the Streamer (docs/room-eq-design.md,
 * Speaker cards on the Streamer): one slot of raw flash per speaker, no file
 * system and no change to the partition tables. Where:
 *  - a "userdata" partition (the S3 with 16 MB): from its start;
 *  - else the end of "storage", past the speakers' firmware image that the
 *    Streamer keeps there (their app slot, STRM_ROOMEQ_FW_MAX): the P4;
 *  - else nowhere (the S3 with 8 MB): the page keeps the cards in the
 *    browser.
 * A slot is a 64-byte header (magic, MAC, flags, length, CRC32, the page's
 * time) and the card. A write erases the sectors it needs, writes the card, then
 * the header: a write cut by a power loss leaves the slot empty, never
 * broken. The Streamer does not read the cards: opaque JSON from the page.
 *
 * GET  /api/roomeq/store           {available, slot_bytes, slots, items: [{mac, bytes, t, saved}]}
 * GET  /api/roomeq/store?mac=..    the card, or 404
 * POST /api/roomeq/store?mac=..&t=..[&saved=1]      (admin) the card as the body; 413 too large
 *      saved=1: the page saved this speaker's EQ on it (the Speakers page
 *      counts them without reading the cards)
 * POST /api/roomeq/store?mac=..&action=delete       (admin)
 * A card for a new MAC takes an empty slot, else the oldest. Writes go to
 * flash in a low-priority task, a sector at a time with a pause between;
 * until then a read gets the card from memory. */

#include <stdbool.h>
#include <stddef.h>

#include "esp_http_server.h"
#include "esp_partition.h"

#define STRM_ROOMEQ_SLOT_BYTES 0x18000U  /* 96 KB, whole 4 KB sectors */
#define STRM_ROOMEQ_FW_MAX     0x300000U /* the speakers' app slot (partitions.csv) */

bool strm_roomeq_store_available(void);
/* Where the store begins in partition p: p->size when it is not in p. A
 * speaker's firmware image kept in p must end before it. */
size_t strm_roomeq_store_start_in(const esp_partition_t *p);
void strm_roomeq_store_register_web(httpd_handle_t server);
