# USB player: design notes

How the Streamer's own player works and why, for whoever changes
`main/strm_player*.c`, `main/strm_relay.c` (lane mode), `main/strm_usb.c` and
`web/player.js`. How to use it is in [usb-player.md](usb-player.md).

Options: `CONFIG_AIRPLAY_SURROUND_PLAYER_STREAMS` (the speakers' side, on by
default), `CONFIG_STREAMER_USB_PLAYER` (the player) and
`CONFIG_STREAMER_USB_PLAYER_USB` (the USB drive). Without them the Streamer
and the speakers build as if the player did not exist.

"Mono" below means **one channel: the one of the speaker's role** (only R,
say), not a mix. The speaker writes it to both of its outputs, as its RIGHT
route writes R to both today; full range or bi-amp go on from there.

## The idea: one lane per role

The player is a sender of its own, like the web radio: it takes the
speakers, keeps its own clock line, encrypts and sends a buffered AirPlay
stream (type 103) through the relay's loopback. What is new is that it
sends **one lane per role**: every speaker gets **only its own channel**,
bit for bit where the file allows, instead of the whole stream.

- Lane = role, because the player's internal order `L R C LFE Ls Rs Lrs Rrs`
  is the order of `aac_speaker_t` (`-1` mono mix, `0` L … `7` Rrs).
- Two speakers with one role (two subwoofers) get the same lane. The Wi-Fi
  carries the sum of the lanes, not N copies of the stream.
- A board with two speakers has a lane of its own with both channels, one
  per pair of roles (`surround_pair_roles`): the front pair, both surrounds,
  a surround and the Top of its side.
- A channel without a speaker is not sent; a speaker whose role has no
  channel is not started. In a pair's lane a missing channel is silence, and
  the lane is not sent when both are missing.

### What each role plays

`common/surround/surround_route.h` (`surround_role_signal`) holds the table:

| Role | Stereo file | 5.1 file | 7.1 file |
|---|---|---|---|
| L / R | L / R, bit for bit, ALAC at the file's depth | L / R | L / R |
| C | not started | C | C |
| LFE | `0.5(L+R)`, ALAC 24 | LFE, with the LFE gain | same |
| Ls / Rs (Surround) | not started | Ls / Rs (BL/BR in a 5.1 FLAC) | Ls / Rs (BL/BR) |
| Lrs / Rrs (Top) | not started | not started | Lrs / Rrs (SL/SR) |
| Mono mix | `0.5(L+R)`, ALAC 24 | mean of the non-LFE channels, ALAC 24 | same |

- A mono file: M to L and R, and M to the subwoofer and the mono mix
  (`0.5(M+M) = M`), all bit for bit.
- A 7.1 file is laid out as an Apple TV sends 7.1 (its 5.1.2 render): the
  rear pair on Surround, the side pair on Top, bit for bit (the Apple TV
  plays the sides about 3.5 dB lower).
- Only 1, 2, 6 (5.1) and 8 (7.1) channels; other layouts are skipped with a
  message.
- `0.5(L+R)` is exact in 24 bits for a 16-bit file; for a 24-bit file half
  of the lowest bit is rounded (−144 dBFS). The subwoofer stays 24-bit:
  rounded to 16 it would save about 0.35 Mbit/s and lose at most ½ LSB.

### Lane formats and the speaker

The speaker picks the format of every packet by its SSRC. The player's
formats are a table of their own (`common/surround/surround_player_formats.h`),
never announced to Apple: ALAC 44.1/16, 44.1/24, 48/16 and 48/24, one or
two channels, 352 samples a frame. SSRC `0x50ssrrbb`: `0x50` ('P'), the
source (`01` a stereo or mono file, `81` a 5.1/7.1 file; `02` and `82` with
two channels), the rate in kHz, the bits. The speaker looks in it only when
the SSRC is not Apple's, and decodes one channel into both outputs.

With two channels bits 4-5 of the source byte are the pair (`02`, `12`,
`22`, `32`; `82` ... `b2`). Slot 0 is always the pair's lower role, also when
the outputs are swapped: the speaker takes each output's slot by its role
(`apply_player_route`). A block of another pair, sent before a change of
role, therefore gives silence and never another speaker's channel; the same
for a one-channel block on a board that now has two speakers.

