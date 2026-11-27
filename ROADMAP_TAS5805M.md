# ROADMAP_TAS5805M.md — TAS5805M amplifier support on the speakers

Repository: `Kristian8606/esp32-airplay2-surround`, speaker firmware (`speaker/`,
`common/amp_control.*`). Written against `ff32f6e` (v4.5.114, protocol 15).

## The decision (do not change it)

- **The ESP stays the only DSP.** EQ (24 bands), crossover, delay, polarity,
  volume, Room EQ, REW import and the REW measure mode all keep running in
  `audio_eq.c` / `sound_engine.c` exactly as today.
- **The TAS5805M is a "smart amplifier".** It amplifies and, configured once per
  speaker, provides the analog gain (a hard limit on the output voltage, which
  protects the tweeter), BTL stereo (bi-amp) or PBTL mono (subwoofer), its own
  protections, fault reporting, and silent mute/sleep over I2C.
- **The TAS DSP is left neutral:** no EQ, crossover, DRC, AGL or loudness.
  Whether its DC blocking stays on is decided by measurement in phase 3. A
  protective limiter is a possible later extra (phase 8), never on during
  measurements.
- **The TAS's gain works like the level potentiometer on an old amplifier**
  (phase 4a): one setting per board, set once by hand, a protection/limit of
  the outputs. Everything else stays on the ESP as today: volume from the
  phone, level matching (Calibrate), Room EQ, crossover, per-driver levels,
  alignment. The TAS gain is never changed by playback, volume, calibration
  or the Gateway.
- **No hardware DSP backend.** Moving EQ/crossover into the TAS is out of scope.
  It would mean 15 BQ per channel instead of 24 + crossover, coefficients
  reloaded at every 44.1↔48 kHz change, and a second path for Room EQ, REW and
  the alignment, all tested twice.

## How the amplifier is chosen

Goal: a new user ticks TAS5805M in menuconfig, builds, flashes, and it plays.
No setup page to visit first. One system can still mix amplifiers: speakers
with a TAS5805M and speakers with an I2S DAC and an analog amplifier
(PCM5102A + TPA3116/TPA3255, MAX98357A).

- **Kconfig:** `CONFIG_SPK_AMP_TAS5805M` ("TAS5805M amplifier"), plus I2C
  SDA/SCL, an optional FAULT pin (−1 = none), the I2C clock (100/400 kHz) and
  `CONFIG_SPK_TAS5805M_PVDD_MV` (the board's supply, default 12000: too low
  is the safe side). PDN is the existing `CONFIG_AIRPLAY_AMP_GPIO` (default
  21). The TAS code is in separate files and compiled only with this option.
  **Without it, nothing about the TAS exists:** no code, no card, no flag.
- **With it, the TAS is the default.** NVS key `amp` absent = TAS5805M. The
  speaker starts the TAS by its own steps (phase 2) with the default level
  (phase 4a) and plays. Nothing to set.
- **The speaker's main page `/` gets a new "Amplifier" card** (only in this
  build): the choice TAS5805M / "I2S DAC + amplifier (TPA, MAX98357A…)", the
  level "pot", BTL/PBTL, and short information: state (Play/Hi-Z/Sleep), I2C
  address, PVDD from the build, active faults. The card has the anchor `#amp`.
  Changing the amplifier saves `amp` in NVS and restarts after a
  confirmation.
- **TAS not answering at boot: no fallback.** The speaker tries **3 times**
  (PDN low → high, ≥5 ms, read the ID at 0x2C–0x2F), about 1–2 s in all. If
  none answers:
  - PDN stays low, nothing is played to the amplifier, an error is logged;
  - `SURROUND_STATUS_AMP_FAULT` is set, with no more retries until a restart
    or "Try again" on the card;
  - the Amplifier card is red with: "TAS5805M did not answer after 3 attempts.
    If this speaker has a DAC + amplifier, choose it here."
- **On the Gateway, that speaker's card turns red** (a red outline, using the
  theme's error colour) with one line: "Amplifier: TAS5805M did not answer
  after 3 attempts", and a link "Set amplifier" to `http://<ip>/#amp`. No new
  button on normal cards: the existing `Page` link leads to the same page.
  The same red state also covers a TAS fault (over-temperature error,
  over-current, DC…), with the fault's name in the line.
- **No protocol change:** STATUS `flags` has bits 0x20–0x80 free.
  `SURROUND_STATUS_AMP_FAULT 0x40` is enough for the red state. Add a 1-byte
  reason only if it fits without a version bump; otherwise the Gateway shows
  a generic "Amplifier problem" and the speaker's card has the details. A
  Gateway that does not know the bit ignores it. Check that nothing rejects
  unknown flag bits, and say so in the report.
