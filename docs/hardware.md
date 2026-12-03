# Assembly and wiring

[← Back to the README](../README.md)

The Streamer needs no wiring (only the optional calibration microphone, see
[What you need](../README.md#the-streamer)). Everything below is for the speakers.

> [!NOTE]
> The GPIOs below are the defaults. An ESP32-S3 DevKitC and a **Seeed Studio
> XIAO ESP32S3** use the same ones ([below](#seeed-studio-xiao-esp32s3)), so one
> speaker firmware fits both. Another board: change the pins in `menuconfig`
> (see [Installation](install.md#installation)); such a speaker then has a
> firmware of its own and is updated on its own page. Wiring options may be extended in
> future versions; this section will be updated.

## Option A — I2S amplifier (MAX98357A)

<a href="../images/wiring-max98357a.png"><img src="../images/wiring-max98357a.png" alt="MAX98357A wiring" width="420" align="right"></a>

| ESP32-S3 | MAX98357A |
|---|---|
| GPIO 5 | BCLK |
| GPIO 6 | LRC (WS) |
| GPIO 4 | DIN |
| 5V | VIN |
| GND | GND |

- Speaker to **SPK+ / SPK−** (4–8 Ω).
- Leave **SD** and **GAIN** unconnected (default: (L+R)/2 output, 9 dB gain).
  Because both I2S slots carry the same channel, the result is that channel
  at full level.
- At full volume the amplifier draws up to ~1 A from 5 V: use a good USB
  supply and short power wires.

<br clear="right">

## Option B — DAC + any amplifier

<a href="../images/wiring-pcm5102a-2way.jpg"><img src="../images/wiring-pcm5102a-2way.jpg" alt="PCM5102A wiring with a 2-channel amplifier" width="420" align="right"></a>

| ESP32-S3 | PCM5102A |
|---|---|
| GPIO 5 | BCK |
| GPIO 6 | LCK (LRCK / WS) |
| GPIO 4 | DIN |
| 5V | VIN |
| GND | GND |
| — | SCK: not used (connect to GND, or close the module's SCK bridge) |

On the common purple PCM5102A module check the solder jumpers on the back:
**FLT = L, DEMP = L, XSMT = H** (otherwise the DAC stays muted), **FMT = L**
(I2S).

The DAC's **L OUT** and **R OUT** carry the same speaker channel, which lets
you use **any amplifier, small or powerful, one- or two-channel**:

| Amplifier | Connection | Setup on the speaker's EQ page |
|---|---|---|
| **One channel** (mono amp, a single side of a stereo amp, a subwoofer plate amp) | L OUT → amp input | nothing; a subwoofer's low-pass is its **Crossover** on the Streamer's speakers page |
| **Two channels, one full-range speaker** | L OUT → amp, use one channel | nothing |
| **Two channels, active 2-way (woofer + tweeter)** | L OUT → CH1 → **woofer**, R OUT → CH2 → **tweeter** | **Bi-amp** mode, with its crossover |
| **Powered speaker / active subwoofer** | L/R OUT → its line input | nothing |

**Active 2-way speaker** (bi-amp):

1. Open `http://<speaker-ip>/eq` and tick **Enable EQ and preamp**.
2. Switch the output mode to **Bi-amp** and choose which output drives the
   tweeter (the other one drives the woofer).
3. Set the **crossover**: frequency 800–8000 Hz (2500 Hz by default) and
   slope **LR2**, **LR4** (24 dB/oct, the default) or **LR8**
   (48 dB/oct). The tweeter's output stays silent whenever its high-pass
   cannot run.
4. Per output: a **level** (tweeters are usually louder: turn it down until
   both drivers sound balanced), a **Delay** of up to 2 ms and **Invert
   polarity**, to make the two drivers add up at the crossover; then up to
   24 bands each to correct the driver, or let [Room EQ](calibration.md#room-eq) do it.
5. **Apply & Save**: the change is live and stored, no restart needed. A
   change of layout fades out and back in (about 25 ms).

> [!WARNING]
> Always set the tweeter's high-pass **before** playing loud. Full-range
> bass destroys a tweeter in seconds. The per-output **Mute** buttons on the
> EQ page help while setting up.

**Power:** the ESP32-S3 and the DAC run from USB 5 V; a larger amplifier gets
its own supply (e.g. 12 V ≥ 2 A). Connect the grounds of the DAC and the
amplifier (the signal ground), and keep the amplifier's power wires away
from the I2S wires.

<br clear="right">

## Option C — TAS5805M amplifier (I2S + I2C)

<a href="../images/speaker-amplifier-card.png"><img src="../images/speaker-amplifier-card.png" alt="The speaker's Amplifier card with a TAS5805M" width="420" align="right"></a>

TI's TAS5805M: a digital class-D amplifier on the speaker's I2S, set up and
watched over I2C. Up to 2 × 23 W (woofer + tweeter) or 1 × 45 W
(subwoofer), no DAC. The ESP stays the only sound processor; the TAS only
amplifies, with a level setting, its protections and quiet power states.

| ESP32-S3 | TAS5805M |
|---|---|
| GPIO 5 / 6 / 4 | SCLK / LRCLK / SDIN |
| GPIO 1 | PDN (10 kΩ pull-down to GND) |
| GPIO 8 / 9 | SDA / SCL (4.7 kΩ to 3.3 V each) |
| GPIO 2 (optional) | ADR/FAULT |
| 3.3V / GND | DVDD / GND |

Everything about it, from the wiring and `menuconfig` to the speaker's
Amplifier card, the level, the faults and troubleshooting:
**[TAS5805M amplifier](tas5805m-amplifier.md)**.

<br clear="right">

## Seeed Studio XIAO ESP32S3

The DevKitC and the XIAO ESP32S3 use the **same GPIOs**, so one speaker
firmware fits both and the Streamer updates every speaker, whatever its
board; nothing is set in menuconfig. The wiring of Options A–C stays, on
these pads:

| Function | GPIO | XIAO pad |
|---|---|---|
| I2S BCLK / LRCK / DATA | 5 / 6 / 4 | D4 / D5 / D3 |
| Amplifier enable (TAS5805M PDN, PCM5102A XSMT) | 1 | D0 |
| TAS5805M SDA / SCL | 8 / 9 | D9 / D10 |
| TAS5805M ADR/FAULT | 2 | D1 |
| Wired latency measurement (ADC loopback) | 7 | D8 |
| WS2812 RGB VU LED | 38 | none: the XIAO has no RGB LED and no pad for GPIO38, so nothing lights |
| Sync test pulse | 3 | D2 |

Left free: 43 (D6), where the ESP32-S3 writes its boot log, and GPIO21,
the XIAO's orange LED.

> [!IMPORTANT]
> **Speakers wired before v4.5.126 on a DevKitC** move three wires to the
> new pins: amplifier enable **21 → 1**, TAS5805M SCL **18 → 9**, FAULT
> **17 → 2** (and the sync test pulse 9 → 3). I2S, SDA, the ADC loopback
> and the LED stay. Or keep the old wiring and set the old pins in
> menuconfig; such a speaker then has a firmware of its own and is updated
> on its own page. Power the XIAO from its 5V pad or USB-C; its 3V3
pad gives up to 700 mA for a DAC or the TAS5805M's DVDD.

## Optional extras (speakers)

| Function | Default GPIO | Notes |
|---|---|---|
| Amplifier enable / standby | 1 | switches the amplifier on while audio plays; active high or low |
| WS2812 RGB VU LED | 38 | the on-board LED of many DevKitC boards |
| Wired latency measurement (ADC loopback) | 7 | DAC output → coupling capacitor + bias divider → ADC pin |
| Sync test pulse (also on the Streamer) | 9 | for an oscilloscope, see [Measuring sync](calibration.md#measuring-sync) |
