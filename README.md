# GoldenNote

A karaoke game for jailbroken **PS5** and **PS4** consoles and for **Windows** and **Linux**.
Pick a song, its YouTube video plays, the lyrics and notes scroll by, and every
singer is scored on pitch. Sing alone or with up to four people, with phones as
microphones, and online with other GoldenNote players.

GoldenNote is homebrew: it runs only on consoles that run unsigned code.

## Downloads

The [releases page](https://github.com/exploitizm/GoldenNote/releases) has these
files, the source they were built from and their checksums (`SHA256SUMS`):

| Platform | File | How to install |
| --- | --- | --- |
| **PS5**, app folder | `PPSA99361.zip` | Extract it into a folder named `PPSA99361` and upload that folder to `/data/homebrew` ([docs/platform/DEPLOYMENT.md](docs/platform/DEPLOYMENT.md)) |
| **PS5**, package | `GoldenNote-<version>-PS5.pkg` | Experimental: install it with the console's package installer ([docs/platform/RELEASE_ZIP.md](docs/platform/RELEASE_ZIP.md)) |
| **PS4** | `GoldenNote-<version>-PS4.pkg` | Install it with GoldHEN, then copy two modules from your own console ([docs/PS4.md](docs/PS4.md)) |
| **Windows** | `GoldenNote-<version>-Setup-x64.exe`, or `GoldenNote-<version>-Windows-x64.zip` without installing | Run it. It is unsigned, so Windows may warn |
| **Linux** | `.flatpak` for any distribution, `.deb` for Ubuntu 26.04, `.rpm` for Fedora 44 | [docs/PC.md](docs/PC.md) |

On a PS5, use the folder or the package, not both: they share a title ID. What is
in each version: [CHANGELOG.md](CHANGELOG.md).

## Platforms

| Platform | What you need | Build |
| --- | --- | --- |
| **PS5** (the main target) | A jailbroken PS5 with an ELF loader on port 9021 and a homebrew environment. Developed and tested on firmware 12.70 with ShadowMount+; other combinations are untested | `make` |
| **PS4** | A jailbroken PS4 with GoldHEN (FTP and package installation), and two graphics modules copied from **your own** PS4, which are never shipped ([docs/PS4.md](docs/PS4.md)) | `make ps4` |
| **Windows** | A 64-bit Windows PC | `make windows-installer` or portable `make windows` ([docs/PC.md](docs/PC.md)) |
| **Linux** | Flatpak, or a matching Debian, Ubuntu or Fedora release | `make linux-flatpak`, `make linux-deb` or `make linux-rpm` ([docs/PC.md](docs/PC.md)) |

Every platform needs network access to YouTube. Phones need to be on the same
home network as the console or PC.

## What it does

- **One to four singers.** Up to four singers per song, each with a colour; duets
  with a part per singer.
- **Phones as microphones.** Scan a QR code with a phone's browser, no app. The
  phone measures the pitch itself and sends notes, never sound.
- **Microphones.** On the PS5 the controller's microphone; on the PS4 a headset
  on the DualShock 4 (supported, not yet tested); on a PC up to four USB microphones (a SingStar adapter
  can be used as two: left and right).
- **Scoring on pitch** with three difficulties (Easy, Normal, Hard), golden notes
  and a bonus per lyric line ([docs/SCORING.md](docs/SCORING.md)). Note names can be shown
  on the bars and beside each singer's score.
- **Calibration** of each microphone's delay, and a lyrics timing setting for
  the TV.
- **Online rooms.** Create or join a room with a five-letter code; PS5, PS4 and
  PC players sing the same song together, see each other's scores and the
  others' singing on their own notes. It goes through GoldenNote's own room
  server ([docs/ONLINE.md](docs/ONLINE.md), [server/](server/README.md)). Only
  scores and notes are sent, never sound or video. Online is off until you turn
  it on.

## Local parties

Choose **Party** on Home and **Start party**. Scan the dashboard QR code
to browse and request songs without a microphone. Use **Singers** for
local guests, **Requests** for approvals and **Up next** to start the queue.
**Profiles** keeps personal records and favourites on this installation.
**Party games** there has five competitions: Pass the Mic, Golden Duel, Battle
of the Bands, King of the Stage and Last Singer Standing ([rules](docs/GAMES.md)).
See [Party Mode and the phone companion](docs/PARTY.md) for controls,
recovery, limits and physical testing.

## Songs

In **Sing**, type to search on a PC or press the top face button for the
on-screen keyboard. Move up from the first row to combine filters or change
the sort order. Press **F2** or click the right stick to save a favourite.
**F4** or the left face button picks a surprise from the results. You can
pick again before opening setup. See [controls and hardware checks](docs/DISCOVERY.md).

GoldenNote checks the [community catalogue](https://github.com/exploitizm/GoldenNote-songs)
at startup. Choose **Settings → Songs → Check for song updates** to check manually.
Turn off **Automatic song updates** for manual checks only, or **Community catalogue**
to hide downloaded charts and stop checking. **Rescan personal songs** works offline.
The **Recently added** sort uses local chart file times, including revised charts. The library
opens from local storage while the game checks for updates. If a pack fails, GoldenNote tries individual charts.
Verified updates are available even if some charts fail. Failed replacements keep
their previous verified versions. Retry missing updates in Settings. A revision
keeps the song’s scores and play history. On the next launch with the catalogue
enabled, GoldenNote cleans up obsolete downloaded revisions. Video playback still requires YouTube.

On PS5, allow the first scan to finish while GoldenNote transfers verified
community charts to `/data/GoldenNote/community-ps5/`. If an earlier download
stopped partway through, use **Settings → Songs → Check for song updates**
to finish the catalogue. Keep personal charts outside the managed cache.

To add personal songs, put each UltraStar `.txt` chart in its own folder under
the path below and include `#VIDEO:v=<id>`. Personal charts take priority over
matching community entries.

| Platform | Song folder |
| --- | --- |
| PS5, PS4 | `/data/GoldenNote/songs/` |
| Windows | `Documents\GoldenNote\songs` |
| Linux | `~/GoldenNote/songs` |

Charts contain lyrics and melodies that belong to others; use charts you may
use.

## AllKaraoke: compatible, not a copy

The idea comes from [AllKaraoke](https://github.com/Asvarox/allkaraoke), a
browser karaoke game by Asvarox. GoldenNote is **not a copy or a port** of it
and is not affiliated with it. It has its own name, look, sounds and code.

GoldenNote reads UltraStar charts, including AllKaraoke's extra headers.
The initial community catalogue includes validated charts from an AllKaraoke
collection. GoldenNote uses its own catalogue hosting and online rooms.

## Building

On Linux or WSL2 with `clang-18`, `ninja`, `meson`, `nasm`, `make`, `python3`,
`curl` and `git`:

```bash
make deps        # toolchains and libraries, into .deps/
make             # PS5: dist/<TITLE>/ and dist/<TITLE>.zip
make ps5-fpkg-deps && make ps5-fpkg  # optional experimental native PS5 .pkg
make linux-deb   # Debian or Ubuntu installer for the build host's distribution
make linux-rpm   # Native RPM, build on Fedora
make linux-flatpak  # Flatpak bundle using the Freedesktop 26.08 SDK
make windows-installer  # Windows setup EXE, from WSL with MSYS2 and Inno Setup 6
make pc          # Linux; make run-pc starts it
make windows     # Windows, from WSL with MSYS2 (docs/PC.md)
make ps4-deps && make ps4   # PS4 package (docs/PS4.md)
make test        # unit and integration tests
```

More: [docs/platform/GETTING_STARTED.md](docs/platform/GETTING_STARTED.md)
(host set-up, PS5 build and deploy), [docs/PC.md](docs/PC.md),
[docs/PS4.md](docs/PS4.md).

## Documentation

| File | What it is |
| --- | --- |
| [AGENTS.md](AGENTS.md) | Rules for everyone working on the code, people and coding agents |
| [CONTRIBUTING.md](CONTRIBUTING.md) | What to check before committing |
| [CHANGELOG.md](CHANGELOG.md) | What each version brings |
| [docs/ARCHITECTURE.md](docs/ARCHITECTURE.md) | How the game is put together |
| [docs/UI.md](docs/UI.md) | The game's screens and look |
| [docs/SCORING.md](docs/SCORING.md) | How singing is scored |
| [docs/GAMES.md](docs/GAMES.md) | The five party games: rules, points and how they are built |
| [docs/PC.md](docs/PC.md), [docs/PS4.md](docs/PS4.md) | The PC and PS4 versions |
| [docs/ONLINE.md](docs/ONLINE.md), [server/README.md](server/README.md) | Online rooms and the room server |
| [docs/KIT.md](docs/KIT.md), [docs/COMPONENTS.md](docs/COMPONENTS.md) | The UI kit |
| [docs/platform/](docs/platform/README.md) | The PS5 build, packaging and runtime |

## Contributing

Read [AGENTS.md](AGENTS.md) and [CONTRIBUTING.md](CONTRIBUTING.md) first. In
short: run the tests and `make lint`, keep console calls behind the platform
folders, never add AllKaraoke's code, art or charts, and never add anything that
downloads or saves YouTube videos.

## Credits

- [ytps5](https://github.com/haasele/ytps5), a native YouTube app for the PS5:
  GoldenNote is a fork of it and keeps its YouTube engine, video player, mixer,
  renderer and UI kit. ytps5 is built on BlackBearReloaded's
  [ps5-native-app-boilerplate](https://github.com/blackbearreloaded/ps5-native-app-boilerplate)
  and [ps5-homebrew-ui](https://github.com/blackbearreloaded/ps5-homebrew-ui).
- The **UltraStar** `.txt` chart format, from the UltraStar karaoke community.
- The PS4 version is built with the
  [OpenOrbis PS4 Toolchain](https://github.com/OpenOrbis/OpenOrbis-PS4-Toolchain).
- Libraries, fonts and other parts by others are listed in
  [THIRD_PARTY_NOTICES.md](THIRD_PARTY_NOTICES.md), with their licence texts in
  `licences/`.

## Licence

**GPL-3.0-or-later** ([LICENSE](LICENSE)), like the code it is built on.
Whoever gives a build to somebody must give its source code with it
(`tools/make-source-archive.sh`).

## Legal

An independent homebrew project, not affiliated with Sony, Google/YouTube or
AllKaraoke. Using YouTube this way is against YouTube's terms of service; this
project is for personal homebrew use and never downloads or redistributes
videos. "PlayStation", "PS5", "PS4" and "YouTube" belong to their owners.