A lane of a 5.1/7.1 file (`0x81`, `0x82`) is handled like a 5.1/7.1 AAC block: no
stereo route by role (C and the surrounds play) and the LFE gain on the
subwoofer. It is decided per block, so a file change cannot play one block
with the other file's flag.

`SURROUND_MSG_SET_ALAC_CONFIG` carries the encoder's 24-byte
ALACSpecificConfig; the speaker uses it only for a one-channel decoder whose
frame length, depth, channels and rate match, and otherwise its own
`make_cookie()` (pb/mb/kb 40/10/14, maxRun 255), which already matches the
player's encoder.

Protocol 13 comes with `CONFIG_AIRPLAY_SURROUND_PLAYER_STREAMS`: a speaker
that cannot play the lanes does not join a Streamer that sends them, and
gets the Streamer's firmware through FW_UPDATE.

### Lanes in the relay

- **One relay, one buffer, one index.** The player writes one sub-frame per
  lane for every RTP frame, all with the same seq and rtp. FLUSH, pacing,
  hold, joining midway and the stall drop are the relay's usual ones.
- **The lane is in the RTP header**: the CC field (byte 0, low 4 bits) =
  role + 2 (mono mix 1, L 2, R 3, C 4, LFE 5, Ls 6, Rs 7, Lrs 8, Rrs 9),
  or a pair's: L + R 10, Ls + Rs 11, Ls + Lrs 12, Rs + Rrs 13; 0 = to all
  (`surround_lane`). The speaker reads only the 23-bit seq of that word and the
  cipher authenticates bytes 4..11, so the frame reaches the speaker
  unchanged, with no copy and no new format.
- **Lane mode is only for the Streamer's own sender** (`strm_relay_set_lanes`,
  fixed at accept, cleared by `strm_relay_stop`). Apple's connection is
  never in lane mode.
- A speaker gets its frames gathered with `sendmsg`; other lanes' frames are
  skipped at once (`lane_skip`), so a speaker without a lane neither holds
  the buffer's tail nor counts as late.
- **Nonce:** one key and one 8-byte counter across all lanes, so every
  sub-frame has a unique nonce.
- The speaker's lane comes from `strm_audio_target_t.lane`; a role change, or
  a change between one and two speakers, moves the relay to the new lane at
  once. The speaker would still play the old lane up to the lead (up to
  20 s), so the player waits 1 s for more speakers and then seeks to where
  the speakers play (`PL_RESEEK_DELAY_US`).

### Senders

`main/strm_local_src.h` keeps `yield`, `clock_line` and `stop` of the radio
and the player in one place; `strm_proxy.c`, `strm_speakers.c` and
`strm_calib.c` call it. Each local sender stops the other before it takes the
speakers, and any Apple sender takes them from either.

## The encoder: a light ALAC of our own

`esp_alac_enc` (esp_audio_codec 2.6.2) costs 12–15 % of a core per mono
lane, 121 % for eight lanes at 48/24. The player uses its own light encoder
instead (`main/strm_bench_alac_lite.c`): a standard ALAC stream with a fixed
predictor order (4), one pass, the adaptive coefficients carried from frame
to frame, 24 bits coded as Apple's reference encoder does (the low byte
uncompressed, the predictor on the top 16 bits). It follows Apple's
reference decoder (`unpc_block`, `dyn_decomp`, Apache 2.0).

Measured on the S3 Streamer (240 MHz, `-O2`), mono, music:

| | esp_alac_enc | light, order 4 | Size (both) |
|---|---|---|---|
| 44.1/16 | 944 µs = 11.8 % | **495 µs = 6.2 %** | 0.50 Mbit/s |
| 48/16 | 937 µs = 12.8 % | **498 µs = 6.8 %** | 0.54 |
| 48/24 | 1092 µs = 14.9 % | **525 µs = 7.2 %** | 0.93 |
| 8 lanes 48/24 | **121 %** of a core | **57 %** | 7.39 |

Every frame decodes bit for bit with `esp_alac_dec` and the speaker's
cookie, and with Apple's decoder (`afconvert`) on a Mac, a real song
included. Against `afconvert -d alac` (4096-sample frames) the light one is
2–4 % larger, with 352-sample frames.

