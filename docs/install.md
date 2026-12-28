# Installation

[← Back to the README](../README.md)

## 1. Install ESP-IDF

The firmware is built with **ESP-IDF v6.1** (v6.1.1 builds it too). On Linux
and macOS, download it and install its tools for the ESP32-S3 and ESP32-P4
(`install.sh` is ESP-IDF's own installer, in the folder the first line makes):

```bash
git clone -b v6.1 --recursive https://github.com/espressif/esp-idf.git ~/esp-idf
~/esp-idf/install.sh esp32s3,esp32p4
```

On Windows use Espressif's installer, version v6.1; Espressif's
[installation guide](https://docs.espressif.com/projects/esp-idf/en/latest/esp32s3/get-started/index.html)
explains both ways.

Then, in every new terminal, load ESP-IDF; it makes `idf.py` available:

```bash
. ~/esp-idf/export.sh
```

If you see `idf.py: command not found`, load ESP-IDF in the current terminal.
With ESP-IDF in another folder, use the `export.sh` in that folder. After
switching ESP-IDF to another version, such as v6.1.1, run its `install.sh`
once more. On Windows, open the ESP-IDF terminal the installer adds.

### Windows

Espressif's [installer for Windows](https://docs.espressif.com/projects/esp-idf/en/latest/esp32s3/get-started/windows-setup.html),
version v6.1, installs ESP-IDF and its tools. Then work in the **ESP-IDF
terminal** it adds to the Start menu: it loads ESP-IDF by itself.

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

## 2. Get the code

The Streamer and the speakers are in this repository. For a single stereo
speaker that is its own AirPlay receiver, see
[airplay-esp32](https://github.com/Kristian8606/airplay-esp32).

```bash
git clone https://github.com/Kristian8606/esp32-airplay2-surround.git ~/esp32-airplay2-surround
cd ~/esp32-airplay2-surround
```

## 3. Two projects, one codebase

| Folder | Builds | Firmware file |
|---|---|---|
| the repository folder | the **Streamer** (ESP32-S3 or ESP32-P4) | `build/airplay-streamer_<version>.bin` |
| `speaker/` | the **speakers** | `speaker/build/airplay-speaker_<version>.bin` |

| Code | Where |
|---|---|
| the Streamer's own (proxy, relays, speaker registry, speakers page); its AirPlay receiver (mDNS, pairing, RTSP) is `ap2_core` in `components/` | `main/` |
| the speaker's own (audio engine, link to the Streamer, EQ page) and FDK AAC | `speaker/main/`, `speaker/components/` |
| shared (web server, clock, sync protocol) | `common/`, `web/`, and the components in `components/` |
| menuconfig options of both | `components/airplay_options/` |

Both use the shared settings in `sdkconfig.defaults`; the Streamer adds
`sdkconfig.defaults.streamer`, and ESP-IDF adds `sdkconfig.defaults.esp32s3`
or `sdkconfig.defaults.esp32p4` for the chip. Each is an ordinary ESP-IDF
project: go into its folder and run `idf.py` as usual. The speaker is its
own project with its own `build/` and settings: it is always built for the
ESP32-S3, whatever chip the Streamer was set to. No `set-target` is needed,
since the ESP32-S3 is the default; `idf.py set-target esp32s3` (as in the
README) starts the settings from the defaults, so run it before `menuconfig`.
The ESP32-C6
firmware of the P4 board is in `coprocessor/c6/`; the Streamer carries a
built copy and installs it on the C6 by itself.

## 4. Configure (optional)

Run `idf.py menuconfig` in the folder of the firmware you configure (the
repository folder for the Streamer, `speaker/` for the speakers). Both show
the same menus; some options matter for one firmware only:

| Menu | What you can set | For |
|---|---|---|
| **Surround Build Role** | Leave the role set by the folder. Options include a fixed Streamer address for networks that filter mDNS, a sync test pulse and the calibration microphone (INMP441, PDM or ES8311). | both |
| **AirPlay Receiver** | setup Wi-Fi name and password; HomeKit, setup code, manufacturer, artwork; playback buttons (for AirPlay and the USB player) and AirPlay model (the icon senders show) | Wi-Fi both, the rest Streamer |
| **Multichannel Experiment** | 5.1 / 5.1.2 on or off, default speaker position | both |
| **I2S Playout** | BCLK / LRCK / DATA / MCLK GPIOs, output latency of your DAC, wired latency test; web admin password | speakers (password both) |
| **Amplifier Power Control** | amplifier enable GPIO and level, [TAS5805M control](tas5805m-amplifier.md#build-the-firmware) | speakers |
| **RGB Audio/VU LED** | LED on/off and GPIO | both |
| **USB Player (experimental)** | player streams (speakers), the Streamer's player and its USB drive; all on by default | both |
| **AirPlay Logs and Diagnostics** | log detail | both |

Speaker boards with the same wiring share a firmware. Set their roles
on the Streamer's page, including [two speakers on one board](setup.md#two-speakers-on-one-board).

### 16 MB flash

By default both **ESP32-S3** firmwares use **8 MB** flash (`partitions.csv`).
A board with **16 MB** (N16R8) uses all of it with `partitions_16mb.csv`, two settings next to each other in menuconfig (ESP-IDF
does not tie the partition table to the flash size):

1. `idf.py menuconfig` → **Serial flasher config → Flash size** → **16 MB**.
2. **Partition Table → Custom partition CSV file** →
   `partitions_16mb.csv` (in `speaker/`: `../partitions_16mb.csv`).
3. Save and exit. [Build and flash over a cable](#5-build-and-flash)
   once to install the new partition table. Later firmware updates can
   use Wi-Fi.

| Partition | 8 MB | 16 MB |
|---|---|---|
| nvs (settings, Wi-Fi, HomeKit), otadata, phy | as is | the same place and size, so the settings stay |
| ota_0, ota_1 (the firmware, twice for updates) | 3 MB each | the same |
| storage (the speaker firmware the Streamer hands out) | 1.9 MB | 3 MB, as large as a speaker's own slot |
| userdata (includes [Room EQ storage](calibration.md#where-the-measurements-are-kept) on the Streamer) | — | 6.9 MB |

The 16 MB table does not fit an 8 MB flash: ESP-IDF stops the build. A
16 MB flash with the 8 MB table builds and runs, with a warning that the
rest is unused. The Streamer matters most (it keeps the speaker firmware);
speakers can stay on the 8 MB table, their firmware fits their slot.

### Boards

The chip is chosen the usual ESP-IDF way, with `idf.py set-target`; the
flash size in menuconfig.

| Board | Chip | Flash |
|---|---|---|
| ESP32-S3 N8R8 (8 MB flash, 8 MB PSRAM), the smallest supported | `esp32s3`, the default | the default |
| ESP32-S3 N16R8 (16 MB flash, 8 MB PSRAM) | `esp32s3` | [16 MB flash](#16-mb-flash) |
| DFRobot FireBeetle 2 ESP32-P4 with its ESP32-C6, Streamer only | `esp32p4` | set by the target: 16 MB, `partitions_esp32p4.csv` |
| Waveshare ESP32-P4-NANO with its ESP32-C6, Streamer only | `esp32p4`, [P4 boards](#p4-boards) | as the FireBeetle 2 |

`set-target` applies `sdkconfig.defaults.<chip>` (for the P4: Wi-Fi through
the C6, the board's pins, an 8 MiB relay buffer; see
[how the P4 Streamer works](p4-streamer-bringup.md)). It starts the settings again from
the defaults: what you changed in menuconfig is kept only in `sdkconfig.old`.
Either chip builds into the same `build/` folder.

### P4 boards

On an ESP32-P4 Streamer, menuconfig has one more menu, **Streamer board
(ESP32-P4)**, the first of this project's menus (right after Partition
Table). It has two choices:

- **Board:**
  - **DFRobot FireBeetle 2 ESP32-P4**, the default;
  - **Waveshare ESP32-P4-NANO**;
  - **Custom**, for any other P4 board with an ESP32-C6 on SDIO.

  A listed board fixes what is on it (the time pulse from the C6 on GPIO6,
  its microphone and the microphone's pins) and picks its microphone. Custom
  shows every pin. Every microphone type can be chosen on every board.
- **Chip revision:** v1.x or v3.0 and newer. One build runs on one
  family only. The boot log tells which one a board has (`Chip rev: v1.3`).
  The FireBeetle 2 has v1.3. Waveshare boards come with either.

An S3 Streamer has no board menu.

Pick the board and the chip revision once:

```bash
idf.py set-target esp32p4
idf.py menuconfig
```

In menuconfig: Streamer board (ESP32-P4) → Board and Chip revision. The
build then sets the ESP-IDF settings they need by itself and
says so (`Streamer board: set in sdkconfig: …`):

- **the console:**
  - on the FireBeetle 2, its USB-C (the P4's USB-Serial/JTAG);
  - on the Waveshare ESP32-P4-NANO, its Type-C, which is a UART (CH343),
    with USB-Serial/JTAG as a second output;
- **the chip revision:** v1.x or v3.x for ESP-IDF;
- **the bootloader log:** at Warning for v3.x, because a v3.x bootloader at
  Info does not fit in front of the partition table;
- **the microphone:** when the board changes, the old board's own
  microphone becomes the new board's own. A microphone picked by hand stays.

A Custom board keeps the console as set in menuconfig (Component config →
ESP-STDIO).

The Waveshare ESP32-P4-NANO's microphone is its ES8311 codec (I2C SDA 7,
SCL 8; I2S MCLK 13, SCLK 12, LRCK 10, ASDOUT 11; gain in menuconfig).

On the Waveshare ESP32-P4-NANO the USB-A port always gives 5 V. The USB
sound card needs a computer connected through a USB power blocker (a cable
or adapter without VBUS). The Ethernet port is not used yet.

## 5. Build and flash

The commands below assume a fresh checkout. Run `set-target` once per
project **before** changing options. Skip it on subsequent builds to keep
your settings. In `menuconfig`, save with `S` and exit with `Q`.

**Streamer first.** In the repository root, choose the row for your board.

| Board | Programming port | Before the first build |
|---|---|---|
| ESP32-S3 | **UART** (native USB is for [music](usb-player.md)) | Run `idf.py set-target esp32s3`. For N16R8, apply the [16 MB options](#16-mb-flash) to use the full flash. |
| ESP32-P4 | **USB-C programming port** | Follow the [P4 target, board and revision steps](#p4-boards). |

Build and flash the Streamer.

```bash
idf.py build
idf.py flash monitor
```

The first build downloads dependencies and may take a few minutes. The
monitor shows the boot log. Exit with `Ctrl+]`. You can now configure
the [Streamer's Wi-Fi](setup.md#first-start) and power it separately.

**Speaker boards.** Connect the first ESP32-S3 via its **native USB**
port. In the same terminal, from the repository root, run

```bash
cd speaker
idf.py set-target esp32s3
```

Apply any [16 MB flash settings](#16-mb-flash) and enable the
[TAS5805M option](tas5805m-amplifier.md#build-the-firmware) if needed.
Then run

```bash
idf.py build
idf.py flash monitor
```

For each additional board with the same hardware, exit with `Ctrl+]`,
connect the next board and repeat only `idf.py flash monitor`. Type
`cd ..` to return to the Streamer project afterwards.

**Port selection.** If several devices are connected, replace the flash
command with `idf.py -p PORT flash monitor`, substituting the actual port.

On macOS list the ports with `ls /dev/cu.*` (a speaker's USB port is a
`usbmodem`, a UART port a `usbserial` or `wchusbserial`); on Windows the port
is `COMx`, on Linux `/dev/ttyACM0` (USB) or `/dev/ttyUSB0` (UART). Every board also has a
`/logs` page. Continue with [first start and playback](setup.md#first-start).

## 6. Updates

Later versions are installed **over Wi-Fi**:

Both are in the **Firmware** panel of the Streamer's speakers page
(`http://<streamer-ip>/`), each in its own row:

- **Streamer:** row **Streamer** → **Choose .bin** →
  `build/airplay-streamer_<version>.bin` → **Update Streamer**. The Streamer
  restarts, which stops the music for a moment, and the page reloads when it
  is back.
- **Speakers, all at once:** row **Speakers** → **Choose .bin** →
  `speaker/build/airplay-speaker_<version>.bin` → **Update speakers**. The Streamer
  keeps it in its otherwise unused `storage` partition (1.9 MB, 3 MB with
  [16 MB flash](#16-mb-flash), 3.9 MB on the ESP32-P4) and every
  speaker with another build installs it by itself: one at a time and right
  away, also a speaker that was switched off and comes back later. A speaker
  that is playing stops its stream for the update (the others play on),
  checks size and SHA-256 and restarts into the new firmware at once; in a
  buffered stream (music, films) it plays again from the next track, skip or
  seek, in a realtime stream at once. Nothing waits for the playback to end;
  only a running room calibration holds the update back. The Firmware panel
  has a row for every speaker: *Waiting*, *Installing 62%* with a progress bar,
  *Restarting…*, ✓ with its new build, or *Not updated* (after three tries). A speaker
  that is back with its old firmware does not hold up the others: they go
  first, then it is tried again. If a speaker restarts and does not come back
  at all within 3 minutes, the update **stops** there (`update stopped`)
  instead of going on to the next speaker. In both cases the Firmware panel
  names the speaker, also one that has no tile because its old firmware cannot
  join, and shows **Try again**: the Streamer starts over with the firmware it
  holds, only for the speakers that do not run it yet.
  A new speaker firmware that cannot reach the Streamer (crashes at boot, no
  link) goes back to the previous one at its next restart (app rollback). The
  rollback needs the bootloader of v4.5.11 or later: flash every speaker once
  over USB (`idf.py flash` in `speaker/`).
- **One speaker by hand:** its own page (`http://<speaker-ip>/`, or **Page**
  on its tile), **Firmware Update** → choose the `.bin` → **Upload Firmware**.

A Streamer older than v4.5.119 has no Firmware panel yet: update it once on
its main page, **Firmware Update** → **Upload Firmware**.

The web interface is part of the firmware and is updated with it.

> [!IMPORTANT]
> **Speakers older than v4.5.9 cannot update from the Streamer** and need this
> once by hand on their own page. From v4.5.9 on the Streamer also updates
> speakers whose control protocol differs from its own (`protocol version …,
> Streamer speaks …` in its log), so a new Streamer brings the speakers up to it.
> A speaker image larger than the `storage` partition is refused on upload.
