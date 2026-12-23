# USB player (experimental)

[← Back to the README](../README.md)

<table>
  <tr>
    <td width="50%"><a href="../images/speakers-page.png"><img src="../images/speakers-page.png" alt="Now playing: cover, title, artist and album, format chips, seek, controls, volume and the channel each speaker gets" width="100%"></a></td>
    <td width="50%"><a href="../images/player-library.png"><img src="../images/player-library.png" alt="Library: the USB stick's folders and files" width="100%"></a></td>
  </tr>
</table>

*Earlier player views. The [current home page](web-pages.md) has separate
USB Drive and NAS buttons. Both sources use the same file player.*

**Plug in a USB stick, open USB Drive and press play.** The Streamer
decodes the file and sends one channel per board using ALAC. For 44.1 or
48 kHz lossless files, the selected channel can reach the speaker **bit for
bit** before EQ and volume. Resampling and computed mixes change samples.
A stereo album plays on the front pair and, if present, the subwoofer.

> [!IMPORTANT]
> For a complete 5.1 or 7.1 mix from USB or NAS, use one board per position.
> A [shared board](hardware.md#two-speakers-on-one-board) plays only the
> left output's channel for multichannel files.

**What you get**

- 🎵 **File formats** include FLAC, WAV, ALAC, AAC and MP3. The Streamer
  downsamples 88.2 and 176.4 kHz to 44.1 kHz, and 96 and 192 kHz to
  48 kHz, with 24-bit output.
- 🖼️ **Covers and tags:** the album art, title, artist and album, from the
  file itself or a `cover.jpg` / `folder.jpg` next to it. Names in
  Cyrillic and any other script. The ESP32-P4 also makes small thumbnails
  of large covers and keeps them on the stick, so they show at once.
- 🔁 **Gapless playback** works between compatible tracks with matching
  output sample rate, bit depth and channel layout. A format change starts
  a new stream.
- 📂 **A library on the page:** browse the stick's folders, play a whole
  folder, start from any song, add songs to the queue, see what comes next,
  or play your **m3u playlists**. **All songs** shows an artist's folder
  with every song of its album folders at once, album by album.
- 📝 **Your own playlists:** make them on the page, add a song, a folder or
  a whole artist with the add button, drag the songs into order, play or shuffle.
  They are kept on the stick (see **Playlists** below).
- ⏯️ **All the controls:** seek, pause, next, previous and volume (shared
  with the web radio and kept over a restart), from the page or the
  hardware buttons on the Streamer.
- 📊 **You see what plays where:** the format, a *bit for bit* badge, which
  speaker gets which channel, and the room map lighting up.
- 🔌 **Plug and play:** put the stick in and pull it out while the Streamer
  runs. AirPlay and the web radio still work as before; whoever starts
  playing takes the speakers.

**Which files**

| Plays | |
|---|---|
| FLAC, WAV, ALAC (`.m4a`) | lossless, 16 / 24-bit, mono, stereo, 5.1 or 7.1 |
| AAC (`.m4a`, `.aac`), MP3 | mono or stereo, including VBR |
| m3u / m3u8 playlists | from the stick or a web server; up to 500 songs |
| Mono, stereo, 5.1, 7.1 | 44.1 / 48 kHz, and hi-res 88.2 / 96 / 176.4 / 192 kHz |

A 7.1 file plays as an Apple TV plays 7.1: its rear pair on the **Surround**
speakers, its side pair on the **Top** speakers, so a speaker plays the same
channel from both.

Not played: 32-bit and floating-point WAV, Ogg, Opus, WMA and DSD. A file
the player cannot play just shows a message, and the next song starts.

**Which USB stick**

- **Any small USB 2.0 stick** is enough. On an **ESP32-S3** Streamer a USB 3
  stick works too but is not faster: the S3's USB port runs at USB 1.1
  speed (about 1 MB/s). The **ESP32-P4** has a high-speed USB 2.0 port.
- Format it **FAT32** with a **Master Boot Record** (on a Mac: Disk Utility →
  *MS-DOS (FAT)*, scheme *Master Boot Record*). exFAT, NTFS and APFS are
  not read.
- It is powered by the Streamer board, so pick one that draws little power;
  a hard disk needs a powered USB hub.
- **On an ESP32-S3, prefer FLAC to WAV.** FLAC is the same sound, bit for
  bit, at half the size. Stereo WAV plays fine, but a 5.1 / 7.1 WAV is too
  heavy for the S3's port and stops every few seconds to catch up (the
  player warns when it starts such a file). One command turns it into
  FLAC: `ffmpeg -i film.wav -c:a flac film.flac`.
- **7.1 at 24-bit is the S3's limit.** Eight channels of a dense film mix
  at 24-bit take more than the ESP32-S3 has to decode them and send every
  speaker its channel, so it stops now and then to catch up (5.1 at 24-bit
  plays fine). As a 16-bit FLAC the same 7.1 file plays without a stop:
  `ffmpeg -i film.wav -af aresample=osf=s16:dither_method=triangular -c:a flac film.flac`.
  The ESP32-P4 has a faster CPU and port for such files.
