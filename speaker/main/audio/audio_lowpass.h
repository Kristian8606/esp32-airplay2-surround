#pragma once

/* Subwoofer crossover (pure C, no IDF calls).
 *
 * A Linkwitz-Riley low-pass of 4th order (24 dB/octave), as AV receivers and
 * active crossovers use: two identical 2nd-order Butterworth sections
 * (Q = 1/sqrt(2)) in a row, -6 dB at the crossover frequency. The front
 * speakers' matching LR4 high-pass (high = true) sums flat and in phase
 * with it. Float PCM, stereo
 * interleaved, in place; each channel has its own state.
 *
 * The coefficients are designed in double once per frequency/rate change.
 * A changed frequency keeps the filter state (transposed direct form II
 * tolerates new coefficients: no step in the signal); only a stop clears
 * it (audio_lowpass_reset). Turning the filter on or off while music plays
 * goes through audio_xover_t: a 20 ms crossfade between the filtered and
 * the plain signal, so it does not click. */

#include <math.h>
#include <stdbool.h>
#include <stdint.h>

typedef struct {
  float b0, b1, b2, a1, a2; /* a0 = 1 */
} audio_lowpass_coeff_t;

typedef struct {
  bool high;     /* high-pass (the front speakers' match), set before use */
  uint32_t hz;   /* the coefficients are for this frequency; 0 = off */
  uint32_t rate; /* ... and this sample rate */
  audio_lowpass_coeff_t c;
  float z[2][2][2]; /* [channel][section][z1, z2] */
} audio_lowpass_t;

/* 2nd-order Butterworth low-pass (RBJ cookbook, Q = 1/sqrt(2)). False when
 * the frequency is not below Nyquist. */
static inline bool audio_lowpass_design(audio_lowpass_coeff_t *c, double hz,
                                        double rate) {
  if (!c || hz <= 0.0 || rate <= 0.0 || hz >= rate * 0.5) return false;
  const double w0 = 2.0 * M_PI * hz / rate;
  const double cw = cos(w0);
  const double alpha = sin(w0) / (2.0 * M_SQRT1_2);
  const double a0 = 1.0 + alpha;
  c->b0 = (float)((1.0 - cw) * 0.5 / a0);
  c->b1 = (float)((1.0 - cw) / a0);
  c->b2 = c->b0;
  c->a1 = (float)(-2.0 * cw / a0);
  c->a2 = (float)((1.0 - alpha) / a0);
  return true;
}

/* 2nd-order Butterworth high-pass, the low-pass's mirror: an LR4 high-pass
 * and LR4 low-pass at one frequency sum flat and in phase. */
static inline bool audio_highpass_design(audio_lowpass_coeff_t *c, double hz,
                                         double rate) {
  if (!c || hz <= 0.0 || rate <= 0.0 || hz >= rate * 0.5) return false;
  const double w0 = 2.0 * M_PI * hz / rate;
  const double cw = cos(w0);
  const double alpha = sin(w0) / (2.0 * M_SQRT1_2);
  const double a0 = 1.0 + alpha;
  c->b0 = (float)((1.0 + cw) * 0.5 / a0);
  c->b1 = (float)(-(1.0 + cw) / a0);
  c->b2 = c->b0;
  c->a1 = (float)(-2.0 * cw / a0);
  c->a2 = (float)((1.0 - alpha) / a0);
  return true;
}

static inline void audio_lowpass_reset(audio_lowpass_t *lp) {
  for (int ch = 0; ch < 2; ++ch)
    for (int s = 0; s < 2; ++s) lp->z[ch][s][0] = lp->z[ch][s][1] = 0.0f;
}

/* Set the frequency (0 = off) for this sample rate. Returns false when the
 * filter is off (or the frequency is impossible at this rate): the caller
 * then leaves the block untouched. */
static inline bool audio_lowpass_prepare(audio_lowpass_t *lp, uint32_t hz,
                                         uint32_t rate) {
  if (hz == 0U || rate == 0U) {
    if (lp->hz != 0U) audio_lowpass_reset(lp); /* next start: from silence */
    lp->hz = 0U;
    return false;
  }
  if (hz != lp->hz || rate != lp->rate) {
    audio_lowpass_coeff_t c;
    const bool ok = lp->high
                        ? audio_highpass_design(&c, (double)hz, (double)rate)
                        : audio_lowpass_design(&c, (double)hz, (double)rate);
    if (!ok) {
      if (lp->hz != 0U) audio_lowpass_reset(lp);
      lp->hz = 0U;
      return false;
    }
    if (lp->hz == 0U || rate != lp->rate) audio_lowpass_reset(lp);
    lp->c = c;
    lp->hz = hz;
    lp->rate = rate;
  }
  return true;
}

/* Both sections over the block, one channel at a time, with the state in
 * locals: the coefficients and state stay in registers. */
