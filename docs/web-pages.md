# Settings

[← Back to the README](../README.md)

Everything is configured in the browser. Every page comes in two colour
themes, **Warm** (the default) and **Violet**: the switch on the settings
page and on the speakers page changes them, and the browser remembers the
choice.

## Streamer: settings (`http://<streamer-ip>/settings`)

**⚙ Settings** at the top of the speakers page opens it. Before the Streamer
is on Wi-Fi (the set-up access point), this page is also at `/`.

| Card | What it does |
|---|---|
| **Surround Speakers** | opens the speakers page below |
| **Playback** | play/pause, next, previous and volume of the current AirPlay sender |
| **WiFi Network** | scan and change the network |
| **Device Settings** | the AirPlay name the Apple TV shows |
| **AirPlay Formats** | **All (up to 5.1.2)** is the default and includes stereo, 5.1 and 5.1.2. **Up to 5.1** is for systems without height speakers: Apple TV then mixes the height sounds of Atmos films into the surrounds. Changing this setting ends the current AirPlay session. |
| **Apple Home** | reset the HomeKit pairing and restart the Streamer, keeping Wi-Fi and speaker settings |
| **Firmware Update** | **Open Firmware** opens the Firmware panel of the speakers page, where the Streamer and its speakers are updated |
| **System** | IP, MAC, memory, firmware, uptime, reset reason, Wi-Fi signal and channel; restart. **Address by name**: the Streamer's `.local` address, a link to this page by name instead of IP |
| **System Logs / WiFi Speedtest** | links to the pages below |

The Streamer has no audio output, so it has no EQ or latency cards.

## Streamer: speakers page (`http://<streamer-ip>/`)

The Streamer's home page; `/speakers` opens it too.

![Streamer playback controls and the 5.1.2 room map with example data](../images/streamer-overview.png)

*Example data. The count 6 · 8 of 8 positions means six boards are
connected and two of them each drive two speakers.*

At the top, **Now playing** shows what the speakers play and where it comes
from. An AirPlay stream shows the title, artist and album its app sends, its
format and, on an ESP32-P4 Streamer, its artwork, with play/pause, skip and
volume buttons that go to the Apple device. **Radio**, **USB Drive** and
**NAS** open their respective music sources. **USB Audio** switches the USB port to sound card mode after a
confirmation and a restart. To switch it back, open **USB Drive** and
choose **Use USB for music**. A green outline marks the current source.

<a id="powering-the-usb-sound-card"></a>
**Powering the USB sound card.** The Streamer must get its power from one
place only:

| The Streamer is powered by | Connect the computer with |
|---|---|
| the computer's USB cable, and nothing else | a normal USB cable |
| its own supply (a charger, or 5 V on the 5V pin) | a **USB power blocker**: a cable or adapter that passes the data but not the 5 V |

The Waveshare ESP32-P4-NANO always needs the blocker: its USB-A port gives
5 V itself.

Beside **Now playing**, a **room map** seen from above shows the screen at
the top, you in the middle and all eight positions around you. An empty
position is dashed, a position with a speaker is outlined, and a speaker
that is playing glows. Two speakers on the same position are marked orange.
Click a position to jump to its speaker. Above both: what is playing now
(`AAC · 48 kHz · Stereo`), how many positions are taken and the colour
switch.

