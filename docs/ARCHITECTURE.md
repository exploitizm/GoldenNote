# Architecture

How GoldenNote is put together. GoldenNote is a fork of ytps5, a native YouTube
app for the PS5: it keeps ytps5's YouTube engine, video player, mixer, renderer
and UI kit, replaces its screens with the game's own, and adds the karaoke
logic, the microphones, phones as microphones and online rooms. One source tree
builds the PS5 version (the main target), the PS4 version and the PC versions
(Windows, and Linux for tests).

## Big picture

```
 YouTube ─▶ yt::Service ─▶ Player (FFmpeg) ─┬─▶ picture ─▶ renderer (AGC, OpenGL ES 2.0, OpenGL)
                                            ├─▶ sound ─▶ audio::Mixer ─▶ audio out (48 kHz)
                                            └─▶ clock_s() ─▶ SongClock ─┐
 chart .txt ─▶ karaoke::Chart ──────────────────────────────▶ SingSession ─▶ note tracks, lyrics
                                                                         │
 microphone ─▶ ring ───────┬─▶ audio::VoiceInput ─▶ karaoke::Scorer ◀────┘
 phone ─▶ net::Server ─────┘    (pitch frames)       │
                                                     ├─▶ scores, pitch lines on screen
                                                     └─▶ online::Client ◀──▶ room server (server/)
```

## Platforms

| | PS5 | PS4 | PC |
| --- | --- | --- | --- |
| Start and frame loop | `src/main.cpp` | `ps4/main.cpp` | `pc/main.cpp` |
| Built with | ps5-payload-sdk and PacBrew (`make`) | OpenOrbis (`make ps4`, [PS4.md](PS4.md)) | clang and SDL3 (`make pc`); MSYS2 from WSL (`make windows`, [PC.md](PC.md)) |
| Picture | AGC renderer (`src/platform/ps5/agc/`), the OpenGL one kept as fallback | OpenGL ES 2.0 through Piglet (`ps4/gles2_renderer.*`) | OpenGL (`src/gfx/renderer.*`) |
| Video decode | FFmpeg and dav1d, optional hardware decoder ([HARDWARE_DECODE.md](HARDWARE_DECODE.md)) | FFmpeg in software (`pc/videodec.cpp`), H.264 720p by default | FFmpeg and dav1d (`pc/videodec.cpp`: no hardware decoder) |
| Sound out | `src/platform/ps5/audio_out.*` | the same file | SDL3 audio stream |
| Local microphone | the controller's mic (`src/platform/ps5/mic_in.*`) | a headset on the DualShock 4, through the same file | up to four through SDL3 (`pc/audio.hpp`, `audio::MicSet`) |
| Phones as microphones | yes | yes | yes |
| HTTPS | console curl (`src/platform/ps5/http_curl.cpp`) | `ps4/http_ps4.cpp` | system curl (`host/http_host.cpp`) |
| Online WebSocket | `src/platform/ps5/ws_curl.cpp` | `ps4/ws_ps4.cpp` (`src/online/ws_connect_only.*`) | `host/ws_host.cpp` |
| Songs | `/data/GoldenNote/songs` | `/data/GoldenNote/songs` | `~/GoldenNote/songs`, `Documents\GoldenNote\songs` |

`make pc` builds the Linux version used for development and tests; `make
host-snapshots` and `make smoke` build the same screens without a window. The
console SDK calls stay in `src/platform/ps5/`, `ps4/` and `pc/`; everything else
in `src/` is shared.

**Outbound connections.** All four builds use `src/net/curl_defaults.h` for
HTTP, media and online WebSocket clients. Keep both IPv4 and IPv6 enabled.
PS5 uses `src/platform/ps5/console_resolver.c` to return A and AAAA answers.
PS4, Windows and Linux use their platform resolvers. A connection may use
either family. The local phone server has separate IPv4 subnet checks.

