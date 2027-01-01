<h1 align="center">ESP32 AirPlay 2 Surround</h1>

<p align="center">
  <b>Wireless surround sound that you build yourself.</b><br>
  One small Streamer plays your music and films on up to eight speakers over Wi-Fi.<br>
  No AV receiver, and no speaker cables across the room.
</p>

<p align="center">
  <a href="images/stream.png"><img src="images/stream.png" alt="Wireless surround 7.1 / 5.1 / 2.1 from an ESP32 streamer: USB, radio and AirPlay to wireless speakers" width="100%"></a>
  <br><sub><i>An illustration. A display and an enclosure for the Streamer are planned.</i></sub>
</p>

<p align="center">
  <a href="#how-it-works">How it works</a> · <a href="#speaker-layouts">Layouts</a> · <a href="#what-it-does">Features</a> · <a href="#what-you-need">Parts</a> · <a href="#wiring">Wiring</a> · <a href="#quick-start">Quick start</a> · <a href="#first-playback">First playback</a> · <a href="#guides">Guides</a>
</p>

## What is this?

Open firmware for small **ESP32** boards that turns ordinary speakers into
one wireless system. Each speaker gets a board and an amplifier. One more
board, the **Streamer**, connects them. Your iPhone or Apple TV sees the
whole system as a single AirPlay speaker.

- **What it plays:** AirPlay 2 from iPhone, iPad, Mac and Apple TV, web radio,
  music from a USB drive or a NAS, and sound from a computer.
- **Speaker layouts:** stereo, 2.1, 5.1, or 5.1.2 with two height speakers for
  Dolby Atmos films from Apple TV.
- **To start:** two or three ESP32 boards for stereo. Add more speakers later.
- **Control:** from AirPlay, Apple Home or any browser. Setup, EQ, room
  calibration and updates are on web pages too, with no app to install.

<p align="center">
  <a href="https://www.paypal.com/donate/?business=VGY3ZM78NAL78&no_recurring=0&currency_code=EUR"><img src="https://img.shields.io/badge/Donate-PayPal-ff5e5b?style=for-the-badge&logo=paypal&logoColor=white" alt="Donate with PayPal"></a>
  <br><sub>Built and tested in my free time. A small donation helps buy test hardware. Thank you! ❤️</sub>
</p>

## How it works

Your Apple device sends the sound to the Streamer, and the Streamer passes it
over Wi-Fi to every speaker. However many speakers you connect, you see just
one in AirPlay.

![A living room with a full 5.1.2 system. Apple TV sends sound over AirPlay 2 to the Streamer. The Streamer sends it over Wi-Fi to eight speakers: Front Left, Front Right, Centre, Subwoofer, Surround Left, Surround Right and two Top speakers in the ceiling. An ESP32 board and an amplifier drive each speaker.](images/airplay-surround.svg)

1. **Play.** Choose the Streamer in AirPlay on your Apple TV, iPhone, iPad
   or Mac. You can also start web radio, a USB drive or a NAS from the
   Streamer's web page, without an Apple device.
2. **The Streamer sends the sound to every speaker board** over Wi-Fi,
   together with the exact time to play it. It has no speaker output of
   its own.
3. **Each speaker board plays its own channel** through its amplifier. The
   boards find the Streamer by themselves, and you choose once in a browser
   which one is **Front Left**, **Centre** and so on. They use the same Wi-Fi
   access point as a shared clock to stay in sync.

