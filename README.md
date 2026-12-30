# Sound3DS 🎵
[![XERJ Corpus Hub contributor](https://hub.xerj.org/contributors/PeppiDev/badge.svg)](https://hub.xerj.org/contributors/PeppiDev)

**English** | [Español](README.es.md)

### A good-looking music player for Nintendo 3DS / 2DS (optimized for Old 3DS)

**Sound3DS** is a music player (MP3, AAC and FLAC) and streaming client for Nintendo 3DS/2DS: SoundCloud, your own Navidrome/Subsonic server, Bandcamp and internet radio. The performance goal is a smooth interface on Old 3DS/2DS; performance and audio output must be validated on real hardware.

## 📲 Install with a QR code
<p align="center">
  <a href="https://github.com/PeppiDev/sound3ds/releases/latest/download/sound3ds.cia">
    <img src="docs/qr-cia.png" alt="QR code to install sound3ds.cia with FBI" width="220">
  </a>
</p>

On your console, open **FBI → Remote Install → Scan QR Code** and scan the code: it downloads and installs the `.cia` of the latest release. When it finishes, Sound3DS shows up on the HOME menu. Requires Wi-Fi and a console with CFW (Luma3DS).

<p align="center">
  <img src="docs/screenshot-soundcloud.png" alt="Sound3DS playing pyro (Slowed) By ZERTAL from SoundCloud" width="420">
  <br>
  <em>Streaming "pyro (Slowed) By ZERTAL" from SoundCloud</em>
</p>

---

## 🌟 Main features

1. **Four music sources** on the main menu:
   - **SoundCloud**: search songs and playlists, and with your account connected, your **Likes**, **Playlists** and **Feed**. Full tracks over HLS + AAC; 30-second previews are marked "30s".
   - **Your own server**: **Navidrome** or any **Subsonic** server (Airsonic, Gonic…), with search, favorites, albums, random and downloads. Any format plays: the server converts it to MP3.
   - **Bandcamp**: search and browse Popular, Featured and New releases (listen only, no downloads).
   - **Local**: your music on the SD card.
2. **Local library with cover flow**: MP3, AAC and **FLAC** (up to 24-bit / 96 kHz on an Old 3DS), grouped by album from their tags and shown like the iPod cover flow. It's read in the background and indexed on the SD card, so it opens instantly after the first time. Includes an **All songs** album, a **Favorites** album (the star button) and your own **playlists**, built right on the console (only references, saved as `.m3u`). Albums play **gapless**: no silence between tracks on live or mixed records.
3. **Downloads to the SD card**: songs and whole playlists from SoundCloud, and songs and albums from your server, with tags and cover art. The queue runs in the background and resumes if it's interrupted.
4. **Internet radio**: put a station's stream address in an `.m3u` playlist (or send it from Sound3DS Share) and it plays live, with the song the station announces.
5. **Playback controls**: shuffle and repeat (off / list / song), seeking, instant repeat of the last streamed song (it stays in memory, so repeating or seeking doesn't download it again), the button on wired headphones with a mic (1 click pause, 2 next, 3 previous) and **sleep mode**: close the lid and the music keeps playing, with L/R to control it.
6. **[Sound3DS Share](https://github.com/PeppiDev/sound3ds-share)** on your PC: send songs and radio playlists over Wi-Fi with a QR code (hi-res FLAC is converted on the way) and connect your SoundCloud account, your server or Bandcamp. Your passwords never reach the console.
7. **Themes and extras**: seven themes with a preview picker (the palette button):
   - **Modern Glow**: a dark cyberpunk/minimalist look with violet/neon accents and continuous antialiased bars.
   - **Y2K Classic Tunes**: 2000s player style (classic iTunes / Winamp), with brushed aluminum background, a retro green phosphor LCD display and a spectrum analyzer with discrete LED segments (green/yellow/red).
   - **Midnight** (pure black), **Sakura** (light pink), **Ocean**, **Synthwave** and **Pocket LCD** (the four greens of a handheld console screen).
   - **Five visualizers** (Bars, Mirror, Wave, Neon and Garden), a cube mascot that dances to the music, **four minigames** (two of them play to the beat of your song) and a rainbow notification LED while music plays.
8. **Synced lyrics** in Local (karaoke style), from `.lrc` files or embedded in the song.
9. **Equalizer** with presets and **even volume across songs**, for every music source.
10. **Background mode (beta)**: your music keeps playing on the HOME Menu and inside games. Needs Luma3DS; see [Background mode](#background-mode-beta).
11. **Under the hood** (built for Old 3DS / 2DS):
   - Decoding on the console: MP3 with `minimp3`, AAC with Helix AAC (fixed point) and FLAC with `dr_flac` on the second CPU core.
   - **NDSP** audio (preferred, gapless with real pause; needs `sdmc:/3ds/dspfirm.cdc`, dump it with [DSP1](https://github.com/zoogie/DSP1)) with an automatic **CSND** fallback. The top screen shows the backend and the decoder load.
   - Audio, network, library and cover art run on their own threads, so the UI never freezes and every transfer can be cancelled.
   - 1024-point FFT over what's being heard at that moment, for the 32-band visualizer.

---

## 🎮 Controls

### First start
The first time you open it, a short welcome lets you pick the language and theme, and explains where your music can come from and how to connect each service. You can skip it with **(B)** and see it again in **Settings → Display**.

### Main menu
- **Top screen**: the mascot, a cube with little square eyes that reacts to what you do (and falls asleep if you leave it alone).
- **Bottom screen**: pick **SoundCloud**, **Local**, **Server** or **Bandcamp** with the D-pad + (A) or by tapping the card. The palette button opens the theme picker, and the "now playing" pill takes you to what's playing.

### Player (SoundCloud and Local)
- **Top screen**: cover art, title, artist, time, equalizer and the small mascot.
- **Search bar**: searches in SoundCloud; filters your songs in Local (empty = all).
- **List**: SoundCloud results 50 at a time (account lists load more when you reach the end) and up to 10,000 songs in Local, in pages of 5.
- **Account tabs** (with your account connected): **Search · Likes · Playlists · Feed**, below the search bar. Tapping the active tab or the title reloads the list.
- **Progress bar**: drag and release to seek.
- **Transport**: shuffle, previous, play/pause, next and repeat (off → whole list → this song). Shuffle mixes the list you're playing from (an album, a playlist, your Likes…) without repeating songs until all of them have played.
- **Bottom row**: theme palette, minigame, download (SoundCloud and your server) or **add to playlist** (Local), settings, the favorite **star**, pager and home button to go back to the menu.
- **In Local**, the top screen is the album cover flow and the list shows the songs of the focused album. The first album, **All songs**, has your whole library (or whatever matches the filter).

### Buttons
- **D-pad up / down**: move through songs (or cards in the menu)
- **D-pad left / right**: previous / next page
- **(A)**: play the focused song, or pause/resume the one playing
- **(B)**: back to the menu
- **(L) / (R)**: previous / next track
- **(ZL) / (ZR)** (New 3DS and New 2DS XL): previous / next account tab
- **(Y)**: download the focused song (SoundCloud and your server); in Local, the song's menu (playlists, background mode and delete)
- **(X)**: mark the playing song as a favorite (star)
- **(SELECT)**: switch to the next theme
- **(START)**: exit
- **Circle Pad** (Local): **up** shows the lyrics, **down** switches the covers for the player with its visualizer
- **Volume**: the console's volume slider

### Settings
The **gear** button (in the menu next to the palette, and in the player next to the download button) opens the settings, in four tabs (tap them or use **(L) / (R)**).

**General**
- **Language**: English (default) or Spanish.
- **RGB LED while playing**: the notification LED (the StreetPass one) glows in rainbow colors while music is playing. Works on every model of the 3DS family.
- **L/R with the lid closed**: **Tap** (1 tap pauses, 2 taps change track), **Hold** (hold L or R for 1 second to change track, L+R together to pause, so they don't get pressed in your pocket), **Seek** (like Tap, plus holding R or L seeks forward or back in 10-second jumps until you let go) or **Off**.
- **Connections**: your SoundCloud account, your server and your Bandcamp account, each with a **Disconnect** button (deletes the session from the SD card).
- **Receive from PC**: opens the camera to scan a Sound3DS Share QR code (songs or your account).

**Playback**
- **Sleep timer**: 15, 30, 60 or 90 minutes, or **End** (when the song ends). The volume fades out at the end and the music pauses, with the lid closed too.
- **Equalizer**: **Bass**, **Treble**, **Voice**, **Rock** or **Speaker** (louder and clearer without headphones).
- **Even volume across songs**: brings every song to the same level without distortion. It uses the song's ReplayGain tag if it has one; otherwise the console measures it the first time it plays and remembers it.
- **Background mode** and **Background music**: see [Background mode](#background-mode-beta).

**Display**
- **Theme**, **Visualizer** (each theme's own, or the same one for all; Y2K Tunes and Pocket LCD keep their LED meter), what the **top screen in Local** shows, and seeing the welcome again.

**Games**
- Which minigame the gamepad button opens, and the difficulty.

Navigate by touch or with the D-pad and **(A)**; **(B)** or the **X** at the top closes it. Changes are saved to `sdmc:/3ds/sound3ds/settings.ini`.

### Minigames
The **gamepad** button (next to the palette) switches the top screen between the player and a minigame. Pick which one in **Settings → Games**, where you also set the difficulty of Rhythm and Jump:

- **Cube vs. Noise** (default): move the cube with the **Circle Pad** and dodge the noise blocks (more of them spawn with the bass). **(X)** is a quick dash, and you can't be hit while it lasts; **(Y)** is a shockwave that clears nearby noise (charged by collecting 4 notes). You have three lives.
- **Rhythm**: the notes come from the beats of the song that's playing. Hit them with **←**, **↑**, **(X)** and **(A)** (Easy uses two lanes). Combo, final grade and a high score per song. If your presses are always a bit early or late, the game adjusts itself from one song to the next.
- **Jump**: the cube runs and the obstacles arrive with the beat; jump them with **(A)**. Also with three difficulties and a high score per song.
- **Disc Breaker**: a brick breaker with the **Circle Pad**; **(X)** launches the disc. The bricks pulse with the music, breaking one right on the beat is worth double, and some drop upgrades (wide paddle, three discs, fire disc or an extra life).

*Cube vs. Noise* and *Disc Breaker* don't interrupt the music. *Rhythm* and *Jump* start the song from the beginning on each round, **(START)** pauses them, and they work with any song except live radio.

### Sleep mode
If you close the lid (or flip the 2DS sleep switch) while music is playing, the app keeps playing with the screens off. Sound comes out of the speakers, or the headphones if they're plugged in. Controls: by default a single tap of **(L)** or **(R)** pauses/resumes, a double tap of **(L)** goes to the previous track and a double tap of **(R)** to the next one (you can switch to *Hold* or turn them off in Settings); when you open it, everything goes back to normal. With no music playing, the console sleeps as usual.

### Headphone button
Wired headphones with a mic and an inline button (the usual phone kind) work like on a phone, with the lid open or closed:
- **1 click**: pause / resume
- **2 clicks**: next track
- **3 clicks**: previous track

### Local music and cover flow
Drop your MP3, AAC and FLAC files into `sdmc:/music/` (or send them over Wi-Fi with [Sound3DS Share](#-sound3ds-share-connect-your-account-and-send-music-from-your-pc)), no folder organizing needed: Local mode groups them by **album** based on their tags. Before copying them, tag them with [Mp3tag](https://www.mp3tag.de/) or similar:
- **Title**, **Artist**, **Album** and **Track number** (the order within the album)
- **Album artist** if the album has several artists
- Embedded **cover art** (JPEG or PNG): this is what the cover flow shows

The top screen shows albums like the iPod cover flow and the bottom screen lists the songs of the focused album. **D-pad left/right** (or the Circle Pad) changes album; **up/down** and **(A)** pick the song. Songs without an album go to "No album" and, without tags, the title and artist are taken from the file name `Artist - Title.mp3`.

### Downloading from SoundCloud
In SoundCloud, focus a song and tap the **arrow** button (or press **(Y)**): it downloads to `sdmc:/music/SoundCloud/` in the background, with its metadata and cover art, and shows up in the **SoundCloud** album in Local mode. Downloaded songs get a ✓. Tracks that SoundCloud only offers as a 30-second preview can't be downloaded.

An open **playlist** has a **Download** button: it downloads every song to `sdmc:/music/SoundCloud/<playlist>/` and shows up in Local as an album with its name and cover art. The queue is saved on the SD card: if you quit, go to HOME, the console turns off or the Wi-Fi drops, Sound3DS asks to resume it next time you open it.

### SoundCloud account
To see your **likes, playlists and feed** on the console:

1. On your PC open [Sound3DS Share](https://github.com/PeppiDev/sound3ds-share) and click **Connect SoundCloud**. SoundCloud's official sign-in page opens: log in as usual (Google or Apple work too).
2. Share shows a QR code. On the console open **Settings → Receive from PC** and scan it.
3. Done: the **Likes · Playlists · Feed** tabs and your name show up. The session renews itself.

**Important:** Sound3DS stores your SoundCloud session on the SD card. Anyone who copies the SD card could use your account: don't share the card, and use **Disconnect** in Settings if you lend or sell it. The app only **reads** from your account (it doesn't post, buy or change anything). This is not an official SoundCloud integration: it uses the same API as their website and could stop working if SoundCloud changes it. If the session expires, just connect it again.

### Favorites and your own playlists (Local)
- **Favorites**: the **star** button (next to the gear) or **(X)** marks the song that's playing. In Local your favorites form the **Favorites** album at the start of the cover flow; on your own server the star is saved on the server itself.
- **Playlists**: in Local, focus a song and press **(Y)** or the **list +** button on the bottom row. Choose **+ New playlist…** (you type the name with the console's keyboard) or one of your playlists; the ones that already have the song show a ✓. Your playlists show up in the cover flow after Favorites and play in their own order (shuffle and repeat work inside them).
- Inside a playlist, the same button lets you remove the song, add it to another playlist, rename the playlist or delete it (the songs stay on the SD card).
- Playlists only store **references**: each one is an `.m3u` file in `sdmc:/3ds/sound3ds/playlists/` with one path per line, so they take almost no space. You can also create or edit them on your PC; songs that are no longer on the SD card are skipped. Up to 32 playlists of 500 songs each.

### Deleting songs (Local)
Focus a song, press **(Y)** and choose **Delete the song from the SD**. It asks first, and also removes the song from Favorites and your playlists.

### Lyrics (Local)
The **microphone** button next to the search bar (or **Circle Pad up**) switches the list for the lyrics of the song that's playing. If they're timed, the current line is highlighted and they scroll on their own; if not, scroll with the stylus, the D-pad or the Circle Pad.

- They're read from a `.lrc` file with the same name next to the song (`Song.mp3` and `Song.lrc`), or from the lyrics saved inside the MP3 or FLAC.
- Sound3DS Share 1.3.0 sends them with your music and, if you turn it on, looks up missing ones on [LRCLIB](https://lrclib.net).
- If the timing is off, **− / +** at the top (or D-pad left / right) shifts it by 0.1 s, and it's remembered for that song.

### Background mode (beta)
Your music keeps playing on the HOME Menu and inside games. **It's in beta**: it may fail, cut out or freeze the console, so save your game often. It works with many games, but not all of them.

**You need** Luma3DS 12 or newer with these two options on (hold **SELECT** while turning the console on to open the Luma menu, mark them with **(A)** and press **START** to save):
- **Enable loading external FIRMs and modules**
- **Enable game patching**

Keep both on or both off while you use it, never just one of them.

**How to use it**
1. In Local, open an album or playlist (up to 200 songs), press **(Y)** and choose **Use this list in background mode**. Each song is converted once to a light format and kept on the SD card (about 2.6 MB per minute). The console takes a while, but you can keep using the app; Sound3DS Share 1.3.0 can send the songs already converted.
2. In **Settings → Playback → Background mode**, tap **Start** and pick what plays: an album, a playlist or everything you've prepared.
3. Press **HOME** and open a game.

To stop it, press **SELECT + B** anywhere, or tap **Stop** in the same setting. After turning the console off, open Sound3DS and start it again.

**Controls**, anywhere: **SELECT + A** pause, **SELECT + X** next, **SELECT + Y** previous, **SELECT + B** quit.

- On 2DS and 3DS (not New), big games like Smash Bros. restart the console when you open and close them: the music stops for a moment and comes back on its own. There may also be some stutter while a game loads.
- The equalizer and even volume don't apply in this mode.
- While it's on, playing something in Sound3DS offers to stop it, so the two don't play at once.
- To delete the converted songs, go to **Settings → Playback → Background music**. Your original songs aren't touched.
- Tested on an Old 2DS only. If a game doesn't open, stop background mode; if that doesn't help, turn off both Luma options and [open an issue](https://github.com/PeppiDev/sound3ds/issues).

### Internet radio
A line with an `http://` or `https://` address in an `.m3u` playlist is a live radio station (Icecast/SHOUTcast, MP3 or AAC). For example, save this as `Newgrounds Radio.m3u`:

```
#EXTM3U
#EXTINF:-1,Newgrounds Radio
https://stream.newgroundsradio.com/radio.mp3
```

Copy it to `sdmc:/3ds/sound3ds/playlists/` or send it with [Sound3DS Share](https://github.com/PeppiDev/sound3ds-share) (it goes straight to that folder). It shows up in Local like any playlist, and a playlist can mix radios and songs. A radio plays "LIVE", without duration or seeking, shows the song the station announces, reconnects on its own if the stream drops and, after a pause, jumps back to what's on air.

### Gapless and instant repeat
- **Gapless** (Local): when a song ends the next one starts with no silence in between. For MP3 the encoder delay and padding are trimmed (LAME tag), so the cut is exact; FLAC and AAC tracks are chained as they are. If the next song has another format or sample rate, there's a short switch as before.
- **Instant repeat** (SoundCloud, Bandcamp and your server): the last song you listened to stays in memory (up to 8 MB, about 8 minutes at 128 kbps). Repeating it or going back to it plays right away, and seeking inside a song that's fully downloaded is instant too. It's saved once the song has downloaded completely, which happens near its end. Radios aren't saved.

### FLAC
Local mode plays **FLAC** besides MP3 and AAC, with its tags (title, artist, album, track) and embedded cover art. On an Old 3DS/2DS, CD quality (16-bit / 44.1 kHz) and hi-res up to **24-bit / 96 kHz** play fine; files above 96 kHz (for example 192 kHz) are too heavy and are skipped with a notice. You don't lose anything by converting them: the 3DS outputs about 32.7 kHz / 16-bit anyway. [Sound3DS Share](https://github.com/PeppiDev/sound3ds-share) converts FLAC above 48 kHz to 16-bit / 44.1 or 48 kHz automatically when it sends them (same sound on the console, about 5 times smaller).

### Your own server (Navidrome / Subsonic)
If you have your own music server with the Subsonic API (**Navidrome**, Airsonic, Gonic…), the **Server** card on the menu opens it:

1. On your PC open [Sound3DS Share](https://github.com/PeppiDev/sound3ds-share), click **Connect server** and type the address (for example `http://192.168.1.10:4533`), your user and password. Share checks them against the server.
2. Share shows a QR code. On the console open **Settings → Receive from PC** and scan it.
3. Done: **Server** on the menu has the **Search · Favorites · Albums · Random** tabs.

- The console never gets your password: only a token (the Subsonic standard `md5(password + salt)`). It's stored in `sdmc:/3ds/sound3ds/server.json`; **Disconnect** in Settings deletes it.
- The server converts every song to **MP3 192 kbps** while you listen (FLAC, Opus, whatever you have), so it always plays on the 3DS. Seeking works.
- The **star** marks the song as a favorite on the server (it shows up in the Favorites tab and in your other Subsonic apps).
- **Downloads**: songs and whole albums download as MP3 192 kbps with tags and cover art to `sdmc:/music/<server>/` (for example `sdmc:/music/Navidrome/`). Single songs form the **Navidrome** album in Local, with its own cover; albums keep their name and cover.
- **Outside your home**: the console only needs to reach the address you connected. At home a local IP is enough. To listen away from home, publish the server through a reverse proxy with **HTTPS** (Caddy, nginx, a Cloudflare Tunnel…) or a VPN like Tailscale, and connect that address. Avoid opening the server port over plain **HTTP** to the internet: the token and your music would travel unencrypted.

### Bandcamp
The **Bandcamp** card is for listening and discovering, no account needed: **Search** (songs or albums), **Popular**, **Featured** (albums) and **New**, from Bandcamp's Discover. It plays the same 128 kbps MP3 that Bandcamp lets anyone stream; songs the artist only allows after buying are skipped.
- **No downloads**: Bandcamp lives on people buying music, so Sound3DS doesn't download from it. Buy the album on Bandcamp if you want to keep it (you can then send it to the console with Share).
- **Account (experimental)**: Share can connect your Bandcamp account (**Connect Bandcamp**), and then the middle tab becomes **Your collection**. This hasn't worked reliably in our tests (the collection may show up empty), so treat it as experimental.
- Bandcamp has no public API for listening: Sound3DS uses the same routes as its website, so it could stop working if Bandcamp changes them.

---

## 📲 Sound3DS Share: connect your account and send music from your PC
<p align="center">
  <a href="https://github.com/PeppiDev/sound3ds-share">
    <img src="https://raw.githubusercontent.com/PeppiDev/sound3ds-share/main/docs/share-pc.png" alt="Sound3DS Share on the PC" width="640">
  </a>
</p>

**[Sound3DS Share](https://github.com/PeppiDev/sound3ds-share)** is the companion app for your PC (Windows, Linux and, experimentally, macOS). It's **needed to connect your SoundCloud account** (steps in [SoundCloud account](#soundcloud-account)), and it also lets you **fill up Local mode without taking out the SD card**:

1. Open **Sound3DS Share**, browse your folders and pick songs. They're grouped by album with their cover art and tags, and you can fix anything missing (album, artist, track number, cover) before sending.
2. Click **Generate QR**.
3. On the console, open **Settings → Receive from PC** and scan it: the songs download over Wi-Fi to `sdmc:/music` in the background (music keeps playing) and show up in **Local**, each one in its album in the cover flow.

Share also sends **radio playlists** (`.m3u` files with stream addresses): they go to `sdmc:/3ds/sound3ds/playlists/` and show up in Local right away. Sending one again replaces it.

Sound3DS Share downloads and instructions are in its repository: **https://github.com/PeppiDev/sound3ds-share** (the standalone Sound3DS QR app still works, but you don't need it anymore).

---

## 🛠️ Building and running

The project uses an isolated **Podman** container with the official `devkitpro/devkitarm` toolchain.

### 1. Build the `.3dsx`
```bash
./scripts/build_bg.sh
./scripts/build.sh
```
`build_bg.sh` builds the background mode module that the app carries inside. Without it, the app builds the same but without that mode.

### 2. Run it in the Azahar emulator (Citra fork)
```bash
./scripts/run_azahar.sh
```

### 3. Test the HLS/AAC path on the PC
```bash
tests/host/run.sh <folder with playlist.m3u8, init.mp4 and seg0.m4s, seg1.m4s...>
```
Builds the demuxer and Helix AAC for the PC, decodes the segments and compares the result against ffmpeg (it must exceed 40 dB SNR).

### 4. Build the `.cia`
```bash
./scripts/build_cia.sh
```
Requires `makerom` ([Project_CTR](https://github.com/3DSGuy/Project_CTR)) and `bannertool`; by default it looks for them in `~/.local/share/3ds-tools/` (you can set `MAKEROM=` and `BANNERTOOL=`). The icon, banner and banner sound are in `cia/`.

### 5. Install on your console (Old 3DS / 2DS / New 3DS)
- **As a `.cia`**: serve the file with a local server (for example `serve_cia.py`) and use *Remote Install → Scan QR Code* in FBI. It stays on the HOME menu.
- **As a `.3dsx`**: copy `sound3ds.3dsx` and `sound3ds.smdh` to `sdmc:/3ds/sound3ds/` and launch it from the **Homebrew Launcher**.

Binaries aren't stored in the repository; every version is published on GitHub Releases.

---

## 📌 Current status and next steps

- Tested on real hardware: Old 2DS, New 3DS XL and New 2DS XL (Luma3DS). The CSND fallback still needs testing on a console (Azahar doesn't play it).
- Streaming supports progressive MP3 and HLS with AAC-LC in fMP4. DRM-encrypted SoundCloud tracks can't be played.
- AAC decoder load measured by a user on a real Old 3DS: a stable 12-13% (the top screen shows it as a percentage).
- FLAC on an Old 2DS: 16-bit / 44.1 kHz and 24-bit / 96 kHz play fine (decoded on the second CPU core); 192 kHz doesn't keep up.
- 0.9.0 (radio, gapless, instant repeat, new font and themes) and 1.0.0 (background mode, lyrics, equalizer, visualizers and minigames) tested on an Old 2DS.
- Bandcamp's account collection is experimental and didn't show up in our tests.
- The SoundCloud `client_id` is hardcoded and SSL verification is disabled; both will be revisited when evaluating providers.
- The YouTube Music evaluation is in [`docs/YOUTUBE_MUSIC_EVALUATION.md`](docs/YOUTUBE_MUSIC_EVALUATION.md) (in Spanish).

## 🤖 AI usage

Yes, Sound3DS was developed with AI (Claude). I'm not hiding it, and here's how.

It wasn't *vibe coding* (asking a chatbot for things and pasting whatever comes out). It was built with **spec-driven development** (SDD):

1. **Spec first.** Every feature starts from a document: what it must do, why, its limits (the CPU and memory of an Old 3DS, a format, a service) and how we know it's done. I decide the design, the scope and what *won't* be done.
2. **The AI implements against that spec**, in C, with the same devkitPro libraries any homebrew uses.
3. **It gets verified.** First with automated tests in the emulator (Azahar), then on real consoles: Old 2DS, New 3DS XL and New 2DS XL. Nothing ships in a release without working on hardware.
4. **The hardware has the final say.** Several decisions came from measuring on the console, not from theory: the headphone button was found by reading the codec registers on a 2DS, 192 kHz FLAC was dropped because an Old 2DS can't keep up decoding it, and a hang when seeking was found and fixed on the console.

The AI writes most of the code; the decisions, the testing and the responsibility for what gets released are mine. If something breaks, open an issue: I'll be the one reading it.

<details>
<summary>If you only came here to check whether AI was used</summary>

<br>

Then this part is for you. If your review of this project started and ended in this section, you didn't review the project: you reviewed a word. If you dismiss an app, a homebrew or any code as soon as you read "AI", I'd invite you to rethink that criterion, because a criterion that fits in a Ctrl+F isn't a criterion, it's a filter. Judging a program by how it was written instead of by what it does is like judging a book by the typewriter it was typed on. You very likely already use software made partly with AI; the difference is that here you were told.

The useful question isn't "was AI used?" but: does it work? Is it stable? Does it respect the people who use it? Is its code open for review? All of Sound3DS is in this repository. Read it, try it on your console and criticize it for what you find. That kind of criticism actually helps me. "AI slop", on the other hand, isn't criticism: it's the fastest way to have an opinion about something without ever opening it.

The 3DS hasn't had official support for years. What keeps it alive is people making new things for it, with whatever tools they have. Commenting "AI slop" under someone else's work hasn't kept a single console alive yet. If you really care about homebrew quality, this repository takes issues and pull requests; they just take a bit more effort than a comment.

</details>

## 🙌 Credits and third-party licenses

- [minimp3](https://github.com/lieff/minimp3) (CC0) for MP3, RealNetworks' [Helix AAC](https://github.com/pschatzmann/arduino-libhelix) (RPSL) for AAC, [stb_image](https://github.com/nothings/stb) (public domain / MIT) for cover art, [quirc](https://github.com/dlbeer/quirc) (ISC) to read QR codes, [dr_flac](https://github.com/mackron/dr_libs) (public domain / MIT-0) for FLAC and the [Nunito](https://github.com/googlefonts/nunito) font (SIL OFL 1.1).
- [devkitPro](https://devkitpro.org): libctru, citro2d/citro3d, libcurl, mbedTLS and jansson.
- Third-party license texts are in [`THIRD_PARTY_NOTICES.md`](THIRD_PARTY_NOTICES.md).

## 📄 License

Sound3DS is released under the [MIT License](LICENSE). Third-party components keep their own licenses (see [`THIRD_PARTY_NOTICES.md`](THIRD_PARTY_NOTICES.md)); the Helix AAC decoder in `source/helix-aac/` is under the RealNetworks Public Source License.

## Versioning and release notes

See [`CHANGELOG.md`](CHANGELOG.md) (in Spanish) for the history.