static inline void audio_lowpass_process(audio_lowpass_t *lp, float *pcm,
                                         uint32_t frames) {
  const audio_lowpass_coeff_t c = lp->c;
  for (int ch = 0; ch < 2; ++ch) {
    float s1 = lp->z[ch][0][0], s2 = lp->z[ch][0][1];
    float t1 = lp->z[ch][1][0], t2 = lp->z[ch][1][1];
    float *p = pcm + ch;
    for (uint32_t f = 0; f < frames; ++f, p += 2) {
      const float x = *p;
      const float y = c.b0 * x + s1;
      s1 = c.b1 * x - c.a1 * y + s2;
      s2 = c.b2 * x - c.a2 * y;
      const float v = c.b0 * y + t1;
      t1 = c.b1 * y - c.a1 * v + t2;
      t2 = c.b2 * y - c.a2 * v;
      *p = v;
    }
    /* After silence the state decays toward denormals: clear what is far
     * below the 32-bit LSB (as audio_eq.c does). */
    if (fabsf(s1) < 1e-20f) s1 = 0.0f;
    if (fabsf(s2) < 1e-20f) s2 = 0.0f;
    if (fabsf(t1) < 1e-20f) t1 = 0.0f;
    if (fabsf(t2) < 1e-20f) t2 = 0.0f;
    lp->z[ch][0][0] = s1;
    lp->z[ch][0][1] = s2;
    lp->z[ch][1][0] = t1;
    lp->z[ch][1][1] = t2;
  }
}

/* As audio_lowpass_process, but the output is the input plus *share of the
 * filter's change, *share moving toward target by step per frame: a
 * crossfade between the plain and the filtered signal. */
static inline void audio_lowpass_process_mix(audio_lowpass_t *lp, float *pcm,
                                             uint32_t frames, float *share,
                                             float target, float step) {
  const audio_lowpass_coeff_t c = lp->c;
  float g_end = *share;
  for (int ch = 0; ch < 2; ++ch) {
    float g = *share;
    float s1 = lp->z[ch][0][0], s2 = lp->z[ch][0][1];
    float t1 = lp->z[ch][1][0], t2 = lp->z[ch][1][1];
    float *p = pcm + ch;
    for (uint32_t f = 0; f < frames; ++f, p += 2) {
      const float x = *p;
      const float y = c.b0 * x + s1;
      s1 = c.b1 * x - c.a1 * y + s2;
      s2 = c.b2 * x - c.a2 * y;
      const float v = c.b0 * y + t1;
      t1 = c.b1 * y - c.a1 * v + t2;
      t2 = c.b2 * y - c.a2 * v;
      if (g < target) g = fminf(g + step, target);
      else if (g > target) g = fmaxf(g - step, target);
      *p = x + g * (v - x);
    }
    if (fabsf(s1) < 1e-20f) s1 = 0.0f;
    if (fabsf(s2) < 1e-20f) s2 = 0.0f;
    if (fabsf(t1) < 1e-20f) t1 = 0.0f;
    if (fabsf(t2) < 1e-20f) t2 = 0.0f;
    lp->z[ch][0][0] = s1;
    lp->z[ch][0][1] = s2;
    lp->z[ch][1][0] = t1;
    lp->z[ch][1][1] = t2;
    g_end = g;
  }
  *share = g_end;
}

/* A crossover that turns on and off without a click: the filtered signal's
 * share of the output ramps over AUDIO_XOVER_FADE_S. Off keeps the old
 * frequency running until the share reaches 0. After a stop
 * (audio_xover_reset) or at the first block, the share starts where it
 * belongs: nothing played before to be continuous with. */
#define AUDIO_XOVER_FADE_S 0.020f

typedef struct {
  audio_lowpass_t f; /* f.high set before use */
  float share;       /* of the filtered signal in the output, 0..1 */
  bool started;      /* false: the next block takes the share it wants */
} audio_xover_t;

static inline void audio_xover_reset(audio_xover_t *x) {
  audio_lowpass_reset(&x->f);
  x->started = false;
}

/* hz 0 = off. In place, stereo interleaved float. */
static inline void audio_xover_process(audio_xover_t *x, uint32_t hz,
                                       uint32_t rate, float *pcm,
                                       uint32_t frames) {
  const float target = hz ? 1.0f : 0.0f;
  if (!x->started) {
    x->started = true;
    x->share = target;
  }
  if (rate == 0U || (target == 0.0f && x->share == 0.0f) ||
      (target == 0.0f && x->f.hz == 0U)) {
    (void)audio_lowpass_prepare(&x->f, 0U, rate); /* off: state cleared */
    x->share = 0.0f;
    return;
  }
  /* On, or fading out at the frequency it had. */
  if (!audio_lowpass_prepare(&x->f, hz ? hz : x->f.hz, rate)) {
    x->share = 0.0f; /* not possible at this rate */
    return;
  }
  if (x->share == target) {
    audio_lowpass_process(&x->f, pcm, frames);
    return;
  }
  audio_lowpass_process_mix(&x->f, pcm, frames, &x->share, target,
                            1.0f / (AUDIO_XOVER_FADE_S * (float)rate));
}
