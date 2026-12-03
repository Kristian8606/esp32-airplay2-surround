# ESP32-P4 Streamer: how it works

What is different about a Streamer on an ESP32-P4, and why it is built as it
is. Building and flashing it is in [install.md](install.md#p4-boards). All
of this was checked in Espressif's and DFRobot's code and documents, or
measured on a DFRobot FireBeetle 2 ESP32-P4 (DFR1172).

The P4 has no radio of its own. Its Wi-Fi is the board's ESP32-C6, over
SDIO, through Espressif's ESP-Hosted. That changes three things for the
Streamer: Wi-Fi goes through a co-processor, the access point's beacon timer
(TSF) has to come from the C6, and so does the receive time of Apple's PTP
packets.

## Boards and chip revision

| | FireBeetle 2 ESP32-P4 | Waveshare ESP32-P4-NANO |
|---|---|---|
| Chip | v1.x (the tested boards: v1.3) | v3.x (a tester's board: v3.2) |
| CPU | 360 MHz | 400 MHz |
| Console | USB-C, USB-Serial/JTAG | Type-C, a UART (USB-Serial/JTAG second) |
| Microphone | PDM on the board (CLK 12, DATA 9) | ES8311 codec (I2C SDA 7, SCL 8; I2S MCLK 13, SCLK 12, LRCK 10, ASDOUT 11) |
| C6 | SDIO CLK 18, CMD 19, D0–D3 14–17, reset 54; time pulse C6 GPIO2 → P4 GPIO6 | the same |

The board and the chip revision are picked in menuconfig, in the menu
**Streamer board (ESP32-P4)**. Support for P4 revisions below 3.0 and from
3.0 up is mutually exclusive in ESP-IDF: an image for v1.x does not start
on v3.x and the other way round.

- **v1.x** needs `CONFIG_ESP32P4_SELECTS_REV_LESS_V3` and
  `CONFIG_ESP32P4_REV_MIN_100`; the CPU is then 360 MHz and PSRAM at most
  200 MHz.
- **v3.x**: 400 MHz. A v3.x bootloader at log level Info is 24.9 KB, over
  the 24 KB before the partition table at 0x8000, so its log is at Warning.

ESP-IDF keeps every value sdkconfig already has, so these do not follow a
board change in menuconfig by themselves. `common/cmake/p4_board.cmake`
sets them in sdkconfig before ESP-IDF reads it (the console, the chip
revision, the bootloader log, and on a board change the board's own
microphone), and the root `CMakeLists.txt` stops on a mismatch.

`esp_audio_codec` 2.6 and later refuse a P4 below v3.0 at build time, so the
P4 stays on 2.5 (`main/idf_component.yml`). Only the speakers decode audio;
the Streamer uses the component's ALAC encoder for the radio.

### Pins on the FireBeetle 2

Taken: 6 (the C6's time pulse), 14–19 and 54 (SDIO and the C6's reset),
39–45 (the TF card; its supply group depends on the board), 9 and 12 (the
PDM microphone), 3 (a single-colour LED, not a WS2812), 34–38 (strapping;
37/38 also UART0), 24/25 (USB-JTAG). Free on the headers: 4, 5, 20–23,
31–33, 48–52, and 7, 8, 28–30 when I2C or SPI are not used.

Defaults on the P4: INMP441 SCK 5, SD 4, WS **52** (6 is the time pulse);
sync test pulse **50** (9 is the microphone); the WS2812 output is off by
default (it can go on 33).

## Wi-Fi through the C6

- **ESP-Hosted 3.1.0** on both sides, SDIO 4-bit at 40 MHz. 40 MHz is the
  ceiling: the SDMMC driver divides 160 MHz by a whole number, so 50 MHz
  becomes 40.
- ESP-IDF 6.1 has `esp_wifi_remote` built in; `espressif/esp_hosted` is the
  only extra component, fetched only for the P4.
- On the P4 the `CONFIG_ESP_WIFI_*` buffer options only copy
  `CONFIG_WIFI_RMT_*`; those go to the C6 with `esp_wifi_init()`. Espressif's
  values for P4 + C6 are used: static RX 16, dynamic RX 64, BA TX/RX 32.
- Host power save is off, so ESP-Hosted itself never touches the C6's GPIO2
  line, which the time pulse uses.

**Throughput** (TCP, same place, same access point on 2.4 GHz channel 11,
20 MHz, to a Mac on 5 GHz):

| | Out of the board | Into the board |
|---|---|---|
| ESP32-S3, the Streamer's settings | 8.0–8.2 Mbit/s | 6.9–7.1 Mbit/s |
| P4 + C6, Espressif's settings | 15.1–15.8 Mbit/s | 12.8–13.0 Mbit/s |

About 1.5–2× the S3. Espressif states about 30 Mbit/s in open air; the
difference is most likely the 2.4 GHz air of a home with several
neighbouring networks, which both chips share.

**What works through the C6 unchanged:** every `esp_wifi_*` and
`esp_netif_*` call the Streamer makes (`components/wifi` runs as it is),
scanning, the setup access point with its captive DNS (which needs PSRAM:
its task is created in PSRAM), mDNS, and PTP multicast (Sync, Announce) and
unicast (Delay_Resp) on ports 319/320. **What does not:**
`esp_wifi_get_tsf_time()` is not implemented in ESP-Hosted, and the P4 has
no Wi-Fi MAC of its own.

## MAC address

On the P4 `esp_read_mac(ESP_MAC_WIFI_STA)` fails ("mac type is incorrect"):
ESP-IDF lists Wi-Fi MACs only for chips with Wi-Fi. On chips with Wi-Fi the
station MAC is the base MAC anyway, so the Streamer reads **`ESP_MAC_BASE`**
everywhere (the AirPlay device id, the pairing id, the serial number, the
default name, the PTP clock identity): the same value on the S3, the eFuse
MAC on the P4.

The C6 starts with its own MACs after every reset, so `components/wifi`
gives it the P4's on every start, between `esp_wifi_init()` and
`esp_wifi_start()` (the interface takes its MAC at `STA_START`): the station
gets `ESP_MAC_BASE`, the setup access point `esp_derive_local_mac(BASE)`,
since the two must differ. DHCP then runs with the P4's MAC.

In setup mode the C6's access point comes up about 60 ms after the Streamer
would start the Apple clock, and joining the PTP multicast group fails
without an interface with an address (`EADDRNOTAVAIL`). `main.c` therefore
retries `apple_clock_start()` for up to 10 s.

## Time: the TSF from the C6

The speakers play by the access point's beacon timer, so the Streamer needs
TSF samples. On the P4 they come from **this project's firmware on the C6**
(`coprocessor/c6/`, project `airplay-streamer-c6`), which is ESP-Hosted's standard
co-processor plus four small parts.

### On the C6

- **Clock** (`c6_clock.c`): one GPTimer at 40 MHz (25 ns) from the PLL,
  counting up, never reloaded (54 bits, about 14 years).
- **Pulse** (`c6_pulse.c`): the second GPTimer toggles GPIO2 through ETM
  every half period of `SURROUND_TIME_INTERVAL_MS` (125 ms): a rising edge
  every 125 ms, no CPU involved. A GPTimer alarm switches itself off in
  hardware, so ETM also re-arms it (`GPTIMER_ETM_TASK_EN_ALARM`). The timer
  value at each edge is captured through ETM for nine edges at start;
  after that edge n is `edge0 + n · period`, because every software read of
  the clock overwrites the same capture register. The period is a whole
  number of ticks (5 000 004 or 5 000 006, the auto reload adds a little).
- **TSF** (`c6_tsf.c`): every 125 ms a task reads clock, TSF, clock eight
  times through the documented path (`esp_wifi_get_tsf_time()` from a task,
  about 37 µs through the Wi-Fi task) and keeps the tightest pair. A line
  over the last 16 pairs (2 s) maps the C6's clock to TSF. Reading from an
  interrupt takes an undocumented fast path in the closed library and gives
  no better line, so it is not used. One TSF sample carries about 5.5 µs
  rms; the line brings the TSF at an edge to about 2 µs.
- **PTP receive time** (`c6_ptp.c`): a callback in front of ESP-Hosted's own
  for frames from the air (`eh_cp_set_traffic_tx_cb`, public API) reads the
  clock first, records type, sequence id and source port of every PTPv2
  packet to 319/320, and always passes the frame on unchanged. A watcher
  puts it back if ESP-Hosted re-initialises.
- **Messages** (`c6_link.c`, format in `common/strm_c6/strm_c6_proto.h`) over
  ESP-Hosted's peer data: `HELLO` (name, version, features, clock rate,
  period; also on `HELLO_REQ` from the P4), `TICK` about 1 ms after every
  edge (the edge's clock value and TSF), `PTP` right after each record.

The C6 firmware **never stops on an error** (no `ESP_ERROR_CHECK` outside
NVS and the event loop): a C6 that resets in a loop can no longer be updated
from the P4, only over its test pads with a USB-TTL adapter.

### On the P4

`main/strm_c6_time.c`:

- GPIO6's rising edge → ETM → capture of a 40 MHz GPTimer, read in an IRAM
  interrupt; the same interrupt pairs the GPTimer with `esp_timer` (one
  crystal, so only an offset).
- Edges are numbered as the C6 numbers them and each `TICK` is paired with
  its edge **by number**, not by arrival time: a `TICK` sometimes arrives a
  whole period late.
- A line from the C6's clock to local time over the last 64 pairs (8 s).
- `common/surround/tsf_fit.c` takes its samples from it on a chip without
  Wi-Fi (`!SOC_WIFI_SUPPORTED`); its own logic is the S3's.

Measured: the C6 → P4 line within **7–21 ns rms**; the Streamer's `tsf_fit`
over 64 samples **2.1–2.6 µs rms**. Each speaker's playout error stayed
within ±0.03 ms on average (at most 0.04 ms), the same order as with an S3
Streamer.

### Apple's clock

`apple_clock` has a receive-time hook (`apple_clock_set_rx_time_hook`). On
the P4 it looks up the C6's record of each Sync (by type, sequence and
source) and converts it with the line above, so the Wi-Fi path from the C6
to the P4 (0.1–1.5 ms of jitter) leaves the Sync's time. Without a record
it uses the socket's time, as on the S3. Measured: 573 of 573 Syncs timed
by the C6, the lowest round trip 2.03 ms instead of 2.8–4.1 ms, and the
line's deviation within −0.07 … +0.04 ms instead of −0.34 … +0.11 ms.

`Delay_Req` is timed on the P4, as on the S3: the C6's transmit-done
callback only sees the already encrypted 802.11 frame and cannot tell which
packet it was.

## The C6's firmware

The DFRobot board ships with an old ESP-Hosted slave (0.0.6, two 1.5 MB OTA
partitions). The P4 Streamer carries this project's C6 image
(`coprocessor/c6/prebuilt/`, built by `coprocessor/c6/update_prebuilt.sh`)
and installs it itself (`main/strm_c6_fw.c`):

- The C6 is recognised by its `HELLO`: ESP-Hosted 3.1.0's
  `esp_hosted_get_coprocessor_app_desc()` fills in only the host's own
  version and never asks the C6. The factory firmware sends no `HELLO`.
- No `HELLO` within 20 s, or another name or version than the image carried:
  OTA over SDIO (`begin`, `write` in 1400-byte pieces, `end`, and `activate`
  for a C6 from 2.6 on), about 9–10 s for 1.15 MB, then the P4 restarts
  itself. (When the C6 restarts, SDIO drops and ESP-Hosted would otherwise
  abort the P4.)
- At most three tries per image, counted in NVS; a power-on or the reset
  pin starts the count again, the Streamer's own restarts do not.
- The settings page (`/settings`) has an **Update** button for the C6
  (`/api/c6`), shown only on a P4 Streamer.
- A power cut during the update is harmless: OTA writes the other partition
  and switches only at the end. The factory bootloader starts the new
  image.

## Memory and flash

- 16 MB flash, `partitions_esp32p4.csv`: two 6 MB firmware slots and 3.9 MB
  `storage` for the speaker firmware.
- The relay buffer for Apple's stream is 8 MiB on the P4 (4 on the S3), and
  the Streamer announces 8 MiB of buffer to Apple (6 on the S3)
  (`AIRPLAY_STREAMER_RELAY_RING_MIB`, `AIRPLAY_STREAMER_ADVERTISED_BUFFER_MIB`).
- The Streamer's own OTA checks the image's chip id against the build's
  (`CONFIG_IDF_FIRMWARE_CHIP_ID`): an S3 image is refused on a P4 and the
  other way round.

## The FireBeetle 2's microphone

PDM receive exists only on I2S0. On a P4 below v3.0 the I2S clock defaults
to the crystal, and PDM at 48 kHz needs a 24.576 MHz MCLK from a source at
least twice as fast ("sample rate is too large"), so the Streamer takes the
APLL. The hardware PDM-to-PCM filter gives 16-bit PCM with a 35.5 Hz
high-pass. Its polarity is the INMP441's.

## Recovering a C6

Only needed if a C6 firmware no longer starts: a 3.3 V USB-TTL adapter on
the C6's test pads on the back (`ESP32C6_RX`, `TX`, `GND`, `3V3`, `RST`,
`IO9/BOOT` to GND while resetting for download mode), then `esptool`.
DFRobot's guide and factory image:
[ESP32-C6 Firmware Update Guide](https://wiki.dfrobot.com/dfr1172/docs/21646).

## Sources

- ESP-IDF v6.1: `esp_hw_support` (`mac_addr.c`, the P4's revision options),
  `esp_wifi/remote`, the GPTimer and GPIO ETM drivers.
- [esp_hosted](https://components.espressif.com/components/espressif/esp_hosted)
  3.1.0: `docs/design/performance.md`, `docs/migration.md`, the co-processor's
  `eh_cp.h`.
- DFRobot: [wiki](https://wiki.dfrobot.com/dfr1172/),
  [schematic](https://dfimg.dfrobot.com/wiki/21103/DFR1172_firebeetle-esp32-p4r32-development-board_schematics_V1.0.pdf).