- A speaker set to "I2S DAC + amplifier" keeps that in NVS through every later
  update, so it turns red at most once (the first boot of a TAS build).
- Every speaker in one system shares the same pins. Choose SDA/SCL pins not
  used by the existing wiring (I2S BCLK 5, WS 6, DIN 4, amp 21, LED 38, latency
  loopback 7, buttons), so the 3 attempts on a DAC/TPA speaker touch nothing
  else. On those speakers PDN is the amplifier's enable pin, so it stays
  low (amplifier off) while it is red: correct, since it plays nothing.
  Document the pins in docs/hardware.md.

## Rules for the agent

- **For the end user there is nothing to check or test:** tick the option,
  build, flash, listen. Every test in this roadmap is done once, here, during
  development, and its results become the defaults (pot, latency, start-up).

- Write the driver from TI's documents only: the datasheet SLASEH5 (TAS5805M)
  and the application report SLOA263 (process flows). Do not copy or adapt any
  existing TAS5805M driver (Linux, Arduino, ESP-IDF community drivers): this
  code is Kristian's own.
- Every register, bit and timing you use: cite the datasheet section in a
  comment. If the datasheet is unclear, say so in the report and choose the
  safe option.
- **No I2C, no delays and no blocking in the audio path.** The audio path only
  sets atomics and notifies the `amp_ctrl` task (as `amp_control` does today).
  All I2C runs in that task.
- **DAC/MAX98357A speakers must behave exactly as before**, bit for bit. That
  is the first regression test of every phase.
- **No protocol change** until phase 7, and that one only after asking. The
  two STATUS flag bits of phase 4 use free bits and need no version bump.
- If you find a problem in the existing code on the way, fix it properly and
  list it in the report (as in ROADMAP_REVIEW_FIXES.md).

---

## Phase 0 — the boards (with Kristian)

Before writing code, write down in `docs/tas5805m.md`:
- which modules or boards these are (a bare TAS5805M module, or a board with an
  ESP32-S3 on it), a photo or a link, and the schematic if there is one;
- PVDD (the supply voltage) and the speakers on each board (impedance;
  woofer + tweeter bi-amp, or a subwoofer);
- the I2C address (ADR resistor), and whether PDN has a pull-down so the TAS
  stays off while the ESP boots;
- the output filter (inductors or ferrite beads), which decides the modulation;
- how PBTL is made on that board (a jumper, solder bridges, or wiring), so
  BTL/PBTL in software can be checked against the hardware.

## Phase 1 — amp backend interface (no TAS yet)

- `common/amp_control.c` keeps its public API and its task. Inside it, add a
  small backend interface (e.g. `amp_backend_t` with `probe`, `power_on`,
  `play`, `idle`, `power_off`, `poll`) and move today's GPIO code into
  `amp_gpio.c` unchanged.
- `amp_tas5805m.c` / `tas5805m.h` / `tas5805m_regs.h` are compiled only with
  `CONFIG_SPK_AMP_TAS5805M` (CMake `if()`), not `#if` across the code. The
  Gateway build never includes them.
- New notifications from `audio_playout.c` into amp_control: **clocks started**
  and **clocks stopping/stopped** (I2S enable/disable, session end, codec
  change, DMA fault). These are atomics + notify only; the GPIO backend
  ignores them.
- Test: a DAC speaker and a MAX98357A speaker behave as before (on/off, delay,
  logs).

## Phase 2 — I2C, detection, start-up sequence

- I2C master (new ESP-IDF `i2c_master` driver), with Book/Page selection
  (register 0x00 page, 0x7F book) so later DSP-memory access is possible.
- With TAS5805M chosen (the default in this build): the 3 attempts described
  above (PDN high, ≥5 ms, read a known register such as the die ID at
  0x2C–0x2F). No answer → the red state, no fallback. With "I2S DAC +
  amplifier" saved, nothing is probed: the GPIO backend, as today.
- Start-up as in the datasheet (Startup Procedures, 7.5.3.1): PDN high → ≥5 ms
  → I2S clocks running → Hi-Z + DSP enabled → ≥5 ms → configuration → Play.
  Because the TAS needs stable I2S before its DSP is initialised, the
  configuration step runs on the **first "clocks started"** after boot. Until
  then it stays in Hi-Z.
