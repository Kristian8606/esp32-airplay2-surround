#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define AAC_DECODER_INPUT_HEADROOM 7U

typedef struct aac_decoder aac_decoder_t;

typedef struct {
  int sample_rate;
  int channels;
  int bits_per_sample; /* Announced AirPlay metadata; ignored by AAC decode. */
} aac_decoder_config_t;

/* EXPERIMENT (multichannel): the speaker of a 5.1/7.1 stream this receiver
 * plays, on both stereo slots. Names follow the 7.1 order C L R Ls Rs Lrs
 * Rrs LFE; see the Kconfig help of AIRPLAY_MULTICHANNEL_SPEAKER for the ISO
 * caveat. A speaker whose channel is not in the stream is silent. */
#define AAC_SPEAKER_NONE (-2) /* no second speaker (aac_decoder_get_second) */
typedef enum {
  AAC_SPEAKER_MIX = -1, /* all channels except LFE, mono */
  AAC_SPEAKER_L = 0,
  AAC_SPEAKER_R,
  AAC_SPEAKER_C,
  AAC_SPEAKER_LFE,
  AAC_SPEAKER_LS,
  AAC_SPEAKER_RS,
  AAC_SPEAKER_LRS, /* 7.1 only; silent with 5.1 */
  AAC_SPEAKER_RRS, /* 7.1 only; silent with 5.1 */
  AAC_SPEAKER_COUNT
} aac_speaker_t;

typedef struct {
  int channels;
  uint32_t limiter_delay_frames;
  uint32_t output_rtp; /* RTP of output[0], corrected for PCM lookahead. */
} aac_decode_info_t;
uint32_t aac_decoder_limiter_delay_frames(const aac_decoder_t *decoder);
/* Tail is needed within the queued-DMA horizon, even if TCP stays open. */
bool aac_decoder_tail_due(const aac_decoder_t *decoder,
                            uint32_t wanted_rtp, uint32_t lead_frames);
uint32_t aac_decoder_tail_wait_ms(const aac_decoder_t *decoder,
                                   uint32_t requested_ms, uint32_t maximum_ms);
/* Publish a valid final tail at EOS/forward gap; not for cancelled audio. */
int aac_decoder_drain(aac_decoder_t *decoder, float *output,
                       size_t capacity_frames, aac_decode_info_t *info);

/* Cancelled PCM must never be drained into the next play sequence. */
void aac_decoder_discard_pending(aac_decoder_t *decoder);

aac_decoder_t *aac_decoder_create(const aac_decoder_config_t *config);
void aac_decoder_destroy(aac_decoder_t *decoder);
/* input points to payload with AAC_DECODER_INPUT_HEADROOM writable bytes
 * immediately before it. Raw AU input receives an ADTS header there; payload
 * is never moved. Input that already has ADTS is passed through unchanged.
 * Output is stereo float32 (mono duplicated), normalized from FDK signed32
 * by 2^31 without a 16-bit intermediate. Capacity counts stereo frames. */
int aac_decoder_decode(aac_decoder_t *decoder, uint8_t *input,
                       size_t input_len, float *output,
                       size_t output_capacity_frames,
                       uint32_t input_rtp, bool mute_output,
                       aac_decode_info_t *info);

/* EXPERIMENT (multichannel): log the reset reason and, after a crash, the
 * FDK decoder step that was running (kept in RTC memory across the reboot).
 * Call once at boot after logging is up. No-op in normal builds. */
void aac_decoder_report_last_run(void);

/* Multichannel speaker selection. set takes effect on the next decoded frame
 * of a running stream (any task may call it); get returns the selection.
 * Out-of-range values select AAC_SPEAKER_MIX. */
void aac_decoder_set_speaker(int speaker);
int aac_decoder_get_speaker(void);
/* Two speakers on one board: speaker plays on the left amplifier output,
 * second on the right. Only the pairs of aac_speaker_pair_valid(); any other
 * second leaves the one speaker on both outputs, as aac_decoder_set_speaker()
 * does. aac_decoder_get_second() is AAC_SPEAKER_NONE without a pair. */
void aac_decoder_set_speakers(int speaker, int second);
int aac_decoder_get_second(void);
/* Both surrounds, or a surround and the top of its side, in either order. */
bool aac_speaker_pair_valid(int speaker, int second);
/* "Front Left (L)" etc.; "Mono mix" for AAC_SPEAKER_MIX. */
const char *aac_speaker_name(int speaker);
/* While a 5.1/7.1 stream decodes: the decoded channel index now played (-1 =
 * mix) and FDK's label for it ("front #1"). With two speakers the label says
 * which of them the stream has: "pair", "left", "right" or "silent". false when none is decoding or
 * the build has no multichannel support. */
bool aac_decoder_get_mc_status(int *output_channel, int *stream_channels,
                               char *label, size_t label_len);