With the light encoder 7.1 at 48/24 fits the CPU (about 57 % for the
encoders, plus the file's decoder); the limit is the Wi-Fi: **7.4 Mbit/s in
real time**, with little room to catch up.

## Reading files

**Containers.** Own parsers, no `esp_extractor`:

- **WAV**: PCM and WAVE_FORMAT_EXTENSIBLE, 16/24 bits (also 24 in 32),
  44.1/48 kHz and higher; the channel mask sets the order (5.1 `0x3F` or
  `0x60F`, 7.1 `0x63F`).
- **FLAC**: STREAMINFO for the layout, ID3v2 skipped. The player cuts the
  frames itself (a frame ends where the next valid header starts and the
  CRC-16 before it is right) and feeds `esp_audio_dec` one frame at a time:
  the simple decoder's parser lost very small frames (digital silence,
  14 bytes each). Channel order as the FLAC spec: 6 = FL FR FC LFE BL BR,
  8 = FL FR FC LFE BL BR SL SR.
- **M4A** (`strm_player_m4a.c`): its own index from `moov` wherever it is (up
  to 4 MiB): stsd (the ALAC cookie, AAC's AudioSpecificConfig from esds,
  MP3), stts, stsc, stsz, stco/co64, mdhd. Each sample goes straight to
  `esp_audio_dec`; AAC gets an ADTS header from the player. ALAC 5.1 is
  C L R Ls Rs LFE; 8 channels are C Lc Rc L R Ls Rs LFE, with Lc/Rc (7.1's
  rears) to Ls/Rs and Ls/Rs (its sides) to Lrs/Rrs (Apple's `afconvert`
  drops the rear channels of a 7.1 ALAC, so 7.1 ALAC is experimental).
- **MP3 and AAC (ADTS)**: the simple decoder. MP3's Xing/Info tag gives the
  exact length and the seek TOC. 5.1/7.1 AAC is refused: the channel order
  of `esp_aac_dec` is not checked.
- Recognised by the first bytes after ID3v2: `fLaC`, `ftyp`, ADTS sync,
  MPEG sync, else WAV.

**Seeking.** WAV to the frame; FLAC by SEEKTABLE and an interpolating search
checked by `flac_frame_at` (sync, header CRC-8, channels and depth), landing
up to 0.5 s early and dropping the rest; M4A to the sample (stts, then
stsc/stco/stsz); MP3 by TOC or bitrate and AAC by bitrate, approximate. A
seek flushes the speakers as Apple's FLUSHBUFFERED does and anchors again;
RTP time and seq go on.

**Gapless.** The next track with the same rate, depth and channels goes on
in the frame being filled, in the same stream and anchor, with no empty
sample. AAC's encoder delay and padding come from iTunSMPB or the edit list;
`esp_mp3_dec` removes MP3's itself. A track of another format waits for the
speakers to play out, then a new stream starts.

**Hi-res.** 88.2/96 kHz ÷2 and 176.4/192 kHz ÷4 (two stages) to 44.1/48 kHz
(`strm_player_decim.c`): half-band Kaiser filters (β 11.2), 87 taps for
96→48, 155 for 88.2→44.1, 35 for the first ÷4 stage; flat within
0.0001 dB to 20 kHz, aliasing into 0–20 kHz below −109.7 dB. The result is
calculated, so its lanes are ALAC 24. 44.1/48 kHz files pass untouched.

**Tags and covers** (`strm_player_tags.c`): FLAC Vorbis comments and PICTURE,
ID3v2.3/2.4 (text from Latin-1, UTF-16 and UTF-8; not v2.2 or
unsynchronisation), M4A `ilst`. Without an embedded cover, `cover.jpg`,
`folder.jpg` or `front.jpg` (also upper case and `.png`) from the folder.
Covers over 2 MB are not shown.

**Playlists.** `.m3u` and `.m3u8`, read as UTF-8: `#` lines skipped,
relative entries from the playlist's folder, `/path` from the drive's root,
`\` to `/`, `file://` removed; missing files on the drive are left out.
Up to 500 entries in the queue.

## Tasks and memory

- **Core 0, `strm_player_dec`:** reading, M4A/FLAC frames, decoding, encoder
  delay and seek trimming; the hi-res filters for FLAC, WAV, MP3 and AAC.
- **Core 1, the player** (next to lwIP and the relay): the channels to
  lanes, the hi-res filters for ALAC, the encoders, sending. The decoder on
  core 1 next to Wi-Fi was slower (7.1 ALAC 0.95× real time), hence the
  swap.
- Between them a 512 KB FreeRTOS message buffer in PSRAM, in pieces of up
  to 8 KB. Sub-frames go to the relay in 8 KB chunks: one `send()` per
  600-byte sub-frame with `TCP_NODELAY` woke the relay for every segment and
  held the player at 1.27× real time.
