# Room EQ: design notes

Why Room EQ measures and calculates as it does. How to use it is in
[calibration.md](calibration.md); this is the reasoning behind it, for
whoever changes the code (`web/roomeq.html`, `main/strm_calib.c`, the
speaker's `cal_chirp.c`).

The rule is **as REW does**: its sweep, its levels, its window, its
smoothing and its EQ steps, taken from REW's own help (`makingmeasurements`,
`measurementlevel`, `graph`, `analysis`, `impulseresponse`, `eqwindow`,
`eqsettings`). A result from Room EQ should look like the same measurement
in REW.

## Why the first Room EQ was not as smooth as REW

The first version was measured against REW on the Centre speaker (bi-amp,
2.5 kHz LR8 crossover, P4 Streamer with its PDM microphone). Five causes,
the biggest first:

1. **Low SNR in the bass.** What counts is the SNR of the **impulse
   response** after deconvolution, per frequency, not "dB above the noise"
   of the whole recording. Measured (the direct sound and the room, 500 ms,
   against 500 ms of noise at the end of the impulse response):

   | Woofer | 31.5 Hz | 63 | 125 | 250 | 500 | 1k | 2k | 4k | 8k |
   |---|---|---|---|---|---|---|---|---|---|
   | −30 dBFS peak, 2.5 s sweep | −1 | 4…5 | 7…16 | 32…37 | 28…33 | 42…59 | 43…60 | 25…43 | 22…39 |
   | −12 dBFS peak | 6 | 29 | 40 | 51 | 50 | 64 | 70 | 41 | 36 |

   Below 125 Hz, where Room EQ has the most to do, 0–40 dB: the filters
   chased noise. The causes were the low level, the short sweep, a quiet
   microphone (−40 to −33 dBFS peak in the recording) and the room's own
   noise (−78 dBFS in the morning, −63 in the evening).
2. **Smoothing.** Ours was 1/12 octave in the bass and 1/3 from 1 kHz, a
   box average; REW's Var is 1/48 below 100 Hz, 1/6 at 1 kHz, 1/3 at
   10 kHz, with a Gaussian kernel.
3. **The window.** We fitted a mix (the room below 350 Hz, the direct sound
   above 700 Hz); REW fits the one measurement it shows, 125 ms left and
   500 ms right, frequency-dependent windowing only if asked.
4. **The microphone.** The INMP441 and the P4 boards' microphones are not
   calibrated; their own response shows up as the speaker's. A calibrated
   USB microphone (UMIK-1) is the real fix and is planned.
5. **The filter fit** already followed REW's steps; what differed was what
   it fitted: the smoothing and the window above.

## What follows from it

| | As built |
|---|---|
| Sweep | exponential, 128k / **256k** (REW's default) / 512k samples at 48 kHz, 1 s of silence between repeats, as REW |
| Level | in dBFS **RMS**, as REW states it (a sine sweep's peak is 3 dB higher); each speaker's own, set on its card and kept on the Streamer ([calibration.md](calibration.md#measure)) |
| Repeats | 1, 2 or 4, averaged in the browser on the complex spectra with each repeat's fractional start (REW: one longer sweep beats more of them) |
| Pink noise | REW's Check levels: 3 s of pink noise at the speaker's level, EQ off; the input's RMS against REW's range (−30 to −12 dB) with REW's colours, and an approximate SPL with a 75 dB target |
| Window | REW's: 125 ms left, 500 ms right, for all frequencies; FDW optional |
| Smoothing | REW's: 1/1 … 1/48 octave, **Var** (also for the EQ), Psy and ERB, a Gaussian kernel on the linear FFT bins approximated by a forward and backward IIR, before the 1/48-octave grid |
| Filters | REW's EQ steps: from the largest deviation from the target, frequency (±10 %), Q and gain optimised, Q up to 5 (10 below 200 Hz with narrow filters), filters under half the flatness target dropped |

Expected gain in SNR from these settings, by REW's rules and the numbers
above: −30 dBFS peak → −12 dBFS RMS about +21 dB, 2.5 s → 5.46 s about
+3.4 dB, two repeats +3 dB. The bass then reaches about 29 dB at 63 Hz and
31–40 dB at 125 Hz: better, still below a calibrated USB microphone.

**Approximate SPL.** The INMP441 reads −26 dBFS at 94 dB SPL, so SPL ≈
dBFS + 120. The boards' own microphones have their own sensitivity.

## Memory

The recording is `int16` in PSRAM, 96 KB a second at 48 kHz, at most 30 s
(`STRM_CAL_RECORD_MAX_S`). A 256k sweep with 1 s of room tail, per driver:
one repeat about 13 s (1.25 MB), two about 26 s (2.5 MB). 512k with more
repeats would not fit an S3 with 8 MB PSRAM, so 512k is limited. The radio
and the USB player free the recording when they start
(`strm_calib_release_recording`).

## Speaker cards on the Streamer

The page keeps a **card** per speaker (`main/strm_roomeq_store.c`): its
measurements, its correction's settings, state and check, as JSON the
Streamer does not read. A measurement keeps only the two responses the page
uses (the room's 500 ms window and the frequency-dependent one), each 499
points of the 1/48-octave grid as 16-bit hundredths of a dB in base64
(exact, as the page rounds to 0.01 dB): about 3 KB a measurement.

| | |
|---|---|
| Where | the S3 with 16 MB: the start of `userdata` (0x920000). The P4: the end of `storage` (0xC20000, 0x3E0000), past the first 3 MB, the most a speaker's firmware image takes there (the speakers' app slot is 0x300000; `strm_fw.c` stops an image before the cards). The S3 with 8 MB: none, the page keeps the cards in the browser. |
| Slots | 8 (`SURROUND_MAX_SPEAKERS`) of 96 KB (0x18000, whole 4 KB sectors): 768 KB. A card for a new speaker takes an empty slot, else the oldest. |
| Header | 64 bytes: magic `RQS1`, version 1, MAC, flags (bit 0: the page saved this speaker's EQ), length, CRC32 of the card, the page's time |
| Write | the card's sectors erased, the card written, the header last: a write cut by a power loss leaves the slot empty, never half a card. A task at priority 2 writes a sector at a time with 20 ms between, through a 4 KB internal buffer. Until it is written a read gets the card from memory. |
| Read | the header and the CRC are checked at the first request; a slot that fails is empty |
| When | the page writes a card after a measurement, on Apply & Save and on a deletion; changes in between stay in the browser until then |

No file system and no change to the partition tables, which only change
over USB.

## Protocol

Protocol 14 (`common/surround/surround_proto.h`): `CAL_PLAY` carries the
sweep's length in ms, its range in Hz, its RMS level in tenths of a dB and
the number of repeats, and a pink-noise kind for Check levels. The speaker
makes the sweep from them, with the same fades as before. The room
calibration's chirps are unchanged. A speaker with another protocol is
updated by the Streamer, as for any version change.
