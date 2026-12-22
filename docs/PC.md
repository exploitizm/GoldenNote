# PC version

Decided 2026-12-13 (D-030). The PS5 stays the main target; nothing here may slow it down
or make its code worse.

## Why

1. **Testing without the console.** The user and the workers can try a build in minutes.
2. **Microphones.** PC sound systems accept any USB mic, so two-singer play and SingStar
   dongles can be developed there.
3. Friends without a jailbroken PS5 can play.

## Shape

- **One game, two shells.** `src/` (game, menus, scoring, YouTube engine) is shared as it
  is. Platform code for the PC lives in a new top folder `pc/`, because
  `tools/build.sh` compiles everything under `src/` for the console.
- **SDL3** (zlib licence) for the window, OpenGL context, keyboard, gamepads, sound output
  and microphones. The OpenGL renderer (`src/gfx/`) already exists and is what the host
  pictures use.
- **The video player is shared:** `src/platform/ps5/player_ffmpeg.cpp` is FFmpeg and
  dav1d code with one console part, the hardware decoder, behind `videodec.hpp`. The PC
  build compiles the same file with a decoder that says "not available". The file stays
  close to ytps5, so that its fixes still apply.
- Same behaviour as on the console wherever possible: same screens, settings, files,
  timing rules (monotonic stamps, round trip, `OutputLevel`), same YouTube rules (no
  downloading, D-014), no AllKaraoke content or servers (D-004).

| Part | PS5 | PC |
| --- | --- | --- |
| Start and frame loop | `src/main.cpp` | `pc/main.cpp` |
| Picture | AGC or OpenGL | OpenGL through SDL3 |
| Sound out | `audio_out.*` | SDL3 audio stream, same `Mixer` |
| Mic | `mic_in.*` | SDL3 recording, same `audio::MicSource`; up to four through `audio::MicSet` |
| Input | `pad.*` | SDL3 mouse, text, keyboard and gamepad, same `InputTracker` |
| HTTPS | console curl | system curl (`host/http_host.cpp`) |
| Songs and data | `/data/GoldenNote/songs`, `/download0/hui` | the user's folders, see below |

Folders on Linux: `~/GoldenNote/songs` and `$XDG_DATA_HOME/GoldenNote` (normally
`~/.local/share/GoldenNote`); on Windows `Documents\GoldenNote\songs` and
`%LOCALAPPDATA%\GoldenNote`. Existing `PS5Karoke` folders continue to be used where they are
without moving files (D-041). A start option can name another song folder.

## Desktop installers

The desktop packages use the version in `sce_sys/param.json`, with leading zeros
removed (for example, `01.000.000` becomes `1.0.0`). Increase it for a new
release so package managers recognise upgrades. The native packages use the portable builds' songs
and settings folders. Flatpak shares the songs folder and keeps separate settings.
Normal removal leaves these folders intact. Keep the corresponding source archive alongside any distributed build.

### Windows x64