- Configuration, all with datasheet citations: I2S format matching
  `audio_playout.c` (Philips I2S, 32-bit slots, ESP master, no MCLK),
  EQ/DRC/AGL off or bypassed, BTL or PBTL from NVS, the level "pot" from
  NVS (phase 4a; default 70 % of the PVDD's clean maximum), modulation from
  NVS (default: the reset default), clock-halt auto-recovery and fault
  auto-recovery as the datasheet recommends.
- **First try without PurePath Console:** only register writes. Phase 3
  checks that this is neutral. If it is not, generate a flat profile once in
  PPC3 and embed it as a register table (`tas5805m_profile.h`) with a note on
  how it was made.
- Between sessions use Hi-Z or Sleep via register 0x03, **not PDN low**: PDN
  low clears every register. Power-down sequence as in the datasheet: Hi-Z →
  wait ≥6 ms → only then may the clocks stop. If the clocks stop first
  (DMA fault), the TAS goes Hi-Z by itself and reports a clock error. On the
  next "clocks started", clear the fault and re-enter Play.
- The ESP's existing fade-out before a stop and fade-in (~87 ms) after a start
  stay as they are. Check for pops at start, stop, pause (I2S keeps running
  with zeros), codec change and 44.1↔48 kHz (datasheet: sample rate on the fly
  change).
- **Sample-rate change (44.1↔48 kHz).** The datasheet (7.3.5, Sample Rate on
  the Fly Change) supports it, but the host must hold LRCLK/SCLK halted
  **at least 100 µs** before the new rate. `audio_playout_set_rate()` does
  flush (disable) → `i2s_channel_reconfig_std_clock()` → a later enable. Make
  sure the clocks are halted ≥100 µs in every path, including a disable and
  re-enable done back to back. With the TAS backend, add the wait in
  `audio_playout.c` (a few hundred µs; it happens only at a rate change) and
  state why in a comment. The TAS goes Hi-Z while the clocks are halted and
  recovers by itself (clock-halt auto-recovery). Check after every rate
  change that it is back in Play with no fault left. Samples dropped while it
  locks fall inside the ESP's fade-in and do not move the timing (the
  timing comes from the ESP's I2S clock). Test: alternate 44.1 kHz (AirPlay
  ALAC/AAC) and 48 kHz sources (USB player, radio, realtime) 50 times. No
  pop, no stuck Hi-Z, no fault.
- **Live clock tuning (±160 ppm, `live_tune_write` / `live_dither_step`).**
  Only the fractional part of the MCLK divider changes, so the clocks never
  stop and the BCLK/LRCLK ratio stays 64. That is 0.016 % at most, far inside
  the 48 kHz class the TAS detects. The PCM5102A already takes the same clock.
  Still, prove it: during a 2-hour multiroom session with the servo
  active, poll CLKDET_STATUS (0x39) and the clock-error bit in
  GLOBAL_FAULT1 (0x71) every second and log any change. Compare a REW
  distortion/noise measurement with tuning frozen and active. Expected:
  no clock error, no difference.

**Test (low volume first):** the speaker plays; the right driver plays on each
output (woofer on the output the ESP route sends the woofer to). A wrong
mapping sends the woofer's signal to the tweeter, so check it with the ESP's
crossover on and the volume low before going louder.

## Phase 3 — prove the TAS is transparent

- REW, measured as Kristian always does, over AirPlay. EQ off on the ESP. The
  same driver on the old DAC + amplifier and on the TAS, same position and
  level: the curves must match (allow the different gain). Do this at 44.1
  and 48 kHz.
- Low end: check where DC blocking cuts (important for the subwoofer). Keep it
  on if it is below the speaker's useful range, otherwise turn it off and keep
  the ESP's own DC protection (verify there is one).
