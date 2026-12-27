#pragma once

#include <stdint.h>

/* RTP time against an anchor (an RTP time and the time it plays at), in
 * 32-bit RTP frames. A difference of two RTP times holds only up to 2^31
 * frames: 12.4 h at 48 kHz, 13.5 h at 44.1 kHz. A stream may play longer on
 * one anchor (web radio, a long playlist), so the frame due now is counted
 * first, in 64 bits, and only the short way from it to the asked one is
 * taken from the RTP times. */

/* ns to frames, toward zero; no overflow however long the stream plays. */
static inline int64_t rtp_time_frames(int64_t ns, int rate) {
  const int64_t s = ns / 1000000000LL;
  return s * rate + (ns - s * 1000000000LL) * rate / 1000000000LL;
}

/* frames to ns, toward zero. */
static inline int64_t rtp_time_ns(int64_t frames, int rate) {
  const int64_t s = frames / rate;
  return s * 1000000000LL + (frames - s * rate) * 1000000000LL / rate;
}

/* Frames from the anchor to rtp. since_ns: from the anchor's time to now;
 * rtp is the one nearest to now. */
static inline int64_t rtp_time_from_anchor(uint32_t rtp, uint32_t anchor_rtp,
                                           int64_t since_ns, int rate) {
  const int64_t due = rtp_time_frames(since_ns, rate);
  return due + (int32_t)(rtp - (anchor_rtp + (uint32_t)due));
}