- The USB file source reads up to 1 MB ahead in its own task (512 KB when
  PSRAM is short).
- Both busy tasks rest one tick a second, so the idle tasks run and the
  task watchdog stays quiet. FreeRTOS runs at 100 Hz on the Streamer, so a
  short wait is at least one tick (`pdMS_TO_TICKS(<10)` is 0).
- ESP-IDF 6.1's `vStreamBufferDeleteWithCaps` frees the buffer twice, so the
  reader's stream buffer is static (`xStreamBufferCreateStatic`).

## Lead and Wi-Fi

The speaker holds 6 MiB of compressed audio (`ap2_buffered_fifo`), about
54 s of a mono 48/24 lane, so the speaker does not limit the lead; the
Streamer's Wi-Fi does (about 8–9 Mbit/s in all). Start-up and a seek fill
the lead at up to 2× real time.

| | |
|---|---|
| Start | 1 s on the P4, 2 s on the S3 (`PL_START_DELAY_NS`) |
| Lead | up to 20 s (`PL_MAX_LEAD_NS`); 8 s when the lanes carry over 4 Mbit/s in all (`PL_MAX_LEAD_BUSY_NS`) |
| Too little lead | under 250 ms: pause and anchor again, as the radio |
| Resume after a pause | 1 s ahead |

| Stream to one speaker | Mbit/s on the wire |
|---|---|
| mono 44.1/16, music | 0.50 |
| mono 48/24, music | 0.93 |
| mono 48/24, worst case (uncompressed frames) | 1.20 |

## The USB drive

- `espressif/usb` and `usb_host_msc`, fetched only with
  `CONFIG_STREAMER_USB_PLAYER_USB`. `strm_usb.c` installs the USB host once,
  with MSC as its client; a FAT32 drive mounts on `/usb` when plugged in and
  is released when pulled, without a restart (the player stops first if it
  plays from it).
- **FAT32 only.** ESP-IDF 6.1's FatFs has `FF_FS_EXFAT 0` with no Kconfig;
  exFAT would need a copy of the `fatfs` component.
- File names are UTF-8 (`CONFIG_FATFS_API_ENCODING_UTF_8`); hubs are
  enabled (`CONFIG_USB_HOST_HUBS_SUPPORTED`, not tried).
- **S3:** USB OTG and USB-Serial/JTAG share one PHY (GPIO 19/20), so with the
  drive the console is on UART0 and flashing goes over the UART port or OTA.
  The P4 has a separate high-speed port.
- **Speed on the S3** (full speed): about **1.05 MB/s = 8.4 Mbit/s**
  sequential, whatever the read size; a random 4 KiB read 23 ms on average,
  51 ms at most. Enough for FLAC up to 7.1 48/24, not for a 7.1 48/24 WAV
  (9.2 Mbit/s). The player warns about a file over 6 Mbit/s and says it
  will stop to buffer over 8 Mbit/s; it plays it anyway.

## The web page

`web/player.js`, served by `strm_player.c` at `/player.js` and included by
`speakers.html` next to `radio.js` (404, and the page as before, without the
player). `GET /api/player` gives the state, the track, tags, cover id, queue
and per-lane traffic; `POST /api/player` takes `play` (a URL, a list or a
playlist), `add`, `next`, `prev`, `jump`, `pause`, `resume`, `seek`, `stop`
and `volume`; `GET /api/player/files?path=…` lists a folder (up to 400
entries, folders first, hidden and `._` files left out);
`GET /api/player/cover?id=N` gives the cover. With a 5.1/7.1 file
`/api/speakers` adds each speaker's channel and label
(`strm_player_lane_status`), since a lane's format does not say which channel
it is. For a pair the label says which of the two the file has.

## Measuring

- `CONFIG_STREAMER_PLAYER_BENCH` (`main/strm_bench.c`, off by default): about
  20 s after boot one task times the ALAC encoders, one and two channels, and
  prints `BENCH` lines.
- The player logs a CRC-32 of the first 10 s of decoded PCM, and of 10 s
  after every seek (`pcm_crc10` in `/api/player`). The same CRC from Apple's
  decoder on a Mac proves a file plays bit for bit: WAV, FLAC, ALAC, from
  HTTP and from USB, after seeks and across a gapless join.
