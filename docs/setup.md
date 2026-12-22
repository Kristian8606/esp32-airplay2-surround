# Setup

[← Back to the README](../README.md)

From the first start to a tuned system: Wi-Fi and names, where each speaker
goes and what it plays, the subwoofer, Apple Home and the Wi-Fi signal. What
every card and button on the pages does: [Settings](web-pages.md).

- [First start](#first-start)
- [Speaker positions](#speaker-positions)
- [What each speaker plays](#what-each-speaker-plays)
- [Subwoofer and bass](#subwoofer-and-bass): the crossover, the fronts' high-pass, the LFE and the polarity
- [Apple Home (HomeKit)](#apple-home-homekit)
- [Wi-Fi signal](#wi-fi-signal): what the speaker tiles' signal means

## First start

1. **Connect every board to Wi-Fi.** A new board opens the access point
   **`ESP32-AirPlay-Setup`**. Join it with a phone or laptop; the setup page
   opens by itself (or go to `http://192.168.4.1/`). Choose your network,
   enter the password, **Connect to WiFi**.
2. **Name the boards.** Find each IP address in your router (or the serial
   log), open `http://<board-ip>/` (on the Streamer **⚙ Settings**, or
   `http://<streamer-ip>/settings`) and set its name (**AirPlay Device Name**
   on the Streamer, **Speaker Name** on a speaker). The
   Streamer's name is what the Apple TV shows; clear speaker names
   (*Front Left*, *Centre*, …) make the speakers page easy to read.
3. **Speakers connect by themselves.** A speaker finds the Streamer on the
   network and shows up on the Streamer's speakers page; there is nothing to
   switch on.
4. **Give every speaker its role.** Open the Streamer's page
   `http://<streamer-ip>/` (the speakers page), pick a role, level and delay
   for each speaker, **Save**.
   One board can also drive **two speakers**, one on each amplifier output:
   *Surround Left + Surround Right*, *Surround Left + Top Left* or
   *Surround Right + Top Right*. Each has its own level, delay and EQ, and
   is calibrated by itself.
5. **Choose the Streamer on the Apple TV.** Open Control Center, select the
   **AirPlay / audio output** icon and tick **only the Streamer**. The speakers
   are not listed there; they follow the Streamer.
6. **Play** something in surround (a film, or an Apple Music Dolby Atmos
   track). The speakers page shows what every speaker plays right now, e.g.
   *AAC · 48 kHz · 24-bit · 5.1.2 · plays: Front Left*. That format is what the
   Apple TV really sends: if it shows *Stereo*, the track or app offered only
   stereo.

> [!TIP]
> **Open the Streamer by name.** It answers on mDNS to `http://<name>.local/`,
> so you need no IP, and the address stays when the router gives it another
> IP. **⚙ Settings → System → Address by name** shows it as a link.
> - The name is the Streamer's AirPlay name: Latin letters and digits stay,
>   every run of anything else becomes one `-`, and case does not matter
>   (*ESP32 Streamer-5B4E* → `http://ESP32-Streamer-5B4E.local/`). A name
>   with no Latin letter or digit falls back to `esp32-airplay-xxxxxx`.
> - A new name takes effect after a restart.
> - Works on a Mac, iPhone, iPad, Windows 10/11 and Linux (with Avahi); some
>   Android phones only find the IP.
> - Speakers have no such name (they only look for the Streamer): open them
>   by IP.

> [!TIP]
> A speaker that joins or restarts during a film stays silent until the next
> **skip or seek** (the Apple TV then restarts the stream at a point every
> speaker can start from). During screen mirroring it joins at once.

## Speaker positions

| Position | Where to put it | Notes |
|---|---|---|
| Front Left / Right (L / R) | ~30° left / right of the screen | main pair; music and effects |
| Centre (C) | above or below the screen | most of the dialogue |
| Subwoofer (LFE) | anywhere low, often near a corner | the low-frequency effects channel; with stereo, the L+R mix |
| Surround Left / Right (Ls / Rs) | beside or a little behind the listener, ~100–120° | the surrounds of 5.1 and Atmos, and 7.1's rear channels |
| Top Left / Right (Ltm / Rtm) | on the ceiling, above or a little in front of the listener, or high on the side walls | the Atmos heights and 7.1's side channels (the Apple TV sends both as 5.1.2); silent with 5.1. Without ceiling speakers, place them beside the listener, ~90° |
| Mono mix | anywhere | every channel except LFE in one speaker; uses the most CPU |

> [!IMPORTANT]
> With 5.1 / 5.1.2 the **Subwoofer** plays only the LFE channel (the extra bass
> effects of films), **not** the bass of the other speakers. There is no bass
> management, so the front speakers should reproduce reasonable bass on their
> own. With music the LFE channel is often silent; with films it is busy.
> With stereo the subwoofer does take the fronts' deepest bass
> ([Subwoofer and bass](#subwoofer-and-bass)).

## What each speaker plays

| Source | Front L / R | Centre | Subwoofer | Surround / Top | Mono mix |
|---|---|---|---|---|---|
| **5.1.2** (Dolby Atmos and 7.1, as the Apple TV sends them) | own channel | own channel | LFE channel | Surround: the surrounds (7.1's rears); Top: the heights (7.1's sides) | all except LFE |
| **5.1** (films, series) | own channel | own channel | LFE channel | Surround L/R; Top silent (Atmos heights come from the surrounds) | all except LFE |
| **Stereo** (music, YouTube) | left / right | silent | mix of L and R | silent | mix of L and R |

With stereo the subwoofer plays the bass below its crossover and the front
pair hands that bass over to it; with 5.1 and 5.1.2 every channel plays full
range and the subwoofer plays the LFE channel direct. How and why:
[Subwoofer and bass](#subwoofer-and-bass).

## Subwoofer and bass

The subwoofer has four bass settings of its own: **Bass** at the bottom of
its tile on the speakers page opens them in a window, with a short note
under each, and its **Save** applies them at once. The **Bass** row of the
tiles shows what is in use. The Streamer passes them on to the other
speakers where needed, so nothing has to be set on the fronts.

### Crossover (stereo)

With a stereo source (AirPlay music, the radio, the USB player) the
subwoofer plays the mix of left and right, **(L+R)/2**, below this
frequency: **80, 100, 120** (the default) or **150 Hz**, or **Off** when the
subwoofer's own amplifier has a low-pass. The filter is a Linkwitz-Riley of
24 dB/octave (LR4), the same kind an AV receiver uses.

Pick about **1.5 times the lowest frequency your fronts play well**: 80 Hz
(the THX choice) for fronts that reach down to about 50 Hz, 100–120 Hz for
small bookshelf speakers, 150 Hz only for very small ones, since above about
100 Hz you start to hear where the subwoofer is. Do not also add a low-pass
on the subwoofer's own EQ page, or the bass is cut twice.

### Front speakers (stereo)

What the front pair (and a **Mono mix** speaker) does with the bass below
the crossover.

**High-pass at crossover** (the default) gives them the matching LR4
high-pass at the same frequency, as an AV receiver does for speakers set to
"small". Below the crossover the bass now comes from the subwoofer alone.
At the crossover both filters are −6 dB, and because they are the same kind
they add up **flat and in phase**: the sum is 0 dB at every frequency. A
bonus: the fronts' woofers no longer move for the deepest bass, so they
play cleaner and can go louder.

**Full range** keeps all the fronts' bass and the subwoofer adds to it. This
is for large fronts where the subwoofer should only help, but the two
overlap: below the crossover the bass is doubled (up to +6 dB, boomy), and
near the crossover the subwoofer's filter has turned its phase so far that
the two partly cancel (a hole of about −7 dB).

The fronts go back to **full range by themselves**, with a 20 ms crossfade
and no click, when there is nothing to hand the bass to: while no subwoofer is connected (or it has been silent for
about 4 s, for example switched off), while its crossover is **Off**, and
while a 5.1 / 5.1.2 source plays. The **Bass** row of every front tile says
what it does now and why (*High-pass 80 Hz*, *Full range · no subwoofer*,
*Full range (5.1/5.1.2)*).

With the high-pass the deepest bass comes from one speaker instead of three.
If the bass now seems weaker, turn up the subwoofer's amplifier, or turn the
fronts' **Level** down a little.

### 5.1 and 5.1.2: the LFE plays direct

With a film every speaker plays its own channel full range, and the
subwoofer plays the **LFE** channel (low-frequency effects: explosions,
rumble) **without the crossover**. The film's mix already limits the LFE to
120 Hz, so a crossover would add nothing but delay, and at 80 Hz it would cut
the top of the effects away. The subwoofer's tile shows *LFE direct, no
crossover* while it plays.

**LFE gain (5.1/5.1.2)**: 5.1 and 5.1.2 mix their LFE channel 10 dB lower than
the other channels, and a receiver adds those 10 dB back. **+10 dB** is the
standard; 0 or +5 dB for less rumble. Stereo is never boosted, and a limiter
keeps boosted peaks from clipping.

### Polarity

**0°** or **180°**. The subwoofer often stands farther from you than the
fronts, or its amplifier adds a few milliseconds of its own. Then, around
the crossover, its bass arrives up to half a wave late and cancels the
fronts' instead of adding to them: the bass around the crossover sounds thin.
**180°** turns that cancelling into adding.

To choose, sit in your usual place with music that has a steady bass line,
switch between 0° and 180° (Save after each), and keep the one where the
bass around the crossover sounds fuller. Polarity applies to everything the
subwoofer plays, films too.

With the microphone, Calibration & Room EQ finds both for you: **Step 3,
Subwoofer and front speakers** measures the fronts and the subwoofer and proposes the
subwoofer's delay and polarity that make them add up in phase around the
crossover. It proposes a change only when it is sure; otherwise it says
the seat is unclear and changes nothing. When the subwoofer is late even
at 0 ms, the other speakers get more delay instead. **Measure together**
then plays a sweep to the fronts and the subwoofer at once, as music, to
check that the result holds in playback. It also measures the
subwoofer's level against the fronts together and sets it, or says how
far to turn its amplifier up. Calibrate keeps that timing afterwards, and
it holds for films too
([Subwoofer and front speakers](calibration.md#subwoofer-and-front-speakers)).
Switching the polarity in the **Bass** window by hand ends that alignment,
as a new crossover does; align again in Room EQ afterwards.

**Room EQ** measures each front with its high-pass, and its target rolls off
with it, so it never boosts the bass the subwoofer now plays; the subwoofer
is measured through its crossover the same way
([Room calibration](calibration.md)).

## Apple Home (HomeKit)

Add the Streamer as a speaker in **Apple Home** to see artwork for the current
music or video and control playback and volume. The surround system appears
as **one accessory**, with every speaker keeping its assigned channel.

HomeKit support, setup code, manufacturer and artwork advertising can be
configured under **AirPlay Receiver** in `idf.py menuconfig`.

<table>
  <tr>
    <td align="center" width="50%">
      <a href="../images/homekit-streamer.jpg"><img src="../images/homekit-streamer.jpg" alt="ESP32 Streamer in Apple Home with film artwork, playback and volume controls" width="300"></a>
      <br><sub>The Streamer in Apple Home</sub>
    </td>
    <td align="center" width="50%">
      <a href="../images/homekit-player.jpg"><img src="../images/homekit-player.jpg" alt="Apple Home speaker view showing artwork and playback controls" width="300"></a>
      <br><sub>Artwork and playback controls</sub>
    </td>
  </tr>
</table>

## Wi-Fi signal

Every speaker tile on the speakers page shows the access point's signal as
that speaker hears it: bars beside its state and a **Wi-Fi** row with the
value in dBm (closer to 0 is stronger). It is refreshed every few seconds.

| Signal | Shown as | What it means |
|---|---|---|
| −55 dBm and stronger | **strong**, 4 green bars | plenty of room |
| −55 to −65 dBm | **good**, 3 green bars | fine for every stream |
| −65 to −72 dBm | **fair**, 2 yellow bars | plays, but short pauses are more likely; move it a little closer if you can |
| below −72 dBm | **weak**, 1 red bar | gaps are likely; move the speaker or the access point |

The speakers play from a buffer (the USB player keeps about 20 s ahead), so
a short pause on Wi-Fi is usually not heard. If the
Streamer's log shows *its connection took no audio for … ms* again and again
for one speaker while its signal is good, the Wi-Fi channel is likely
crowded by nearby networks: setting the access point's channel to **Auto**,
or to a free one of 1, 6 or 11, usually helps.
