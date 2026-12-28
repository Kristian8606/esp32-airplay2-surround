# Limitations and troubleshooting

[← Back to the README](../README.md)

## Limitations

- **Test coverage.** Playback with one Streamer and seven speakers has
  been reported for Apple TV films (5.1 and 5.1.2) and iPhone stereo.
  Earlier five-speaker tests included skip, seek, pause, volume, role and
  level changes during playback, switching senders and web radio. The
  [eight supported positions](hardware.md#number-of-boards) describe the
  layout capacity.
- **Room calibration** is tested with an INMP441 and up to six speakers.
  An echo more than 12 dB louder than the direct sound (a speaker behind an
  obstacle) can mislead its timing. The subwoofer's chirp includes its
  crossover delay and the microphone's low cut (about 1 ms in simulation).
  For stereo, use [Subwoofer and front speakers](calibration.md#subwoofer-and-front-speakers)
  to check delay, polarity and level after calibration.
- **Realtime** (screen mirroring, system audio from a Mac) through the
  Streamer works, also in the REW measuring mode.
- **Test limits.** The results here cover up to seven speakers. They do
  not establish performance with all eight positions playing together,
  stereo routing with a subwoofer, oscilloscope timing or weak Wi-Fi.
- **Two speakers on one board.** Only the [four listed
  pairs](hardware.md#two-speakers-on-one-board) work.
- **Late joins:** a speaker that connects during a film waits for the next
  skip or seek; until then it stays silent.
- **One access point.** All boards must be associated with the same access
  point (on a mesh, the same node).
- **Playout servo:** each speaker holds its own playout within ±0.4 ms; two
  speakers differ by 0.1–0.3 ms. That is inaudible as an echo but could be
  tightened for a perfectly fixed stereo centre.
- **No bass management**: with 5.1 / 5.1.2 the Subwoofer plays only LFE.
- **Mono mix** decodes all channels and may not keep up with 5.1.2.
- A switch between 44.1 and 48 kHz has a short silence while I2S is
  reconfigured.
- **Surround and top channels are often nearly silent in music**; they come
  alive with films and Atmos mixes.
- **USB player** (experimental): on an ESP32-S3 Streamer a file heavier
  than about 5 Mbit/s (WAV 5.1 / 7.1) stops to buffer every few seconds,
  and so does a dense 7.1 film mix at 24-bit (CPU; 16-bit plays); an
  ESP32-P4 Streamer plays a heavy 7.1 WAV without a stop. FAT32 only, one
  drive, hubs not yet tested; no repeat (Shuffle is in the playlists), and
  the queue is not kept over a restart.
- **ESP32-P4 Streamer**: tested on the FireBeetle 2 and the Waveshare
  ESP32-P4-NANO with the same speakers; another P4 board is **Custom** in
  `menuconfig`, with its own pins and C6 wiring
  ([P4 boards](install.md#p4-boards), [how the P4 Streamer works](p4-streamer-bringup.md)).
- **USB sound card** (experimental): about 1 s behind, the time a speaker
  has to ask again for a packet lost on Wi-Fi. Stereo at 44.1 kHz / 16 bit,
  no microphone input; tested only on an ESP32-P4 with macOS.
- **The stream key goes to the speakers unencrypted** on the control link
  (port 7100) of your own network. Anyone on that network could decrypt the
  audio the Streamer relays.
- A sender can postpone audio after AirPlay setup. Distinguish that from
  clock acquisition using `apple_clock` readiness and the speaker's
  `PLAYOUT START` / timing-watchdog logs; a long wait is not automatically
  a sender delay.

## Troubleshooting and logs

| Problem | Check |
|---|---|
| A speaker does not appear on `/speakers` | Same Wi-Fi as the Streamer; its log says `connected to Streamer …`. If mDNS is filtered, set **Surround Build Role → Streamer IPv4 address** on the speaker. |
| A speaker still shows up as an AirPlay speaker on an iPhone | It runs an old firmware from before the Streamer design: update it. |
| Which build does a speaker run? | Its tile shows `fw v4.5.5 7c5d1e74`: the version plus a code that changes with every build. A speaker on a different build than the others is marked; the Streamer's own is under the page title. |
| *Update stopped* or *Update failed* in the Firmware panel | Switch the speaker it names off and on, then press **Try again**. The speaker fetches the firmware itself, its web page is not needed. |
| A page answers only *Header fields are too long* | The browser sends more than the board accepts, mostly cookies another device left for the same address: open it in a private window or delete the cookies of that address. From v4.5.170 on a board accepts four times more. |
| A speaker connects and drops again | `protocol version …, Streamer speaks …` in the Streamer log: update both to the same firmware. |
| A speaker is silent after joining | Wait for the next skip or seek (`speaker … joins at this FLUSH`). Then its role on `/speakers`, the **Mute** buttons on its EQ page, the PCM5102A **XSMT** jumper, the BCLK / LRCK / DATA wiring. |
| A new speaker is silent, its tile says *New board* | Choose [what is connected](setup.md#first-start) on its EQ page. The same after its memory was erased. |
| A tile says *The saved EQ was lost* | The speaker plays without filters, a bi-amp one with its saved crossover. Run [Room EQ](calibration.md#room-eq) again or set the EQ on its page, then **Apply & Save**. |
| `no common TSF, no sender time` on a speaker | It is on another access point (or mesh node) than the Streamer. |
| `TIMING WATCHDOG ... reason=no-sender-time` | Check Streamer `apple_clock` readiness, Announce and Delay_Req/answered counters. Audio can already be buffered while the clock is acquiring. |
| No sound at all after a Streamer update or restart | The Apple TV dropped the session: select the Streamer again as the audio output. |
| Apple TV sends stereo only | Check **Now playing**. The app or track may offer only stereo over AirPlay, even with an Atmos label. |
| Dialogue is missing on the front pair | For a 5.1 or 5.1.2 film, assign a Centre speaker. Front Left and Front Right play only their own channels. Test a new pair with stereo music first. |
| Top speakers are silent | Check the format. Stereo and 5.1 have no Top channels. For 5.1.2, choose **Settings → AirPlay Formats → All (up to 5.1.2)** and reconnect. |
| Only one speaker of a pair plays | Check the [board's two roles](setup.md#two-speakers-on-one-board), the incoming format and the source. A 5.1 stream has no heights. |
| Subwoofer silent with surround music | Normal: most music has no LFE. Try a film. |
| Dropouts | Wi-Fi signal at that speaker and at the Streamer (`/speedtest`, RSSI under **System** in the settings). |
| One speaker early or late | Its **Delay** on `/speakers`; its **Output Latency** (DSP, external processors). |
| The USB stick is not seen | The Library says *no drive*: the native USB port gets no 5 V (on many DevKitC boards a solder bridge, see [the USB stick](usb-player.md#usb-player-experimental)). *Not FAT32*: format it FAT32 with a Master Boot Record. |
| A song from the stick stops every few seconds | `buffering: The file comes too slowly` in the Streamer log: on an ESP32-S3 a WAV 5.1 / 7.1 or a 7.1 at 24-bit is too heavy; convert it to FLAC (16-bit for 7.1), or use an ESP32-P4 Streamer. |
| A TAS5805M speaker is silent, its tile red | Its Amplifier card says why; the log lines and fixes are in [TAS5805M amplifier → Troubleshooting](tas5805m-amplifier.md#troubleshooting). A speaker with a DAC in a TAS5805M build: choose **I2S DAC + amplifier** on its card. |
| A test from the Streamer is too loud or too quiet | On Calibration & Room EQ: the **level for all speakers** for Calibrate and Test ([Test level](calibration.md#test-level)), a speaker's **Measurement level** on its card for its sweeps ([Measure](calibration.md#measure)); on a TAS5805M speaker also its level on the Amplifier card |
| No log or no flashing over the Streamer's USB port | An ESP32-S3 Streamer's console is on its **UART** port; the native USB port is the USB player's. The ESP32-P4's console is on its USB-C. |

Every board streams its log to `http://<board-ip>/logs`. Useful lines:

| Line | Where | Meaning |
|---|---|---|
| `FWD set_format AAC 48000 Hz …` | Streamer | an Apple TV instruction forwarded to the speakers |
| `RELAY rx … \| buffered … KiB, flushed … pkts, paced … ms \| … RELAY tx Front:live …` | Streamer | audio in from the sender and out to each speaker; how much waits in the buffer, frames dropped by a FLUSH, how long sending was held back |
| `RT RELAY data … pkts -> N speakers \| NACK …` | Streamer | realtime audio and retransmit requests |
| `control connection from …` / `speaker … joins at this FLUSH` | Streamer | a speaker connected / started playing |
| `two-way clock owns UDP 319/320 ...` | Streamer | the standalone Apple clock owns the PTP transport |
| `master ... announces itself from <ip>` | Streamer | a device that is its own PTP master talks to the Streamer |
| `master ...: new clock ..., measured at the master <ip> (the sender itself / the sender relays it, N steps)` | Streamer | which device gives the time; `waiting for it to announce itself` until the master talks to the Streamer |
| `line ready epoch 1: N exchanges, 1 fit points ...` | Streamer | the line started from the first second whose best exchange is fast |
| `apple_clock: ready epoch ... floor RTT ... seconds +N -M ... steps ... jumps ... Delay_Req ... answered ...` | Streamer | clock line, RTT floor, used/unused seconds, steps of Apple's clock, line restarts, exchange counters |
| `TIME apple_clock ready=1 epoch=... rate=... (TSF)` | Streamer | the published Apple line mapped onto TSF and sent to the speakers |
| `TIME tsf fit 64 samples ... rms ... locked=1` | speaker | local TSF fit quality and external clock state |
| `PLAYOUT START ... first audio N ms after anchor` | speaker | measured startup wait; the status task may print the event later |
| `ROLE: Surround speaker (follows the Streamer)` | speaker | boot banner of the speaker firmware |
| `connected to Streamer …` | speaker | the control link is up |
| `CMD start_buffered: ESP_OK, audio port …` | speaker | a forwarded instruction run locally |
| `sender time from the Streamer: gm=…` | speaker | the speaker has the Apple TV's clock |
| `audio_status: AAC \| 48000 Hz \| … sync=+0.06ms \| i2s=-51ppm …` | speaker | playback, its sync error and I2S correction |
| `NOW PLAYING \| AAC-LC \| 48000 Hz \| 24-bit (F24) \| 7.1 (8ch) \| Front Right (R)` | speaker | the channel actually played (an Apple TV's 8 channels are its 5.1.2 render) |
| `stereo sources: silent (role Centre (C))` | speaker | what this role plays from a stereo song |
| `MC CPU … avg …% of one core` | speaker | decoding time per frame |
| `strm_usb: drive mounted at /usb: 8.1 GB, …` | Streamer | the USB stick is in and read |
| `strm_player: track 2 of 5: usb:/Music/…` / `gapless on into track 3` | Streamer | the player's queue |
| `PLAYER playing … (1.18x real time) \| read … decode … encode … send …` | Streamer | the player keeps up when it runs above 1x; where the time goes |
| `PCM CRC-32 of 10 s from 0.000 s …` | Streamer | a checksum of the decoded samples, to compare with the file (bit for bit) |
| `PLAYING buffered ALAC … one channel (player lane, both slots)` | speaker | the speaker plays its own channel from the Streamer's player |
| `AMPLIFIER: TAS5805M build` / `TAS5805M found at 0x2D` | speaker | a firmware with the TAS5805M, and the amplifier answered ([TAS5805M amplifier](tas5805m-amplifier.md#put-it-into-the-system)) |
| `test chirps at -24 dBFS peak (Test level -18.0)` | Streamer | a Calibrate chirp and the level it played at |

For deeper debugging enable **AirPlay Logs and Diagnostics → Log every RTSP
request and response** in `menuconfig` on the Streamer (verbose; turn it off
afterwards).