**Set up with REW** (on the room map, and at the top of Calibration & Room
EQ) opens a window
with the same map for measuring with REW on a Mac: click a speaker and only
it plays, choose a bi-amp speaker's driver, switch its EQ or flip its
tweeter while measuring, and paste REW's filters for it
([Set up with REW](calibration.md#set-up-with-rew)). While the mode is on,
`/speakers` and `/roomeq` show a bar, *REW: only … plays*, with **Exit**.

There is one tile per connected **board**. A [shared board](setup.md#two-speakers-on-one-board)
shows both outputs on the same tile.

| Field | What it does |
|---|---|
| **Role** | which channel it plays: Front Left … Top Right, or Mono mix |
| **Role, two speakers** | Choose the front pair, both surrounds, or one surround with the Top speaker on the same side. Each output has independent level, delay and EQ. **Swap outputs** exchanges the two assignments and their settings. Not with Bi-amp, nor with a TAS5805M in PBTL. |
| **Outputs** | what the board's two outputs drive: one speaker, a woofer and a tweeter (**Bi-amp**) or two speakers |
| **Level (dB)** | trim from −30 to 0 dB; turn the louder speakers down, the quietest stays at 0 dB |
| **Delay (ms)** | 0–50 ms; about **2.9 ms per metre** a speaker is closer to the listener than the farthest one |
| **Bass** | subwoofer only: a button beside **Page** and **EQ** that opens the window with the four settings below, a note under each and its own **Save** ([Subwoofer and bass](setup.md#subwoofer-and-bass)) |
| **Crossover (stereo)** | subwoofer only: Off, 80, 100, 120 (default) or 150 Hz, a 24 dB/oct Linkwitz-Riley low-pass for stereo sources; the LFE of 5.1/5.1.2 plays direct |
| **Polarity** | subwoofer only: 0° or 180°, when the subwoofer and the fronts cancel around the crossover |
| **Front speakers (stereo)** | subwoofer only: **High-pass at crossover** (default) gives the front pair and a mono mix speaker the matching 24 dB/oct high-pass, so they add up flat with the subwoofer; **Full range** keeps their bass. They play full range by themselves while no subwoofer is connected, its crossover is Off, or the source is 5.1/7.1 |
| **LFE gain (5.1/5.1.2)** | subwoofer only: 0, +5 or +10 dB on the LFE channel of surround streams |
| **Live status** | coloured tags: format, rate and bits (`AAC · 48 kHz · 24-bit`), layout (`5.1.2`, `5.1`, `Stereo`; `7.1` for a USB player's 7.1 file), the channel actually played, buffered or realtime stream, playout sync and I2S correction, buffer fill, TSF quality |
| **Bass** | subwoofer and fronts: the crossover in use (*Low-pass 120 Hz*, *LFE direct, no crossover* with 5.1/5.1.2, *· 180°* with the polarity flipped), a front's *High-pass 120 Hz* or *Full range* and why |
| **Wi-Fi** | the access point's signal as the speaker hears it: bars beside the status and a row with dBm, green from −65 dBm up (strong, good), yellow to −72 (fair), red below (weak); it comes with the speaker's status every 2 s and the page shows it every 3 s, no extra request. A speaker with older firmware shows — until the Streamer updates it |
| **Links** | the speaker's own page and its **EQ**; on the subwoofer also **Bass** |
| **Amplifier line** | only when the speaker reports it: a red outline and *Amplifier problem: the speaker is silent* (its TAS5805M did not answer, or a fault), or a yellow *temperature warning*, with **Set amplifier** to its Amplifier card |

Every speaker keeps its settings in its own flash and applies a change at
once, also while playing. A warning shows when two speakers have the same
role.

**Calibration & Room EQ.** Under the room map, one line on the
measurements with the Streamer's microphone: how many speakers have their
EQ saved from there (when the Streamer keeps their cards), when Calibrate
was last applied, and in yellow every speaker whose EQ changed since.
**Open** goes to its page, below. It shows on a Streamer with the
calibration microphone.

**Firmware.** The panel under Calibration & Room EQ updates the Streamer and its
speakers ([Updates](install.md#6-updates)). Its title shows the state while
it is closed (*All up to date*, *Updating Top Left…*). The **Streamer** row
shows the build it runs, with **Choose .bin** and **Update Streamer**; the
**Speakers** row shows the speaker firmware the Streamer holds and the build
of every speaker, with **Choose .bin** and **Update speakers**. A row takes
only its own firmware: the page reads the chosen file and says when it
belongs in the other row, is not a firmware of this project, or is the
build already running.

### Web radio

The **Radio** button in the Now playing card opens the
stations: **Favourites**, your **country** (the browser's own at first, any
other to choose), **Search** and **URL** for any stream address. The station
lists come from [Radio Browser](https://www.radio-browser.info), straight
from your browser; the Streamer keeps only the favourites and the volume
(one volume for the radio and the USB player, kept over a restart).

<a href="../images/web-radio.png"><img src="../images/web-radio.png" alt="Now playing with a web radio station: its logo and name, the song, the format, volume, Stations and Stop. The Radio button has a green outline" width="100%"></a>

While the radio plays, the Now playing card shows the station, the song
title, the format (`MP3 128 → ALAC 44.1/16`), the volume, **Stop** and your
favourite stations in a row, one tap to switch.
The Streamer reads the station (MP3 or AAC, HTTP or HTTPS), encodes it to
ALAC (48 kHz streams at 48 kHz / 24-bit, others at their own rate, 16-bit)
and plays it to the speakers as a buffered sender of its own, so they play
it like music from an iPhone (the front pair and the subwoofer). A station
started while AirPlay plays disconnects the AirPlay sender first; an AirPlay
sender that connects stops the radio. HLS streams and station playlists
(`.m3u`, `.pls`) are planned.

## Streamer: Calibration & Room EQ (`http://<streamer-ip>/roomeq`)

One page for everything the microphone measures
([Room calibration and Room EQ](calibration.md)), from the top:

| Part | What it does |
|---|---|
| **Set up with REW**, **Room EQ on/off** | the REW window, as on the speakers page; every speaker's EQ on or off until it restarts (not saved) |
| **Levels and delays** | at the top: the **level for all speakers** (a scale), **Calibrate**, the time of the last one, a warning when an EQ changed since, and every speaker's delay and level with **−** and **+**, its distance and **▶ Test** (pink noise at that level). Under it, folded, **Settings**: the microphone and **Test mic**, the graphs' view, the sweep's range, length and repetitions, where the measurements are kept, **Delete all**. |
| **Speaker chips** | one per speaker, its dot in the colour of its card's state; a click scrolls to the card |
| **EQ for each speaker** | a card per speaker: its state, level, delay and distance; its **Measurement level** with **−**, **+** and **▶ Pink noise**; **1 2 3 4** to measure at those positions (EQ off); **Calculate**, **Apply**, **Apply & Save**, **Measure with EQ**; **More** with Target and filters for that speaker, Export for REW and Delete (its measurements and its Room EQ filters); its graph (a bi-amp speaker's with **Whole speaker** and **Drivers** tabs) and its filters with **Lock**; tabs **Room EQ · microphone**, **REW** and, for a bi-amp speaker, **Alignment** (its drivers' delay and polarity) |
| **Subwoofer and front speakers** | the subwoofer's timing, **Measure together** and its level; shown with a subwoofer and a front speaker |

Connected speakers come first, in the order of their roles; a speaker not
connected keeps its card, grey. On a phone a card is one column. On an
ESP32-P4 Streamer (or an S3 with 16 MB of flash) the cards are kept on the
Streamer, so every browser shows them; otherwise in the browser.

## Speaker: main page (`http://<speaker-ip>/`)

| Card | What it does |
|---|---|
| **Surround Speaker** | a reminder that role, level and delay are set on the Streamer's page |
| **WiFi Network / Device Settings** | network, and the speaker's name shown on the Streamer's page |
| **Output Latency** | delay of your hardware after the ESP (DAC, DSP), so all speakers stay in sync; *Measure* runs a wired loopback test, its chirp at the **Chirp level** (−24 dBFS by default, −40 to −12) |
| **Amplifier** | only in a firmware built with the TAS5805M: which amplifier this speaker has, its state, level, BTL/PBTL and faults ([TAS5805M amplifier](tas5805m-amplifier.md#the-amplifier-card)) |
| **Firmware Update / System** | OTA update of this speaker alone, board status, restart |
| **Audio EQ / System Logs / WiFi Speedtest** | links to the pages below |

Every page of a speaker has the same line at the top, also while you scroll:
what it plays, its name and address, and what is on its left and right
outputs (**L (A)** and **R (B)** with a TAS5805M). The browser tab starts
with the role too.

## Speaker: Audio EQ page (`/eq`)

<a href="../images/front-pair-eq.png"><img src="../images/front-pair-eq.png" alt="EQ page of a board with two speakers: the heading with both roles and their outputs, and a separate card with level, curve, 24 bands and mute for Front Right on L (A), then for Front Left on R (B)" width="620"></a>

*A board that plays the front pair. Each speaker has its own card.*

| Card | What it does |
|---|---|
| **Surround speaker (5.1 / 5.1.2)** | role of this speaker (the same setting as on the Streamer's page; a change here shows there too) |
| **Loudness** | ISO 226 loudness compensation: restores bass and treble at low volume. It follows the sender's volume; the speaker's **Level** on the Streamer's page does not count, so every speaker gets the same correction |
| **What is connected to this board?** | only on a new or erased board, which stays silent until you choose: **Speakers with their own crossover**, or **A woofer and a tweeter** and the output the tweeter is wired to |
| **Amplifier outputs** | **One speaker**: both outputs play the speaker's channel full range. **Bi-amp**: one output the tweeter, the other the woofer, through an LR2 / LR4 / LR8 crossover at 800–8000 Hz, with a delay (up to 2 ms) and polarity per output (see [Option B](hardware.md#option-b--dac--any-amplifier)). A subwoofer has no Bi-amp. Another mode, or the tweeter on the other output, asks you to confirm the wiring. Leaving Bi-amp removes the woofer's and tweeter's filters. If the saved EQ is lost, a bi-amp speaker plays with its saved crossover and no filters, and says so here and on its tile. |
| **Output filters** | per output a chain of up to **24 biquad filters**: peak, low-pass, high-pass, band-pass, notch, low shelf, high shelf, computed as REW's Generic equaliser does (RBJ Audio EQ Cookbook: the same frequency, gain and Q give the same curve; a shelf's frequency is its centre, Q 0.71 = 12 dB/octave); a curve and sliders with Hz / Q, a headroom check, a **preamp** and a **mute** button |
| **Apply & Save** | applies live and stores in flash |

## Other pages (every board)

- **`/logs`**: live log of the board over WebSocket.
- **`/speedtest`**: ping, download and upload between the browser and the
  board, to check Wi-Fi at the speaker's (or the Streamer's) position.

**Security:** with a **Web UI admin password** set in `menuconfig`, firmware
updates, restart, Wi-Fi and name changes, the latency test and changes on
the Amplifier card require the user `admin` and that password.
