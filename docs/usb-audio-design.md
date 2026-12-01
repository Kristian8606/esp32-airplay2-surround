# USB sound card: design notes

How the Gateway's USB sound card works and why, for whoever changes
`main/gw_uac.c`, `main/gw_uac_src.c` and `main/usb_audio/gw_tusb_config.h`.
How to use it with REW is in [calibration.md](calibration.md#set-up-with-rew).

The card is experimental: tested on an ESP32-P4 with macOS. Windows, Linux
and the S3 Gateway are untested.

## The USB port: drive or sound card

The port is either the USB player's drive (the default) or a sound card,
never both. The mode is kept in NVS and the Gateway **restarts into it**
(about 5 s); at start it runs either the drive's stack (`usb_host`, MSC) or
TinyUSB. Switching live would need TinyUSB to stop cleanly, which is not
reliable; a restart is simple and frees the drive's memory in sound-card
mode. The restart ends an AirPlay session, and the page says so before it
switches. The speakers' protocol does not change.

## TinyUSB with our own descriptor

The card is TinyUSB's UAC2 audio class (`espressif/esp_tinyusb`, which
carries TinyUSB 0.21) with our own descriptor, after TinyUSB's
`uac2_speaker_fb` example. `main/usb_audio/gw_tusb_config.h` switches the
audio class on through `CFG_TUSB_CONFIG_FILE`.

Espressif's ready `usb_device_uac` component is not used: it has one rate
fixed at build time, no deinit, and its guide says one build cannot serve
both Windows and Linux.

The feedback endpoint: TinyUSB 0.21 sends UAC2 feedback as 16.16 in 4 bytes
also at full speed (`audiod_fb_send`). Windows wants exactly that for every
USB 2.0 device and Linux takes both formats, so no per-OS correction is
needed on the S3 either. (The 10.14 format is only UAC1's.)

## Formats

- **48 kHz only**, stereo, 24 bits (the default) and 16 bits as two
  alternate settings of the interface. One rate means one session to the
  speakers, never reopened for a rate change, and REW measures at 48 kHz.
  44.1 kHz music is resampled by the computer (Core Audio and PipeWire do
  that well; Windows in shared mode resamples in its mixer anyway).
- **16 bits** stay for REW's Java drivers, which send 16 bits, and for
  Linux programs writing straight to an ALSA `hw:` device, where the format
  must match one offered.
- **To the speakers** always ALAC 48 kHz / 24-bit, as a 48 kHz radio
  stream.
- 96 kHz is not offered: at full speed it is at the limit, and it would
  only add Wi-Fi traffic.

**The S3's USB FIFO.** The S3's controller has 256 words of FIFO RAM for
every endpoint (`dcd_dwc2.c`). 24-bit stereo out (a 178-word RX FIFO) and a
stereo microphone in (74 words) do not fit together; without the
microphone, and on the P4 (1024 words), the output offers 24 and 16 bits.

## Clock

**The Gateway is the master.** The speakers already play by the Gateway's
clock line when a local source plays (`gw_local_src_clock_line`), and the
Gateway sends at the nominal rate by its crystal. The UAC2 asynchronous
feedback endpoint (TinyUSB's FIFO-count method, the FIFO kept at half)
tells the computer the exact rate, so there is no resampling and no sample
is dropped or repeated.

## Delay: the 2 s lead

USB audio arrives in real time, so the lead to the speakers is set at the
start and is the card's delay: **2 s** (`UAC_LEAD_NS`), as long as AirPlay
keeps for real-time audio. Under 0.5 s (`UAC_MIN_LEAD_NS`) the Gateway
pauses and anchors again.

Why not less: the Gateway's link to one speaker sometimes stalls for
1.3–2.2 s on Wi-Fi while the other speakers keep getting audio. With a
0.5 s lead a speaker ran dry (`pcm=0ms`) twice in two minutes; with 2 s one
such stall left 51 ms to spare, and 1 s would not cover it. The relay also
skips frames more than 0.5 s late (`GW_RELAY_LATE_SKIP_NS`), so a slow link
catches up instead of crackling. The stall looks like lwIP's TCP resend
timing, not the Gateway's sending; once it is fixed the lead can come down.

- **Music:** the delay does not matter.
- **Video:** the picture runs ahead; players such as VLC and mpv have an
  audio delay setting.
- **REW:** the delay stays the same for the whole measurement, and REW
  finds the sweep without a timing reference, as through AirPlay.

## No microphone input

The card plays only (`GW_UAC_MIC 0`). With the Gateway's microphone as the
card's input, the P4 lost about 5 of the output's 8000 packets a second
(one packet's jump in a sine, a crackle), because every microframe also
carried the input's packet. Moving TinyUSB to another core did not help,
and DWC2 PTI (`TINYUSB_DWC2_PTI_ENABLE`) stopped the output after about
2.6 s. So REW over USB measures with the computer's own microphone, and a
digital loopback for REW (a second input channel returning the output at
the moment the speaker plays it, which would give REW the absolute delay)
waits for a working input.

## Power: a USB power blocker

On both Gateways the computer's VBUS would meet the board's own 5 V:

- **ESP32-S3 DevKitC:** the pad that gives the drive 5 V on VBUS is
  soldered, so the board's 5 V and the port's VBUS are joined.
- **FireBeetle 2 ESP32-P4** (schematic DFR1172 V1.0, page 3 "USB"): VBUS of
  the high-speed USB-C (U8, USB0) goes straight to VCC_5V; the flashing
  USB-C's VBUS (U5, USB1) goes to VCC_5V through a 1.5 A PTC fuse, no diode.
  U8's CC pins have 5.1 kΩ to ground, so a USB-C computer sees a device and
  gives 5 V.
- **Waveshare ESP32-P4-NANO:** the USB-A port always gives 5 V.

So the computer is connected through a **USB power blocker** (a cable or
adapter without VBUS): the Gateway keeps its own supply and the computer
sees only the data. TinyUSB does not need VBUS to enumerate. A Gateway
powered only from the computer also works. An external USB PHY on GPIOs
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
