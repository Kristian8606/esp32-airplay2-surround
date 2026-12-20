<p align="center">
  <b>Enjoying this project?</b> It is built and tested in my free time. A small
  donation helps buy test hardware and keeps the development going. Thank you! ❤️
  <br><br>
  <a href="https://www.paypal.com/donate/?business=VGY3ZM78NAL78&no_recurring=0&currency_code=EUR"><img src="https://img.shields.io/badge/Donate-PayPal-ff5e5b?style=for-the-badge&logo=paypal&logoColor=white" alt="Donate with PayPal"></a>
</p>

<p align="center">
  <a href="images/stream.png"><img src="images/stream.png" alt="Wireless surround 7.1 / 5.1 / 2.1 from an ESP32 streamer: USB, radio and AirPlay to wireless speakers" width="100%"></a>
  <br><sub><i>An illustration. A display and an enclosure for the Streamer are planned.</i></sub>
</p>

# ESP32 AirPlay 2 Surround Streamer

**Wireless 5.1 and Dolby Atmos 5.1.2 surround sound from an Apple TV, built from low-cost
ESP32 boards: one Streamer (an ESP32-S3, or an ESP32-P4 for the most
features), and one ESP32-S3 per speaker.**

The Apple TV sees **one AirPlay 2 speaker: the Streamer**. The Streamer takes
the complete surround stream and passes it on, unchanged, to up to **eight
speaker boards** over your Wi-Fi. Every speaker decodes **only its own
channel** (Front Left, Centre, Subwoofer, Top Right, …) and plays it through
any amplifier and speaker you like. All speakers share one clock taken from
the Wi-Fi access point itself, so they play each sample at the same moment.
No cables between the speakers, no AV receiver, one web page for the whole
system.