The picture shows the full 5.1.2 system. You can begin with stereo and add
the rest later. Each speaker needs power and a connection to its amplifier.
With a two-channel amplifier one board can also play
[two speakers](#two-speakers-on-one-board), such as the whole front pair.

[Signal path and timing](docs/technical.md) · [Where to place the speakers](docs/setup.md#speaker-positions)

## Speaker layouts

Each box is **one ESP32 board**. The Streamer is always one of them.

| Layout | What each board is for | Boards | Boards with<br>bi‑amp |
|---|---|---:|---:|
| Stereo | `Streamer` + `Front Left and Right` | **2** | **3** |
| 2.1 | `Streamer` + `Front Left and Right` + `Subwoofer` | **3** | **4** |
| 5.1 | `Streamer` + `Front Left and Right` + `Centre` + `Subwoofer` + `Surround Left and Right` | **5** | **7** |
| 5.1.2 | `Streamer` + `Front Left and Right` + `Centre` + `Subwoofer` + `Surround and Top Left` + `Surround and Top Right` | **6** | **9** |

- **Two speakers on one board** need a two-channel amplifier, one output for
  each speaker. [More](#two-speakers-on-one-board)
- **Bi-amp** means that one board drives a single speaker: the woofer on one
  output and the tweeter on the other. Every speaker then has its own board,
  so you need more of them. If only the front pair is bi-amp, add just one
  board to the first number.
- **A one-channel amplifier** such as the MAX98357A also plays one speaker per
  board. Count the boards as with bi-amp.

**5.1.2 or 7.1?** Apple TV renders compatible Dolby Atmos content before
sending it. AirPlay calls the eight-channel AAC format **7.1**. The system
plays it as **5.1.2**, with two height speakers. A **7.1 file** from USB
or NAS uses Surround for the rear pair and Top for the side pair.
[Channel mapping](docs/technical.md#channels) · [Speaker placement](docs/setup.md#speaker-positions)

### Two speakers on one board

One ESP32-S3 with a two-channel amplifier plays two speakers, each with its
own channel.

<a href="images/front-pair-tile.png"><img src="images/front-pair-tile.png" width="330" align="right" alt="Tile of a board that plays Front Left and Front Right from AirPlay: Outputs shows Two speakers, and each output has its own level and delay"></a>

These pairs can share a board:

- **Front Left + Front Right**, a whole stereo pair
- **Surround Left + Surround Right**
- **Surround Left + Top Left**
- **Surround Right + Top Right**

Choose the pair under **Role** on the board's tile and press **Save**. Each
speaker keeps its own level, delay, EQ and calibration. If left and right are
the wrong way round, press **Swap outputs** and **Save**. There is no need to
move the wires.

The front pair plays from every source: AirPlay, radio, USB, NAS and computer
audio. The other pairs play with 5.1 and 5.1.2 sound. In the picture one
board plays the front pair, with Front Right on the amplifier's left output.

[Parts and wiring](docs/hardware.md#two-speakers-on-one-board) · [Setup](docs/setup.md#two-speakers-on-one-board)

<br clear="right">

> [!WARNING]
> Both speakers need **their own crossover** inside, as ordinary passive
> speakers have. In a pair every output carries the full range, and that
> burns a tweeter connected directly to the amplifier.

## What it does

- **Music and films** — AirPlay 2 stereo from iPhone, iPad and Mac (including
  lossless ALAC), Apple TV surround, and [web radio, USB, NAS and computer audio](#other-audio-sources).
- **Control** — a [live room map](#web-interface), playback and volume,
  and [Apple Home](docs/setup.md#apple-home-homekit)
  with artwork and controls for the whole system.
- **Flexible outputs** — a board drives one speaker, [two speakers](#two-speakers-on-one-board),
  or the woofer and tweeter of one speaker through an active crossover
  (bi-amp).
- **Sound** — individual levels, delays, bass settings, loudness, two
  24-band equalisers per board and [calibration and Room EQ](#tuning-the-sound).
- **Tweeter protection** — a new board stays silent until you say what is
  connected. A bi-amp speaker keeps its crossover even if its EQ settings are lost.
- **Maintenance** — [update the Streamer and all speaker boards over Wi-Fi](docs/install.md#6-updates),
  check signal strength, inspect live logs and run a network speed test.

## What you need

Every system has one Streamer and at least one speaker board with an
amplifier. The picture shows a first stereo build with three boards.

![Stereo example. An Apple device sends AirPlay 2 to one Streamer. Wi-Fi carries audio and timing to a separate ESP32-S3 and amplifier for each front speaker.](images/airplay-stereo.svg)

**For a first stereo build**, get three ESP32-S3 boards, two MAX98357A
amplifier modules, two small full-range speakers, power supplies, jumper
wires and a USB data cable. Use one board as the Streamer and build the
same speaker circuit twice.

**For stereo from one speaker board**, get two ESP32-S3 boards and a
two-channel amplifier: a TAS5805M, or a PCM5102A DAC with any stereo
amplifier. Connect two ordinary speakers with their own crossover.

| Part | How to choose |
|---|---|
| Streamer | An ESP32-S3 DevKitC with separate UART and native USB ports, or a DFRobot FireBeetle 2 ESP32-P4 or Waveshare ESP32-P4-NANO. The P4 boards offer faster USB, an onboard microphone and AirPlay artwork in the browser. |
| Speaker boards | Always ESP32-S3, even with a P4 Streamer. For **all S3 boards** choose **N16R8** (16 MB flash, 8 MB PSRAM) when buying new. N8R8 works with less flash space. |
| Wi-Fi | Connect every ESP board to **one 2.4 GHz access point**. On a mesh, use the same node. A shared network name alone is insufficient for timing. |

[Full parts list and S3 vs P4 comparison](docs/hardware.md#what-you-need)

## Wiring

The Streamer only needs USB power for AirPlay. Connect the amplifier or
digital-to-analogue converter (DAC) to the **speaker board**. The pictures
show two simple connections.

**MAX98357A with a single speaker**

![MAX98357A example. GPIO 5 to BCLK, 6 to LRC, 4 to DIN, 5V to VIN and GND to GND.](images/wiring-max98357a.png)

**PCM5102A with an external amplifier**

![PCM5102A connections from an ESP32-S3 speaker board to an analogue amplifier.](images/pcm5102a-connections.svg)

| Use case | Signal path and wiring guide |
|---|---|
| Small speaker | ESP32-S3 → [MAX98357A](docs/hardware.md#option-a--i2s-amplifier-max98357a) → speaker |
| Existing amplifier or powered speaker | ESP32-S3 → [PCM5102A DAC](docs/hardware.md#option-b--dac--any-amplifier) → line input |
| Digital amplifier with software controls | ESP32-S3 → [TAS5805M](docs/tas5805m-amplifier.md#wiring) → speaker(s) |
| Two speakers on one board | ESP32-S3 → PCM5102A and a stereo amplifier, or a TAS5805M → [one speaker per output](docs/hardware.md#two-speakers-on-one-board) |

Use the printed signal names on your modules. The physical pin order varies.

An optional [INMP441 measurement microphone](docs/hardware.md#calibration-microphone)
connects to the **Streamer**. Both listed P4 boards use their own microphone
by default. [Optional speaker hardware](docs/hardware.md#optional-extras-speakers)
includes amplifier standby control, an RGB level indicator and a wired
output latency test.

[All wiring, pins and options](docs/hardware.md) · [TAS5805M amplifier](docs/tas5805m-amplifier.md)

> [!WARNING]
> **A woofer and a tweeter on separate amplifier outputs (bi-amp).**
> [Set the crossover](docs/hardware.md#option-b--dac--any-amplifier) before you
> play any audio. Without it the full range reaches the tweeter and can burn it.

## Quick start

There are **two firmware projects**. The repository root builds the
Streamer. The `speaker/` folder builds the speaker firmware. These steps
are for a first install. For later versions use [Wi-Fi updates](docs/install.md#6-updates).

### 1. Prepare the computer

ESP-IDF is Espressif's toolkit that builds the firmware. On macOS or
Linux, install it once.

```bash
git clone -b v6.1 --recursive https://github.com/espressif/esp-idf.git ~/esp-idf
~/esp-idf/install.sh esp32s3,esp32p4
```

On Windows, use [Espressif's installer](docs/install.md#windows) and work
in its ESP-IDF terminal. [Already have ESP-IDF, or use v6.1.1?](docs/install.md#1-install-esp-idf)

Load ESP-IDF in **every new terminal** (macOS and Linux).

```bash
. ~/esp-idf/export.sh
```

Then download this project once.

```bash
git clone https://github.com/Kristian8606/esp32-airplay2-surround.git
cd esp32-airplay2-surround
```

### 2. Flash the Streamer

Connect the Streamer to your computer and choose its chip.

**ESP32-S3**, connected by its **UART** port:

```bash
idf.py set-target esp32s3
```

For N16R8, follow the [16 MB flash settings](docs/install.md#16-mb-flash)
now to use the full flash.

**ESP32-P4**, connected by its **USB-C programming port**:

```bash
idf.py set-target esp32p4
idf.py menuconfig
```

In the menu choose your [board and chip revision](docs/install.md#p4-boards).

Then, for either Streamer, build and flash.

```bash
idf.py build
idf.py flash monitor
```

A P4 installs its ESP32-C6 firmware automatically on first boot and restarts.
Exit the log with `Ctrl+]`. Disconnect the Streamer until Wi-Fi setup.

### 3. Flash the speaker boards

Connect a speaker board via its **native USB** port. In the same terminal,
switch to the speaker project.

```bash
cd speaker
idf.py set-target esp32s3
```

For a [TAS5805M](docs/tas5805m-amplifier.md#build-the-firmware), enable
its option in `idf.py menuconfig` now. For a [16 MB speaker build](docs/install.md#16-mb-flash)
the partition file is `../partitions_16mb.csv`. Then build and flash.

```bash
idf.py build
idf.py flash monitor
```

Exit with `Ctrl+]`, disconnect the board and repeat only
`idf.py flash monitor` for each identical board. [Port selection](docs/install.md#5-build-and-flash)

## First playback

1. **Set up Wi-Fi one board at a time.** Power up the Streamer first. Join
   `ESP32-AirPlay-Setup` from a phone or laptop and open `http://192.168.4.1/`
   if the page doesn't appear. Choose your home network, enter its password
   and press **Connect to WiFi**. Power up and configure each speaker board in turn.
2. **Open the Streamer** from your home network at `http://<streamer-ip>/`.
   Find the IP address in the router or serial log. The speaker boards
   appear automatically. Give each a descriptive name under **Page**.
3. **Say what is connected.** A new speaker board is silent until you do.
   Follow **Open its EQ page** on its tile, choose **Speakers with their own
   crossover** or **A woofer and a tweeter**, then press **Save and play**.
   A wrong choice can burn a tweeter, so check the wires first.
4. **Assign the front pair.** With two boards choose **Front Left** on one
   tile and **Front Right** on the other. With one board choose **Front Left +
   Front Right**. Press **Save** on each tile.
5. **Try a stereo song first.** Select the Streamer in AirPlay on your
   phone or computer. Start at low volume. You should hear both speakers
   and see **Stereo** with **FL** and **FR** lit on the room map.
6. **Try a film in surround.** Assign the remaining speaker roles. On
   Apple TV, select only the Streamer in **Control Center → AirPlay**.
   Play a film with surround audio and check **Now playing** to see
   which format Apple TV is sending.

The default **All (up to 5.1.2)** already supports both **5.1** and **5.1.2**.

**No height speakers?** Choose **Settings → AirPlay Formats → Up to 5.1**.
Apple TV then mixes the height sounds of Atmos films into the surround
speakers. With the default they would be lost. Stereo still works.

> [!IMPORTANT]
> In surround playback, a missing speaker means a missing channel. With
> only Front Left and Front Right, a 5.1 film can lose most dialogue
> because it belongs to Centre. [What each speaker plays](docs/setup.md#what-each-speaker-plays)

## Web interface

The Streamer has its own web page. There you see what is playing, control the
music, set up each speaker and install updates. Open `http://<streamer-ip>/`
in any browser on your home network.

![Streamer home page with playback controls, four source buttons and all eight positions of a 5.1.2 room lit.](images/streamer-overview.png)

*Example data in the current web interface. Six speaker boards cover eight
positions because each surround shares a board with the Top speaker on its side.*

<a href="images/now-playing-airplay.png"><img src="images/now-playing-airplay.png" alt="Now playing with a song from AirPlay: the cover, title, artist, album, format and playback controls. Front Left and Front Right are lit on the room map" width="100%"></a>

*A song from AirPlay on a stereo system, with its cover, title, artist and
album. The cover needs an ESP32-P4 Streamer.*

- **Now playing** shows the incoming format and playback controls. Select
  a position on the **Room** map to jump to its board.
- **Speaker tiles** show the role, level, delay, Wi-Fi signal and sync.
  **Outputs** says whether the board drives one speaker, two speakers or a
  bi-amp speaker. Use **Bass** on the subwoofer, **EQ** for filters or
  **Page** for the board's own settings.
- **Every page of a speaker** shows at the top which speaker it is, its
  address and what is on its left and right outputs. The browser tab starts
  with the role too, so several open speakers are easy to tell apart.
- **Settings** opens the Streamer's Wi-Fi, name and AirPlay format options.
  The **Firmware** panel on the main page updates both types of board.

[All settings](docs/web-pages.md) · [Gallery](GALLERY.md) · [Apple Home](docs/setup.md#apple-home-homekit)

## Tuning the sound

Every speaker has its own level, delay and equaliser, and the system can
measure your room with a microphone.

<a href="images/front-pair-eq.png"><img src="images/front-pair-eq.png" alt="EQ page of a board with two speakers. The heading names both speakers and their outputs. Front Right on output L (A) has its own level, curve, 24 bands and mute button, and the card for Front Left on R (B) starts below" width="100%"></a>

*The EQ page of a board that plays the front pair. Each speaker has its own
level, 24 filters and mute button. Here both are still flat.*

For a full tune-up, adjust the EQ before measuring levels and delays.

1. **Set up each speaker.** Adjust the preamp, loudness and
   [24 filters per output](docs/web-pages.md#speaker-audio-eq-page-eq).
   In **Bi-amp** mode one board drives a woofer and tweeter through an
   active crossover.
2. **Correct the room response.** With a microphone at the listening seat,
   [Room EQ](docs/calibration.md#room-eq) measures up to four positions per
   speaker, proposes filters and lets you check the result. You can also
   [align bi-amp drivers](docs/calibration.md#bi-amp-drivers) or
   [measure and import filters with Room EQ Wizard (REW)](docs/calibration.md#set-up-with-rew).
3. **Match the speakers.** [Calibrate](docs/calibration.md#room-calibration)
   measures distance and suggests levels and delays. Review them before
   applying. Finish by [aligning the subwoofer](docs/calibration.md#subwoofer-and-front-speakers)
   with the front pair for stereo.

Two speakers on one board are measured, corrected and calibrated separately,
as if each had its own board.

[Calibration, Room EQ and REW](docs/calibration.md) · [EQ page](docs/web-pages.md#speaker-audio-eq-page-eq)

## Other audio sources

The Streamer can play music without an Apple device. The source buttons
are under **Now playing**.

<table>
  <tr>
    <td align="center" width="50%">
      <a href="images/usb-library.png"><img src="images/usb-library.png" alt="The library of a USB drive over the player: folders on the left, the songs of the open folder on the right with Play all and Add to playlist, and the song that is playing highlighted" width="100%"></a>
      <br><sub><b>USB drive:</b> folders on the left, songs on the right</sub>
    </td>
    <td align="center" width="50%">
      <a href="images/web-radio.png"><img src="images/web-radio.png" alt="Now playing with a web radio station: its logo and name, the song, the format, volume, Stations and Stop. The Radio button has a green outline" width="100%"></a>
      <br><sub><b>Web radio:</b> the station, the song and the format</sub>
    </td>
  </tr>
</table>

| Button | What you can do |
|---|---|
| **Radio** | Search by country or station, save favourites or paste a direct MP3 or AAC stream URL. [Web radio](docs/web-pages.md#web-radio) |
| **USB Drive** | Browse a FAT32 drive, queue tracks, create or shuffle playlists and play compatible albums gaplessly. Supports FLAC, WAV, ALAC, AAC and MP3, with covers and tags. [USB player](docs/usb-player.md) |
| **NAS** | Find a DLNA/UPnP server on your local network and browse, queue or play its music. [NAS setup](docs/usb-player.md#music-from-a-nas) |
| **USB Audio** | Use the Streamer as a computer sound card. Switching between drive and sound card restarts the Streamer. Stereo only, 44.1 kHz / 16-bit, about one second of delay. [USB audio](docs/usb-audio-design.md) |

The file player and USB sound card are experimental. USB and NAS support
5.1 and 7.1 in WAV, FLAC and ALAC. High-resolution files up to 192 kHz
are downsampled to 44.1 or 48 kHz. For large multichannel files, prefer
FLAC on an S3 or use a P4 Streamer.

[USB and NAS player](docs/usb-player.md) · [Web radio](docs/web-pages.md#web-radio) · [USB audio](docs/usb-audio-design.md)

> [!WARNING]
> **Power for USB Audio.** Power the Streamer from the computer's USB cable
> only. If it has its own supply (a charger or the 5V pin), connect the
> computer through a USB power blocker. The Waveshare ESP32-P4-NANO always
> needs the blocker. [More](docs/web-pages.md#powering-the-usb-sound-card)

## Limitations and troubleshooting

This project is under active development. A Streamer and seven speakers
have played films from Apple TV and stereo from an iPhone. A front pair on
one board has played stereo for hours over AirPlay, and from USB. The design
supports up to eight speaker positions. Features, defaults and wiring may change.

| If you notice… | Check this first |
|---|---|
| A new speaker board is silent | It waits until you [say what is connected](#first-playback) on its EQ page. |
| A board is missing or silent | Check the access point, assigned role and Wi-Fi signal. If it joined mid-film, skip or seek once. |
| Left and right are swapped | With two speakers on one board press **Swap outputs** on its tile, then **Save**. With two boards exchange their roles. |
| The speakers stay silent after a Streamer update | Update the speakers too, in the **Firmware** panel. After some updates they connect again only with the matching version. |
| Only the fronts and subwoofer play | This is normal for stereo. An Atmos badge alone doesn't guarantee a surround stream. |
| The Top speakers are silent | A 5.1 stream has no Top channels. Check **Now playing** and **Settings → AirPlay Formats**. |
| The subwoofer is quiet in a film | In surround it plays the dedicated effects channel (LFE). The [stereo crossover](docs/setup.md#subwoofer-and-bass) works differently. |

[Full limitations and logs](docs/troubleshooting.md) · [Measured synchronisation](docs/technical.md#sync-as-measured)

## Planned

- Select the Streamer as a playback device from a DLNA app on a phone.
- Play radio stations that require HLS or station playlists (`.m3u8`, `.m3u`, `.pls`).
- Add Home Assistant support and UMIK-1 USB microphone support for Room EQ.
- Build a display and enclosure for the Streamer. [Concept illustration](images/stream.png)

## Guides

| Task | Documentation |
|---|---|
| Build the system | [Hardware and wiring](docs/hardware.md) · [TAS5805M amplifier](docs/tas5805m-amplifier.md) · [Installation and updates](docs/install.md) |
| Use it | [Setup and placement](docs/setup.md) · [Web controls](docs/web-pages.md) · [USB and NAS](docs/usb-player.md) · [Gallery](GALLERY.md) |
| Tune it | [Calibration, Room EQ and REW](docs/calibration.md) · [Subwoofer and bass](docs/setup.md#subwoofer-and-bass) |
| Diagnose or develop | [Troubleshooting](docs/troubleshooting.md) · [Signal path, timing and code](docs/technical.md) · [All documentation](docs/) |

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
  replies** ([`fairplay_tables.c`](components/ap2_core/src/fairplay/fairplay_tables.c)) are fixed
  interop data from reverse engineering, not under the Apache License; see
  [`components/ap2_core/NOTICE`](components/ap2_core/NOTICE).
- **Fraunhofer FDK AAC** ([`fdk-aac`](speaker/components/fdk_aac/fdk-aac)) is under the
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