**Folders.** `src/core/folders.*` chooses them with one rule for every
platform: a GoldenNote folder that exists and isn't empty is used; otherwise an
existing folder of the old name (`PS5Karoke`, `PS4Karoke`) is used where it is,
never moved, renamed or deleted (D-041). Songs are read from all of them, new
first. PS5 uses `/download0/hui` for title data. The community cache uses
`/data/GoldenNote/community-ps5` so downloaded charts do not fill the title
storage reservation. On first use the worker copies verified managed charts,
checks each copy and commits any existing catalogue before reclaiming the
duplicated cache files. It keeps the original folder in use if copying fails.
Staged charts with no index require a successful catalogue check to appear.
Personal songs stay in place. The package ships no charts in `/app0/songs`.

## Time: one clock

- **`Player::clock_s()` is the only song clock.** It is media time; it survives
  seeks, pauses and speed changes. Nothing in the karaoke code keeps its own
  song timer.
- Chart time: UltraStar beats map to seconds with
  `t = gap_s + beat * 60 / (bpm * 4)` (UltraStar BPM counts quarter beats). The
  rules (GAP in ms, decimal commas, `#VIDEOGAP`, `#RELATIVE`, `#START`) are in
  `karaoke::Chart` and `src/karaoke/timing.*`, with host tests.
- **Latency.** What the singer hears is `clock_s()` minus the output delay
  (audio buffers, TV). What comes from the microphone is late by the input
  delay. A pitch frame captured at local time `t_mic` is scored against the
  song clock as it was at `t_mic - round_trip`. One number per input,
  `round_trip_ms`, covers both; the calibration screen measures it by playing
  clicks and hearing them back in the microphone. Until somebody calibrates,
  280 ms counts, on the PS4 200 ms.
- **Two times while singing.** `SingSession::position` is where the sound is
  when it leaves the game; scores, the end of the song and online rooms go by
  it. `picture` is what is drawn (lyrics, notes, pitch lines, "now" line,
  countdown, progress): `picture = position - lyrics_ms`. The player sets
  `lyrics_ms` ("Lyrics timing", -300 to +300 ms, saved per console or PC),
  because how long sound and picture take to reach the singer depends on the TV.
  It starts at 0, on the PS4 at -80. Scoring never sees it; the video isn't
  moved.
- **The timing test's click** (Settings) comes from the mixer (`set_pulse`),
  one a second, counted in samples; `pulse_time` says when each left the game
  (`PulseClock` in `src/app/lyrics_timing.hpp`).
- **How well the singing fitted in time** goes into the log after each song,
  for every singer (`karaoke::TimingFit`): the accepted, voiced pitch frames are
  moved against the chart by -300 to +300 ms in steps of 20, and the share that
  hits is written for each shift. The frames are kept in memory only and thrown
  away afterwards.
- The microphone thread stamps each grain with a monotonic time; the frame
  thread converts that to song time using the clock samples it records each
  frame.

### How the game recognises TV sound

Every microphone uses a level gate that learns how loud playback sounds in the room.
Local microphones also compare 32 ms frequency profiles with the mixer's output around
the calibrated delay (±80 ms). Each profile contains 64 relative magnitudes up to 2 kHz.
A close match to at least two output profiles for eight consecutive mic frames suppresses
scoring even above the level gate's ceiling. A different profile ends suppression immediately.
A voice with nearly identical harmonics can still be rejected, and room effects can hide a match.

Profiles stay in memory. The end-of-song log's `spectrum_rejected` counts frames the
level gate would have accepted. Phones send pitch and level only and use the level gate alone.

## Modules