- **Latency:** measure the TAS's input→output delay once (44.1 and 48 kHz),
  here during development, and build it in: with the TAS chosen, it is the
  speaker's default output latency (on top of `AIRPLAY_OUTPUT_LATENCY_US`),
  so a new user never has to measure anything.
  The safest way is acoustic: the Room EQ arrival time or REW, same position,
  DAC speaker against TAS speaker.
  **Never connect a probe or ADC ground to a TAS output.** BTL outputs are
  bridged: OUT− is not ground, and a ground clip on it shorts the output. With
  one oscilloscope probe, measure OUT+ to ground only (tip only, ground clip on
  the board's GND), or measure acoustically. The ADC loopback wire of
  `latency_cal` must not go to the speaker terminals of a TAS.
- Room EQ and Set up with REW run unchanged on a TAS speaker (measure mode,
  EQ off, invert tweeter, bi-amp alignment).

## Phase 4a — the level "potentiometer" (a hardware limit)

Like the level pot on an old amplifier: set once per board, then the phone's
volume works as always below it. It limits what ESP full scale can give at
the outputs, as a protection, whatever the ESP sends (a bug, a boost, a loud
source, full volume).

- **One setting per board: the analog gain, AGAIN (0x54, bits 4:0)**, 32 steps
  of 0.5 dB, 0 dB down to −15.5 dB. At 0 dB, ESP full scale gives 29.5 V peak
  at the output; at −15.5 dB, 4.95 V peak. It acts on both channels, as one
  pot. The different levels of woofer and tweeter stay where they are
  today, on the ESP (bi-amp output levels, Room EQ, alignment). No
  per-channel digital gain in the TAS.
- **Shown as a percentage, like a pot:** 100 % = the loudest clean output the
  board's PVDD allows, `max_dB = 20·log10(PVDD / 29.5)` rounded down to a
  0.5 dB step (PVDD from `CONFIG_SPK_TAS5805M_PVDD_MV`, e.g. 12 V gives
  −8 dB). The setting is `max_dB + 20·log10(pct / 100)` (amplitude, so
  70 % ≈ −3 dB), rounded down to 0.5 dB. Beside it the card shows the dB, the
  peak voltage and the power for an impedance entered there
  (`P = Vpeak² / (2·R)`), for information only. The card can also correct
  PVDD (NVS), which overrides the build's value.
- Below −15.5 dB, AGAIN's last step: the rest comes from the TAS's
  digital volume DIG_VOL_CTL (0x4C, both channels, so still one pot). It is
  fixed, set with the pot and never used as a volume control.
- **Default: 70 %.** A new board plays at once with 3 dB of headroom under its
  clean maximum, and the phone's volume works below it as always. Turning
  it down never asks anything; turning it up above 70 % asks for a
  confirmation.
- Written at start-up and when changed on the page (in Hi-Z, or as the
  datasheet allows while playing). Never during a measurement.
- A changed setting changes the speaker's level like turning a pot, so the
  page reminds to run Calibrate on the Gateway again.
- **Verify on the bench.** A TI forum thread reports AGAIN not limiting as
  expected, so measure it: a 1 kHz sine at 0 dBFS (ESP volume full, EQ off),
  a dummy load or the driver at low PVDD first, and an **AC multimeter across
  the speaker terminals** (floating, no ground). Expected:
  `Vrms ≈ Vpeak / √2` of the setting, within ~0.5 dB, for every step that
  will be used and both channels.

## Phase 4b — one Test level for Calibrate and Room EQ

The TAS boards are stronger than the current amplifiers. Tests must not
shout: a test needs to be clearly heard by the microphone, nothing more.

Found in the code (v4.5.114):
- **Calibrate ignores the speaker's limit.** The chirp ladder `k_levels_db`
  (−30, −24, −18, −12 dBFS) and the play-only level `CAL_PLAY_ONLY_DB` (−24) in
  `main/gw_calib.c` never check `gw_calib_cap_get()`. The cap is only used by
  the Room EQ sweep and Check levels (`level_allowed`).
- The speaker's wired latency measurement plays its chirp at a fixed
  −12 dBFS (`CHIRP_AMPL` in `latency_cal_dsp.c`). It also goes out of the
  amplifier.

Do:
- **One general "Test level" on the Gateway** for all speakers, for every
  test signal the Gateway plays: the Calibrate chirps (level matching and
  delay), the Room EQ sweep, Check levels and the after-EQ check. It is set in
  one place, next to the Calibrate button on the speakers page, and shown
  (and settable) on /roomeq too. NVS on the Gateway.
  - Unit: dBFS peak, the loudest any test signal may reach. A sweep's RMS is
    then 3 dB lower. Check levels plays its noise with peaks at most this
    level, as in the review fix.
  - **Default −18 dBFS peak** (quieter than today: Calibrate went up to −12,
    and the Room EQ sweep's default −18 RMS is −15 peak). Range −40…−6.
  - Calibrate's ladder already starts quiet and stops at the first level
    that measures, so it is usually below the limit. Start it 6 dB lower,
    `k_levels_db = {−36, −30, −24, −18, −12}`, and **skip every step above the
    Test level**. If the last allowed step is still unclear: "Not heard
    clearly at the test level (X dBFS). Raise the Test level a little and
    run again." Never louder by itself.
  - The play-only chirps (no microphone): min(−24, Test level).
  - Room EQ's sweep level field: its maximum is the Test level, and its
    default is the Test level minus 3 dB (RMS).
- The existing per-speaker "speaker's limit" on /roomeq stays as it is, as an
  extra and optional lower limit for one delicate speaker. The level used
  is the lower of the two. No change to its NVS key.
- Up/down rule for both: down freely, up with a confirmation that says how
  much louder it gets.
- Everything is relative to the speaker's full scale, so the TAS pot
  (phase 4a) scales the tests too: a board turned down to 50 % also tests
  6 dB quieter. Say this next to the setting.
- Speaker side: the wired latency chirp (`CHIRP_AMPL`, −12 dBFS) becomes
  −24 dBFS by default, a setting on the speaker's page (range −40…−12).
- REW mode: REW and the phone volume set the level as today, so no change.
  One line on the Set up with REW window: "start with the volume low".
- Test: with the Test level at −30, nothing the Gateway plays is louder than
  −30 (log every chirp's and sweep's level), and the message appears when
  that is too quiet. With the default, Calibrate and a Room EQ run in a
  normal room must still succeed with the INMP441 and with the UMIK-1.

## Phase 4 — the Amplifier card and the Gateway's red state

- **Speaker main page `/`: a new "Amplifier" card**, anchor `#amp`, compiled
  only with `CONFIG_SPK_AMP_TAS5805M`, in the page's existing style and with
  its admin auth for changes:
  - the choice TAS5805M (default) / "I2S DAC + amplifier (TPA, MAX98357A…)",
    with the restart confirmation;
  - red when the TAS did not answer, with "Try again" (three more attempts,
    no restart) and the hint to choose "I2S DAC + amplifier" if this
    speaker has one;
  - with TAS5805M working: the pot (phase 4a, 70 % default), BTL/PBTL
    (changing to PBTL asks "Are the outputs wired in parallel on this
    board?" and restarts; PBTL amplifies the left I2S slot, which the ESP
    already fills with the subwoofer's channel), and the information: state
    (Play/Hi-Z/Sleep), I2C address, PVDD, active faults and warnings
    (over-temperature warning/error, over-current, DC, under/over-voltage,
    clock error) with a count since boot and a "Clear" button;
  - modulation only under "Advanced", if a board needs another than the
    default.
- The amp task polls the fault registers every 1–2 s while active (and on the
  FAULT pin's edge if one is wired), logs changes, and clears them as the
  datasheet says.
- `/api/amp` JSON for the card, with admin auth for changes.
- Speaker: `SURROUND_STATUS_AMP_FAULT` while the TAS is chosen and did not
  answer, or has an active error (not for a warning).
- Gateway `web/speakers.html`: with `AMP_FAULT`, the speaker's card gets a red
  outline (the theme's error colour), the line "Amplifier: TAS5805M did not
  answer after 3 attempts" (or "Amplifier problem", or the fault's name if a
  reason byte fits), and a link "Set amplifier" to `http://<ip>/#amp`.
  Normal cards do not change. The Gateway's status JSON passes the bit
  through.

## Phase 5 — subwoofer in PBTL

- On a board wired for PBTL: PBTL mode, check the sub plays, measure its
  response and level, run the Gateway's crossover and Room EQ for it.
- If the speaker's role is LFE and the TAS is in BTL, the page may suggest
  PBTL, but it never switches by itself.

## Phase 6 — docs and finish

- docs/hardware.md: "Option C — TAS5805M": wiring (I2S, I2C, PDN, FAULT,
  pull-ups, PVDD, grounds), BTL/PBTL, the warnings above, the default pins.
- docs/tas5805m.md: what the TAS does and does not do here, the start-up and
  power states, the measured latency at 44.1/48 kHz, the transparency check
  (graphs), the boards from phase 0.
- Build: speaker for S3 (and P4 if the speaker builds there), Gateway S3/P4
  (must not change). No new warnings.
- VERSION bump, release note, and a report: every change, every extra fix,
  anything left for Kristian.

## Later, only if Kristian asks

- **Phase 7 — detailed faults on the Gateway:** which fault, the TAS state,
  the pot setting, in the speaker's STATUS and shown on the Gateway (the
  two flag bits of phase 4 already give the link and the warning mark).
  This needs a protocol bump. Ask before doing it.
- **Phase 8 — protective limiter:** the TAS's DRC/AGL as a safety limiter at a
  threshold set per speaker. Off by default, and always off in REW measure
  mode and during Room EQ measurements (the same place that already turns
  loudness and the LFE limiter off).
