#pragma once

/* What each speaker role plays from a source, as one table for the
 * Streamer's player (docs/player-design.md). The speakers
 * do the same for Apple streams today (spk_link.c apply_stereo_route,
 * aac_decoder.c); this header does not change them.
 *
 * Roles are aac_speaker_t: -1 mono mix, 0 L, 1 R, 2 C, 3 LFE, 4 Ls, 5 Rs
 * (Surround L/R), 6 Lrs, 7 Rrs (Top L/R; the API keeps the names Lrs/Rrs).
 * Source channels are in the same internal order, so a role's own channel
 * has the role's index. A mono source is in slot 0 (L). */

#include <stdbool.h>
#include <stdint.h>

#define SURROUND_ROLE_MIX (-1)
#define SURROUND_ROLE_LFE 3
#define SURROUND_ROLES 9 /* -1..7 */
#define SURROUND_ROLE_NONE (-2) /* no second speaker */

/* Two speakers on one board, one per amplifier output: the front pair, both
 * surrounds, or a surround and the top of its side, the lower role first. */
#define SURROUND_PAIRS 4
static const int8_t surround_pair_roles[SURROUND_PAIRS][2] = {{0, 1}, {4, 5}, {4, 6}, {5, 7}};

/* The pair of two roles, in either order; -1 when a board cannot play them. */
static inline int surround_pair_index(int a, int b) {
  const int lo = a < b ? a : b, hi = a < b ? b : a;
  for (int i = 0; i < SURROUND_PAIRS; ++i)
    if (surround_pair_roles[i][0] == lo && surround_pair_roles[i][1] == hi) return i;
  return -1;
}

/* The player's lane for a board, 4 bits in the RTP header (strm_relay.c):
 * 1..9 one channel for a role, 10..13 the two channels of a pair. 0 is every
 * board's. */
#define SURROUND_LANE_PAIR 10
static inline uint8_t surround_lane(int role, int second) {
  const int pair = surround_pair_index(role, second);
  return (uint8_t)(pair >= 0 ? SURROUND_LANE_PAIR + pair : role + 2);
}

typedef enum {
  SURROUND_SIG_NONE = 0,    /* nothing: the speaker gets no lane */
  SURROUND_SIG_CHANNEL,     /* one source channel, bit for bit */
  SURROUND_SIG_HALF_LR,     /* 0.5 * (L + R), computed: 24 bit */
  SURROUND_SIG_MEAN_NO_LFE, /* mean of all channels but LFE, computed: 24 bit */
} surround_sig_kind_t;

typedef struct {
  surround_sig_kind_t kind;
  uint8_t channel; /* SURROUND_SIG_CHANNEL: source slot */
} surround_sig_t;

/* source_channels: 1, 2, 6 (5.1) or 8 (7.1, laid out as 5.1.2); present:
 * bit n set when slot n carries a channel (5.1 has no Lrs/Rrs). */
static inline surround_sig_t surround_role_signal(int role, int source_channels,
                                                  uint8_t present) {
  const surround_sig_t none = {SURROUND_SIG_NONE, 0};
  if (source_channels == 1) {
    /* M to L, R, the subwoofer and a mono mix, bit for bit */
    if (role == 0 || role == 1 || role == SURROUND_ROLE_LFE || role == SURROUND_ROLE_MIX)
      return (surround_sig_t){SURROUND_SIG_CHANNEL, 0};
    return none;
  }
  if (source_channels == 2) {
    if (role == 0 || role == 1) return (surround_sig_t){SURROUND_SIG_CHANNEL, (uint8_t)role};
    if (role == SURROUND_ROLE_LFE || role == SURROUND_ROLE_MIX)
      return (surround_sig_t){SURROUND_SIG_HALF_LR, 0};
    return none; /* centre and surrounds stay silent with a stereo source */
  }
  /* 5.1 / 7.1: every channel on its own speaker, no mixing (decisions 5, 7);
   * a mono mix speaker plays the mean of the non-LFE channels (8.3). */
  if (role == SURROUND_ROLE_MIX) return (surround_sig_t){SURROUND_SIG_MEAN_NO_LFE, 0};
  if (role >= 0 && role < 8 && (present & (1U << role)))
    return (surround_sig_t){SURROUND_SIG_CHANNEL, (uint8_t)role};
  return none;
}

static inline const char *surround_role_name(int role) {
  static const char *const names[SURROUND_ROLES] = {"mix", "L", "R", "C", "LFE",
                                                    "Ls", "Rs", "Lrs", "Rrs"};
  return role >= -1 && role < 8 ? names[role + 1] : "?";
}