- On the ESP32-P4 the player writes cover thumbnails to the stick, in the
  folder `.airplay-covers-v1` (up to 128 of them); delete it any time.

**Folders and All songs**

The **USB** tab shows one folder at a time. A folder with subfolders, such
as an artist's folder with an album folder each, has a switch:
**Folders** shows the folder as it is, **All songs** shows the songs of the
folder and of its subfolders, down to 4 levels, album folder by album
folder, each with its cover: `cover.jpg`, `folder.jpg` or `front.jpg` in the
folder, or else the picture in its first FLAC or MP3 file. Tap a song and everything from it on plays; **Play all** plays all
of them, **Add to playlist** adds all of them. In the Folders view, **Play
all** plays the songs of that folder alone and **Play with subfolders**
the songs under it. One view and the queue take up to 500
songs. The Streamer reads the folders when you open them; there is no
library index to build.

**Playlists**

The **Playlists** tab lists your playlists with their number of songs;
**New playlist** makes one. In a playlist: **Play all**, **Shuffle**,
**Rename** and **Delete** (the songs stay on the stick), tap a song to play
from it, drag ⋮⋮ to move it, × to take it out. Every change is saved at
once. To fill one, tap the add button on a song (while something plays **Play
next**, which puts it right after the song that plays, and **Add to Up
next**, which puts it at the end; **Play now** while nothing plays; then
your playlists and **+ New playlist…**), **Add to playlist** next to
**Play all**, or **Save as playlist** on the **Up next** tab.

They are `.m3u8` files in the folder `Playlists` on the stick, one song a
line, as its path from the stick's root (`/Bonnie Tyler/1983/Total Eclipse
of the Heart.flac`), so a computer and other players read them too. A
`.m3u` or `.m3u8` you put in that folder shows up as well. A playlist takes
up to 500 songs. A song that is no longer on the stick stays in its
playlist, marked *not on the drive*, and is skipped when it plays. The
playlists live on the stick: another stick has its own.

The player can also play files from a web server on your network, through
the Streamer's `/api/player` (play, pause, seek, next, previous, queue,
volume, stop).

## Music from a NAS

Enable a DLNA / UPnP Media Server with a music library on the NAS. Connect
the NAS and the Streamer to the same IPv4 subnet. In the Streamer's web
page, open **NAS** under **Now playing** and select the server. Use **Find servers** to
refresh the list after starting the NAS or changing its settings.

Open a folder or album and select a track: it plays, followed by the
tracks after it in that folder, as on the USB drive. The add button at the
end of a row opens the same menu as on the USB tab: **Play next**, **Add to
Up next** (**Play now** while nothing plays); the playlists on the stick
do not take NAS songs yet. **Play all** queues the tracks of an album or
a folder (not those of its subfolders). Albums
are listed in track order when the server can sort them. The NAS provides
the catalog in pieces: the next ones load as you scroll down. The line
above the list shows the way back (the arrow, or any name in the path),
and the Streamer reads the selected audio
from the HTTP address the server provides. The lists, Up next and Now
playing show the names, covers and lengths the server gives, also for
files without tags or a cover of their own (WAV). The covers load from the
NAS directly, so the phone or computer must be on the same network.

As on the USB tab, the folders show as a tree beside the list, every
server the Streamer found at its top
(on a phone: the folder button in the bar); a folder's subfolders are
read when you open it there, up to 200 of them. The tab opens where you
left it: the servers the Streamer found last and the folder you had open. A NAS whose disks sleep can take several seconds
to answer the first time.

## Build

The player is **on by default** in both firmwares: a plain `idf.py build`
gives a Streamer with the player and the USB drive, and speakers that take
its streams. On an **ESP32-S3** the drive takes the Streamer's **native USB
port** (GPIO19/20), so the Streamer's **console, logs and flashing are on
its UART port** (UART0, GPIO43/44, 115200 baud; on a DevKitC the connector
marked *UART* or *COM*), or OTA from its page. The **ESP32-P4** has a
separate high-speed USB port for the drive. The speakers keep their USB
port as before.

To build a Streamer without the player (and with the console back on the
native USB port), turn off **USB Player (experimental) → Streamer player** in
`idf.py menuconfig`, and set **Component config → ESP System Settings →
Channel for console output** to **USB Serial/JTAG** (S3). The S3 Streamer
image with the player is about 2.1 MB and fits the 8 MB table (the P4's is
about 3.4 MB in a 6 MB slot); the speaker image with player streams still
fits the Streamer's copy of it.

> [!NOTE]
> An existing `sdkconfig` keeps the choices it already has: after an update
> from an older version, delete `sdkconfig` (or set the options above in
> `menuconfig`) to get the new defaults.
