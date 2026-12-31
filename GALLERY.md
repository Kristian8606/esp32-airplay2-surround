# Gallery

[← README](README.md) · [Two speakers from one board](#two-speakers-from-one-board) · [Speaker hardware](#building-a-speaker) · [Room EQ](#room-calibration-and-room-eq) · [Apple Home](#apple-home)

## The system

![AirPlay Streamer showing 5.1.2 playback and eight speaker positions](images/streamer-overview.png)

*The Streamer's web interface with example data.* In this 5.1.2 layout,
six ESP32-S3 boards drive eight speakers. Each surround shares a board
with the Top speaker on the same side.
[See the two-output controls](docs/setup.md#two-speakers-on-one-board)

The map uses **TL** and **TR** for Top Left and Top Right. Apple TV can
send an eight-channel **5.1.2** render over AirPlay. The file player
also supports **7.1** files from USB and NAS.
[How the channels map](docs/technical.md#channels)

<a href="images/now-playing-airplay.png"><img src="images/now-playing-airplay.png" alt="Now playing with a song from AirPlay: the cover, title, artist, album, format and playback controls" width="100%"></a>

*A song from AirPlay on a stereo system.* The page shows its title, artist
and album, and with an ESP32-P4 Streamer its cover too.

## Two speakers from one board

One ESP32-S3 with a two-channel amplifier plays the whole front pair.
[How to set it up](docs/setup.md#two-speakers-on-one-board)

<table>
  <tr>
    <td align="center" width="35%">
      <a href="images/front-pair-tile.png"><img src="images/front-pair-tile.png" alt="Tile of a board that plays Front Left and Front Right from AirPlay, each output with its own level and delay" width="100%"></a>
      <br><sub><b>One tile for the board:</b> what it plays, its live sync, and level and delay for each output</sub>
    </td>
    <td align="center" width="65%">
      <a href="images/front-pair-eq.png"><img src="images/front-pair-eq.png" alt="EQ page of the same board: the heading with both roles and their outputs, and a card with level, curve and 24 bands for each speaker" width="100%"></a>
      <br><sub><b>The EQ page of the same board:</b> the heading stays at the top, and each speaker has its own level, 24 filters and mute button</sub>
    </td>
  </tr>
</table>

## Concept illustrations

The Streamer is currently a development board controlled in the browser.
The enclosure and display below are planned. These illustrations use
the earlier 7.1 labels. Use the [placement guide](docs/setup.md#speaker-positions)
to position your speakers.

<a href="images/stream.png"><img src="images/stream.png" alt="Concept for a future Streamer enclosure and display" width="100%"></a>

<table>
  <tr>
    <td align="center" width="50%">
      <a href="images/airplay-surround-dark.png"><img src="images/airplay-surround-dark.png" alt="ESP32 AirPlay 2 Surround 7.1" width="100%"></a>
      <br><sub>Home cinema concept in a dark room</sub>
    </td>
    <td align="center" width="50%">
      <a href="images/airplay-surround-light.png"><img src="images/airplay-surround-light.png" alt="Surround setup around a TV" width="100%"></a>
      <br><sub>Audio travels over Wi-Fi from the Streamer to the speaker boards</sub>
    </td>
  </tr>
</table>

## A speaker with a TAS5805M

<table>
  <tr>
    <td align="center" colspan="2">
      <a href="images/speaker-amplifier-card.png"><img src="images/speaker-amplifier-card.png" alt="A speaker's page with its Amplifier card: TAS5805M at I2C 0x2D in Play, PVDD 12 V, no faults, the mode Normal or Full gain, the level at 70 % = -11.5 dB, 7.8 V peak, 3.9 W into 8 ohm, BTL woofer and tweeter" width="100%"></a>
      <br><sub><b>The Amplifier card</b> on a speaker with a TAS5805M: its state and I2C address, PVDD, faults, the mode (Normal or Full gain), the level like an amplifier's level pot (dB, peak voltage, power into the speaker), BTL or PBTL and the modulation</sub>
    </td>
  </tr>
  <tr>
    <td align="center" colspan="2">
      <a href="images/streamer-amp-problem.png"><img src="images/streamer-amp-problem.png" alt="A speaker's tile on the Streamer's speakers page with a red border: Amplifier problem, the speaker is silent, Set amplifier" width="360"></a>
      <br><sub><b>An amplifier problem</b> on the Streamer: the speaker's tile turns red, says the speaker is silent and links to its Amplifier card</sub>
    </td>
  </tr>
</table>

## The Streamer's speakers page

The earlier screenshots below show album art, playback and diagnostics.
Some use the old name **Gateway** and **RL/RR** labels. For today's
controls and layout, see the [current interface](#the-system).

<table>
  <tr>
    <td align="center" colspan="2">
      <a href="images/speakers-page-airplay.png"><img src="images/speakers-page-airplay.png" alt="Speakers page while AirPlay plays: Now playing with the album artwork, format, controls, and the room map with the front pair playing" width="100%"></a>
      <br><sub><b>AirPlay plays:</b> the sender's artwork (ESP32-P4 Streamer), the format, play/pause, skip and volume that go to the Apple device, and the room map with the speakers that play</sub>
    </td>
  </tr>
  <tr>
    <td align="center" colspan="2">
      <a href="images/speakers-page.png"><img src="images/speakers-page.png" alt="Speakers page in the Warm theme: an album from the USB stick playing with its cover, and the room map" width="100%"></a>
      <br><sub><b>Music from the USB stick:</b> cover, title and album, bit for bit to the front pair</sub>
    </td>
  </tr>
  <tr>
    <td align="center" width="50%">
      <a href="images/speakers-page-tiles.png"><img src="images/speakers-page-tiles.png" alt="One tile per speaker: role, level, delay and live sync" width="100%"></a>
      <br><sub><b>One tile per speaker:</b> role, level, delay and live sync</sub>
    </td>
    <td align="center" width="50%">
      <a href="images/player-library.png"><img src="images/player-library.png" alt="USB player Library: folders and FLAC files, Play folder and + to the queue" width="100%"></a>
      <br><sub><b>The USB player's Library:</b> the stick's folders and files, <b>Play folder</b>, <b>+</b> to the queue</sub>
    </td>
  </tr>
  <tr>
    <td align="center" width="50%">
      <a href="images/player-bar.png"><img src="images/player-bar.png" alt="Violet theme: the player with a FLAC album, its format chips and the stream each speaker gets" width="100%"></a>
      <br><sub><b>Violet theme:</b> the player with its format chips (<i>FLAC 44.1/16 · bit for bit</i>) and the ALAC stream each speaker gets</sub>
    </td>
    <td align="center" width="50%">
      <a href="images/speakers-page-room.png"><img src="images/speakers-page-room.png" alt="Violet theme: room map and speaker tiles with sync, I2S correction, buffer and TSF quality" width="100%"></a>
      <br><sub><b>Live status of every speaker:</b> what it plays, sync, I2S correction, buffer fill and clock quality</sub>
    </td>
  </tr>
</table>

## Room calibration and Room EQ

<table>
  <tr>
    <td align="center" colspan="2">
      <a href="images/speakers-page-calibration-5.png"><img src="images/speakers-page-calibration-5.png" alt="Room calibration: distance, delay and level of five speakers measured from the seat" width="100%"></a>
      <br><sub><b>Room calibration:</b> five speakers measured from the seat with the Streamer's microphone, distance, delay and level each</sub>
    </td>
  </tr>
  <tr>
    <td align="center" width="50%">
      <a href="images/roomeq-page.png"><img src="images/roomeq-page.png" alt="Room EQ page: measured response of a 2-way speaker, its target and the expected result" width="100%"></a>
      <br><sub><b>Room EQ:</b> a 2-way speaker's response, its target and the filters for its woofer and tweeter</sub>
    </td>
    <td align="center" width="50%">
      <a href="images/speakers-page-calibration.png"><img src="images/speakers-page-calibration.png" alt="Room calibration without a microphone: every speaker played its chirps, nothing measured" width="100%"></a>
      <br><sub><b>Without a microphone:</b> every speaker still plays its chirps, so you hear that each one works</sub>
    </td>
  </tr>
</table>

## Set up with REW

<table>
  <tr>
    <td align="center" width="50%">
      <a href="images/rew-window.png"><img src="images/rew-window.png" alt="The Set up with REW window: output AirPlay to the Streamer, the room map with the speakers FL and FR, EQ while measuring, Close and Exit REW mode" width="100%"></a>
      <br><sub><b>Only the speaker you click plays:</b> REW on a Mac measures it through AirPlay; a bi-amp speaker also by driver</sub>
    </td>
    <td align="center" width="50%">
      <a href="images/rew-filters.png"><img src="images/rew-filters.png" alt="Filters from REW for Front Right, both outputs: the pasted REW filter file, Load .txt, the table of PK filters and the curve they make" width="100%"></a>
      <br><sub><b>REW's filters straight to the speaker:</b> paste the export or load the file, check, Apply</sub>
    </td>
  </tr>
</table>

## Apple Home

<table>
  <tr>
    <td align="center" width="50%">
      <a href="images/homekit-streamer.jpg"><img src="images/homekit-streamer.jpg" alt="The Streamer in Apple Home with artwork, playback and volume controls" width="300"></a>
      <br><sub><b>The whole system as one speaker</b> in Apple Home</sub>
    </td>
    <td align="center" width="50%">
      <a href="images/homekit-player.jpg"><img src="images/homekit-player.jpg" alt="Apple Home speaker view with artwork and playback controls" width="300"></a>
      <br><sub><b>Artwork and playback controls</b> from the Home app</sub>
    </td>
  </tr>
</table>

## Building a speaker

<table>
  <tr>
    <td align="center" width="50%">
      <a href="images/wiring-max98357a.png"><img src="images/wiring-max98357a.png" alt="ESP32-S3 + MAX98357A I2S amplifier + speaker" width="100%"></a>
      <br><sub><b>The simplest speaker:</b> ESP32-S3 + MAX98357A I2S amplifier + one driver</sub>
    </td>
    <td align="center" width="50%">
      <a href="images/pcm5102a-connections.svg"><img src="images/pcm5102a-connections.svg" alt="ESP32-S3 to PCM5102A DAC and a two-channel amplifier" width="100%"></a>
      <br><sub>PCM5102A line outputs to an amplifier. See the <a href="docs/hardware.md#option-b--dac--any-amplifier">bi-amp setup</a> for a woofer and tweeter.</sub>
    </td>
  </tr>
</table>

Wiring is in [docs/hardware.md](docs/hardware.md), building and flashing in
[docs/install.md](docs/install.md).