Install [Inno Setup 6](https://jrsoftware.org/isdl.php) on Windows in addition
to the MSYS2 dependencies below. From WSL run `make windows-installer`.
For a custom compiler location set `ISCC` to the absolute WSL path to
`ISCC.exe`. The build first refreshes the portable folder and then creates
`dist/windows/GoldenNote-<version>-Setup-x64.exe`. Keep the matching debug
symbols separately. The installer is unsigned.

Run Setup to install for the current user in
`%LOCALAPPDATA%\Programs\GoldenNote`. Launch from Start or choose the optional
desktop shortcut. Close the game and run a newer Setup to upgrade in place.
Remove it through Settings → Apps → Installed apps.

### Debian and Ubuntu

Run `make linux-deb` on the target distribution with the Linux build dependencies
plus `dpkg-dev` and `binutils`. The package uses system libraries. The host's
`dpkg-shlibdeps` determines the required versions, so a package built on a
newer distribution may require a rebuild on an older one.

From the folder containing the package, install or upgrade with the actual
filename, for example `sudo apt install ./goldennote_1.0.0_amd64.deb`.
Open GoldenNote from the applications menu or run `goldennote` in a terminal.
Relative `--songs` and `--data` paths refer to the directory you launched
from. Remove the package with `sudo apt remove goldennote`.

### Fedora RPM

Build on the Fedora release you intend to support. The RPM uses its system
libraries and records ELF dependencies automatically. The x86-64 build was
tested on Fedora 44. On a Fedora development machine run

```bash
sudo dnf install rpm-build redhat-rpm-config make gcc-c++ python3 ninja-build pkgconf-pkg-config \
    SDL3-devel libdav1d-devel libcurl-devel openssl-devel libglvnd-devel \
    'pkgconfig(libavformat)' 'pkgconfig(libavcodec)' 'pkgconfig(libavfilter)' \
    'pkgconfig(libavutil)' 'pkgconfig(libswresample)' 'pkgconfig(libswscale)'
make linux-rpm HOST_CC=gcc HOST_CXX=g++ USE_CCACHE=0
```

Install or upgrade with `sudo dnf install ./dist/goldennote-1.0.0-1.fc44.x86_64.rpm`
using the filename from the build. Launch from the menu or run `goldennote`.
Use `sudo dnf remove goldennote` to uninstall.

### Flatpak

Build with Flatpak, Bash, Make and Python 3 on a host with working user
namespaces. Install the SDK and runtime once for your account.

```bash
flatpak remote-add --user --if-not-exists flathub https://dl.flathub.org/repo/flathub.flatpakrepo
flatpak install --user flathub org.freedesktop.Sdk//26.08 org.freedesktop.Platform//26.08
make linux-flatpak
```

The compiler runs inside the SDK. Its object cache lives in `build/flatpak-sdk`.
The bundle includes GoldenNote and its assets. Flatpak downloads missing runtime
components separately. The following commands use the x86-64 bundle.

```bash
flatpak install --user ./dist/GoldenNote-1.0.0-x86_64.flatpak
flatpak run io.github.exploitizm.GoldenNote
```

The application can access `~/GoldenNote/songs`, graphics, gamepads, the display,
audio and microphones, and the network for playback, songs, phones and rooms.
Settings and scores live in `~/.var/app/io.github.exploitizm.GoldenNote/data/GoldenNote`.
To replace a local bundle, install the new file with `--reinstall`. To remove
the application while keeping its data, run
`flatpak uninstall --user io.github.exploitizm.GoldenNote`.

The RPM and Flatpak are unsigned. The release workflow builds them, the Debian
package (on Ubuntu 26.04) and the Windows files for each GitHub release; none is
published to a package repository.

## Steps

| Task | Goal |
| --- | --- |
| T-030 | The game runs in a window under Linux and WSL: songs, video, sound, mic, keyboard and gamepad. A developer tool, not a release |
| T-031 | A native Windows build: `.exe` with its libraries, in a folder that can be copied |
| T-032 | Choosing microphones; two singers with two mics or a stereo dongle (shares its code with T-010 on the console) |
| T-033 | Something to hand to others: settings that make sense on a PC, full screen, licences, a short guide |

The PS4 has a version of its own since D-040 (`ps4/`, T-054); it isn't part of this plan.

## Running it (T-030, works since 2026-12-13)

```bash
make run-pc
make run-pc PC_ARGS="--songs /path/to/songs --data /path/to/data"
```

`make pc` names the missing packages. Windows and Linux start with keyboard shortcuts. Using a controller switches the prompts
to its SDL button layout. Press a mapped key to return to keyboard shortcuts.
Arrows move, Enter confirms, Esc goes back and Space pauses a performance.
In Songs, type to search, including spaces, T and Q. F2 toggles a favourite,
F3 opens search and F4 picks a surprise. Elsewhere T adds a phone in
Microphones and Q handles secondary actions. Page Up and Page Down change
pages. F11 toggles full screen. Click to choose, right-click to go back and
use the wheel to scroll. See the [discovery guide](DISCOVERY.md).
Swapping confirm and back also swaps their prompts. Gamepads work through SDL. The log is `yt.log` in the data folder.

## Windows (T-031, works since 2026-12-13)

```bash
make windows         # dist/windows/GoldenNote: the folder to copy, about 190 MB
make windows-tests   # the unit tests as a Windows program
```

Built from WSL with the MSYS2 in `C:\msys64` (mingw64; `make windows` names missing packages).
Windows' compiler works on a copy in Windows' folder for temporary files
(`GoldenNote-build-<number>`, named in the output; delete it whenever you like).

- `pc/shell.hpp` is what differs around the window: `pc/shell.cpp` for Linux,
  `pc/windows/shell.cpp` for Windows. The rest of `pc/windows/` stands in for the POSIX parts of
  six files in `src/`; nothing of it gets into the console build.
- **Files** (`pc/windows/files.cpp`): UTF-8 names, paths beyond 260 characters, and replacing in
  one step. If another program keeps the old file open, the new one waits beside it as
  `<name>.new` and is used from there; the next start puts it in place.
- **Network** (`pc/windows/network.cpp`): the address for the phones is that of a real card, not of
  WSL, Hyper-V or a VPN. Sockets keep their POSIX names through `pc/windows/include/`.
- **OpenGL**: a newly used function must be added to `pc/windows/include/GL/glcorearb.h`; the
  compiler says so.
- **Certificates** come from Windows, for curl and for FFmpeg.
- **Crash record**: in `yt.log`, as on the console, and Windows' own error report is left out
  because its dump could hold a voice or the sign-in. `pc/windows/crash.cpp` says how to read the
  numbers with `dist/windows/symbols/GoldenNote.debug`; keep that file for every build given away.
- **Package** (`tools/package-windows.py`): reads the import tables for the libraries needed and
  writes their versions and licences into `licences/LIBRARIES.txt`.

## Microphones (T-032)

**Microphones > Add a microphone** lists what the system has. Cross uses one, Cross again takes it
away; four at most. Until something is chosen, the game follows the system's standard microphone.
The first choice keeps that one too, under its real name.

- **Parts.** `audio::MicTable` (`src/audio/mic_set.hpp`, no SDL) decides which chosen microphone is
  which device; `pc/audio.hpp` opens exactly those. Each has its own stream, ring, `MicClock` and
  pitch detector, so block sizes, clocks and the order of callbacks don't matter. `host/fake_mics.hpp`
  imitates devices for tests and pictures.
- **Two on one device.** A device with two channels can be used "As one microphone" or as "Two
  microphones (left and right)"; `receive_pair` takes them apart before anything else sees them. If
  the name contains "USBMIC" or "SingStar", two is suggested. The names are not checked on a real
  dongle yet.
- **Same names.** SDL tells devices apart by a number that lasts while they are plugged in. So two of
  one name stay themselves while the game runs, if one at a time is pulled out. After a new start the
  system's order decides, and if only one of them is there, it is taken for the chosen one.
- **Delays** are kept per microphone in `settings.bin` (version 12), also while it is unplugged or
  taken away (the last 12). The standard one uses `round_trip_ms`, as ever.
- **Plugging.** The standard one is opened anew when any recording device comes or goes; chosen ones
  go on undisturbed. One that can't be opened is tried again after 2 s, then less and less often.
- **Privacy.** Listing opens nothing. Names are in `settings.bin` and on the screen, never in the log
  ("microphone 2"). The first is called "controller" in the log, as on the consoles. Whether Windows
  forbids microphones is read from the registry (`ConsentStore\microphone`).

## Risks

- WSL adds its own sound delay and jitter: calibration will show larger numbers there.
  Judge timing on native Windows or on the console.
- Nothing PC-only may creep into `src/`. `make` and `make lint` for the console stay the
  measure for every change.
