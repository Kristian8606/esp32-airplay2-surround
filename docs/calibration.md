# Room calibration and Room EQ

[← Back to the README](../README.md)

Everything measured with the Streamer's microphone is on one page,
**Calibration & Room EQ** (`/roomeq`, **Open** on the Speakers page), from
the top:

- **Levels and delays**: one level for all speakers, **Test** and
  **Calibrate**, every speaker's distance, delay and level from your seat
  ([Room calibration](#room-calibration)); under it, folded, the
  [settings](#settings);
- **EQ for each speaker**: a card for each speaker with its own measurement
  level, its measurements, its correction and its check ([Room EQ](#room-eq));
- **Subwoofer and front speakers**: the subwoofer's delay, polarity and
  level ([Subwoofer and front speakers](#subwoofer-and-front-speakers)),
  shown with a subwoofer and a front speaker.

The order of the work: each speaker's EQ first, then Calibrate (the EQ
changes a speaker's level), and the subwoofer last. The long explanations
are behind each panel's **?**.

The Speakers page sums it up in one line: how many speakers have their EQ
saved from here, when Calibrate was last applied, and in yellow every
speaker whose EQ changed since.

### Settings

Folded under Levels and delays, its line says what is set:

| | |
|---|---|
| **Microphone** | the Streamer's own, named as it was built (the INMP441, the FireBeetle 2 P4's PDM microphone or the Waveshare P4-NANO's on its ES8311; menuconfig picks the board's own by default), trusted up to 16 kHz; or a calibrated flat one, up to 20 kHz. The approximate dB SPL under Pink noise is shown with the INMP441 only, whose sensitivity is known. |
| **Test mic** | checks the microphone and shows the room noise; −60 dBFS or quieter is good. Music may keep playing meanwhile. |
| **Graphs** | smoothing, window and vertical range of every graph on the page, kept in this browser |
| **Sweep** | the range, length and repetitions of every measurement ([Measure](#measure)) |
| **Storage** | where the measurements are kept ([below](#where-the-measurements-are-kept)); **Delete all** deletes every speaker's |

**Room EQ on/off**, at the top of the page, turns every speaker's EQ on or
off until it restarts, to hear the difference. Nothing is saved, and a
bi-amp speaker's crossover stays on. Measure with it on.

### Where the measurements are kept

On a Streamer with room for them (an ESP32-P4, or an S3 with 16 MB of
flash) each speaker has a **card** on the Streamer: its measurements, its
correction's settings (target, limits, locked filters), its state and its
check. Every browser, a phone's too, shows the same cards. A Streamer with
8 MB of flash has no room: the cards stay in the browser that measured, and
the settings say *in this browser only*.

The Streamer writes a speaker's card after a measurement, on **Apply &
Save** and when measurements are deleted, so dragging the target line or
ticking a box writes nothing to its flash. Changes in between stay in this
browser and go with the next write. A card holds about 96 KB, some 30
measurements; when it is full its oldest measurements go first (those not
ticked before the others, then older checks), and the card says which.
The writes go a sector at a time with pauses, so music keeps playing.

Measurements kept by the earlier version of this page in a browser: with
the Streamer's store, **Move this browser's measurements to the Streamer**
(under Settings) puts each speaker's on its card, and only then removes them
from the browser; without it, they become that browser's cards by
themselves.

## Room calibration

**Levels and delays**, at the top of the page. An optional **INMP441 microphone** on the
Streamer ([wiring](hardware.md#calibration-microphone)), or the onboard
microphone of a FireBeetle 2 ESP32-P4 (PDM) or Waveshare ESP32-P4-NANO
(ES8311), measures every speaker from your seat and suggests its
**delay** and **level**, in about 8 s per speaker:

1. Put the Streamer with its microphone at your listening seat, at ear
   height (a power bank will do). Keep the room quiet.
2. **Test mic** (under Settings) checks the microphone and shows the room noise; −60 dBFS
   or quieter is good. Music may keep playing meanwhile.
3. **Calibrate**: if the Apple TV is connected, it is disconnected for the
   measurement (the speakers can only chirp between streams); afterwards
   pick the Streamer again as its audio output. Each speaker in turn plays
   four short chirps (300 Hz–8 kHz, 20 ms; the subwoofer 30–150 Hz, 200 ms)
   for its distance, then, except the subwoofer, two 1 s sweeps for its level,
   through its own EQ, so a 2-way speaker's crossover protects the tweeter,
   at the **level for all speakers** ([below](#test-level)): the run never
   makes them louder by itself. A speaker the microphone does not hear
   clearly at it says *Too quiet at … dBFS: raise the level*; one heard,
   but too close to the room noise for a level, *Too quiet for a level (…
   dB over the noise): raise the level*. Raise the scale and Calibrate
   again.
4. The table shows every speaker's **distance**, suggested **delay** (the
   farthest gets 0 ms, the others 2.9 ms per metre they are closer) and
   **level** (the quietest gets 0 dB, the others are turned down to it).
   **Apply to speakers** saves them like a manual edit; **Discard** changes
   nothing. What was measured is applied; a speaker without a delay or a
   level keeps the one it has, and the message names it. Delays and levels
   compare speakers, so each needs at least two full-range speakers
   measured. A speaker left unchanged was set against another reference:
   measure again once it plays clearly.

Without a new result the table shows what each speaker has now: under its
name its distance from the last applied calibration and **▶ Test**, then
its **Delay** and **Level** with **−** and **+** (0.1 ms and 0.5 dB, as on
its tile on the Speakers page). **Test** plays 3 s of pink noise from that
speaker through its EQ, its peaks at the level for all speakers, plus its
own Level: listen to each, and move the scale until all are clearly heard
but not too loud. Like Calibrate, it disconnects the Apple TV. A subwoofer
aligned to the fronts asks first before its delay changes by hand, as that
ends the alignment.

A board that drives **two speakers** has two rows here, two cards below and
two speakers in the REW window, *Amp out L* and *Amp out R*: they are
measured one after the other, and each has its own distance, delay, level
and EQ. What is measured of a speaker goes with its role when the outputs
are swapped. After choosing a pair, calibrate and measure both.

**Last calibration** says when Calibrate was last applied; the time comes
from the browser, and the Streamer keeps it with each speaker's distance.
After **Apply & Save** of a speaker's EQ (from its card, or from REW) the
speaker is marked *EQ changed after the last calibration*, on its card, in
Levels and delays and on the Speakers page, since the EQ changes its level: Calibrate
again. An EQ saved on the speaker's own page is not seen.

### Test level

**Level, all speakers** (the Test level), the scale at the top of Levels and
delays: the level of Test's pink noise, in dBFS RMS like each card's
Measurement level, so the same number sounds as loud in both places.
Calibrate's sweeps play at the same RMS, and never above a speaker's own
Measurement level; its short chirps peak where the noise's peaks do, 12 dB
above its RMS (the Streamer keeps that peak, the Test level). For every speaker; kept on
the Streamer when the scale is let go. **−30 dBFS RMS** by default (−18
peak), −52 to −18. A speaker whose Measurement level was never set starts
at it. Lower is quieter and kinder to small or
strong speakers (a TAS5805M speaker can be much louder than a small
amplifier). It does not set Room EQ's sweeps: each speaker has its own
[measurement level](#measure) on its card. It is relative to each speaker's
full scale, so a speaker turned down on its own page (a TAS5805M at 50 %)
also tests about 6 dB quieter. Every chirp, sweep and noise logs its level
on the Streamer, for example `test chirps at -24 dBFS peak (Test level
-18.0)`.

| In the table | Meaning |
|---|---|
| **± cm** after a distance | how much the four chirps disagree; a few cm is normal |
| **± dB** after a level | how much the two sweeps disagree |
| *Disturbed by a noise: Calibrate again in a quiet room* | a noise covered the sweeps, twice (they are repeated once by themselves): the delay is applied, the level stays |
| *Too quiet for a level (… dB over the noise): raise the level* | the sweeps are under 10 dB above the room noise; its delay is applied, its level stays. Raise the level, turn its amplifier up or measure in quiet |
| *Too quiet (… dB over the noise): raise its Measurement level* | the same, but the speaker's own Measurement level, on its card, is what keeps it quiet |
| *Level clipped: lower the level* | its sweeps reached the microphone's full scale: the delay is applied, the level stays |
| *Too quiet at … dBFS: raise the level* | the chirps did not stand out of the noise at the level set, or fewer than three of the four agree on the travel time within 0.5 ms |
| *Not heard clearly (match …, spread … ms)* | the speaker is well above the noise, so louder would not help, but its chirps do not agree or do not look like the one played: something stands close to the microphone or in the way, or a noise came in between; measure again |
| *Clipped at … dBFS: move the microphone away from it* | the recording reached full scale, which makes the level read low; the run is not used: lower the level or move the microphone |
| *No sound at … dBFS: check its cable, or raise the level* | the chirp's shape is not found and it is under 6 dB above the room noise: left unchanged |
| *No other level to compare with: level unchanged* | it is the only full-range speaker with a level |
| *Only … of 4 chirps placed in the recording* | the speaker's chirp times could not be placed on the recording (TSF or microphone timing); louder would not help |
| *Hint: the chirp came back inverted* | + and − may be swapped (or a 2-way speaker's tweeter is wired so); only a hint, nothing is changed |
| *Subwoofer: level and delay by ear* | its low chirp gives a delay, but no level |
| *Subwoofer: kept aligned with the fronts* | it was aligned in Room EQ ([Subwoofer and front speakers](#subwoofer-and-front-speakers)): its delay follows the fronts' new ones instead of its chirp |
| *Subwoofer: aligned, kept (no front measured)* / *(not every front measured)* | the same, but not every front was measured this time (the offset is to all of them): its delay stays; measure again |
| *Subwoofer: aligned, kept (needs … ms, over 50)* | keeping the alignment would take a delay over the 50 ms limit: nothing moves |

Two runs in a quiet room should agree within a few centimetres and about
0.5 dB; if they do not, measure again before applying.

**Apply** checks the delay and level reported back by each speaker. A
speaker that did not take its settings stays pending, and its line says
why: not connected or not ready (**Apply** again once it is back), playing
another role now (**Calibrate** again), or no confirmation (**Apply**
again). **Discard** drops what is still pending.

How it measures:

- **Travel time without cables.** A speaker plays its chirps when it can
  and reports when each one left it, on the access point's TSF (its output
  latency included); the Streamer timestamps its recording on the same TSF.
  The difference is the sound's travel time.
- **The direct sound, not an echo.** The arrival is the first correlation
  peak within 12 dB of the strongest one: the direct sound always comes
  first, while a reflection off a wall can be louder.
- **One disturbed chirp is left out.** A chirp whose travel time is far
  from the others' (a door, a cough) does not count; three of the four
  must agree within 0.5 ms.
- **Level in the middle band:** two exponential sweeps (1 s each), compared
  from 500 Hz to 2 kHz, every octave counting the same, with the first
  100 ms of the room. Lower, the room's modes and a small speaker's missing
  bass would count; higher, where the speaker and the microphone point. Bass
  and treble are the EQ's work, so set each speaker's EQ first. The noise is
  read from the same recording, when the room has died down, and taken out.
- **Tested in a simulated room** (the real `strm_calib.c` on a computer, with
  noise, reflections, a 2-way crossover, a loose cable, a door slam and a
  clipping microphone): distances within 1 mm, a reflection up to 12 dB
  louder than the direct sound ignored. The level, on the measured responses
  of two real speakers in a room, is within 0.1 dB.
- **Every speaker's run is in the log** (`strm_calib`): level played, chirps
  found, travel time, level, dB above the noise, recording peak, match.

*No signal from the microphone: check its wiring* means the Streamer clocks
the microphone but reads a constant value: check VDD → 3V3, GND, L/R → GND
(otherwise it sends on the other channel), SD → GPIO 4, SCK → GPIO 5,
WS → GPIO 6 (GPIO 52 on the P4). Without a microphone signal the speakers still play their
chirps one after another (so you hear that each one works), and the table
says nothing was measured.

<a href="../images/speakers-page-calibration-5.png"><img src="../images/speakers-page-calibration-5.png" alt="Room calibration panel after a run with the microphone: distance, delay and level of five speakers, all on the same firmware" width="100%"></a>

*A run with the microphone: five speakers of a 5.1 setup measured, their
distances, delays and levels ready to apply.* Without a microphone signal:

<a href="../images/speakers-page-calibration.png"><img src="../images/speakers-page-calibration.png" alt="Room calibration panel after a run without a microphone: every speaker played its chirps, nothing measured" width="100%"></a>

## Room EQ

**EQ for each speaker.** The same microphone measures each
speaker's **frequency response**, and Room EQ corrects it with the
speaker's EQ. It works as [REW](https://www.roomeqwizard.com) does: the
same measurement, the same smoothing, the same kind of target and filters.

Each speaker has a **card**. On its left: the speaker's role, name and
type (full range, bi-amp or subwoofer); its state (*Not measured*,
*Measured*, *Calculated · not applied*, *Applied · not saved* or *EQ
saved*, with the check's deviation from the target); a yellow *EQ changed
after the last calibration* when it applies; its Level, Delay and Distance;
a bi-amp speaker's outputs now (delay, polarity, crossover) and the last
measurement. Then its **Measurement level** with **−**, **+** and
**▶ Pink noise**; **1 2 3 4**, which measure at those positions; and
**Calculate**, **Apply**, **Apply & Save** and **Measure with EQ**, the
next step highlighted. **More** holds **Target and filters** for this
speaker alone, **Export for REW** and **Delete**: its measurements, its
correction and the Room EQ filters on the speaker (saved; its own high-
and low-pass bands, crossover, delays and polarity stay), after asking.
On its right: its graph, the measurements under it with their tick boxes,
and its filters.

The chips above the cards jump to a speaker's card; their dot has the
colour of its state. A speaker that is not connected keeps its card, grey,
to look at. One measurement runs at a time: the other cards say which
speaker is measuring. After a reload every card calculates its correction
again from the same measurements, saved or not as it was, with its check,
when it comes into view.

### Measure

**Measurement level**: the level of this speaker's sweeps, in dBFS RMS as
REW states it (a sweep's peak is 3 dB higher), kept on the Streamer for
each speaker; until set, the level for all speakers ([above](#test-level)).
**−** and **+** move it a
dB at a time (−40 to −3). **▶ Pink noise** plays 3 s of pink noise at it
with the speaker's EQ off, as REW's Check levels: listen, and turn it up
or down. Under it, what the microphone heard: its RMS level against REW's
range (−30 to −12 dBFS), the headroom to full scale (red under 6 dB), how
far it is above the room noise and, with an INMP441, an approximate SPL
(REW aims at about 75 dB SPL at the seat). The noise's peaks are about
12 dB above its RMS, so it plays at most at −12 dBFS RMS (louder, its
peaks would clip at the speaker); a higher level is measured at −12 and
the result scaled up, marked "estimated". Neither the sweeps nor the noise
of a speaker are ever louder than its level.

**1 2 3 4** measure at that microphone position (1 is the main seat;
measure two to four positions 40–60 cm apart, they are averaged), always
with the speaker's EQ off; a tick marks the positions measured. Measuring a
position again replaces what it had (each driver of a bi-amp speaker on its
own); a measurement with the EQ on stays apart. To drop one, × beside it in
the list under the graph; untick it to keep it without using it. A **bi-amp** speaker is measured as chosen
beside them:

- **Each driver**: the tweeter, then the woofer, the other output silent;
- **Both together**: as it plays, through its crossover;
- **All three**: each driver and both together, in one run.

A subwoofer is swept from 15 to 300 Hz. A measurement that clips stops
with an error.

#### Sweep

The rest of REW's measurement dialog, under **Settings → Sweep**, for every
speaker:

| Setting | |
|---|---|
| **Start / End (Hz)** | the range to measure; the sweep runs from half the start to twice the end, as REW's (10 Hz – 21 kHz at most). A subwoofer is always 15–300 Hz. |
| **Length** | 128k (2.7 s), **256k** (5.5 s, REW's default) or 512k (10.9 s) samples. Each doubling gives almost 3 dB less noise. |
| **Repetitions** | 1, 2 or 4 sweeps, averaged as REW does (almost 3 dB less noise per doubling; one longer sweep is better than more of them). |

**Export for REW** (**More**) saves the speaker's last measurement's impulse responses as WAV
files; REW opens them with **File → Import → Import impulse response**, to
compare its own analysis with this one.

#### The graph

The graph as REW draws it: a log frequency scale with every line and
labels where they fit, dB on the left. Move over it for the frequency and
every curve's value; drag across it to zoom in, double-click (or tap twice)
for the whole range. **Smoothing** (under Settings) as REW's: **Var** by
default (1/48 octave below 100 Hz, 1/6 at 1 kHz, 1/3 above 10 kHz), Psy,
ERB, 1/1 to 1/48 octave or none. **Window**: the room (500 ms, as REW) or
the direct sound (FDW). The tick boxes under it choose what is shown and
what the correction uses. Measurements with the speaker's EQ on are
dashed. Once calculated, the graph also draws the target line, the
expected curve and the check. A subwoofer's graph runs from 15 to 400 Hz.
A bi-amp speaker's has two tabs: **Whole speaker** (both drivers together)
and **Drivers** (each driver with its target and the crossover as a line).
The [alignment of the drivers](#bi-amp-drivers) has a tab of its own on
the card.

### Correct

**Calculate** on the card works out the correction from its measurements
with the EQ off (several positions are averaged). Its settings are under
**More → Target and filters**, for this speaker alone: first the target
line and the boost limits, then the target's type and curve and the
filters' settings (for the subwoofer only what applies to its straight
line); the line under the heading sums them up. A bi-amp speaker is
corrected each driver on its own or as the whole speaker (**Bi-amp:
correct**, there too). The correction is calculated as REW's EQ does, on
the room's response (500 ms) with Var smoothing; **Direct sound above 500
Hz** uses the speaker's own sound up there instead.

- **Target type**, as REW's: **Full range** (an LF cutoff and slope; 0 for
  flat), **Bass limited** (the bass management high-pass, 80 Hz at
  12 dB/octave) or **Subwoofer** (20 Hz at 24 dB/octave), with REW's room
  curve on top (**HF fall**, **LF
  rise**). The subwoofer's is a straight line (below). A bi-amp driver's
  target goes through its own crossover. A
  front speaker with the subwoofer's matching high-pass is measured with it
  and its target rolls off with it, so nothing is boosted below the
  crossover.
- **The target line**, as in REW: everything above the dashed line is cut
  down to it; below it a dip is raised by at most **Raise dips by at most …
  each** (REW's individual max boost, +3 dB by default; 0 dB cuts only) and
  **… in all** (the overall max boost): a dip no deeper than the limit each
  is raised to the line, a deeper one (say 4 dB with +3 dB) is left as it
  is, and all filters together raise no frequency by more than the limit in
  all; a narrow dip is not raised. Each dip is judged on its own: it ends
  where the curve comes within half the flatness target of the line, and
  two dips side by side count as two where the curve rises at least the
  flatness target between them. The line reaches over the whole graph, but the two ends
  where the speaker itself rolls off (below its lowest note, above its
  crossover) are never raised: the correction works from where the curve
  first meets the line to where it last does. **Auto** puts it on the
  speaker's typical level in its band (200 Hz – 2 kHz, the subwoofer 35 Hz
  to about 0.7 times its crossover), using only the measured passband. A
  sweep outside the preferred band uses the measured part of the passband.
  The median of its curve sets the level, so its peaks
  (a room mode) do not lift the line and only what sticks out above it is
  cut. **▲ ▼** move it a dB at a time, the number is its level (type
  another); or drag the line on the graph. The line under it is no longer
  a threshold for the peaks alone: the flat part above the line is cut
  too, the whole curve comes down (the speaker plays quieter; Calibrate
  and the subwoofer's Level bring it back). The note under the number says
  how far the line is from that level, yellow from 2 dB under it.
- **Filters**, as REW's filter tasks: flatness target, narrow filters below
  200 Hz, vary max Q above 200 Hz, low and high shelf, match range (under
  **Target and filters**). Filters go where the curve is furthest from the target
  first, then their gain, Q and frequency are optimised; one under half the
  flatness target is dropped. Two peaking filters within 1/12 octave, both
  cuts or both boosts, become one while that leaves the curve within 0.6 dB
  of the flatness target (or of the fit before); a narrow deep one beside a
  wide shallow one stays two.
- **The subwoofer's target is a straight line**: no room curve, no low cut,
  not bent by its crossover. Move it up or down (▲ ▼, or drag it) to choose
  what is cut: every peak above it is cut down to it, a dip below it is
  raised within the limits above (0 dB: cuts only). It corrects from where
  its curve first reaches the line to where it last does, so the roll-off
  below its lowest note and above its crossover is left alone. Its graph
  shows 15–400 Hz.
- The filters are a table under the graph, as REW shows them (#, type,
  Fc, gain, Q), with the speaker's own high- and low-pass bands, which stay,
  in grey (*kept*). A
  ticked **Lock** keeps a filter as it is when you calculate again; the
  others fit around it. The tick in the **Lock** column's head locks (or
  frees) all of that driver's filters at once. Each driver shows its expected deviation from the
  target.
- A bi-amp speaker is corrected **driver by driver** or as a **whole
  speaker** (the measurement of both together; the same filters on both
  outputs, ahead of the crossover).
- **Apply** sends the filters now, **Apply & Save** also keeps them after a
  restart (and writes the card to the Streamer). They replace the EQ bands and levels of the outputs; the high-
  and low-pass bands, crossover, polarity and delay stay.

#### Room EQ or REW: a card's tabs

A card has two tabs, **Room EQ · microphone** and **REW**: the one the
speaker uses comes first, marked *in use*, and opens when that changes;
the other stays behind, a click away. A bi-amp speaker has a third,
**Alignment**: its drivers' delay and polarity
([Bi-amp drivers](#bi-amp-drivers)), the same for either EQ. The Streamer notes where a speaker's
saved EQ came from whenever Room EQ or the REW window saves it (an EQ
saved on the speaker's own page is not seen).

- **REW:** the filters from REW on the speaker (each output's bands, its
  own high- and low-pass marked *own*, its level) and their curve, with
  **Set up with REW** to import new ones, which replace them. Without any:
  how to get them.
- **Room EQ · microphone:** everything above, to measure with the
  Streamer's microphone.

Only one of the two is ever on the speaker:

- Filters from REW saved: Room EQ's measurements here (those made before)
  and its correction go; the REW tab comes first.
- Room EQ's **Apply** or **Apply & Save** over REW's filters replaces them
  on every output (an output the correction does not set keeps only its
  own high- and low-pass); the Room EQ tab comes first and the REW tab
  says there are none. Measurements made in the Room EQ tab while REW was
  in use stay until then.

#### Check

**Measure with EQ** measures the speaker as it plays, at the position it
was last measured at, when you choose (a bi-amp speaker in one run, each
driver and both together). After **Apply** or **Apply & Save** it is the
correction's check. The graph draws
the measured curve dotted over the curve before, the target and the
expected curve; a bi-amp speaker's both drivers together are green, in the
Whole speaker tab, against the target they should add up to. Under the
filters, for each driver: how far the measurement is from the target, and
how far from what was expected. More than 1 dB from the expected curve
gives a warning: the microphone moved, the room was noisier, or a setting
changed. The card's state then says *EQ saved · checked ±… dB*. Afterwards
run **Calibrate** in Levels and delays, as the correction changes the speaker's
level.

### Bi-amp drivers

In a bi-amp speaker's **Alignment** tab, next to **REW** and **Room EQ ·
microphone** on its card, **Measure for alignment** sweeps the woofer, the
tweeter and both together in one run, as the speaker plays now (its EQ,
crossover, polarity and delay on), with the Streamer's microphone: after
the EQ, whether it came from REW or from Room EQ (the EQ changes the
drivers' phase). It always plays one 5.5 s sweep each, 20 Hz to 20 kHz,
whatever the measurement settings at the top of the page (those are for
the EQ), so it always fits in one run. Each sweep is placed on one time
base from the time the speaker played it, to a fraction of a sample (it
repeats within about ±5 µs from one microphone position).

The tab has the speaker's **Measurement level** above the button: the same
single level as on its Room EQ tab, so changing it on either tab changes
both. **▶ Pink noise** plays 3 s at that level, as loud as the sweeps will
be, and shows what the microphone heard.

<a href="../images/roomeq-alignment.png"><img src="../images/roomeq-alignment.png" alt="The Alignment tab of a bi-amp centre speaker, crossover 2.5 kHz LR8: Measure for alignment, the graph of the sum now, with the proposal and measured together around the crossover, and the result: the woofer's sound arrives 0.03 ms before the tweeter's" width="100%"></a>

*The Alignment tab of a bi-amp centre speaker (2.5 kHz, LR8) after Apply &
Save: the woofer's sound arrived 0.03 ms before the tweeter's, so the
woofer got 0.03 ms; the dotted line is the sum measured together
afterwards.*

How it decides, from the **direct sound** of each driver only (3 periods of
the crossover frequency, 1 ms at least, before most of the room's
reflections; the floor's comes 1.5 to 2 ms later at a seat):

1. **The polarity comes first**, from each driver's own sound: the woofer in
   the two octaves below the crossover, the tweeter in the two above. Each
   says when it arrives and **which way up** it plays. What the driver itself
   and its EQ do to the phase is worked out from its measured level and left
   out, so an EQ does not look like a reversed driver.
2. **Then the delay**, with the EQ in it, as the speaker plays: the phase of
   the two around the crossover, where both play.
3. The proposal **lines them up**: the earlier driver is delayed, and the
   tweeter is inverted when it plays the other way round, or set back to
   normal when it is inverted and should not be. The final delay of each
   output is between 0 and 2 ms, in 0.01 ms steps.
4. **What is saved now does not change the answer.** Nor does the dip choose
   the polarity: around a steep crossover, half a period later with the other
   polarity adds up just as well there, but not above.
5. In the right polarity and within an eighth of a period (0.04 ms at
   3.3 kHz, up to 0.7 dB) there is **nothing to change**.
6. When the answer is **not clear**, nothing is proposed: the room's noise
   added again, or a shorter or longer piece of the sound, must not give
   another one. The page says whether it is the noise, or the reflections or
   the drivers themselves, and what to do. A driver whose own roll-off or
   resonance is near the crossover stays unclear wherever the microphone is:
   try another crossover frequency.

When both speakers of a pair (front, surround or top) with the same crossover
are measured, they are also compared with each other. Two speakers of the same
model, wired alike, come out the same. Nothing is changed by itself:

- **Left and right differ**: the tweeter, or the woofer, plays the other way
  round in one of them. Check the + and − of the drivers in both.
- **Left and right play opposite**: each speaker is fine on its own, but when
  one pushes, the other pulls, so voices do not stand in the middle and the
  bass is weaker. Swap + and − on both drivers of one of them, or change
  **Invert** on both of its outputs, and measure it again.

The sweep of both together in the same run is shown with the dip it has
around the crossover. It is not judged: the proposal comes from the two
separate sweeps.

The result says it in four lines: the **problem** (the dip around the
crossover, as measured with both playing), its **cause** (the woofer's
sound arriving later or earlier, as if it sat that many centimetres
further back, and/or the tweeter playing the other way round), the
**correction** (which output gets how much delay, whether the tweeter is
inverted) and the **result** (the dip that is left). A table shows each
output's delay and polarity now and after; a graph shows the sum now and
after the correction. The numbers behind it are under *Details*. Nothing changes until **Apply & Save**, which sets
only the delays and the polarity. Changes to the crossover, EQ, routing or
polarity since the measurement require a new sweep. When the polarity is not
the usual one for the slope (LR2 inverted, LR4 and LR8 not), a driver is
probably wired the other way round. Its sweeps do not go on the card, and nothing
else on the card (a check, an EQ measurement) changes the alignment.

**Test**, after **Apply & Save**, plays one more sweep with both drivers
(about 7 s) and draws it over the one from before the correction: two
measured lines, before and after. It judges nothing. Look around the
crossover; higher up the two can differ when the microphone moved a little.

**Measure for alignment** again checks the saved setting: it should say
**Nothing to change**, with the dip that is left.

Put the microphone at the seat, at ear height, away from a chair back or a
table, and do not move it during the sweeps. Each driver's level is judged in its own band (the tweeter
above half the crossover, the woofer below twice it), so a tweeter does not
read quiet for the part of the sweep it does not play.

A measurement that would not fit in one run (more than 6 sweeps, or more
than 28 s of them) is refused before it starts, with what to change.

## Subwoofer and front speakers

For stereo with a subwoofer: the subwoofer's **delay** and
**polarity** that make it add up in phase with the front speakers around
the crossover, as the delay of an AV receiver's subwoofer is set.


1. Do it last: after the speakers' Room EQ and after **Calibrate**, with
   the microphone at position 1, your seat. The line above the panel turns
   yellow while Calibrate is out of date (an EQ changed after the last
   calibration). Its sweeps do not go on the speakers' cards.
2. **Measure for alignment** sweeps Front Left, the subwoofer and Front
   Right (and a Mono mix) one after another, as they play now: their EQ,
   the fronts' high-pass, the subwoofer's low-pass and its polarity. Like
   the drivers of a bi-amp speaker, all are on one time base: each sweep
   from the moment its speaker played it, on the access point's TSF.
3. A sweep plays without the speakers' **Delay** and **Level**, so the page
   adds them. Bass in music is mostly in the middle, so the fronts count as
   they play together.
4. It lines up the fronts and the subwoofer **around the crossover**, as
   REW's impulse alignment does: both through the same band-pass (an LR4
   high-pass and low-pass at the crossover frequency: the fronts get the
   low-pass, and the high-pass too when they play full range; the
   subwoofer the high-pass), each from just before its own sound for three
   periods. Their analytic cross-correlation shows where their energy lines
   up (it has no sign, so no single wave decides) and, from its phase
   there, how far the subwoofer is turned against the fronts: the proposal
   puts it in phase at the crossover frequency on the cycle the energy
   chooses, in the same polarity when that phase is within 90°, else
   turned. With the fronts full range (**Front speakers** off, or the
   crossover **Off**) the proposal also moves the subwoofer as the two
   filters ask, from their exact responses. Within 1/32 of a period (11°,
   0.39 ms at 80 Hz) and in the same polarity is *nothing to change*.

   A second way checks it: the **first wave** of each (a front's direct
   sound peak; where the subwoofer's response first reaches 30% of its
   largest value, less the time its own low-pass takes to rise). The two
   fail differently: a room that rings around the crossover leads the band
   astray, a small first wave or a front's sharp double peak (its tweeter)
   the first wave. Only when both say the same polarity within a quarter
   period is anything proposed; otherwise the page says **Unclear at this
   seat** with what each says, proposes nothing and **Apply timing** stays
   off: measure again, then with the microphone 30–50 cm to the side, or
   move the subwoofer. **Apply timing** saves only a proposal: what an
   earlier Apply timing saved stays, and Calibrate keeps it. With the
   crossover **Off** (the subwoofer's amplifier has its own low-pass) it
   works around the subwoofer's own corner, where it has fallen 6 dB below
   its level from 30 to 60 Hz. When neither stands clear of the room noise,
   there is no proposal: raise those speakers' measurement level, or use a
   longer sweep or more repetitions.

   Why not the timing that sums best at the seat: in the bass the room
   turns the phase between fronts and subwoofer at the seat. A 10 cm move of
   the microphone changes which delay or polarity sums best there, and a
   whole period later (12.5 ms at 80 Hz) sums nearly as well, so the result
   jumped from one measurement to the next. In simulated rooms with ten
   reflections, three room modes (one near the crossover), the noise of a
   measurement and the microphone moved, every proposal is in the right
   polarity, repeated ones agree within an eighth of a period, and the rest
   say unclear. The band needs to stand 10 dB
   clear of the noise; it stays right some 14 dB further.
5. The graph shows the fronts together, the subwoofer, the sum now and the
   sum with the proposal; the text, where the direct sounds start and how
   much the sum at the seat loses on average and at its worst frequency;
   the table, every delay that changes. The sum is calculated from the
   separate measurements, not measured together. A loss of more than 3 dB
   at one frequency is the room's at this seat: a reflection or a room mode
   turns the phase between fronts and subwoofer there. A timing that filled
   it there would open it a step away; moving the subwoofer or the seat
   changes it.
6. The subwoofer cannot play before 0 ms. Often it is late even then: its
   driver and box, and its amplifier's own processing, add a few ms, and
   with the fronts full range its low-pass alone puts its bass about 5.6 ms
   later at 80 Hz. Then every other speaker gets the difference, so their
   timing among them stays.
7. Measure twice. Each result is compared with the page's previous
   measurement and with the alignment saved on the Streamer (the subwoofer
   against the fronts, and its polarity): when they differ by more than
   0.5 ms, or in polarity, it says so. Apply when two measurements agree.
8. **Apply timing** sets the delays and the subwoofer's polarity, kept on
   the speakers as if set on their tiles. It is all or nothing: if one speaker
   does not take its change (it dropped off the network, say), the ones
   already changed are set back and the page says so.
9. **Measure together** checks it in playback. The Streamer plays the
   sweep through its own stream, as music: its player plays the same signal
   on L and R, so the stereo route gives it to the fronts and the
   subwoofer, each with its Delay, Level, EQ and filters, at the shared
   volume's 0 dB. The recording is placed by the time the sweep's first
   sample plays. The graph draws the measured sum over the one calculated
   from the separate measurements with the current delays, levels and
   polarities, including the polarity set by **Apply timing**. When they differ by
   more than 2 dB, it says whether the subwoofer comes later or earlier in
   playback than its own sweep said (more than 0.5 ms), whether it or the
   fronts play louder or quieter (more than 1 dB, each where it plays
   alone), and what to change. The same shift for every speaker does not
   change how they add and is only noted. The sweep runs from 15 Hz to
   2 kHz at the lowest of the speakers' levels; AirPlay, the radio and the
   player stop for it.

**Level**: from the same measurements, the subwoofer in its own band (a
third to two thirds of the crossover frequency, 27–53 Hz at 80 Hz) against
the fronts together in theirs (1.5 to 3 times it, 120–240 Hz), each
through its filter, as a receiver sets a subwoofer's level. In stereo the
subwoofer plays (L+R)/2, so with the same amplifier gain as one front it
usually reads about 6 dB under the two fronts together; the room changes
that, which is why it is measured. **Apply level** sets the subwoofer's
Level (0 dB at most, −30 at least); when even 0 dB is not enough it says how
far to turn its own amplifier up (its knob, or **Amplifier → Level** on its
own page). Calibrate gives the subwoofer no level, so it keeps this one;
after Calibrate, measure here again, as the fronts' levels may change.

Afterwards **Calibrate** keeps the subwoofer's timing to the fronts: it
sets the fronts by distance, then the subwoofer at the same offset from
their average (when that is below 0 ms, the other speakers get the
difference again). It does this only when every front was measured in that
run, and only within the 50 ms limit; otherwise the subwoofer keeps its
delay and its note says why. The alignment ends, and Calibrate measures the
subwoofer by its chirp again, when what it was measured with changes: the
subwoofer's delay or polarity set by hand, its crossover, **Front speakers**
(High-pass or Full range), or which speaker is the subwoofer. The **Bass**
window says so before you save such a change. Align again after moving the
subwoofer.

The delay found holds for films too: in 5.1 and 5.1.2 the LFE skips the
low-pass and the fronts skip the high-pass, and the two filters delay
alike (an LR4 low-pass and high-pass have the same phase at every
frequency), so the timing between them stays. With the fronts on **Full
range** only the subwoofer has a filter in stereo, so in films it plays
about that filter's delay early.


<a href="../images/roomeq-page.png"><img src="../images/roomeq-page.png" alt="Room EQ page: measured response of a 2-way speaker, its target and the expected result, with the filters for the woofer and the tweeter" width="100%"></a>

## Set up with REW

**Set up with REW** (next to the room map on the Speakers page, and at the
top of Calibration & Room EQ) lets [REW](https://www.roomeqwizard.com) measure the speakers the
usual way, with your own measurement microphone (a UMIK-1, for example).
REW plays to the Streamer through AirPlay from a Mac, or through the
Streamer's USB sound card (experimental, below). Only the speaker or driver
you click plays, and the filters REW makes for it go straight to that
speaker.

<a href="../images/rew-window.png"><img src="../images/rew-window.png" alt="The Set up with REW window: output AirPlay to the Streamer, the room map with the speakers FL and FR, EQ while measuring, Close and Exit REW mode" width="100%"></a>

*The window over the speakers page: only the centre speaker (bi-amp) plays.
The bar at the top stays while the mode is on, also with the window closed.*

### What the window has

| Part | What it does |
|---|---|
| **The bar** *REW: only … plays* | at the top of `/speakers` and `/roomeq` while the mode is on: which speaker plays, which driver, EQ off or the tweeter flipped. **Open** brings the window back, **Exit** ends the mode. |
| **Hint** | the output to choose in REW: *AirPlay to* the Streamer's name |
| **Room map** | the same map as on the speakers page (the window has its own, so it opens the same from Calibration & Room EQ). Click a speaker: only it plays, lit, the others grey and silent (still in the stream and in sync). Click another: the mode moves to it at once. Click the lit one again: none plays. A mono-mix speaker is a button under the map. |
| **Whole / Woofer / Tweeter** | a bi-amp speaker only: both drivers through the crossover, or one of them, the other output silent. **Whole**, and its filters to both drivers, corrects the speaker as it is heard, both drivers together: the simple way. |
| **EQ On / EQ Off** | a button that shows which it is; the mode starts with **EQ Off**. Off: the speaker without its EQ bands and levels, for a measurement to make new filters from. On: as it plays, to check them. The crossover, polarity and delay always stay. It changes only when you press it. |
| **Invert the tweeter** | a bi-amp speaker only: flips the tweeter while the mode is on, nothing saved. With both drivers playing it shows the dip at the crossover, which helps to find their delay with REW's RTA. |
| **Filters from REW** | what is on the marked speaker now, and REW's filters for it or for one driver (below) |
| **Warnings** | a 5.1 or 5.1.2 stream (the speaker plays its own channel, not L+R), and clipping: samples above full scale, with the peak |
| **Close / Exit REW mode** | Close only hides the window, the mode stays on; Exit ends it |

### REW settings

- **macOS:** make the Streamer the sound output (Control Centre → Sound, or
  System Settings → Sound → Output), as for any AirPlay speaker. Keep the
  Mac's volume where it is during a measurement: it scales the level after
  the speaker's EQ.
- **Or the USB sound card** (experimental, tested on an ESP32-P4 with
  macOS): under **Now playing**, tap **USB Audio** and confirm; the
  Streamer restarts into it, and the computer sees a USB sound card,
  stereo at 44.1 kHz / 16 bit. The sound reaches the speakers about
  **1 s** late: the Streamer keeps 1 s so that a speaker can ask again for a
  packet lost on Wi-Fi. REW still finds the sweep in its recording. While
  it is a sound card the port takes no USB drive.
- **REW → Preferences → Soundcard:** the output is the Streamer (or the
  default output, now the Streamer; with the USB sound card, its USB device);
  the input is your measurement microphone, with its calibration file in
  **Preferences → Cal files**.
- **Channel:** L or R. Every speaker plays the stereo source as L+R, not
  halved, so REW's L+R plays 6 dB louder than one channel and clips from
  about −6 dBFS in REW (the window's clipping warning shows it). Use L+R
  only at a lower level.
- **Level:** REW's usual sweep level is fine. If the window warns about
  clipping, turn the level down in REW or on the Mac.
- **Timing reference:** none needed. AirPlay (or the USB sound card's 1 s
  buffer) delays the sound, and REW finds the sweep in its recording.
- **EQ in REW:** **Equaliser: Generic**, peaking filters and shelves (with
  their Q too), at most 24 for an output. Then **Export filter settings as
  text** and paste it in the window.

### Steps

1. In REW set the output and the microphone as above.
2. Open **Set up with REW** and click a speaker on the room map: only it
   plays, the others stay silent but in sync. Click another and the mode
   moves to it; click the marked one again and none plays. A bi-amp speaker
   gets **Whole / Woofer / Tweeter**.
3. The mode starts with **EQ Off**: measure the speaker for new filters.
   **EQ On** checks the result. **Invert the tweeter**
   flips it only while the mode is on, to hear or measure the dip at the
   crossover.
4. Make the filters in REW and import them (below).
5. Closing the window keeps the mode on, so REW can measure with the window
   behind it. **Exit**, on the window or on the bar at the top of
   `/speakers` and `/roomeq`, ends it; so do 15 minutes without an action,
   a Streamer restart, and the web radio or the USB player starting.
   Nothing of the mode is saved: roles, EQ, polarity, loudness and LFE gain
   come back as they were.

A 5.1 or 5.1.2 stream plays each speaker's own channel, not L+R: play stereo
from REW. Calibration and Room EQ do not start while the mode is on.

A good order: each speaker's EQ [from the seat](#one-measurement-from-the-seat),
on a bi-amp speaker as **Whole**. Then its drivers' delay and polarity (the
[Alignment](#bi-amp-drivers) tab of its card, or by ear with **Invert the
tweeter** and REW's RTA). Then **Calibrate** (Levels and delays) for level and
delay against the other speakers.

### One measurement from the seat

The room is part of the bass you hear, so the bass is corrected as it sounds
at the seat. Higher up the ear follows the sound that comes straight from the
speaker, but a microphone at the seat also takes in the reflections. An EQ made
from all of it corrects the reflections and spoils a good speaker.

REW's **frequency dependent window** (FDW) solves this with one measurement:
the window is long in the bass and gets shorter with frequency. On a recording
of one speaker from the seat, with 15 cycles, 1–8 kHz came within 0.6 dB of the
direct sound (2.3 dB with the usual window), and the bass within 1.5 dB of the
usual window. There is no border between speaker and room to fall on a peak.

For each speaker by itself:

1. Press **EQ Off** and click the speaker (bi-amp: **Whole**).
2. Measure 20–20000 Hz at the seat and at four places around your head. Keep
   the volume the same.
3. Click **IR Windows** in the toolbar at the top of REW's main window. Set
   **Right width (ms)** to 500, tick **Add FDW** with **15 cycles**, and press
   **Apply windows to all**.
4. On **All SPL** press **Average the responses**. The rest is done with the
   average.
5. In REW's EQ window:

   | Setting | Value | Why |
   |---|---|---|
   | Match Range | 40–10000 Hz | |
   | Individual and Overall Max Boost | 0 dB | only cuts: a dip at the seat comes back at another seat |
   | Allow narrow filters below 200 Hz | on | room modes are narrow |
   | Vary max Q above 200 Hz | on | broad filters higher up |
   | Add room curve, HF Fall | from 1000 Hz, 0.5 dB/octave | not sharp |
   | Target Level | the line through the middle of the highs, not below them | else the highs are cut as a whole |

6. Export the filters and import them (below): **Apply**.
7. Press **EQ On** and measure again with the same windows. If it is good,
   **Apply & Save**.

Then run Alignment and **Calibrate**: a new EQ changes the level and the
drivers' phase.

Without a calibrated microphone take large filters above 2–3 kHz with care:
they may correct the microphone.

### Filters from REW

<a href="../images/rew-filters.png"><img src="../images/rew-filters.png" alt="Filters from REW for Front Right, both outputs: the pasted REW filter file, Load .txt, the table of PK filters and the curve they make; at the top the bar REW: only ESP32 AirPlay 5B4 plays, with Open and Exit" width="100%"></a>

*The import for the centre speaker: paste REW's text or load its file,
choose where the filters go, check them, then Apply.*

REW's filters then go to the marked speaker from the same window:

- In REW's EQ window choose **Equaliser: Generic**, then **Export filter
  settings as text**. An Equalizer APO file (`Preamp:` and `Filter:`
  lines) works too, and so do numbers with a decimal comma (`180,5 Hz`).
- Paste the text or load the `.txt` file. The window shows the filters as
  REW wrote them, what the speaker will compute, and their curve, before
  anything is applied.
- The filters go to the marked speaker's EQ:
  - a **bi-amp** speaker: to the driver chosen in the window. With
    **Whole** (both drivers play through the crossover) you choose under
    the text: **both drivers** (the same filters on both outputs, ahead of
    the crossover, so they correct the whole speaker), the woofer or the
    tweeter;
  - a speaker with one full-range output pair: to both outputs;
  - one of **two speakers on a board**: to its own output only.
- **Apply** plays them now and **Apply & Save** also keeps them, as in
  Room EQ. Before that the window says what is on the speaker now and how
  many old filters go. New filters replace the old, never beside them: an
  output they go to keeps only its own high- and low-pass bands, and its
  level is the `Preamp` line's (−24 to 0 dB) or 0 dB. On a bi-amp speaker given one
  driver's filters, the other driver keeps filters from REW (imported one
  after the other) but loses any from elsewhere, such as Room EQ. The
  crossover, polarity and delay stay.
- Saved, the speaker's card on Calibration & Room EQ says *EQ from REW* and
  shows the filters and their curve ([Room EQ or REW](#room-eq-or-rew-a-cards-tabs)).
- EQ On or Off stays as it was: press **EQ On** to hear or measure the
  result.

The speaker computes its filters as REW's Generic equaliser does, with the
formulas of the RBJ Audio EQ Cookbook. A filter goes over with the same
frequency, gain and Q, and gives the same curve at the same sample rate.
Between 44.1 and 48 kHz a filter's curve differs a little at high
frequencies, as in REW: about 0.3 dB for a peak at 12 kHz.

Which filters work (checked with REW 5.31.3: a measurement with the
imported filters on matches REW's prediction within 0.5 dB):

| REW / Equalizer APO | On the speaker |
|---|---|
| `PK`, `Modal`, `PEQ` (Q or BW Oct) | peaking filter, the same Q (BW Oct becomes its Q) |
| `LP`, `HP`, `LPQ`, `HPQ` | low- and high-pass, 12 dB/octave |
| `NO`, `BP` (with Q) | notch, band-pass |
| `LS`, `HS` | low and high shelf at its centre (half the gain), Q 0.71: 12 dB/octave with no overshoot |
| `LSC`/`HSC`, `LSQ`/`HSQ` (Q, or a slope up to 12 dB/octave) | shelf at its centre, the same Q. A slope becomes its Q, as the Cookbook's S (12 dB/octave = 1). |
| `LS 12dB`, `HS 12dB` | shelf from its corner. Moved to its centre, the same curve at 48 kHz within 0.01 dB. |
| `LS 6dB`, `HS 6dB` (first order), `AP`, `IIR` and the rest | not supported: an error on that line |

An output takes 24 bands at most, the high- and low-pass bands it keeps
included. In REW, **Generic** is what fits.

A speaker updated to this firmware converts the EQ it had saved once, as it
starts. A peak gets its Q in the Cookbook's terms, and a shelf moves to its
centre. Both sound the same as before, so the numbers on its EQ page may
change. Room EQ cards kept on the Streamer are converted the same way when
the page reads them. A speaker with older firmware takes no filters from
Room EQ or REW until it is updated.


## Measuring sync

1. Enable **Surround Build Role → Sync test pulse** on the Streamer and on two
   speakers (GPIO 9 on the Streamer, GPIO 3 on a speaker). Each board raises the pin for 10 ms at every
   whole second of the Apple TV's clock, as it sees it, and logs
   `PULSE … interrupt late avg … max …`.
2. Put the three pins on an oscilloscope, trigger on the Streamer, play
   anything. Streamer → speaker is a speaker's clock error; speaker →
   speaker is the difference the listener would hear before playback adds
   its own.
3. For the full chain give both speakers the role **Mono mix**, play a click
   track and compare the two DAC outputs:

   ```bash
   ffmpeg -f lavfi -i "aevalsrc='if(lt(mod(t,1),0.001),0.8*sin(2*PI*4000*t),0)':s=48000" -t 600 -ac 2 -c:a aac -b:a 256k clicks.m4a
   ```
