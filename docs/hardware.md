# Hardware: parts and wiring

[← Back to the README](../README.md)

What to get for the Streamer and for every speaker, then how to wire a
speaker.

## What you need

### The Streamer

| Part | Notes |
|---|---|
| **One ESP32-S3 board**, the same type as the speakers (N8R8, or N16R8: see the note below), with a **UART port** besides its native USB port (DevKitC boards have both) | It has no audio output: no DAC, no amplifier, no wiring. A USB supply is all it needs. It is flashed and logs over its UART port; the native USB port takes the [USB player](usb-player.md#usb-player-experimental)'s drive. |
| *Or:* **a DFRobot FireBeetle 2 ESP32-P4** or **a Waveshare ESP32-P4-NANO** (16 MB flash, 32 MB PSRAM, Wi-Fi through their ESP32-C6) | The Streamer with the most features (see below). Built with `idf.py set-target esp32p4`; the board is picked in menuconfig ([P4 boards](install.md#p4-boards), [how it works](p4-streamer-bringup.md)). The speakers stay ESP32-S3. |
| **A place with a good signal** | It receives the stream from the Apple TV and sends it again to every speaker, so it carries the most Wi-Fi traffic. Near the access point is best. |
| *Optional:* **a USB stick** | Music for the [USB player](usb-player.md#usb-player-experimental): FAT32. On the S3 it goes on the native USB port, which needs 5 V from the board; on the P4 on its high-speed USB port. |
| *Optional* **INMP441 I2S microphone** | See [microphone wiring](#calibration-microphone) for both chips. The FireBeetle 2 ESP32-P4 has an onboard PDM microphone and the Waveshare ESP32-P4-NANO uses an ES8311 codec. |

### Streamer: ESP32-S3 or ESP32-P4

The Streamer runs the same firmware on both, built for its chip. A **P4 Streamer supports the most
features**; an S3 Streamer does everything the speakers need, with the
limits below. The speakers are always ESP32-S3.

| Streamer | ESP32-S3 (N8R8 / N16R8) | ESP32-P4 (FireBeetle 2, Waveshare P4-NANO) |
|---|---|---|
| CPU, memory | 2 cores at 240 MHz, 8 MB PSRAM | 2 cores at 360 MHz (chip v1.x) or 400 MHz (v3.x), 32 MB PSRAM |
| Wi-Fi | its own, 2.4 GHz | the board's ESP32-C6, 2.4 GHz; the Streamer installs the C6's firmware itself |
| Relay buffer (AirPlay music and films) | 4 MiB | 8 MiB |
| USB port for the player | full speed, about **8.4 Mbit/s** measured: a **5.1 / 7.1 WAV** is too heavy and stops every few seconds to buffer; FLAC of the same file plays | **high speed** (USB 2.0), its own port: a heavy **7.1 WAV** plays without a stop, no bitrate warning |
| 7.1 at 24-bit from the USB player | a dense film mix is at the limit of the CPU and stops now and then; 16-bit plays | more CPU to spare |
| AirPlay artwork on the Now playing card | — (the picture would take up to 2 MB of the memory the relay needs; Apple Home still shows its own) | yes |
| Covers of USB music | sent to the page as they are in the file | turned into small thumbnails by the P4's JPEG hardware and kept on the stick (folder `.airplay-covers-v1`), so the page shows them quickly |
| Player start | 2 s | 1 s |
| Calibration microphone | INMP441 | INMP441, or the board's own: the FireBeetle 2's PDM microphone, the Waveshare P4-NANO's ES8311 codec |
| Console, flashing | its UART port (the native USB port is the player's) | the board's USB-C: USB-Serial/JTAG on the FireBeetle 2, a UART on the Waveshare P4-NANO |
| Flash | 8 MB, or 16 MB ([16 MB flash](install.md#16-mb-flash)) | 16 MB, with 6 MB firmware slots |

Both Streamers are measured: an S3 Streamer's limits above, and on a P4
Streamer a heavy 7.1 WAV from the USB stick plays without a stop.

### Speaker hardware

Start with one board per position, or
[share a board between two speakers](#two-speakers-on-one-board).

| Part | Notes |
|---|---|
| **ESP32-S3 board with 8 MB flash and 8 MB PSRAM** (N8R8), e.g. ESP32-S3-DevKitC-1 N8R8, or with 16 MB flash (N16R8, see the note below) | PSRAM is required: the stream buffer alone takes 6 MB. Boards without PSRAM (or with 2 MB) will not work. Pins: [Speaker pins](#speaker-pins). |
| **Audio output**, one of: | |
| &nbsp;&nbsp;• an **I2S amplifier** such as **MAX98357A** | Simplest: digital in, speaker out, about 3 W. Good for small satellites and surrounds ([wiring](#option-a--i2s-amplifier-max98357a)). |
| &nbsp;&nbsp;• an **I2S DAC** such as **PCM5102A** + **any analogue amplifier** | Any size: mini (PAM8403, 2 × 3 W), medium or powerful (TPA3110 / TPA3116, TDA7498, a plate amplifier for a subwoofer…), **one- or two-channel** ([wiring](#option-b--dac--any-amplifier)). |
| &nbsp;&nbsp;• a **TAS5805M** amplifier board (I2S + I2C) | A digital class-D amplifier, 4.5–26.4 V. Up to 2 × 23 W in BTL for a woofer and tweeter or a supported pair of speakers, or 1 × 45 W in PBTL for a subwoofer (4 Ω, 21 V). The ESP32-S3 controls it over I2C. [TAS5805M amplifier](tas5805m-amplifier.md) |
| **Speaker(s)**, 4–8 Ω | One full-range driver, or a woofer + tweeter pair (see [Option B](#option-b--dac--any-amplifier)). |
| **Power supply** | 5 V USB (≥ 1 A) for the ESP32-S3; a separate supply for a larger amplifier (e.g. 12 V ≥ 2 A, as your amplifier requires). |
| **Enclosure** | 3D-printed, wooden or an existing speaker box. |
| Jumper wires or a small PCB | 5 wires for the I2S connection. |

### Number of boards

Each system has **one Streamer**. The totals below include it.

| System | Positions | One board per speaker | With shared boards |
|---|---|---:|---:|
| Stereo | Front L and Front R | 3 | 2 |
| 2.1 | Front L, Front R and Subwoofer | 4 | 3 |
| 5.1 | 2.1 plus Centre and Surround L/R | 7 | 5 |
| 5.1.2 | 5.1 plus Top L/R | 9 | 6 |

A channel without a speaker is simply not played. The **centre carries most
of the dialogue**, so build it early. Test a front pair with stereo music.

### Two speakers on one board

One ESP32-S3 can drive two separate speakers over one stereo I2S connection
to a DAC and two-channel amplifier, or a TAS5805M wired for BTL. Each
speaker connects to its own amplifier output. Choose **Role → Two speakers**
on that board's tile on the Streamer, then select a pair and **Save**.

| Left amplifier output | Right amplifier output | Typical use |
|---|---|---|
| Front Left | Front Right | One board for stereo, or for the fronts of a surround system |
| Surround Left | Surround Right | One board for both surrounds in 5.1 |
| Surround Left | Top Left | One board on the left side in 5.1.2 |
| Surround Right | Top Right | One board on the right side in 5.1.2 |

Use **Swap outputs** and **Save** if the wires run the other way round.
Each position has independent level, delay, EQ and calibration. For 5.1.2
with the fewest boards, use the front pair, both same-side pairs and one
board each for the centre and the subwoofer.

**Bi-amp** uses both outputs for the drivers of a single speaker. Connect
speakers with their own crossover and switch to **One speaker** on the EQ
page before assigning a pair. A TAS5805M in PBTL has one channel, so it
cannot drive a pair.

[See the two-output controls](setup.md#two-speakers-on-one-board)

### Sender and network

- An **Apple TV** for 5.1 / 5.1.2 (surround is sent only by the Apple TV; an
  iPhone, iPad or Mac sends stereo, which the speakers play as well).
- A **2.4 GHz Wi-Fi** network with good coverage at every speaker (the
  ESP32-S3 and the P4 board's ESP32-C6 have no 5 GHz radio).
- **All boards on the same access point.** The shared clock is that access
  point's beacon timer: each access point, and each node of a mesh system,
  has its own. A speaker on another access point logs a warning and stays
  silent.

> [!IMPORTANT]
> **16 MB flash modules (ESP32-S3 N16R8).** The 8 MB flash of the N8R8
> boards is nearly full: the Streamer keeps a copy of the speaker firmware to
> update the speakers, and that copy has only about 110 KB of room left. A
> board with 16 MB can already use its full flash
> ([16 MB flash](install.md#16-mb-flash)); new features will need it. **If you buy
> boards now, buy N16R8.** 8 MB boards build and update as before. The
> ESP32-P4 Streamer has 16 MB anyway.

## Calibration microphone

For an external INMP441, select **Surround Build Role → Calibration
microphone type → INMP441 on I2S** in the Streamer build. The S3 uses
this by default. Both listed P4 boards default to their onboard microphone.

| INMP441 pin | ESP32-S3 Streamer | ESP32-P4 Streamer |
|---|---|---|
| VDD | 3V3 | 3V3 |
| GND and L/R | GND | GND |
| SCK | GPIO 5 | GPIO 5 |
| WS | GPIO 6 | GPIO 52 |
| SD | GPIO 4 | GPIO 4 |

GPIO 6 on the P4 carries the C6 time pulse. Check the microphone with
**Calibration & Room EQ → Settings → Test mic** before [measuring](calibration.md#room-calibration).

## Speaker wiring

The Streamer needs no wiring (only the optional calibration microphone, see
[The Streamer](#the-streamer)). Everything below is for the speakers.

> [!NOTE]
> The GPIOs below are the defaults ([all of them](#speaker-pins)). They can be
> changed in `menuconfig` (see [Installation](install.md#installation)); a
> speaker with other pins then has a firmware of its own and is updated on
> its own page. Wiring options may be extended in
> future versions; this section will be updated.

## Option A — I2S amplifier (MAX98357A)

<a href="../images/wiring-max98357a.png"><img src="../images/wiring-max98357a.png" alt="MAX98357A wiring" width="420" align="right"></a>

Follow the signal names in the table. The pin order on your boards may
differ from the illustration.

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
- A new board is silent until you choose **Speakers with their own
  crossover** on its EQ page ([First start](setup.md#first-start)).

<br clear="right">

## Option B — DAC + any amplifier

![Connect the PCM5102A to the ESP32-S3 and the amplifier's line inputs using the signal names in the table.](../images/pcm5102a-connections.svg)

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

The DAC's **L OUT** and **R OUT** carry the same speaker channel, or
separate ones for a bi-amp speaker or a supported pair. On a new board both
are silent until you choose on its EQ page what is connected.

| Amplifier | Connection | Setup on the speaker's EQ page |
|---|---|---|
| **One channel** (mono amp, a single side of a stereo amp, a subwoofer plate amp) | L OUT → amp input | **Speakers with their own crossover**; a subwoofer's low-pass is its **Crossover** on the Streamer's speakers page |
| **Two channels, one full-range speaker** | L OUT → amp, use one channel | **Speakers with their own crossover** |
| **Two channels, two speakers** | L OUT → CH1 → first speaker, R OUT → CH2 → second speaker | **Speakers with their own crossover**, then [assign a pair on the Streamer](#two-speakers-on-one-board) |
| **Two channels, active 2-way (woofer + tweeter)** | L OUT → CH1 → **woofer**, R OUT → CH2 → **tweeter** | **A woofer and a tweeter** (Bi-amp), with its crossover |
| **Powered speaker / active subwoofer** | L/R OUT → its line input | **Speakers with their own crossover** |

**Active 2-way speaker** (bi-amp):

1. Open `http://<speaker-ip>/eq`. On a new board choose **A woofer and a
   tweeter** with the output your tweeter is wired to, then **Save and
   play**. On a board in use switch the output mode to **Bi-amp** and check
   **Tweeter on**. Either output can drive the tweeter; the wiring and the
   choice must match.
2. Tick **Enable EQ and preamp**.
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
>
> The speaker keeps the tweeter's output and the crossover apart from the EQ:
> if the saved EQ is ever lost, it still plays in Bi-amp with that crossover.
> Leaving Bi-amp or moving the tweeter to the other output must be confirmed
> on the EQ page. The board cannot see a wrong wire, though: a capacitor in
> series with the tweeter, big enough not to change the crossover, keeps most
> of the bass away in that case.

**Power:** the ESP32-S3 and the DAC run from USB 5 V; a larger amplifier gets
its own supply (e.g. 12 V ≥ 2 A). Connect the grounds of the DAC and the
amplifier (the signal ground), and keep the amplifier's power wires away
from the I2S wires.

## Option C — TAS5805M amplifier (I2S + I2C)

<a href="../images/speaker-amplifier-card.png"><img src="../images/speaker-amplifier-card.png" alt="The speaker's Amplifier card with a TAS5805M" width="420" align="right"></a>

TI's TAS5805M: a digital class-D amplifier on the speaker's I2S, set up and
watched over I2C. Up to 2 × 23 W (woofer + tweeter or a supported pair) or 1 × 45 W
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

## Speaker pins

These are the defaults. Boards with the same wiring can share one
speaker firmware and receive updates from the Streamer.

| Function | GPIO |
|---|---|
| I2S BCLK / LRCK / DATA | 5 / 6 / 4 |
| Amplifier enable (TAS5805M PDN, PCM5102A XSMT) | 1 |
| TAS5805M SDA / SCL | 8 / 9 |
| TAS5805M ADR/FAULT | 2 |
| Wired latency measurement (ADC loopback) | 7 |
| WS2812 RGB VU LED | 38 |
| Sync test pulse | 3 |

> [!IMPORTANT]
> **Speakers wired before v4.5.126** move three wires to the new pins:
> amplifier enable **21 → 1**, TAS5805M SCL **18 → 9**, FAULT **17 → 2**
> (and the sync test pulse 9 → 3). I2S, SDA, the ADC loopback and the LED
> stay. Or keep the old wiring and set the old pins in menuconfig; such a
> speaker then has a firmware of its own and is updated on its own page.

## Optional extras (speakers)

| Function | Default GPIO | Notes |
|---|---|---|
| Amplifier enable / standby | 1 | switches the amplifier on while audio plays; active high or low |
| WS2812 RGB VU LED | 38 | the on-board LED of many DevKitC boards |
| Wired latency measurement (ADC loopback) | 7 | DAC output → coupling capacitor + bias divider → ADC pin |
| Sync test pulse | 3 | GPIO 9 on an S3 Streamer, 50 on a P4 Streamer. See [Measuring sync](calibration.md#measuring-sync) |
