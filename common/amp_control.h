#pragma once

#include "esp_err.h"

/*
 * Amplifier power control is deliberately asynchronous. RTSP/session code only
 * changes an atomic reference count and wakes a dedicated low-priority task.
 * GPIO access and the disconnect grace delay live exclusively in that task.
 */
esp_err_t amp_control_init(void);
/* After settings_init(): lets a backend that needs the settings (the
 * TAS5805M) start. Does nothing for the GPIO backend. */
void amp_control_start(void);
void amp_control_session_connected(void);
void amp_control_session_disconnected(void);

/*
 * I2S clock events from audio_playout (speaker only): after the channel is
 * enabled, and after it is disabled (session end, codec or rate change, DMA
 * fault). Only an atomic and a task notification: safe in the audio path,
 * never blocks. Backends that do not need them (the GPIO one) ignore them.
 */
void amp_control_clocks_started(void);
void amp_control_clocks_stopped(void);
