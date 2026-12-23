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

**Wireless 5.1 and Dolby Atmos 5.1.2 surround sound from an Apple TV, built
from low-cost ESP32 boards: one Streamer, and one ESP32-S3 board in every
speaker.**

The Apple TV sees **one AirPlay 2 speaker: the Streamer**. The Streamer
passes the surround stream over your Wi-Fi to up to **eight speakers**, and
each speaker plays **only its own channel** (Front Left, Centre, Subwoofer,
…) through any amplifier, in sync with the others. No cables between the
speakers, no AV receiver, one web page for the whole system.

## What it does

- 🎬 **Surround from an Apple TV**: 5.1, 7.1 and Dolby Atmos, which the
  Apple TV sends as 5.1.2 with two height speakers
  ([Channels](docs/technical.md#channels)).
- 🎵 **Stereo from any AirPlay 2 sender** (iPhone, iPad, Mac), lossless
  included, on the front pair and the subwoofer.
- ⏱️ **Every speaker in sync**, within a fraction of a millisecond, on the
  clock of your Wi-Fi access point
  ([How it works](docs/technical.md#how-it-works)).
- 📻 **More sources on the Streamer**: web radio, and music from a USB drive
  ([USB player](docs/usb-player.md#usb-player-experimental), experimental)
  or a NAS ([NAS](docs/usb-player.md#music-from-a-nas)).
- 💻 **A USB sound card for a computer** (experimental, about 1 s behind).
  Power the Streamer from the computer's USB cable only. If it has its own
  supply (a charger or the 5V pin), connect the computer through a USB power
  blocker ([more](docs/web-pages.md#powering-the-usb-sound-card)).
- 🏠 **Apple Home**: the whole system as one speaker, with artwork, playback
  and volume ([Apple Home](docs/setup.md#apple-home-homekit)).
- 🎛️ **Set up in the browser**: one page for every speaker's role, level and
  delay, and on each speaker its own 2 × 24-band EQ, bi-amp (woofer +
  tweeter) and loudness ([Settings](docs/web-pages.md)).
- 🎤 **Room calibration and Room EQ** with a microphone on the Streamer, or
  with REW ([Room calibration](docs/calibration.md)).
- 🔄 **Updates over Wi-Fi**: the Streamer updates every speaker
  ([Updates](docs/install.md#6-updates)).

The speakers never show up on an iPhone or the Apple TV: they belong to the
system and follow the Streamer.

> [!NOTE]
> **The project is under active development.** A Streamer and seven speakers
> play films in 5.1 and Dolby Atmos 5.1.2 from an Apple TV, and stereo from
> an iPhone, audibly in sync. Features, defaults and wiring may still change.
> See [Limitations](docs/troubleshooting.md#limitations).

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

## What you need

| For | You need |
|---|---|
| **The Streamer** | one **ESP32-S3** board with a UART port besides its USB port (a DevKitC has both), or an **ESP32-P4** board: the DFRobot FireBeetle 2 ESP32-P4 or the Waveshare ESP32-P4-NANO. No wiring: a USB supply is all it needs. |
| **Every speaker** | one **ESP32-S3** board with PSRAM (N8R8 or N16R8), an amplifier (a MAX98357A, a DAC with any amplifier, or a TAS5805M) and a speaker |
| **Wi-Fi** | 2.4 GHz, every board on the same access point |
| **Sender** | an **Apple TV** for surround; an iPhone, iPad or Mac sends stereo |
| *Optional* | an INMP441 microphone for room calibration (the P4 boards have one of their own), a USB stick with music |

Start with the Streamer and two speakers, Front Left and Front Right, and add
the rest later. Buying ESP32-S3 boards? Take **N16R8** (16 MB flash): the
8 MB boards are nearly full, and new features will need the room.

More: [the full list, S3 or P4, how many boards](docs/hardware.md#what-you-need) ·
[wiring a speaker](docs/hardware.md#speaker-wiring)

## Quick start

### 1. Install ESP-IDF (once per computer)

ESP-IDF is Espressif's toolkit that builds the firmware. On macOS and Linux,
in a terminal:

```bash
git clone -b v6.1 --recursive https://github.com/espressif/esp-idf.git ~/esp-idf
~/esp-idf/install.sh esp32s3,esp32p4
```

The first line downloads ESP-IDF v6.1 into the folder `esp-idf` in your home
folder, the second installs its tools for the two chips this project uses
(a few minutes). On Windows, use Espressif's installer instead
([Windows](docs/install.md#windows)).

### 2. Build and flash the Streamer

Connect the Streamer with a USB cable: an ESP32-S3 by its **UART** port, an
ESP32-P4 board by its **USB-C** port. Then, in a terminal:

```bash
. ~/esp-idf/export.sh
git clone https://github.com/Kristian8606/esp32-airplay2-surround.git
cd esp32-airplay2-surround
idf.py set-target esp32s3
idf.py build
idf.py flash monitor
```

Line by line:

1. loads ESP-IDF from its folder into this terminal; do it in every new
   terminal (on Windows, open the **ESP-IDF terminal** instead)
2. downloads this project
3. goes into its folder
4. picks the Streamer's chip: `esp32s3`, or **`esp32p4`** for a P4 board
5. builds the firmware; the first time takes a few minutes
6. writes it to the board and shows its log; leave the log with `Ctrl+]`

- **Waveshare ESP32-P4-NANO:** after `set-target`, run `idf.py menuconfig`
  and pick **Streamer board (ESP32-P4)** → **Board**: Waveshare
  ESP32-P4-NANO, and the **Chip revision** of your board. Save with `S`,
  leave with `Q` ([P4 boards](docs/install.md#p4-boards)).
- **ESP32-S3 with 16 MB (N16R8):** after `set-target`, set the flash size
  and the partition table in `idf.py menuconfig`
  ([16 MB flash](docs/install.md#16-mb-flash)).
- **Several boards plugged in?** Name the port:
  `idf.py -p PORT flash monitor`. On a Mac, `ls /dev/cu.*` lists the ports;
  on Windows it is `COM3` or similar, on Linux `/dev/ttyUSB0` or
  `/dev/ttyACM0`.
- **ESP-IDF already in another folder?** Use the `export.sh` in that
  folder, for example `. ~/esp/esp-idf/export.sh`. The project builds with
  ESP-IDF v6.1 and v6.1.1; after switching ESP-IDF to another version, run
  its `install.sh` once more.
- **`idf.py: command not found`** means the first line was skipped in this
  terminal.

A P4 Streamer installs this project's firmware on its ESP32-C6 by itself on
the first start and restarts once.

### 3. Build and flash every speaker

Connect a speaker by its **USB** port. In the same terminal (in a new one,
run the first line of step 2 and `cd esp32-airplay2-surround` first):

```bash
cd speaker
idf.py set-target esp32s3
idf.py build
idf.py flash monitor
```

The speakers are always ESP32-S3, and every speaker runs the same firmware:
its role is set later on the Streamer's page. For the next speaker, plug it
in and run only `idf.py flash monitor` again. A speaker with a **TAS5805M**
amplifier needs its option in `idf.py menuconfig` after `set-target`
([TAS5805M amplifier](docs/tas5805m-amplifier.md#build-the-firmware)).

Later versions install over Wi-Fi, from the Streamer's page
([Updates](docs/install.md#6-updates)).

### 4. First start

1. **Wi-Fi.** A new board opens the access point **`ESP32-AirPlay-Setup`**.
   Join it with a phone or laptop; the setup page opens by itself (or go to
   `http://192.168.4.1/`). Choose your network, enter its password,
   **Connect to WiFi**. Do this for every board.
2. **Open the Streamer's page** at `http://<streamer-ip>/` (your router
   shows the IP, and so does the Streamer's log). The speakers show up
   there by themselves.
3. **Give every speaker its role** (Front Left, Centre, Subwoofer, …) and
   **Save**.
4. **On the Apple TV**, open Control Center, select the **AirPlay** icon and
   tick **only the Streamer**. Play a film.

Names, where each speaker goes, what it plays and the subwoofer:
[Setup](docs/setup.md).

## Guides

Step by step, in the order you need them. All are in [`docs/`](docs/).

**1. Build it**

| Guide | Read it when you want to… |
|---|---|
| [Hardware: parts and wiring](docs/hardware.md) | know what to get for the Streamer and every speaker (S3 or P4, how many boards), and wire a speaker with a MAX98357A, or with a DAC and any amplifier (one driver, or woofer + tweeter); the GPIOs and the optional extras |
| [TAS5805M amplifier](docs/tas5805m-amplifier.md) | use a TAS5805M amplifier on a speaker: wiring, `menuconfig`, the speaker's **Amplifier** card, choosing its level, BTL or PBTL, its faults and what they mean |
| [Installation](docs/install.md) | install ESP-IDF (Windows too), build and flash the Streamer and the speakers, choose a P4 board, 16 MB flash, and update them later |

**2. Set it up and use it**

| Guide | Read it when you want to… |
|---|---|
| [Setup](docs/setup.md) | go through the first start, place the speakers, know what each one plays, set up the subwoofer and Apple Home, read the Wi-Fi signal |
| [Settings](docs/web-pages.md) | know what every card and button on the Streamer's and the speakers' pages does: roles, levels, delays, EQ, bi-amp, latency, the Amplifier card, web radio |
| [Room calibration and Room EQ](docs/calibration.md) | measure the speakers from your seat with a microphone: distance, delay and level in one click at one level for all speakers, a frequency-response correction (Room EQ) for each speaker at its own level, or REW on a Mac |
| [USB player](docs/usb-player.md) | play music from a USB drive or a NAS on the Streamer (experimental) |

**3. When something is wrong, or to know more**

| Guide | Read it when you want to… |
|---|---|
| [Limitations and troubleshooting](docs/troubleshooting.md) | find out why a speaker is silent, early, late or not found, and what a log line means |
| [Technical details](docs/technical.md) | understand how it works, the formats, channels, signal path, synchronisation and the code |

## Planned

**Partly working, more to come**

- 🗄️ **NAS and DLNA**: you can already browse the music on your NAS and play
  it from the Streamer's page ([how](docs/usb-player.md#music-from-a-nas)).
  Still to come: choosing the Streamer as the player in a DLNA app on your
  phone.
- 📻 **Web radio**: MP3 and AAC stations already play. Still to come: those
  that offer only an HLS stream or a playlist link (`.m3u8`, `.m3u`, `.pls`).

**Future support**

- 🏠 **Home Assistant**
- 🎤 **UMIK-1**, a calibrated USB measurement microphone, for Room EQ
- 🖥️ **A display and an enclosure** for the Streamer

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