> [!TIP]
> **Dolby Atmos, decoded by the Apple TV itself.** The Apple TV renders
> Dolby Atmos into **5.1.2** and sends it to the Streamer: the bed plus two
> real height channels, played by the speakers set to **Top Left / Top
> Right**. Checked with Dolby's own Atmos test tones: with the 5.1.2 and
> 7.1.2 tones every height tone plays only on its Top speaker; with 7.1.4
> the front and the rear height of a side play together on that side's Top
> speaker; for every other channel the Top speakers stay silent. How the
> channels are laid out: [Channels](docs/technical.md#channels).

**Surround and sync**

- 🎬 **5.1 and 5.1.2 AAC** from an Apple TV. The Apple TV renders Dolby Atmos
  itself into 5.1.2, with two height channels (Top L/R), and sends 7.1 the
  same way: films and series from the Apple TV apps, and Apple Music Dolby
  Atmos when the track comes in surround (the Apple TV picks the format per
  track; some "Atmos" tracks arrive as stereo).
- 🎵 **Stereo** from any AirPlay 2 sender: ALAC 44.1 kHz/16-bit and
  **lossless 48 kHz/24-bit**, AAC 44.1 / 48 kHz. A stereo song plays on the
  front pair and the subwoofer, as on an AV receiver.
- 📡 **One AirPlay target.** You pick the Streamer, not eight speakers. Pairing,
  RTSP and the Apple TV's clock are handled once, by the Streamer.
- ⏱️ **Microsecond clock alignment** between speakers through the access
  point's beacon timer (TSF). No extra hardware, no cables.
- 🔀 **Format changes on the fly**: the Apple TV can switch between stereo and
  surround from track to track; the speakers follow without reconnecting.
- ⚡ About **a third of one CPU core** per speaker for 5.1.2, thanks to a patched
  Fraunhofer FDK AAC decoder that synthesises just one channel.

**More sources**

- 🏠 **Apple Home (HomeKit)**: artwork, playback and volume for the whole
  system as one speaker ([Apple Home](#apple-home-homekit)).
- 📻 **Web radio** on the Streamer: stations of your country, a search, your
  favourites or any stream address (MP3 or AAC over HTTP / HTTPS). It plays
  like a stereo AirPlay stream: the front pair, the subwoofer and any Mono
  mix speaker. AirPlay always takes over.
- 💾 **USB player** (experimental): FLAC, WAV, ALAC, AAC and MP3 from a USB
  drive. Lossless files at 44.1 / 48 kHz reach the speakers **bit for bit**;
  hi-res files are brought down to 44.1 / 48 kHz. 5.1 / 7.1 files play each
  channel on its own speaker; gapless between tracks of the same format,
  with tags, covers and m3u playlists
  ([USB player](docs/usb-player.md#usb-player-experimental)).
- 🎵 **Music from a NAS**: open **NAS** under **Now playing** to browse a DLNA / UPnP
  media server and play tracks or albums through the same player
  ([NAS setup](docs/usb-player.md#music-from-a-nas)).
- 🧪 **USB sound card** (experimental): the Streamer's USB port becomes a sound
  card for a computer, stereo at 44.1 kHz / 16 bit, and REW can measure
  through it. The sound is **about 1 s behind**: it goes to the speakers as
  a realtime AirPlay stream over UDP, where a speaker asks again for a
  packet lost on Wi-Fi, and 1 s leaves time for that. Tested only on an
  ESP32-P4 with macOS; no microphone input yet. Connect the
  computer through a **USB power blocker** (a cable or adapter without
  VBUS): the Streamer boards join the port's 5 V to their own
  ([why](docs/usb-audio-design.md#power-a-usb-power-blocker)).

**Tuning the room**

- 🎛️ **One page for all speakers**: role, level and delay of every speaker,
  and a live view of what each one plays. Each speaker keeps its own
  2 × 24-band parametric EQ, mono or **bi-amp** (woofer + tweeter through a
  Linkwitz-Riley crossover), loudness and latency settings.
- 🎤 **Room calibration** with an INMP441 microphone on the Streamer (or the
  ESP32-P4 board's own): distance, delay and level of every speaker measured
  from your seat, applied with one click.
- 📈 **Calibration & Room EQ** with the same microphone, as REW works, on
  one page: a card for each speaker with its measurements, graph, target
  and filters, corrected from your seat and checked by measuring it again;
  then levels and delays, then the subwoofer's delay, polarity and level
  against the fronts. A bi-amp speaker gets its woofer and tweeter aligned.
  On an ESP32-P4 (or an S3 with 16 MB) the measurements stay on the
  Streamer, so every browser shows them.
- 📐 **Set up with REW**: REW measures through AirPlay from a Mac, or
  through the Streamer's USB sound card, while only the speaker or driver you
  click plays, and its filters go straight to that speaker
  ([Set up with REW](docs/calibration.md#set-up-with-rew)).

**Hardware**

- 🚀 **ESP32-S3 or ESP32-P4 Streamer, one codebase**: an ESP32-S3, the same board
  as the speakers, or an ESP32-P4, which does the most: twice the relay
  buffer, a fast USB port, quick cover thumbnails and a microphone on the
  board ([S3 or P4](#streamer-esp32-s3-or-esp32-p4)). P4 boards: the **DFRobot
  FireBeetle 2 ESP32-P4**, the **Waveshare ESP32-P4-NANO** or a custom one,
  picked in menuconfig ([P4 boards](docs/install.md#p4-boards)).
- 🔌 **Any amplifier on a speaker**: a MAX98357A, or a DAC with any analogue
  amplifier ([Speaker wiring](docs/hardware.md)).
- 🔊 **TAS5805M amplifier** on a speaker: TI's digital class-D amplifier, up
  to 2 × 23 W or 1 × 45 W, set up and watched over I2C, with an Amplifier
  card for its level, BTL or PBTL and its faults
  ([TAS5805M amplifier](docs/tas5805m-amplifier.md)).
- 🔗 **Speakers belong to the system**: a speaker is not an AirPlay
  receiver of its own and never shows up on an iPhone; it just follows the
  Streamer. (For a speaker that is its own AirPlay receiver, see
  [airplay-esp32](https://github.com/Kristian8606/airplay-esp32).)

**Planned:**

- 📺 **DLNA Renderer**: select the Streamer as the playback device in a
  DLNA / UPnP app.
- 📻 **More web radio**: HLS streams (`.m3u8`) and station playlists
  (`.m3u`, `.pls`), so the stations that offer only these play too.
- 🎤 **A UMIK-1 for Room EQ**: the USB measurement microphone on the
  Streamer, calibrated, for the frequency response at your seat.
- 🖥️ **A display and an enclosure for the Streamer**: what plays, its
  cover, the source and the controls.

> [!NOTE]
> **The project is under active development.** A Streamer and seven speakers
> (front pair, centre, surround pair, top pair) play films, 5.1 and Dolby
> Atmos 5.1.2, from an Apple TV and stereo from an iPhone, each speaker its
> own channel, audibly in sync.
> Features, defaults and wiring may still change, and this README is updated
> with every change. See [Limitations](docs/troubleshooting.md#limitations).

> [!IMPORTANT]
> **16 MB flash modules (ESP32-S3 N16R8).** The 8 MB flash of the N8R8
> boards is nearly full: the Streamer keeps a copy of the speaker firmware to
> update the speakers, and that copy has only about 110 KB of room left. A
> board with 16 MB can already use its full flash
> ([16 MB flash](docs/install.md#16-mb-flash)); new features will need it. **If you buy
> boards now, buy N16R8.** 8 MB boards build and update as before. The
> ESP32-P4 Streamer has 16 MB anyway.

## Contents

- [Guides](#guides): wiring, the TAS5805M amplifier, installation, settings, calibration, troubleshooting
- [Gallery](#gallery) (all pictures: [GALLERY.md](GALLERY.md))
- [Apple Home (HomeKit)](#apple-home-homekit)
- [How it works](#how-it-works)
- [What you need](#what-you-need)
- [Quick start](#quick-start)
- [First start](#first-start)
- [Subwoofer and bass](#subwoofer-and-bass): the crossover, the fronts' high-pass, the LFE and the polarity
- [Wi-Fi signal](#wi-fi-signal): what the speaker tiles' signal means
- [Licenses and credits](#licenses-and-credits)

## Guides

Step by step, in the order you need them. All are in [`docs/`](docs/).

**1. Build it**

| Guide | Read it when you want to… |
|---|---|
| [Speaker wiring: I2S amplifier or DAC](docs/hardware.md) | wire a speaker with a MAX98357A, or with a DAC and any amplifier (one driver, or woofer + tweeter); the GPIOs and the optional extras (LED, amplifier switch, latency wire) |
| [TAS5805M amplifier](docs/tas5805m-amplifier.md) | use a TAS5805M amplifier on a speaker: wiring, `menuconfig`, the speaker's **Amplifier** card, choosing its level, BTL or PBTL, its faults and what they mean |
| [Installation](docs/install.md) | install ESP-IDF, build and flash the Streamer and the speakers, choose a P4 board, 16 MB flash, and update them later |

**2. Set it up and use it**

| Guide | Read it when you want to… |
|---|---|
| [Settings](docs/web-pages.md) | know what every card and button on the Streamer's and the speakers' pages does: roles, levels, delays, EQ, bi-amp, latency, the Amplifier card, web radio |
| [Room calibration and Room EQ](docs/calibration.md) | measure the speakers from your seat with a microphone: distance, delay and level in one click at one level for all speakers, a frequency-response correction (Room EQ) for each speaker at its own level, or REW on a Mac |
| [USB player](docs/usb-player.md) | play music from a USB drive on the Streamer (experimental) |

**3. When something is wrong, or to know more**

| Guide | Read it when you want to… |
|---|---|
| [Limitations and troubleshooting](docs/troubleshooting.md) | find out why a speaker is silent, early, late or not found, and what a log line means |
| [Technical details](docs/technical.md) | understand the formats, channels, signal path, synchronisation and the code |

## Gallery

**All pictures** with a short description, AirPlay with its artwork
included: [GALLERY.md](GALLERY.md).

<table>
  <tr>
    <td align="center" width="50%">
      <a href="images/airplay-surround-dark.png"><img src="images/airplay-surround-dark.png" alt="ESP32 AirPlay 2 Surround 7.1" width="100%"></a>
      <br><sub><b>7.1 around the listener:</b> one Streamer, one ESP32-S3 board in every speaker</sub>
    </td>
    <td align="center" width="50%">
      <a href="images/airplay-surround-light.png"><img src="images/airplay-surround-light.png" alt="Surround setup around a TV" width="100%"></a>
      <br><sub>One board in every speaker, all fed wirelessly through the Streamer</sub>
    </td>
  </tr>
  <tr>
    <td align="center" colspan="2">
      <a href="images/speakers-page.png"><img src="images/speakers-page.png" alt="Streamer speakers page in the Warm theme: an album from the USB stick playing with its cover, and the room map with the front pair lit" width="100%"></a>
      <br><sub><b>Streamer speakers page:</b> what plays now, here an album from the USB stick bit for bit on the front pair, and the room map with the positions that play</sub>
    </td>
  </tr>
</table>

## Apple Home (HomeKit)

Add the Streamer as a speaker in **Apple Home** to see artwork for the current
music or video and control playback and volume. The surround system appears
as **one accessory**, with every speaker keeping its assigned channel.

HomeKit support, setup code, manufacturer and artwork advertising can be
configured under **AirPlay Receiver** in `idf.py menuconfig`.

<table>
  <tr>
    <td align="center" width="50%">
      <a href="images/homekit-streamer.jpg"><img src="images/homekit-streamer.jpg" alt="ESP32 Streamer in Apple Home with film artwork, playback and volume controls" width="300"></a>
      <br><sub>The Streamer in Apple Home</sub>
    </td>
    <td align="center" width="50%">
      <a href="images/homekit-player.jpg"><img src="images/homekit-player.jpg" alt="Apple Home speaker view showing artwork and playback controls" width="300"></a>
      <br><sub>Artwork and playback controls</sub>
    </td>
  </tr>
</table>

## How it works

The Apple TV sends surround sound over AirPlay 2 only to a receiver that says
it accepts it. The Streamer says so, receives the whole multichannel stream
and shares it with the speakers:

1. **The Streamer is the only AirPlay receiver.** It announces 5.1 and
   8-channel AAC, so the Apple TV sends it the full multichannel stream (its
   own 5.1.2 render of Dolby Atmos and 7.1). mDNS, HAP pairing,
   RTSP and the Apple TV's PTP clock all run there.
2. **It forwards, it does not decode.** Every instruction from the Apple TV
   (format, key, start, flush, pause, volume, timing) is passed to the
   speakers over a small control protocol, and every encrypted audio packet
   is copied byte for byte to each speaker. The Streamer reads the stream into
   a 4 MiB buffer (8 MiB on the ESP32-P4) and sends each speaker from it, so
   at a track change the
   old track is dropped from the buffer at once instead of being sent only
   to be thrown away.
3. **Every speaker decodes only its own channel.** One ESP32-S3 cannot decode
   all eight channels in real time, and it does not need to. A speaker is
   not an AirPlay receiver: it finds the Streamer by mDNS, decrypts the stream
   with the key the Streamer passed on and plays its channel
   on **both outputs** of its DAC or amplifier (L = R), so you can drive one
   speaker or a subwoofer amplifier, or, in **bi-amp** mode, the woofer on one
   output and the tweeter on the other through its crossover.
4. **One two-way Apple clock for all.** The Streamer measures both directions
   of the PTP path with Sync / Follow_Up and Delay_Req / Delay_Resp, then
   publishes one smooth clock line. Every board on the same access point
   shares its beacon timer (TSF). Eight times a second the Streamer tells the
   speakers "the Apple TV's time P is TSF T". Each speaker converts T to its
   own clock and plays every sample at the moment the Apple TV scheduled it.
   (On the ESP32-P4 the Wi-Fi radio is the board's ESP32-C6: a firmware of
   this project on the C6, installed by the Streamer itself, marks the TSF
   with a pulse on a wire that the P4 timestamps in hardware.)

You choose each speaker's role (Front Left, Centre, Subwoofer, …) on the
Streamer's page, even while music is playing. Start with two or three
speakers and add the rest later.

```
                       ┌─────────────────────────────┐
   Apple TV ──AirPlay──►  Streamer (ESP32-S3 or -P4)  │
   (PTP clock)         │  pairing · RTSP · PTP        │
                       │  no decoder, no audio output │
                       └─────┬──────────────┬─────────┘
              control + time │              │ the same audio packets,
              (TCP, port 7100)              │ unchanged, to every speaker
         ┌──────────┬────────┴─┬────────────┴┬────────────┐
         ▼          ▼          ▼             ▼            ▼
       ESP32      ESP32      ESP32         ESP32        ESP32    (… up to 8)
      Front L    Front R    Centre       Subwoofer    Top L/R
         │          │          │             │            │
        amp        amp        amp           amp          amp
         │          │          │             │            │
      speaker    speaker    speaker      subwoofer     speaker
```

### Sync, as measured

| What | Measured |
|---|---|
| TSF reading jitter per board | ~4.5 µs rms, averaged by a 64-point line fit |
| Clock difference speaker ↔ speaker | a few µs (from the fits) |
| Playout error of each speaker | within ±0.4 ms, corrected slowly by the I2S servo |
| Speaker ↔ speaker in practice | 0.1–0.3 ms, about 3–10 cm of sound travel |
| Transport delay of the time messages | 3–60 ms, does not matter by design |

The time messages carry a TSF timestamp rather than "now", so their travel
time over Wi-Fi is not added to the speaker's clock offset. TSF reading and
fit errors still matter. Speaker playout logs measure following the Streamer
line; they do not measure the acoustic offset to a HomePod.

In a captured **v4.5.33** cold start the Apple clock became ready **80 ms**
after the master was identified, before audio stream SETUP. The speaker
reported its first audio **172 ms after the anchor**, and **223 ms** on a
later start. These are observed starts, not guaranteed latency on every
network.

### What each speaker plays

| Source | Front L / R | Centre | Subwoofer | Surround / Top | Mono mix |
|---|---|---|---|---|---|
| **5.1.2** (Dolby Atmos and 7.1, as the Apple TV sends them) | own channel | own channel | LFE channel | Surround: the surrounds (7.1's rears); Top: the heights (7.1's sides) | all except LFE |
| **5.1** (films, series) | own channel | own channel | LFE channel | Surround L/R; Top silent (Atmos heights come from the surrounds) | all except LFE |
| **Stereo** (music, YouTube) | left / right | silent | mix of L and R | silent | mix of L and R |

With stereo the subwoofer plays the bass below its crossover and the front
pair hands that bass over to it; with 5.1 and 5.1.2 every channel plays full
range and the subwoofer plays the LFE channel direct. How and why:
[Subwoofer and bass](#subwoofer-and-bass).

## What you need

### The Streamer

| Part | Notes |
|---|---|
| **One ESP32-S3 board**, the same type as the speakers (N8R8, or N16R8: see the note at the top), with a **UART port** besides its native USB port (DevKitC boards have both) | It has no audio output: no DAC, no amplifier, no wiring. A USB supply is all it needs. It is flashed and logs over its UART port; the native USB port takes the [USB player](docs/usb-player.md#usb-player-experimental)'s drive. |
| *Or:* **a DFRobot FireBeetle 2 ESP32-P4** or **a Waveshare ESP32-P4-NANO** (16 MB flash, 32 MB PSRAM, Wi-Fi through their ESP32-C6) | The Streamer with the most features (see below). Built with `idf.py set-target esp32p4`; the board is picked in menuconfig ([P4 boards](docs/install.md#p4-boards), [how it works](docs/p4-streamer-bringup.md)). The speakers stay ESP32-S3. |
| **A place with a good signal** | It receives the stream from the Apple TV and sends it again to every speaker, so it carries the most Wi-Fi traffic. Near the access point is best. |
| *Optional:* **a USB stick** | Music for the [USB player](docs/usb-player.md#usb-player-experimental): FAT32. On the S3 it goes on the native USB port, which needs 5 V from the board; on the P4 on its high-speed USB port. |
| *Optional:* **INMP441 I2S microphone** | For [room calibration](docs/calibration.md#room-calibration): VDD → 3V3, GND and L/R → GND, SCK → GPIO 5, WS → GPIO 6 (GPIO 52 on the P4), SD → GPIO 4 (changeable in `menuconfig`). The FireBeetle 2 ESP32-P4 has a PDM microphone on the board and the Waveshare ESP32-P4-NANO an ES8311 codec's; each board's own is used by default. |

#### Streamer: ESP32-S3 or ESP32-P4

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
| Flash | 8 MB, or 16 MB ([16 MB flash](docs/install.md#16-mb-flash)) | 16 MB, with 6 MB firmware slots |

Both Streamers are measured: an S3 Streamer's limits above, and on a P4
Streamer a heavy 7.1 WAV from the USB stick plays without a stop.

### Per speaker (one set for every position)

| Part | Notes |
|---|---|
| **ESP32-S3 board with 8 MB flash and 8 MB PSRAM** (N8R8), e.g. ESP32-S3-DevKitC-1 N8R8, or with 16 MB flash (N16R8, see the note at the top) | PSRAM is required: the stream buffer alone takes 6 MB. Boards without PSRAM (or with 2 MB) will not work. Pins: [Speaker pins](docs/hardware.md#speaker-pins). |
| **Audio output**, one of: | |
| &nbsp;&nbsp;• an **I2S amplifier** such as **MAX98357A** | Simplest: digital in, speaker out, about 3 W. Good for small satellites and surrounds ([wiring](docs/hardware.md#option-a--i2s-amplifier-max98357a)). |
| &nbsp;&nbsp;• an **I2S DAC** such as **PCM5102A** + **any analogue amplifier** | Any size: mini (PAM8403, 2 × 3 W), medium or powerful (TPA3110 / TPA3116, TDA7498, a plate amplifier for a subwoofer…), **one- or two-channel** ([wiring](docs/hardware.md#option-b--dac--any-amplifier)). |
| &nbsp;&nbsp;• a **TAS5805M** amplifier board (I2S + I2C) | A digital class-D amplifier, 4.5–26.4 V: up to 2 × 23 W (BTL: woofer + tweeter, or stereo) or 1 × 45 W (PBTL: subwoofer; 4 Ω, 21 V). Set up and watched by the speaker over I2C ([TAS5805M amplifier](docs/tas5805m-amplifier.md)). |
| **Speaker(s)**, 4–8 Ω | One full-range driver, or a woofer + tweeter pair (see [Option B](docs/hardware.md#option-b--dac--any-amplifier)). |
| **Power supply** | 5 V USB (≥ 1 A) for the ESP32-S3; a separate supply for a larger amplifier (e.g. 12 V ≥ 2 A, as your amplifier requires). |
| **Enclosure** | 3D-printed, wooden or an existing speaker box. |
| Jumper wires or a small PCB | 5 wires for the I2S connection. |

### Number of boards

| System | Boards | Positions |
|---|---|---|
| 5.1 | 1 Streamer + 6 speakers | Front L, Front R, Centre, Subwoofer, Surround L, Surround R |
| 5.1.2 (Dolby Atmos) | 1 Streamer + 8 speakers | the 5.1 positions + Top L, Top R |
| Start small | 1 Streamer + 2–3 speakers | e.g. Front L + Front R (+ Centre) |

A channel without a speaker is simply not played. The **centre carries most
of the dialogue**, so build it early.

### Sender and network

- An **Apple TV** for 5.1 / 5.1.2 (surround is sent only by the Apple TV; an
  iPhone, iPad or Mac sends stereo, which the speakers play as well).
- A **2.4 GHz Wi-Fi** network with good coverage at every speaker (the
  ESP32-S3 and the P4 board's ESP32-C6 have no 5 GHz radio).
- **All boards on the same access point.** The shared clock is that access
  point's beacon timer: each access point, and each node of a mesh system,
  has its own. A speaker on another access point logs a warning and stays
  silent.

## Quick start

The whole way from download to flashed boards;
[Installation](docs/install.md) explains each part. The firmwares build with
**ESP-IDF v6.1.x** on Linux, macOS and Windows. Everything they need is in
this repository, the AirPlay core included (`components/ap2_core`,
`components/apple_clock`); the ESP-IDF component manager fetches only
Espressif's components (mDNS, libsodium, the audio codecs and so on).

Steps 1–3 are done once per computer, step 4 in every new terminal, steps
5–8 once per board. Windows differs only in steps 1, 2 and 4 (see there).

### Step 1. Download ESP-IDF v6.1 (once)

ESP-IDF is Espressif's toolkit for building ESP32 firmware. This downloads
version 6.1 into the folder `~/esp-idf-v6.1`:

```bash
git clone -b v6.1 --recursive https://github.com/espressif/esp-idf.git ~/esp-idf-v6.1
```

On Windows, skip steps 1 and 2: Espressif's
[installer for Windows](https://docs.espressif.com/projects/esp-idf/en/latest/esp32s3/get-started/windows-setup.html),
version v6.1, does both.

### Step 2. Install ESP-IDF's tools (once)

The folder from step 1 brings its own installer, `install.sh`. It downloads
the compilers and the Python packages that ESP-IDF needs, which takes a few
minutes. The words after it name the chips to install the compilers for:
this project uses only the ESP32-S3 (the speakers, an S3 Streamer) and the
ESP32-P4 (a P4 Streamer), so nothing else is downloaded.

```bash
~/esp-idf-v6.1/install.sh esp32s3,esp32p4
```

### Step 3. Download this project (once)

This downloads the project into the folder `~/esp32-airplay2-surround`:

```bash
git clone https://github.com/Kristian8606/esp32-airplay2-surround.git ~/esp32-airplay2-surround
```

### Step 4. Prepare the terminal (in every new terminal)

A new terminal does not know `idf.py` yet. These two lines load ESP-IDF
into this terminal and go into the project folder:

```bash
. ~/esp-idf-v6.1/export.sh
cd ~/esp32-airplay2-surround
```

On Windows, open the **ESP-IDF terminal** the installer added to the Start
menu, then `cd` into the project folder. If a command later says
`idf.py: command not found`, this step was skipped in that terminal.

### Step 5. Choose the Streamer's chip (once)

The project folder builds the Streamer. Pick the line for your board:

- **ESP32-S3 Streamer:** nothing to do; the S3 is the default. With a 16 MB
  board (N16R8), set the flash size and the partition table in
  `idf.py menuconfig` first ([16 MB flash](docs/install.md#16-mb-flash)).
- **ESP32-P4 Streamer, DFRobot FireBeetle 2:**

  ```bash
  idf.py set-target esp32p4
  ```

- **ESP32-P4 Streamer, Waveshare ESP32-P4-NANO:** the same `set-target`, then
  pick the board in `idf.py menuconfig`: **Streamer board (ESP32-P4)** →
  **Board:** Waveshare ESP32-P4-NANO, and **Chip revision** (the one on your
  board). Save with `S`, leave with `Q`.

  ```bash
  idf.py set-target esp32p4
  idf.py menuconfig
  ```

Everything else a P4 board needs (console, chip revision, bootloader log)
the build sets by itself ([P4 boards](docs/install.md#p4-boards)). Other
`menuconfig` settings are optional: the defaults work.

### Step 6. Connect the Streamer and find its port (once per board)

Connect the Streamer with a USB cable to this port:

| ESP32-S3 Streamer | FireBeetle 2 ESP32-P4 | Waveshare ESP32-P4-NANO |
|---|---|---|
| the **UART** port | the **USB-C** port | the **Type-C** port (a UART) |

Its name, which the next step calls `PORT`, is `/dev/cu.usbserial-…` or
`/dev/cu.usbmodem…` on a Mac (list them with `ls /dev/cu.*`),
`/dev/ttyUSB0` or `/dev/ttyACM0` on Linux and `COMx` on Windows.

### Step 7. Build and flash the Streamer

```bash
idf.py -p PORT build flash monitor
```

`build` compiles the firmware (the first time takes a few minutes; the file
is `build/airplay-streamer_<version>.bin`), `flash` writes it to the board,
`monitor` shows the board's log. Leave the log with `Ctrl+]`.

A P4 Streamer whose C6 does not run this project's firmware yet installs it
by itself on the first start and restarts once.

### Step 8. Build and flash every speaker

The speakers are always ESP32-S3. Their firmware is the project in the
`speaker` folder, with its own settings; no `set-target` is needed. Connect
a speaker by its **USB** port, then:

```bash
cd speaker
idf.py -p PORT build flash monitor
```

For the next speaker, connect it and run only the `idf.py` line again. A
speaker with a TAS5805M amplifier needs its option in `menuconfig` first
([TAS5805M amplifier](docs/tas5805m-amplifier.md#build-the-firmware)).
`cd ..` goes back to the Streamer.

Then [First start](#first-start): Wi-Fi, names, roles. Later versions go
over Wi-Fi ([Updates](docs/install.md#6-updates)); the speakers update from the Streamer.

> [!NOTE]
> `set-target` starts the settings again from the defaults. To go back from
> a P4 to an S3 build in the same folder, run `idf.py set-target esp32s3`.

> [!NOTE]
> **Windows:** make a new clone if yours was made with
> `core.autocrlf=true` before this version. The repository's
> `.gitattributes` now checks every text file out with LF line endings, but
> an old clone keeps its CRLF files.
>
> **Windows, ESP32-P4:** the P4's Wi-Fi component (`esp_hosted`) has files
> deeper than Windows' 260-character path limit, and the component manager
> then stops with `FileNotFoundError` while it unpacks it. Turn on long
> paths once (PowerShell as administrator, then a new terminal):
>
> ```powershell
> New-ItemProperty -Path "HKLM:\SYSTEM\CurrentControlSet\Control\FileSystem" -Name LongPathsEnabled -Value 1 -PropertyType DWORD -Force
> ```
>
> or keep the paths short: clone to a short folder such as `C:\esp\surround`
> and set `$env:IDF_COMPONENT_CACHE_PATH = "C:\esp\cache"` before the build.

## First start

1. **Connect every board to Wi-Fi.** A new board opens the access point
   **`ESP32-AirPlay-Setup`**. Join it with a phone or laptop; the setup page
   opens by itself (or go to `http://192.168.4.1/`). Choose your network,
   enter the password, **Connect to WiFi**.
2. **Name the boards.** Find each IP address in your router (or the serial
   log), open `http://<board-ip>/` (on the Streamer **⚙ Settings**, or
   `http://<streamer-ip>/settings`) and set its name (**AirPlay Device Name**
   on the Streamer, **Speaker Name** on a speaker). The
   Streamer's name is what the Apple TV shows; clear speaker names
   (*Front Left*, *Centre*, …) make the speakers page easy to read.
3. **Speakers connect by themselves.** A speaker finds the Streamer on the
   network and shows up on the Streamer's speakers page; there is nothing to
   switch on.
4. **Give every speaker its role.** Open the Streamer's page
   `http://<streamer-ip>/` (the speakers page), pick a role, level and delay
   for each speaker, **Save**.
5. **Choose the Streamer on the Apple TV.** Open Control Center, select the
   **AirPlay / audio output** icon and tick **only the Streamer**. The speakers
   are not listed there; they follow the Streamer.
6. **Play** something in surround (a film, or an Apple Music Dolby Atmos
   track). The speakers page shows what every speaker plays right now, e.g.
   *AAC · 48 kHz · 24-bit · 5.1.2 · plays: Front Left*. That format is what the
   Apple TV really sends: if it shows *Stereo*, the track or app offered only
   stereo.

> [!TIP]
> **Open the Streamer by name.** It answers on mDNS to `http://<name>.local/`,
> so you need no IP, and the address stays when the router gives it another
> IP. **⚙ Settings → System → Address by name** shows it as a link.
> - The name is the Streamer's AirPlay name: Latin letters and digits stay,
>   every run of anything else becomes one `-`, and case does not matter
>   (*ESP32 Streamer-5B4E* → `http://ESP32-Streamer-5B4E.local/`). A name
>   with no Latin letter or digit falls back to `esp32-airplay-xxxxxx`.
> - A new name takes effect after a restart.
> - Works on a Mac, iPhone, iPad, Windows 10/11 and Linux (with Avahi); some
>   Android phones only find the IP.
> - Speakers have no such name (they only look for the Streamer): open them
>   by IP.

> [!TIP]
> A speaker that joins or restarts during a film stays silent until the next
> **skip or seek** (the Apple TV then restarts the stream at a point every
> speaker can start from). During screen mirroring it joins at once.

### Speaker positions

| Position | Where to put it | Notes |
|---|---|---|
| Front Left / Right (L / R) | ~30° left / right of the screen | main pair; music and effects |
| Centre (C) | above or below the screen | most of the dialogue |
| Subwoofer (LFE) | anywhere low, often near a corner | the low-frequency effects channel; with stereo, the L+R mix |
| Surround Left / Right (Ls / Rs) | beside or a little behind the listener, ~100–120° | the surrounds of 5.1 and Atmos, and 7.1's rear channels |
| Top Left / Right (Ltm / Rtm) | on the ceiling, above or a little in front of the listener, or high on the side walls | the Atmos heights and 7.1's side channels (the Apple TV sends both as 5.1.2); silent with 5.1. Without ceiling speakers, place them beside the listener, ~90° |
| Mono mix | anywhere | every channel except LFE in one speaker; uses the most CPU |

> [!IMPORTANT]
> With 5.1 / 5.1.2 the **Subwoofer** plays only the LFE channel (the extra bass
> effects of films), **not** the bass of the other speakers. There is no bass
> management, so the front speakers should reproduce reasonable bass on their
> own. With music the LFE channel is often silent; with films it is busy.
> With stereo the subwoofer does take the fronts' deepest bass
> ([Subwoofer and bass](#subwoofer-and-bass)).

### Subwoofer and bass

The subwoofer has four bass settings of its own: **Bass** at the bottom of
its tile on the speakers page opens them in a window, with a short note
under each, and its **Save** applies them at once. The **Bass** row of the
tiles shows what is in use. The Streamer passes them on to the other
speakers where needed, so nothing has to be set on the fronts.

#### Crossover (stereo)

With a stereo source (AirPlay music, the radio, the USB player) the
subwoofer plays the mix of left and right, **(L+R)/2**, below this
frequency: **80, 100, 120** (the default) or **150 Hz**, or **Off** when the
subwoofer's own amplifier has a low-pass. The filter is a Linkwitz-Riley of
24 dB/octave (LR4), the same kind an AV receiver uses.

Pick about **1.5 times the lowest frequency your fronts play well**: 80 Hz
(the THX choice) for fronts that reach down to about 50 Hz, 100–120 Hz for
small bookshelf speakers, 150 Hz only for very small ones, since above about
100 Hz you start to hear where the subwoofer is. Do not also add a low-pass
on the subwoofer's own EQ page, or the bass is cut twice.

#### Front speakers (stereo)

What the front pair (and a **Mono mix** speaker) does with the bass below
the crossover.

**High-pass at crossover** (the default) gives them the matching LR4
high-pass at the same frequency, as an AV receiver does for speakers set to
"small". Below the crossover the bass now comes from the subwoofer alone.
At the crossover both filters are −6 dB, and because they are the same kind
they add up **flat and in phase**: the sum is 0 dB at every frequency. A
bonus: the fronts' woofers no longer move for the deepest bass, so they
play cleaner and can go louder.

**Full range** keeps all the fronts' bass and the subwoofer adds to it. This
is for large fronts where the subwoofer should only help, but the two
overlap: below the crossover the bass is doubled (up to +6 dB, boomy), and
near the crossover the subwoofer's filter has turned its phase so far that
the two partly cancel (a hole of about −7 dB).

The fronts go back to **full range by themselves**, with a 20 ms crossfade
and no click, when there is nothing to hand the bass to: while no subwoofer is connected (or it has been silent for
about 4 s, for example switched off), while its crossover is **Off**, and
while a 5.1 / 5.1.2 source plays. The **Bass** row of every front tile says
what it does now and why (*High-pass 80 Hz*, *Full range · no subwoofer*,
*Full range (5.1/5.1.2)*).

With the high-pass the deepest bass comes from one speaker instead of three.
If the bass now seems weaker, turn up the subwoofer's amplifier, or turn the
fronts' **Level** down a little.

#### 5.1 and 5.1.2: the LFE plays direct

With a film every speaker plays its own channel full range, and the
subwoofer plays the **LFE** channel (low-frequency effects: explosions,
rumble) **without the crossover**. The film's mix already limits the LFE to
120 Hz, so a crossover would add nothing but delay, and at 80 Hz it would cut
the top of the effects away. The subwoofer's tile shows *LFE direct, no
crossover* while it plays.

**LFE gain (5.1/5.1.2)**: 5.1 and 5.1.2 mix their LFE channel 10 dB lower than
the other channels, and a receiver adds those 10 dB back. **+10 dB** is the
standard; 0 or +5 dB for less rumble. Stereo is never boosted, and a limiter
keeps boosted peaks from clipping.

#### Polarity

**0°** or **180°**. The subwoofer often stands farther from you than the
fronts, or its amplifier adds a few milliseconds of its own. Then, around
the crossover, its bass arrives up to half a wave late and cancels the
fronts' instead of adding to them: the bass around the crossover sounds thin.
**180°** turns that cancelling into adding.

To choose, sit in your usual place with music that has a steady bass line,
switch between 0° and 180° (Save after each), and keep the one where the
bass around the crossover sounds fuller. Polarity applies to everything the
subwoofer plays, films too.

With the microphone, Calibration & Room EQ finds both for you: **Step 3,
Subwoofer and front speakers** measures the fronts and the subwoofer and proposes the
subwoofer's delay and polarity that make them add up in phase around the
crossover. It proposes a change only when it is sure; otherwise it says
the seat is unclear and changes nothing. When the subwoofer is late even
at 0 ms, the other speakers get more delay instead. **Measure together**
then plays a sweep to the fronts and the subwoofer at once, as music, to
check that the result holds in playback. It also measures the
subwoofer's level against the fronts together and sets it, or says how
far to turn its amplifier up. Calibrate keeps that timing afterwards, and
it holds for films too
([Subwoofer and front speakers](docs/calibration.md#subwoofer-and-front-speakers)).
Switching the polarity in the **Bass** window by hand ends that alignment,
as a new crossover does; align again in Room EQ afterwards.

**Room EQ** measures each front with its high-pass, and its target rolls off
with it, so it never boosts the bass the subwoofer now plays; the subwoofer
is measured through its crossover the same way
([Room calibration](docs/calibration.md)).

### Wi-Fi signal

Every speaker tile on the speakers page shows the access point's signal as
that speaker hears it: bars beside its state and a **Wi-Fi** row with the
value in dBm (closer to 0 is stronger). It is refreshed every few seconds.

| Signal | Shown as | What it means |
|---|---|---|
| −55 dBm and stronger | **strong**, 4 green bars | plenty of room |
| −55 to −65 dBm | **good**, 3 green bars | fine for every stream |
| −65 to −72 dBm | **fair**, 2 yellow bars | plays, but short pauses are more likely; move it a little closer if you can |
| below −72 dBm | **weak**, 1 red bar | gaps are likely; move the speaker or the access point |

The speakers play from a buffer (the USB player keeps about 20 s ahead), so
a short pause on Wi-Fi is usually not heard. If the
Streamer's log shows *its connection took no audio for … ms* again and again
for one speaker while its signal is good, the Wi-Fi channel is likely
crowded by nearby networks: setting the access point's channel to **Auto**,
or to a free one of 1, 6 or 11, usually helps.

## Licenses and credits

- **Where it started.** This project began as a fork of
  [airplay-esp32](https://github.com/rbouteiller/airplay-esp32) by Rémi
  Bouteiller, a stereo AirPlay 2 receiver for the ESP32. The code has since
  been rewritten in full, but his project was the starting point and the
  inspiration for this one. Thank you, Rémi! The early versions in this
  repository's history carry his license (the Non-Commercial License of
  that time) and are under it.
- **This repository** is under the **Apache License 2.0**, Copyright 2026
  Kristian Dimitrov: [`LICENSE`](LICENSE), [`NOTICE`](NOTICE). The project
  has been rewritten in full; the components in `components/` carry their
  own copy of the license and a `NOTICE`. The exceptions are below.
- **AirPlay 2 protocol core** (`components/ap2_core`,
  `components/apple_clock`, Apache License 2.0) is part of this repository;
  the Streamer and the speakers share the one copy. Its **FairPlay setup
  replies** (`components/ap2_core/src/fairplay/fairplay_tables.c`) are fixed
  interop data from reverse engineering, not under the Apache License; see
  [`components/ap2_core/NOTICE`](components/ap2_core/NOTICE).
- **Fraunhofer FDK AAC** (`speaker/components/fdk_aac/fdk-aac`) is under the
  Fraunhofer FDK license, [`NOTICE`](speaker/components/fdk_aac/fdk-aac/NOTICE). The
  copy here is a **Third-Party Modified Version of the Fraunhofer FDK AAC
  Codec Library for Android**; the changes and their dates are listed in
  [`MODIFICATIONS.md`](speaker/components/fdk_aac/MODIFICATIONS.md). The license
  allows redistribution in source and binary form without copyright fees but
  **grants no patent rights**: AAC patent licenses are available through Via
  Licensing or the patent owners.
- Other components (ESP-IDF, `esp_audio_codec`, libsodium, mDNS, cJSON,
  led_strip, `usb` / `usb_host_msc` for the USB player's drive, and
  `esp_hosted` for the ESP32-P4's Wi-Fi through its C6) come through the
  ESP-IDF component manager under their own licenses.

Sister project by the same author:
[airplay-esp32](https://github.com/Kristian8606/airplay-esp32), a stereo
AirPlay 2 speaker for the ESP32-S3 that is its own AirPlay receiver, without
a Streamer. AAC decoding through
[fdk-aac](https://github.com/mstorsjo/fdk-aac).

AirPlay, Apple TV and HomePod are trademarks of Apple Inc. This project is not
affiliated with or endorsed by Apple.

<p align="center">
  <br>
  If this project helped you build your surround system, please consider
  supporting it. 🙏
  <br><br>
  <a href="https://www.paypal.com/donate/?business=VGY3ZM78NAL78&no_recurring=0&currency_code=EUR"><img src="https://img.shields.io/badge/Donate-PayPal-ff5e5b?style=for-the-badge&logo=paypal&logoColor=white" alt="Donate with PayPal"></a>
</p>