| Module | Where | What it does |
| --- | --- | --- |
| Chart | `src/karaoke/chart.*`, `timing.*` | Parses UltraStar `.txt` (UTF-8 and Latin-1, CRLF, decimal commas, duets, AllKaraoke's extra headers kept as key/values), reports line-numbered errors; beats to seconds |
| Pitch | `src/karaoke/pitch.*` | YIN on 48 kHz mono, low-passed and decimated; a pitch frame (time, Hz, confidence, level, voiced) every 5 ms; no allocation after construction |
| Scoring | `src/karaoke/scoring.*` | Our own rules ([SCORING.md](SCORING.md)): octave-folded semitone distance, tolerance by difficulty (Easy, Normal, Hard), golden notes, phrase bonus |
| Note names | `src/karaoke/note_name.*` | Pitch-class names on the bars and beside the singer's score, with a short hold against flicker |
| Fingerprint | `src/karaoke/fingerprint.*` | The same song on every console whatever its file is called, from its notes and times; used by online rooms |
| Library | `src/karaoke/library.*`, `file_system.*`, `text_fold.*` | Finds charts under the song folders, reads metadata only, folded search, filters, sorts; its own versioned cache file (`library.cache` in the data folder) |
| App song library | `src/app/song_library.*`, `song_browser_model.*` | Loads the cache, rescans on a worker thread, hands the new library to the frame thread by pointer swap; recently played in `played.txt` |
| Microphones | `src/audio/mic_source.hpp`, `mic_ring.hpp`, `mic_clock.*`, `mic_set.hpp` | Capture threads hand stamped grains over lock-free rings; on a PC `MicTable` decides which chosen microphone is which device |
| Voice input | `src/audio/voice_input.*` | Per singer: state, level and pitch frames with capture times, from a local microphone or a phone; pitch runs only while a screen listens |
| Bleed gate | `src/audio/bleed_gate.*`, `src/audio/spectrum.hpp` | Compares microphone levels and local frequency profiles with playback |
| Calibration | `src/audio/round_trip.*`, `src/app/calibration_screen.cpp` | Clicks out, detection in: `round_trip_ms` per input |
| Singing | `src/app/song_clock.hpp`, `sing_session.*`, `song_video.*`, `karaoke_screen.cpp` | `SongClock`: smooth song position. `SingSession`: chart, up to four singers, their scorers, start and end. `SongVideo`: the player behind an interface (a fake on the host) |
| Results and scores | `src/app/results_*`, `high_scores.*` | Results for up to four singers here (eight online); best scores in `scores.txt` |
| Phones | `src/net/` | The HTTPS and WebSocket server the phones talk to (below) |
| Online | `src/online/` | The room client (below) |
| Screens | `src/app/` | Home, song browser, song setup, karaoke screen, results, settings, microphones, calibration, online, YouTube sign-in ([UI.md](UI.md)) |
| UI kit | `src/gfx/`, `src/ui/` | Drawing, fonts, motion, components ([KIT.md](KIT.md), [COMPONENTS.md](COMPONENTS.md), [THEMES.md](THEMES.md)) |

## Local parties

[Party Mode](PARTY.md) keeps the local session and profile records in
`app/party.*` and the atomic snapshot codec in `app/party_store.cpp`.
The controller lives in the screen context. The frame thread services a
bounded HTTPS inbox before updating the current screen. Each command checks
party and participant identity before altering state. Catalogue lookups
run against the immutable library on the server thread. A paused song can
show the party controls without destroying the live SingSession.
The external room protocol and its data files are independent.

[Party games](GAMES.md) are a layer on top. `app/game.*` holds the rules and the
saved state, `app/game_referee.*` reads note shares from the scorers of the live
SingSession, and `app/game_host.*` joins both to the party. The scorer, the
player and the microphones know nothing about them.

## Phones as microphones

The console (or PC) serves a small web page (`assets/phone/`) from its own
HTTPS server (`src/net/server.*`): one thread, non-blocking sockets, ports from
8443 up. The key and certificate are made on the device itself
(`src/net/identity.*`), and the link with a random code is shown as a QR code.
The phone needs no app: the browser opens the microphone, measures the pitch
itself (`pitch.js`) and sends notes with their times over a WebSocket, never
sound. `src/net/phones.*` gives each phone a singer's place (up to four), and
the notes reach `VoiceInput` through a lock-free ring. Each phone has its own
delay. `src/net/address.*` picks the address on the home network (on Windows
that of a real network card, not of WSL or a VPN).

## Online rooms

GoldenNote has its own online play ([ONLINE.md](ONLINE.md)). Every console plays
the YouTube video itself and scores its own singers; the room server only
introduces the consoles, names a common start time and passes small messages
on: scores, and what each console's singers sang (about every 50 ms), so the
others' singing can be drawn on one's own notes. No sound, video, lyrics or
song titles are sent. A room has a five-letter code and up to four consoles; it
can only sing songs everybody has, compared by chart fingerprint.

- **The client** (`src/online/client.*`): one thread owns the WebSocket,
  reconnects, estimates the clock offset to the server (`clock.*`) and keeps
  the live state the screens read. The messages are in `protocol.*` and
  [server/PROTOCOL.md](../server/PROTOCOL.md); singer names come from word lists
  (`names.*`); saved names and the room seat are in `online.json`
  (`storage.*`). Online is off until the player turns it on.
- **The server address** is compiled in (`src/online/server_address.hpp`) and
  can be changed or emptied with `GOLDENNOTE_ONLINE_SERVER=` on any `make`.
  Tests, snapshots and smoke runs never connect to it.
- **The room server** (`server/`, [server/README.md](../server/README.md)) is
  TypeScript for Cloudflare Workers with one Durable Object per room. It also
  runs on a PC; `make test-online` plays rooms against it there.

## What comes from ytps5, and how it is used

- **YouTube and the player.** `yt::Service` resolves a chart's `#VIDEO:v=<id>`
  to streams and handles sign-in and its token; `SongVideo` opens the FFmpeg
  player (`src/platform/ps5/player_ffmpeg.cpp`, shared by all builds).
  `#VIDEOGAP` and `#GAP` become offsets, never seeks into another video.
  `src/yt/innertube.*`, `decipher.*`, `auth.*`, `codec.*` and `http.*` stay
  close to ytps5, unused functions included, so that its YouTube fixes still
  apply. The game streams the video while it plays; it never downloads, saves
  or redistributes videos or audio.
- **Sign-in.** `login_screen` (YouTube's TV-code sign-in on another device)
  stays for YouTube's "confirm you're not a bot" case.
- **Mixer and audio out.** The song's sound goes through the mixer unchanged;
  the game's own sounds go through its buses.
- **Renderer and UI kit.** All drawing goes through `gfx::DrawList` and `ui::`
  components; no direct AGC or GL calls in game code. Host snapshots cover every
  screen.
- **Screens: replaced.** ytps5's YouTube-app screens are gone; GoldenNote's
  screens follow [UI.md](UI.md). `src/app/tv_layout.hpp` remains as a header of
  sizes some code still includes.
- **Settings and saves.** `core::settings` (`settings.bin`) holds difficulty,
  delays, lyrics timing, the microphones chosen on a PC and more.
- **Self-update.** ytps5's updater is still in the code (`src/update/`,
  `src/yt/update.*`) but does nothing: GoldenNote has no release feed yet, and
  a build only checks for updates if it sets `GOLDENNOTE_UPDATE_FEED`.

## Threads

| Thread | Owner | Notes |
| --- | --- | --- |
| Frame | app | input, `Player::update`, voice input, scoring, drawing |
| Player decode and read-ahead | `player_ffmpeg.cpp` | |
| Audio out | platform | mixer render; never blocks on the frame thread |
| Microphone capture | `MicIn` on the consoles, SDL3's recording on a PC | writes a lock-free ring, never allocates |
| Phone server | `src/net/server.cpp` | all phone connections, non-blocking |
| Online | `src/online/client.cpp` | the room's WebSocket |
| Workers | song library scan, cover thumbnails, YouTube requests | own stacks (1 MiB for the library scan); results handed to the frame thread |

## Boundaries

- `src/karaoke/` includes no SDK, console or YouTube header; it takes `double`
  times and `float` samples, so all of it is tested on the host. (It uses the
  SHA-256 code in `src/update/` for fingerprints.)
- Console calls live in `src/platform/ps5/` and `ps4/`; PC calls in `pc/`. A new
  console library gets a name-only stub in `tooling/stubs/` (as
  `libSceAudioIn.c`).
- Nothing from AllKaraoke's code or assets, anywhere ([AGENTS.md](../AGENTS.md)).
