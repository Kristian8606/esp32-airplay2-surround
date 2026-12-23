# USB sound card: design notes

How the Streamer's USB sound card works and why, for whoever changes
`main/strm_uac.c`, `main/strm_uac_src.c` and `main/usb_audio/strm_tusb_config.h`.
How to use it with REW is in [calibration.md](calibration.md#set-up-with-rew).

The card is experimental: tested on an ESP32-P4 with macOS. Windows, Linux
and the S3 Streamer are untested.

## The USB port: drive or sound card

The port is either the USB player's drive (the default) or a sound card,
never both. The mode is kept in NVS and the Streamer **restarts into it**
(about 5 s); at start it runs either the drive's stack (`usb_host`, MSC) or
TinyUSB. Switching live would need TinyUSB to stop cleanly, which is not
reliable; a restart is simple and frees the drive's memory in sound-card
mode. The restart ends an AirPlay session, and the page says so before it
switches. **USB Audio** under Now playing turns the port into the sound card.
Open **USB Drive** and choose **Use USB for music** to switch it back. Both
actions ask for confirmation. The speakers' protocol does not change.

## TinyUSB with our own descriptor

The card is TinyUSB's UAC2 audio class (`espressif/esp_tinyusb`, which
carries TinyUSB 0.21) with our own descriptor, after TinyUSB's
`uac2_speaker_fb` example. `main/usb_audio/strm_tusb_config.h` switches the
audio class on through `CFG_TUSB_CONFIG_FILE`.

Espressif's ready `usb_device_uac` component is not used: it has one rate
fixed at build time, no deinit, and its guide says one build cannot serve
both Windows and Linux.

