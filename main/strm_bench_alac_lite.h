#pragma once

/* The player's light ALAC encoder, one channel or two (strm_player.c),
 * measured against esp_alac_enc by strm_bench.c
 * (CONFIG_STREAMER_PLAYER_BENCH, off by default). */

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

typedef struct {
  int bits;          /* 16 or 24 */
  int order;         /* predictor order: 4 or 8 */
  int16_t coefs[8];  /* carried from frame to frame */
} alac_lite_t;

void alac_lite_init(alac_lite_t *e, int bits, int order);

/* One frame of n mono samples (n <= 1024; int32, sign-extended to `bits`)
 * into one ALAC frame (an SCE element and ID_END, byte aligned). out needs
 * n * bits / 8 + 64 bytes. Returns the bytes written; *escaped is set when
 * the frame went out uncompressed. */
size_t alac_lite_encode(alac_lite_t *e, const int32_t *pcm, uint32_t n, uint8_t *out,
                        size_t cap, bool *escaped);

/* The same for two channels, each with its own state (e[0], e[1], both with
 * the same bits and order): one CPE element, left and right as they are. out
 * needs n * 2 * bits / 8 + 64 bytes. */
size_t alac_lite_encode_pair(alac_lite_t e[2], const int32_t *l, const int32_t *r, uint32_t n,
                             uint8_t *out, size_t cap, bool *escaped);
