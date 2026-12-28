#pragma once

/* The TAS5805M backend's own API, for the speaker page's Amplifier card
 * (web_amp.c). Only in builds with CONFIG_SPK_AMP_TAS5805M.
 *
 * Every call here returns at once: changes are queued for the amp_ctrl
 * task, which does all the I2C (amp_backend.h). */

#include <stdbool.h>
#include <stdint.h>

#include "esp_err.h"

/* Faults counted since boot (or the last Clear). */
typedef enum {
  AMP_TAS_COUNT_DC = 0,
  AMP_TAS_COUNT_OC,
  AMP_TAS_COUNT_CLOCK,
  AMP_TAS_COUNT_PVDD_OV,
  AMP_TAS_COUNT_PVDD_UV,
  AMP_TAS_COUNT_OTSD,
  AMP_TAS_COUNT_OTW,
  AMP_TAS_COUNT_N
} amp_tas_count_t;

/* Why a TAS that was found is silent, besides its own fault bits. */
typedef enum {
  AMP_TAS_PROBLEM_NONE = 0,
  AMP_TAS_PROBLEM_I2C,         /* no valid answer on I2C for a few reads */
  AMP_TAS_PROBLEM_CONFIG,      /* the configuration was not written */
  AMP_TAS_PROBLEM_NOT_PLAYING, /* should play, but is in another state */
} amp_tas_problem_t;

typedef struct {
  bool found;       /* answered on I2C */
  bool failed;      /* did not answer after the attempts: silent */
  bool retrying;    /* "Try again" is running */
  bool configured;  /* configuration written after the I2S clocks */
  bool clocks;      /* I2S clocks running */
  bool powered;     /* a session needs the amplifier */
  uint8_t addr;     /* 7-bit I2C address */
  uint8_t state;    /* POWER_STATE (7.6.1.28); 0xFF unknown */
  int32_t level_pct;
  int level_half_db; /* the level in 0.5 dB steps (<= 0) */
  int max_half_db;   /* 100 % in 0.5 dB steps (<= 0) */
  uint8_t again;
  uint8_t dig_vol;
  int32_t pvdd_mv;   /* used for the level */
  int32_t pvdd_build_mv;
  bool pvdd_saved;   /* corrected on the page */
  bool full_gain;    /* 100 % is AGAIN 0 dB, the supply cuts above it */
  bool pbtl;
  uint8_t modulation; /* 0 BD, 1 1SPW */
  uint8_t faults[4];  /* CHAN_FAULT, GLOBAL_FAULT1, GLOBAL_FAULT2, OT_WARNING */
  bool error;         /* an active error: the amplifier is silent */
  amp_tas_problem_t problem; /* part of error */
  bool warning;       /* an active warning (over-temperature) */
  uint16_t count[AMP_TAS_COUNT_N];
  int fault_pin;      /* level of the FAULT GPIO, -1 not wired */
} amp_tas_info_t;

/* The TAS runs in PBTL since the start: one channel, the left one. It cannot
 * drive a woofer and a tweeter, nor two speakers. False with another
 * amplifier. */
bool amp_tas5805m_pbtl(void);
/* PBTL is saved for the TAS, also while another amplifier is chosen. */
bool amp_tas5805m_saved_pbtl(void);

/* The latest state; asks the amp task to read the TAS again, so the next
 * call is fresher. */
void amp_tas5805m_info(amp_tas_info_t *out);

/* The level "pot" in percent (1-100): saved, then applied by the amp task
 * with a soft mute around the change (7.6.1.3). */
esp_err_t amp_tas5805m_set_level(int32_t pct);
/* The supply used for 100 %, in mV (0 = the build's value): saved, the
 * level is applied again. */
esp_err_t amp_tas5805m_set_pvdd(int32_t mv);
/* Full gain (true): 100 % of the level is the TAS's 0 dB, 29.5 V peak,
 * whatever the supply; what goes above the supply is cut. Normal (false):
 * 100 % is the loudest clean output PVDD allows. The level changes with
 * it to keep the loudness (or the next quieter step); both are saved
 * together, then applied. */
esp_err_t amp_tas5805m_set_full_gain(bool full);
/* Three more attempts to find a TAS that did not answer, no restart. */
esp_err_t amp_tas5805m_retry(void);
/* Clears the TAS's latched faults (7.6.1.43) and the counts. */
esp_err_t amp_tas5805m_clear_faults(void);
/* Saved for the next start: the amplifier (false = I2S DAC + amplifier),
 * PBTL (1, 0) and the modulation (0 BD, 1 1SPW); -1 keeps what is saved.
 * The caller restarts. */
esp_err_t amp_tas5805m_save_setup(bool tas, int pbtl, int modulation);
