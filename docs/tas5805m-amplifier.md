# TAS5805M amplifier

[← Back to the README](../README.md)

A speaker can drive a **TI TAS5805M** instead of a DAC and an analogue
amplifier. The TAS5805M is a small digital class-D amplifier: the ESP32-S3
sends it the audio over I2S, and sets it up and watches it over I2C. One
chip, two channels, up to 2 × 23 W (or 1 × 45 W in PBTL), no DAC.

<a href="../images/speaker-amplifier-card.png"><img src="../images/speaker-amplifier-card.png" alt="The speaker's Amplifier card with a TAS5805M: Play at I2C 0x2D, PVDD 12 V, no faults, mode Normal or Full gain, level 70 % = -11.5 dB, 7.8 V peak, 3.9 W into 8 ohm, BTL" width="100%"></a>

- [What the TAS5805M does here](#what-the-tas5805m-does-here)
- [What you need](#what-you-need)
- [Wiring](#wiring)
- [Build the firmware](#build-the-firmware)
- [Put it into the system](#put-it-into-the-system)
- [The Amplifier card](#the-amplifier-card)
- [Choosing the level](#choosing-the-level)
- [BTL and PBTL](#btl-and-pbtl)
- [Faults](#faults)
- [Troubleshooting](#troubleshooting)
- [Safety](#safety)
- [The board it was tested on](#the-board-it-was-tested-on)
- [Sources](#sources)

## What the TAS5805M does here

**The ESP stays the only sound processor.** The EQ, the bi-amp crossover,
delay, polarity, loudness, volume, Room EQ and REW all run on the ESP32-S3
exactly as with a DAC. The TAS5805M's own processing (its EQ, compressor,
limiter) is switched off, so it does not colour the sound.

**The TAS5805M amplifies**, and adds what a plain amplifier does not have:

| | |
|---|---|
| **A level setting** | like the level pot on an old amplifier: set once, a hard limit on how loud the outputs can get. The phone's volume works below it as always. It protects the tweeter whatever the ESP sends. |
| **BTL or PBTL** | Two channels for a woofer and tweeter or a [supported speaker pair](hardware.md#two-speakers-on-one-board), or both outputs in parallel for one strong channel (a subwoofer) |
| **Protections** | over-current, DC on the outputs, over- and under-voltage, over-temperature: it switches its outputs off by itself and reports why |
| **Quiet power states** | it sleeps between sessions without a click, and wakes in milliseconds |

A firmware built with the TAS5805M can also run a speaker with a DAC or a
MAX98357A: on that speaker you choose **I2S DAC + amplifier** once, and it
works exactly as before.

## What you need

| Part | Notes |
|---|---|
| A **TAS5805M board** | a module, or your own board after the datasheet's typical application (that is what this was tested on). With an LC output filter (inductors) or ferrite beads. |
| **Output inductors** | 10 µH, with a **saturation current above 5 A**: the TAS5805M's over-current protection acts at about 5 A, and an inductor that saturates earlier trips it. For PBTL with two inductors TI uses 7 A ones. |
| **PVDD** supply | 4.5 to 26.4 V, for example 12 V. More voltage, more power. |
| **DVDD** 3.3 V | from the ESP32-S3 board's 3.3 V pin |
| **Two 4.7 kΩ resistors** | I2C pull-ups from SDA and SCL to 3.3 V. Without them the ESP's weak internal ones can be used ([see below](#build-the-firmware)). |
| **A 10 kΩ resistor** | PDN to GND, so the TAS stays off while the ESP boots (most boards have it) |
| **Speakers** | **BTL**: 6 Ω or more; 4 Ω only with a supply below 20 V. **PBTL**: 4 Ω or more. A woofer and a tweeter or two supported speakers (BTL), or a subwoofer (PBTL) |

## Wiring

| ESP32-S3 | TAS5805M | |
|---|---|---|
| GPIO 5 | SCLK | I2S bit clock |
| GPIO 6 | LRCLK | I2S word clock |
| GPIO 4 | SDIN | I2S data |
| GPIO 1 | PDN | on/off; keep the 10 kΩ pull-down to GND |
| GPIO 8 | SDA | I2C data, 4.7 kΩ to 3.3 V |
| GPIO 9 | SCL | I2C clock, 4.7 kΩ to 3.3 V |
| GPIO 2 | ADR/FAULT | optional: the TAS pulls it low on a fault |
| 3.3V | DVDD | |
| GND | GND | one common ground with the ESP |
| — | PVDD | the amplifier's supply |

All GPIOs are defaults and can be changed in `menuconfig`.

**The I2C address.** On the TAS5805M, ADR and FAULT are **one pin**. Its
resistor to DVDD picks the address:

| Resistor on ADR/FAULT to DVDD | Address |
|---|---|
| 4.7 kΩ | 0x2C |
| 15 kΩ | 0x2D |
| 47 kΩ | 0x2E |
| 120 kΩ | 0x2F |

You do not set it anywhere: the speaker tries all four.

Keep the I2C and I2S wires short and away from the speaker outputs and the
PVDD wires.

## Build the firmware

In `menuconfig` of the speaker project (`speaker/`), **Amplifier Power
Control**:

| Option | Default | |
|---|---|---|
| **TAS5805M amplifier (I2C)** | off | switch it on |
| TAS5805M I2C SDA / SCL GPIO | 8 / 9 | |
| TAS5805M ADR/FAULT GPIO | 2 | −1 when it is not wired |
| **Use the ESP's internal I2C pull-ups** | off | on for a board without the two 4.7 kΩ resistors; I2C then runs at 50 kHz. Works with short wires; the resistors are the proper fix. |
| TAS5805M I2C clock | 100 kHz | 50 kHz with the internal pull-ups, 400 kHz possible |
| TAS5805M supply voltage PVDD (mV) | 12000 | your board's PVDD; too low is the safe side. It can also be corrected later on the speaker's page. |
| Amplifier control GPIO | 1 | the TAS's PDN |

Then build as always (`idf.py build` in `speaker/`). The boot log shows
`AMPLIFIER: TAS5805M build`.

## Put it into the system

1. **Flash each new speaker board over USB first.** For later updates use
   **Firmware → Speakers → Update speakers** on the Streamer.
   [All connected speaker boards](install.md#6-updates) receive the same build.
2. The **TAS5805M speaker** finds its amplifier and plays. Its log:

   ```text
   amp_tas5805m: I2C idle: SDA=1 SCL=1 (pull-ups present)
   amp_tas5805m: TAS5805M found at 0x2D, die id 0x00, state Deep sleep; waiting for the I2S clocks
   amp_tas5805m: Amplifier ON TAS5805M 0x2D sessions=1
   amp_tas5805m: configured: I2S 32-bit, BTL, BD, 768 kHz/175 kHz, level 70% = -11.5 dB (AGAIN 23, DIG_VOL 0x30) at PVDD 12000 mV, EQ/DRC bypassed; Play
   ```

3. A speaker **with a DAC or a MAX98357A** finds no TAS. It stays silent,
   its Amplifier card is red, and its tile on the Streamer's Speakers page
   gets a red outline with **Set amplifier**. Click it, choose **I2S DAC +
   amplifier**, and the speaker restarts and plays as before. It keeps that
   choice through every later update, so this happens once.

## The Amplifier card

On the speaker's own page (`http://<speaker-ip>/#amp`; the tile's **Set
amplifier** link or **Page** on the Streamer lead there). Changes need the
admin password, when one is set.

| Field | What it is for |
|---|---|
| **Amplifier** | **TAS5805M** or **I2S DAC + amplifier (TPA, MAX98357A…)**. With the second the speaker drives only the amplifier enable pin (GPIO 1), as without this option. A change restarts the speaker. |
| **State** | what the TAS does now: **Play** (plays), **Sleep** (no session: resting, set up, ready at once), **Hi-Z** (outputs off for a moment, for example while the clocks stop). *(idle)*: no session right now. *Not found*: the TAS does not answer. |
| **I2C address** | where the TAS answered (0x2C to 0x2F) |
| **PVDD** | the supply the level is worked out for: *(build)* from `menuconfig`, *(corrected)* saved under Advanced; *not used* in Full gain |
| **Faults** | the active faults, or *None* ([Faults](#faults)) |
| **Mode** | **Normal** (default): 100 % is the loudest output the supply gives without clipping. **Full gain**: 100 % is the amplifier's full output, 0 dB, 29.5 V peak, whatever the supply; what goes above the supply is cut off ([Full gain](#full-gain)). Switching to Full gain asks first. Either way the level moves so the speaker plays as loud as before. |
| **Level** | the level setting in % ([Choosing the level](#choosing-the-level)). Beside it the gain in dB, the peak voltage at the outputs and the power into the impedance below (in Full gain no power: the supply decides what is left of the peaks). Applied at once, also while playing, with a soft mute around the step so it does not click. Above 70 % it asks first. |
| **Speaker impedance (Ω)** | only for the power shown; it changes nothing. Kept by the browser. Hidden in Full gain. |
| **Outputs** | **BTL**: two channels (woofer + tweeter). **PBTL**: one channel, outputs in parallel (subwoofer). It must match how the board is wired ([BTL and PBTL](#btl-and-pbtl)). PBTL is refused while the board drives two speakers or is set to Bi-amp. A change asks and restarts. |
| **Since boot** | how often each fault came up since the speaker started (or the last Clear) |
| **Try again** | only when the card is red: three more attempts to find the TAS, without a restart. Useful after fixing a wire. |
| **Clear faults** | clears the faults the TAS keeps and the counters. Some faults keep the outputs off until cleared, on purpose: fix the cause first. |
| **Advanced → Modulation** | how the TAS switches its outputs. **BD** (default): the best sound. **1SPW**: less current when idle. A change restarts. |
| **Advanced → PVDD of this board** | when your supply is not what the build says, enter it and **Save PVDD**: 100 % is worked out again. **Build value** goes back to the `menuconfig` value. Hidden in Full gain. |

When the TAS does not answer, or a fault keeps it silent, the card turns
**red** and says why, and the speaker's tile on the Streamer does too:
**Amplifier problem: the speaker is silent**, with a **Set amplifier** link
to this card.

<p align="center"><a href="../images/streamer-amp-problem.png"><img src="../images/streamer-amp-problem.png" alt="A speaker's tile on the Streamer's speakers page with a red border: Amplifier problem, the speaker is silent, Set amplifier" width="360"></a></p>

## Choosing the level

**100 %** is the loudest clean output the supply allows. At 12 V that is
−8 dB: 11.7 V peak, 8.6 W into 8 Ω. Louder than that would only clip. It
is worked out from PVDD: `20·log10(PVDD / 29.5 V)`, rounded down to a 0.5 dB
step (at 12 V −7.8, so −8.0 dB). The power shown is what that voltage gives
into the impedance, not what the board can deliver.

| Level | 12 V supply | Into 8 Ω |
|---|---|---|
| 100 % | −8.0 dB, 11.7 V peak | 8.6 W |
| 70 % (default) | −11.5 dB, 7.9 V peak | 3.9 W |
| 50 % | −14.5 dB, 5.6 V peak | 1.9 W |

- **Start at 70 %**: 3 dB under the clean maximum, enough for most rooms.
- **Turn it down** for a small or delicate tweeter, or when a speaker is
  much louder than the others at full phone volume.
- It sets **how loud this speaker can get**. The balance between the
  speakers is still done by the Streamer (**Calibrate**, Level on the tiles)
  and the balance between woofer and tweeter by the speaker's EQ page.
- **After changing it, run Calibrate on the Streamer again**: the speaker is
  now louder or quieter than when it was measured.
- The Streamer's test signals (Calibrate, Room EQ) are relative to each
  speaker's full scale, so a speaker turned down also tests quieter: at
  50 % about 6 dB. The level for all speakers (Calibrate) and each
  speaker's measurement level (Room EQ) set how loud they get
  ([Room calibration](calibration.md#room-calibration)).

### Full gain

In **Full gain** the level works the same way, as a pot, but its 100 % is
the TAS5805M's 0 dB: 29.5 V peak at full scale. No supply reaches that
(26.4 V at most), so the supply cuts the peaks above it. That clipping is
heard as louder, but it is distortion, and the cut peaks carry extra high
frequencies that heat the tweeters. With it, a higher supply gives a
louder maximum without entering it anywhere.

| Level | Full gain | 12 V supply | 24 V supply |
|---|---|---|---|
| 100 % | 0 dB, 29.5 V peak | cut at about 12 V | cut at about 24 V |
| 70 % | −3.5 dB, 19.7 V peak | cut at about 12 V | not cut |
| 28 % | −11.5 dB, 7.9 V peak | not cut | not cut |

When the mode changes the level moves so the speaker plays as loud as
before: Normal 70 % at 12 V (−11.5 dB) becomes Full gain 28 %. Back to
Normal it goes to the same level, or to Normal's 100 % when that is
quieter.

Full gain also draws the most current, above all at high levels. If
**Over-current** comes up, see [Over-current](#over-current).

## BTL and PBTL

| | Outputs | For |
|---|---|---|
| **BTL** | two channels: **A is the left output, B the right** | woofer and tweeter in **Bi-amp** mode, a full-range speaker or a [supported pair](setup.md#two-speakers-on-one-board) |
| **PBTL** | both outputs in parallel, one channel, about twice the current | a subwoofer |

PBTL is made on the board (bridges or wiring), not in software alone. Set
**Outputs** on the card to match the board. In PBTL the TAS plays the left
I2S channel, which the ESP fills with the subwoofer's sound.

How the outputs are joined for PBTL:

| Join | Speaker |
|---|---|
| **OUT_A+ with OUT_A−** | + |
| **OUT_B+ with OUT_B−** | − |

**A board wired for PBTL must never play in BTL**: the joined outputs would
work against each other, which is a short circuit. Choose **PBTL** on the
card first, and connect the speaker after that.

## Faults

The speaker reads the TAS's fault registers every second while it plays,
and at once when the FAULT pin (GPIO 2) goes low. A fault counts only
when two reads in a row show it, so one disturbed read never shows a
fault.

| Fault | What happened | What the TAS does | What to do |
|---|---|---|---|
| **DC on the output** | a DC voltage on an output for over half a second | outputs off until cleared | check the wiring and the speakers; then **Clear faults** |
| **Over-current** | a short circuit, a load too low, or an inductor that saturates | outputs off until cleared | [Over-current](#over-current) |
| **Over-temperature warning** | the chip is above 135 °C | turns its own gain down a little | more air or a heatsink, or a lower level |
| **Over-temperature shutdown** | above 160 °C | outputs off, back by itself when it cools | as above |
| **PVDD over-voltage** | PVDD above about 28 V | outputs off until it drops | check the supply |
| **PVDD under-voltage** | PVDD below about 4 V | outputs off until it rises | check the supply and its current |
| **Clock error** | the I2S clocks stopped or are wrong | outputs off until they come back | normal for a moment after a pause or a format change; counted only when it stays while playing (check SCLK, LRCLK) |

**DC on the output** and **Over-current** keep the outputs off until **Clear
faults**. The others end by themselves: when the TAS plays again the red goes
away, and the fault stays counted under **Since boot**.

### Over-current

The TAS switches off at about 5 A (10 A in PBTL). Turn the **Level** down,
press **Clear faults**, and check in this order:

1. **A short**: speaker wires that touch, or one that touches ground.
2. **The outputs**: **BTL** or **PBTL** on the card, the same as the board
   ([BTL and PBTL](#btl-and-pbtl)).
3. **The speaker**: at least 6 Ω in BTL (4 Ω only with a supply below 20 V),
   at least 4 Ω in PBTL.
4. **The inductors**: 10 µH and a saturation current above 5 A. A 3 A
   inductor can trip the protection at loud peaks although nothing is
   shorted.
5. **Full gain**: if it comes up only at a high level, use a lower level or
   **Normal**.

### Silent without a fault

Three more problems keep the speaker silent without a fault bit. The card
shows them as **Amplifier problem:** and says what to do:

| Problem | What happened | What to do |
|---|---|---|
| **It stopped answering on I2C** | three reads in a row failed or came back impossible | the wiring and the supply of the TAS (a TAS that lost DVDD looks like this), then restart the speaker |
| **Its settings could not be written** | I2C failed while the settings were written | it tries again by itself, up to three times, and at the next start of playback; if it stays, the I2C wiring |
| **It should play, but is in Hi-Z / Sleep / Deep sleep** | a session plays, the clocks run, no fault, but the TAS is not in Play and three new starts did not help | **Clear faults** tries again; if it comes back, check the 3.3 V (DVDD) and PDN of the TAS |

## Troubleshooting

| The log says | Meaning | Check |
|---|---|---|
| `I2C idle: SDA=0 SCL=0, both must be 1` | the I2C lines are held low or float | the 4.7 kΩ pull-ups to 3.3 V (or switch on the internal ones), DVDD, ground, the wires |
| `probe device timeout` | the same: a line cannot go high | as above |
| `attempt 1/3: no TAS5805M at 0x2C-0x2F` and `I2C scan 0x08-0x77: nothing answers` | the bus works, but nothing answers on it | DVDD 3.3 V at the TAS, PDN going high (GPIO 1), ground, SDA/SCL wires right up to the chip |
| `I2C scan …: 0x..` (another address) | something else answers | the ADR/FAULT resistor and its contact |
| `fault registers: not readable` … `readable again after N bad reads` | I2C failed for a while, then came back | a loose wire (this is what a loose contact looks like), or a weak bus: add the 4.7 kΩ pull-ups |
| `the TAS was reset (did DVDD or PDN drop?): set up again` | the TAS lost its settings while it played; the speaker wrote them again and went on | the 3.3 V (DVDD) at the TAS, the PDN wire, ground |
| `TAS5805M did not answer after 3 attempts` | no TAS found: the speaker stays silent | the lines above; after a fix press **Try again** |
| a TAS speaker turns back into an old firmware | the Streamer installed its own speaker firmware on it | upload the TAS build to the Streamer, not only over USB |

## Safety

- **Never** clip an oscilloscope or meter ground to a TAS output. The
  outputs are bridged (BTL): OUT− is not ground, and a ground clip shorts
  the output. Measure between the two speaker terminals, with a floating
  meter, or acoustically.
- Start with the volume low the first time, with the ESP's bi-amp crossover
  on before a tweeter is connected.
- PVDD at most 26.4 V.

## The board it was tested on

A TAS5805M board built after the datasheet's typical application (no ESP32
on it), driven by the speaker's ESP32-S3:

| | |
|---|---|
| PVDD | 12 V (the build's default `CONFIG_SPK_TAS5805M_PVDD_MV` 12000) |
| Speakers | 8 Ω, woofer + tweeter: BTL, the speaker's Bi-amp mode |
| Output filter | an LC filter, 10 µH inductors: the TAS's default modulation (BD) fits it |
| I2C address | 0x2D (15 kΩ on ADR/FAULT to DVDD) |
| PDN | a 10 kΩ pull-down: the TAS stays off while the ESP boots and through a reset |
| I2C pull-ups | none on the board: it runs on the ESP's internal ones at 50 kHz; 4.7 kΩ external ones are the proper fix |
| PBTL | possible with solder bridges on the board; left open for BTL |

Two things the speaker does because of how the chip works:

- **The TAS keeps no settings of its own**: without power, or with PDN low,
  it forgets them all. They are saved in the ESP32, and the speaker writes
  them to the TAS at every start of playback.
- **BTL or PBTL is fixed by the board.** Software can only match it, which
  is why the card asks whether the outputs are wired in parallel before it
  switches to PBTL.

## Sources

The driver follows TI's documents only:

- [SLASEH5D, TAS5805M datasheet](https://www.ti.com/lit/ds/symlink/tas5805m.pdf);
- [SLOA263, TAS5805M process flows](https://www.ti.com/lit/an/sloa263/sloa263.pdf);
- [SLAAEU8, How to avoid over-current shutdown](https://www.ti.com/lit/pdf/slaaeu8).

After start-up the speaker switches ADR/FAULT to its FAULTZ output (datasheet
7.6.1.24/25), which goes low on a fault. The die ID (register 0x67, 7.6.1.27)
is only logged: the datasheet does not give its value.
