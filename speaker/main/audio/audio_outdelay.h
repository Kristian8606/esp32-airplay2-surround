#pragma once

/* Delay of the two amplifier outputs against each other, when each drives a
 * speaker of its own (two speakers on one board). The part of the delay both
 * share is in the presentation time (sound_engine_set_extra_delay_us); this
 * line adds the rest to one output. Interleaved float stereo in place; a new
 * delay fades over from the old one within the block, so it never clicks.
 * Header only: the host test builds it as it is. */

#include <stdint.h>
#include <string.h>

/* 50 ms at 48 kHz, the rate of the surround streams; a higher rate gets at
 * most this many frames (such streams are stereo, where a pair is silent). */
#define AUDIO_OUTDELAY_MAX_FRAMES 2400U
#define AUDIO_OUTDELAY_RING       4096U /* a power of two, over MAX + a block */

typedef struct {
  float *ring;      /* AUDIO_OUTDELAY_RING samples of the delayed output */
  uint32_t pos;     /* next sample written */
  int out;          /* output the ring holds, 0 = left, 1 = right */
  uint32_t frames;  /* delay in use now, 0 = none */
} audio_outdelay_t;

/* Playback starts again from silence: the ring is cleared when the next
 * delay begins. */
static inline void audio_outdelay_reset(audio_outdelay_t *d) { d->frames = 0U; }

/* diff > 0 delays the right output by diff frames, diff < 0 the left one. */
static inline void audio_outdelay_process(audio_outdelay_t *d, float *pcm,
                                          uint32_t frames, int32_t diff) {
  if (!d->ring || frames == 0U) return;
  uint32_t want = (uint32_t)(diff < 0 ? -diff : diff);
  if (want > AUDIO_OUTDELAY_MAX_FRAMES) want = AUDIO_OUTDELAY_MAX_FRAMES;
  if (want == 0U && d->frames == 0U) return;
  const int out = want == 0U ? d->out : diff < 0 ? 0 : 1;
  if (d->frames == 0U || out != d->out) {
    /* The ring holds something old, or the other output: from silence. */
    memset(d->ring, 0, AUDIO_OUTDELAY_RING * sizeof(*d->ring));
    d->frames = 0U;
    d->out = out;
  }
  const uint32_t mask = AUDIO_OUTDELAY_RING - 1U;
  const uint32_t old = d->frames;
  uint32_t pos = d->pos;
  float *s = pcm + out;
  if (old == want) {
    for (uint32_t f = 0; f < frames; ++f, ++pos, s += 2) {
      d->ring[pos & mask] = *s;
      *s = d->ring[(pos - want) & mask];
    }
  } else {
    const float step = 1.0f / (float)frames;
    for (uint32_t f = 0; f < frames; ++f, ++pos, s += 2) {
      d->ring[pos & mask] = *s;
      const float g = (float)(f + 1U) * step;
      const float a = d->ring[(pos - old) & mask];
      const float b = d->ring[(pos - want) & mask];
      *s = a + (b - a) * g;
    }
  }
  d->pos = pos & mask;
  d->frames = want;
}