The feedback endpoint: TinyUSB 0.21 sends UAC2 feedback as 16.16 in 4 bytes
also at full speed (`audiod_fb_send`). Windows wants exactly that for every
USB 2.0 device and Linux takes both formats, so no per-OS correction is
needed on the S3 either. (The 10.14 format is only UAC1's.)

## Formats

- **44.1 kHz / 16 bit only**, stereo: exactly the format of the realtime
  AirPlay stream the speakers take over UDP (below), so the computer's
  samples reach the speakers unchanged. One rate means one session to the
  speakers, never reopened for a rate change, and REW measures at
  44.1 kHz. 48 kHz sound (films) is resampled by the computer (Core Audio
  and PipeWire do that well; Windows in shared mode resamples in its mixer
  anyway).
- **16 bits** also suit REW's Java drivers, which send 16 bits, and Linux
  programs writing straight to an ALSA `hw:` device, where the format must
  match one offered.
- **To the speakers** a realtime AirPlay stream (type 96): ALAC
  44.1 kHz / 16 bit in 352-sample frames over UDP, as an Apple sender's.
- 96 kHz is not offered: at full speed it is at the limit, and it would
  only add Wi-Fi traffic.

**24 bits.** An earlier version offered 48 kHz at 24 and 16 bits and sent a
buffered stream over TCP (see the delay below). `STRM_UAC_OUT_24` still builds
the 24-bit setting; the sender keeps its top 16 bits. The S3's controller
has 256 words of FIFO RAM for every endpoint (`dcd_dwc2.c`): 24-bit stereo
out (a 178-word RX FIFO) and a stereo microphone in (74 words) do not fit
together.

## To the speakers: realtime over UDP

`strm_uac_src.c` is a local realtime sender, as the web radio is a local
buffered one. It does what RTSP does for an Apple sender's realtime stream
(stream type, format, key, start, client control), then:

- **Audio:** each ALAC frame, sealed as AirPlay does (ChaCha20-Poly1305),
  goes as one RTP packet over loopback UDP to the Streamer's realtime relay
  (`strm_rt_relay.c`), which copies it to every speaker.
- **Sync (D7)** every second (every 0.25 s for the first 2 s): which sample
  plays at which time on the Streamer's clock line, the line TIME carries
  while the card holds the speakers (marked realtime, so the speakers'
  realtime receivers take it). The playout latency is 0: the lead is in
  the sync packets.
- **Resends:** a speaker that misses a packet asks for it again (a NACK to
  the Streamer's control port; the relay passes one request per range on).
  The sender keeps its last 256 packets (2 s) and answers each from them.
- A speaker that joins plays at once: realtime needs no FLUSH.

lwIP's loopback queue holds 8 packets (`CONFIG_LWIP_LOOPBACK_MAX_PBUFS`), so
a send that finds it full waits a tick (10 ms) and tries once more.

## Clock

**The Streamer is the master.** The speakers already play by the Streamer's
clock line when a local source plays (`strm_local_src_clock_line`), and the
Streamer sends at the nominal rate by its crystal. The UAC2 asynchronous
feedback endpoint (TinyUSB's FIFO-count method, the FIFO kept at half)
tells the computer the exact rate, so there is no resampling and no sample
is dropped or repeated.

## Delay: the 1 s lead

USB audio arrives in real time, so the lead to the speakers is set at the
start and is the card's delay: **1 s** (`UAC_LEAD_NS`). Should the sender
fall under 0.5 s (`UAC_MIN_LEAD_NS`, samples lost from a full ring), it
skips ahead to 1 s and every speaker leaves the same gap.

Why UDP: the first version sent a buffered stream over TCP, and the
Streamer's link to one speaker sometimes stopped for 1.3–2.2 s on Wi-Fi
(lwIP's resend timeout) while the other speakers kept getting audio; with a
faster TCP timer (`CONFIG_LWIP_TCP_TMR_INTERVAL` 100) still 0.4–1.3 s. That
needed a 2 s lead; 1 s and 0.5 s ran a speaker dry (`pcm=0ms`). Over UDP a
lost packet costs one request and its answer, and the packets after it do
not wait for it. Measured on an ESP32-P4 with macOS and three speakers,
about 10 minutes at 1 s: the speakers' buffer stayed at 790–1000 ms
(`pcm=`), never empty; 48 NACKs, 114 packets sent again, none asked for
too late, no skips.

- **Music:** the delay does not matter.
- **Video:** the picture runs ahead; players such as VLC and mpv have an
  audio delay setting.
- **REW:** the delay stays the same for the whole measurement, and REW
  finds the sweep without a timing reference, as through AirPlay.

## No microphone input

The card plays only (`STRM_UAC_MIC 0`). With the Streamer's microphone as the
card's input, the P4 lost about 5 of the output's 8000 packets a second
(one packet's jump in a sine, a crackle), because every microframe also
carried the input's packet. Moving TinyUSB to another core did not help,
and DWC2 PTI (`TINYUSB_DWC2_PTI_ENABLE`) stopped the output after about
2.6 s. So REW over USB measures with the computer's own microphone, and a
digital loopback for REW (a second input channel returning the output at
the moment the speaker plays it, which would give REW the absolute delay)
waits for a working input.

## Power

Powered only from the computer's USB cable, the Streamer needs nothing else.
With its own supply (a charger or the 5V pin), the computer's 5 V (VBUS)
would meet the board's:

- **ESP32-S3 DevKitC:** the pad that gives the drive 5 V on VBUS is
  soldered, so the board's 5 V and the port's VBUS are joined.
- **FireBeetle 2 ESP32-P4** (schematic DFR1172 V1.0, page 3 "USB"): VBUS of
  the high-speed USB-C (U8, USB0) goes straight to VCC_5V; the flashing
  USB-C's VBUS (U5, USB1) goes to VCC_5V through a 1.5 A PTC fuse, no diode.
  U8's CC pins have 5.1 kΩ to ground, so a USB-C computer sees a device and
  gives 5 V.
- **Waveshare ESP32-P4-NANO:** the USB-A port always gives 5 V.

So with its own supply, the computer is connected through a **USB power
blocker** (a cable or adapter without VBUS): the computer sees only the
data. TinyUSB does not need VBUS to enumerate. The Waveshare ESP32-P4-NANO
always needs the blocker. An external USB PHY on GPIOs
(a separate connector) is not used: it needs soldering and is S3-only.

## REW drivers

From REW's help: on Windows the Java drivers give stereo 16-bit at
44.1–192 kHz, WASAPI exclusive inputs show as "EXCL:" when the device
allows exclusive control, ASIO goes through FlexASIO; on Linux, Java with
ALSA. The timing reference can be a loopback, acoustic, or none; without
one REW still measures the frequency response correctly.

## Sources

- TinyUSB [uac2_speaker_fb](https://github.com/hathach/tinyusb/tree/master/examples/device/uac2_speaker_fb);
  Espressif's [TinyUSB guide](https://docs.espressif.com/projects/esp-iot-solution/en/latest/usb/usb_overview/tinyusb_guide.html);
  [esp_tinyusb](https://components.espressif.com/components/espressif/esp_tinyusb).
- [usb_device_uac](https://docs.espressif.com/projects/esp-iot-solution/en/latest/usb/usb_device/usb_device_uac.html)
  (not used).
- REW: [Soundcard preferences](https://www.roomeqwizard.com/help/help/html/soundcard.html),
  [Getting set up for measuring](https://www.roomeqwizard.com/help/help/html/calsoundcard.html).
