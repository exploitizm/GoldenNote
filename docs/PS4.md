# Running GoldenNote on a PlayStation 4

GoldenNote on PS4 is the PlayStation 4 port of GoldenNote (D-040, D-041). It is built with the OpenOrbis PS4
Toolchain and renders through Piglet (OpenGL ES 2.0). The PS5 remains the main target.

## What you need on your PS4

- **A jailbroken PS4** (firmware 5.05, 6.72, 9.00, 11.00, or another firmware supported by
  GoldHEN) with FTP and package installation enabled.
- **Two graphics modules** ([how to get them](#getting-the-two-graphics-modules)):
  - `libScePigletv2VSH.sprx`
  - `libSceShaccVSH.sprx`

  These files belong to Sony and are **never** included in the repository or in any shareable
  package. **They are a pair** and must come from the same place: the console's own Piglet does
  not work together with another shader compiler. A pair known to work (with another program, on a
  PS4 Pro) has 744,208 and 10,394,272 bytes.

## Getting the two graphics modules

Piglet is Sony's OpenGL ES library. The copy in the console's own firmware lacks a matching shader
compiler, so homebrew that draws with OpenGL ES uses a separate pair of modules.

**If another homebrew with this pair already runs on your PS4**, such as the Super Mario 64 or Ship
of Harkinian port, look in `/data/self/system/common/lib/` over FTP. If both files are there,
GoldenNote finds them by itself and you can skip step 1 of the installation.

**Otherwise, copy them out of RetroArch on your PS4:**

1. Install RetroArch for PS4 and start it. Leave it running.
2. Connect to the PS4 with an FTP client set to **binary mode** (in FileZilla: *Transfer → Transfer
   type → Binary*).
3. Under `/mnt/sandbox/`, open the folder of the running RetroArch and find `sce_module` inside it.
   It is there only while RetroArch runs.
4. Download `libScePigletv2VSH.sprx` and `libSceShaccVSH.sprx`, both from that folder.

This way is described for RetroArch R4 in the
[orbisdev guide](https://github.com/OpenPS4/guide-to-install-orbisdev#requirements). We have not
tested it with GoldenNote, and other RetroArch versions may hold different files.

**Check both files on your PC before you use them.** This pair is listed by the
[Ship of Harkinian PS4 port](https://github.com/alechurri/shipofharkinian-ps4/blob/main/docs/INSTALL.md):

| File | Bytes | SHA-256 |
|---|---|---|
| `libScePigletv2VSH.sprx` | 744,208 | `69d6b3adc85b6edf5208b7f18fad3b2638ae7c4648f78880877bae3aa4202efd` |
| `libSceShaccVSH.sprx` | 10,394,272 | `0a64982b0d7e33701745ab5180a1d314c11980215e418d14e868c75de3ca1e12` |

On Windows, `Get-FileHash <file>` in PowerShell shows the SHA-256; on Linux, `sha256sum <file>`. A
different value means another version or a damaged copy: download the file again in binary mode. A
different but intact pair may work too.

Please don't ask for these files in our issues or attach them there.

## How to install

**Delete versions from before 2026-12-15 first** (both *GoldenNote* / old *PS4Karoke* and *GoldenNote Diag* / old *PS4Karoke Diag*: Options →
Delete). The package has another category since then (`gde` instead of `gd`, as Piglet needs it),
and the system does not install one over the other. Your songs and modules in `/data` stay.

1. **Copy your Piglet modules to the PS4** over FTP, in **binary mode**, into:
   ```text
   /data/GoldenNote/modules/libScePigletv2VSH.sprx
   /data/GoldenNote/modules/libSceShaccVSH.sprx
   ```
   If another program has put a pair into `/data/self/system/common/lib/`, that one is found, too.
   The order: the package itself, `/data/GoldenNote/modules/`, `/data/PS4Karoke/modules/`, `/data/PS5Karoke/modules/`,
   `/data/piglet/`, `/data/self/system/common/lib/`, and the console's own folder last. Both
   modules are always taken from one folder; a folder with only one of them is passed over.

   Upload in binary mode here, too: text or automatic mode damages the files. The Ship of Harkinian
   port also reports damaged copies from WinSCP and recommends FileZilla.

   If the game can't start, a system notification says why, and the game closes by itself.

2. **Install the package** from USB or over FTP using GoldHEN's Package Installer:
   - Start with the diagnostic build first (`dist/GoldenNote-PS4-diag.pkg`, built with
     `make ps4-diag`) to verify modules, graphics, memory, folders, songs, certificates, HTTPS,
     online room server, sound, controller, phone server, and frame time on one screen.
   - Then install the game (`dist/GoldenNote-PS4.pkg`, built with `make ps4`).

   > **Personal-only build:** If you set `PS4_PIGLET_DIR=/path/to/your/sprx` when running
   > `make ps4`, the build script creates `dist/GoldenNote-PS4-PERSONAL-DO-NOT-SHARE.pkg` with your
   > modules inside. Never share or upload that file.

## Where songs go

Put UltraStar song folders (one folder per song, containing its `.txt` chart) in:

```text
/data/GoldenNote/songs/
```

GoldenNote also scans existing `/data/PS4Karoke/songs/` and `/data/PS5Karoke/songs/` folders without moving files. Saved settings, YouTube sign-in, high scores, and the song library cache live in
`/data/GoldenNote/data/` (or `/data/PS4Karoke/data/` if it already exists; before 2026-12-15: `/download0/hui/`; the title has no storage of its own
any more). They stay when you delete the title. **Don't give that folder to anybody:** the YouTube
sign-in is in it.

## Microphones and singing

The DualShock 4 has no built-in microphone, only a 3.5 mm headset jack. The main way to sing on
PS4 is with **phones** on the same home Wi-Fi:

1. Open **Microphones** from Home (or press **Triangle** during song setup).
2. Scan the QR code with up to four phones — no phone app is needed.
3. Plugging a wired headset into the DualShock 4 works as **Headset** if you prefer a local mic.

## Video settings and performance

All video decoding on PS4 runs in software on the console's Jaguar CPU cores. The game is made for
the PS4 and PS4 Slim and asks for none of the Pro's extra power. Its heap has 256 MiB (192 if that
is refused) and lies in the *system's flexible memory*, else in direct memory: the title's own
flexible memory, about 255 MiB, belongs to Piglet. Because of this:

- PS4 defaults to **H.264 at 720p** (`VP9` off, `AV1` disabled, hardware decode hidden).
- **Online rooms** work on PS4 with PS5, Linux and Windows players using GoldenNote's RFC 6455
  WebSocket client over libcurl (`CURLOPT_CONNECT_ONLY`) and mbedTLS with the same strict
  certificate verification as HTTPS. Online play stays off until you enable it in Online or
  Settings; saved rooms and names live in `/data/GoldenNote/data/online.json`.
- **HTTPS** always checks TLS certificates using the console's CA store if readable from the
  sandbox, or the bundled Mozilla CA certificate list (`/app0/assets/certs/cacert.pem`). It
  never disables certificate verification.

## The log

Everything from the first instruction on is in one file, also what Piglet says itself and the
record of a crash:

```text
/data/GoldenNote.log
```

Each start begins with `======== start` (existing `/data/PS4Karoke` setups continue writing `/data/PS4Karoke.log`). Past 256 KiB the next start moves the file to
`/data/GoldenNote.log.prev`. It contains no tokens, cookies or passwords. To fetch it from a PC:

```bash
curl ftp://<PS4-IP>:2121/data/GoldenNote.log -o GoldenNote.log
```

Every step has a line before (`->`) and after it (`ok` or `FAILED`). **If the log ends with a `->`
line, that step crashed or never came back.**

| Question | Line |
|---|---|
| Where does the heap lie? | `heap: 256 MiB of system flexible memory: ok` |
| Is a system module or a function missing? | `module ...: MISSING`, `function ... is MISSING`, later `refused: ...` |
| Is time measured rightly? | `clock check`: *game* and *libc++* must say about 100 ms |
| Are file sizes right? | `file size check`: three equal numbers |
| Which graphics modules, how large? | `looking in ...`, `-> loading ... (N bytes)` |
| Is a graphics module missing or damaged? | `FAILED` after `-> loading ...`: `0x80020002` means the file is not there, `0x8002000D` usually a damaged copy |
| How much memory is free? | `memory before Piglet`, `memory with Piglet running` |
| Which configuration of Piglet works? | the last `configuration N` before `ok: eglGetDisplay` |
| Does Piglet show anything at all? | `ok: first picture: one colour, no shader` |
| Does the shader compiler work, how fast? | `-> shader ...`, `ok: compiling the shaders` |
| Does the game draw? | `the game's first picture is out, OpenGL error 0x0` |

## Trying something else without a new package

The text file `/data/GoldenNote/graphics.txt` (or `/data/PS4Karoke/graphics.txt`) is read at every start. All lines are optional:

```text
config=4
swap=1
modules=/data/some/folder
```

- `config` (1 to 9): the configuration of Piglet to try first. The others follow if it fails.
- `swap`: `0` (the default) lets the game's own timer wait for the next picture, `1` the system.
  Try `1` if the picture tears. If the game then hangs at `eglSwapBuffers`, delete the line.
- `modules`: a folder to take both modules from before all others.

Delete the file to get the defaults back.

### Optional shaders and retrying after a shader crash

Only the `quad` and `mesh` shaders are required. The `backdrop` and `blur` (frosted glass) shaders
are optional: before compiling each one, GoldenNote writes its name into:

```text
/data/GoldenNote/shader_skip.txt
```

and removes it once the compiler returns. If `libSceShaccVSH` crashes inside an optional shader,
its name stays in that file and the next start skips it automatically (drawing a plain colour
instead of the backdrop, or skipping glass blur) so the game never gets stuck twice at the same
shader. **To try all shaders again**, delete `/data/GoldenNote/shader_skip.txt`.

## OpenOrbis header constants vs PS4 (FreeBSD 9) kernel

OpenOrbis' C library is a musl port whose headers converted `errno`, `open`/`fcntl`, `mmap`, and
`SOL_SOCKET`/`SO_*` to FreeBSD 9, but left Linux values in several other headers while forwarding
the underlying calls straight to `libkernel`. Every mismatch is translated at link time via
`--wrap` in `ps4/clock_ps4.cpp` and `ps4/syscall_wrap_ps4.cpp` (verified by
`tests/unit/ps4_plan_test.cpp` and `tests/test_ps4_kernel_numbers.py`).

| Group / constant | OpenOrbis header | FreeBSD 9 / PS4 kernel | Translation | What breaks without translation |
|---|---|---|---|---|
| `CLOCK_MONOTONIC` / `CLOCK_PROCESS_CPUTIME_ID` / `CLOCK_THREAD_CPUTIME_ID` / `CLOCK_BOOTTIME` | `1` / `2` / `3` / `7` | `4` / `15` / `14` / `4` | `ps4/clock_ps4.cpp` (`--wrap=clock_gettime`, `clock_getres`, `clock_nanosleep`, `pthread_condattr_setclock`) | `1` is CPU time on PS4; all frame timing, sleeps, and timed waits break |
| `SA_SIGINFO` | `0x4` | `0x40` | `ps4/syscall_wrap_ps4.cpp` (`--wrap=sigaction`) | `0x4` is `SA_RESETHAND`; kernel calls handler as `(sig, code, ctx)` with `info=1`, crashing `on_fatal` at `0x19` |
| `SA_ONSTACK` / `SA_RESTART` / `SA_RESETHAND` / `SA_NODEFER` / `SA_NOCLDSTOP` / `SA_NOCLDWAIT` | `0x08000000` / `0x10000000` / `0x80000000` / `0x40000000` / `0x1` / `0x2` | `0x1` / `0x2` / `0x4` / `0x10` / `0x8` / `0x20` | `ps4/syscall_wrap_ps4.cpp` (`--wrap=sigaction`) | Signal stack, restart, and one-shot flags silently ignored or inverted |
| `SIGBUS` / `SIGUSR1` / `SIGUSR2` / `SIGCHLD` / `SIGCONT` / `SIGSTOP` / `SIGTSTP` / `SIGURG` / `SIGIO` / `SIGSYS` | `7` / `10` / `12` / `17` / `18` / `19` / `20` / `23` / `29` / `31` | `10` / `30` / `31` / `20` / `19` / `17` / `18` / `16` / `23` / `12` | `ps4/syscall_wrap_ps4.cpp` (`--wrap=sigaction`, `pthread_sigmask`) | `SIGBUS` registers on `SIGEMT` (7) instead of `SIGBUS` (10); `SIGUSR1`/`SIGUSR2` hit wrong signals |
| Sending a signal: `raise`, `kill`, `pthread_kill` | the numbers above | the numbers above | `ps4/syscall_wrap_ps4.cpp` (`--wrap=raise`, `kill`, `pthread_kill`; `abort` calls `raise`) | `raise(SIGUSR1)` sends `10`, which is `SIGBUS`: the handler registered for 30 isn't called, and the crash record writes a CRASH line although nothing is wrong |
| `SIG_BLOCK` / `SIG_UNBLOCK` / `SIG_SETMASK` | `0` / `1` / `2` | `1` / `2` / `3` | `ps4/syscall_wrap_ps4.cpp` (`--wrap=pthread_sigmask`; `sigprocmask` calls it) | `SIG_BLOCK` passes `0` (`EINVAL`), `SIG_UNBLOCK` blocks, `SIG_SETMASK` unblocks |
| `stack_t` layout & `SS_DISABLE` | `ss_flags` @ `+8`, `ss_size` @ `+16`; `SS_DISABLE = 2` | `ss_size` @ `+8`, `ss_flags` @ `+16`; `SS_DISABLE = 4` | `ps4/syscall_wrap_ps4.cpp` (`--wrap=sigaltstack`) | `sigaltstack` reads/writes size and flags swapped; alternate signal stack never activates |
| `MSG_DONTWAIT` | `0x40` | `0x80` | `ps4/syscall_wrap_ps4.cpp` (`--wrap=sendto`, `recvfrom`, `sendmsg`, `recvmsg`) | **`0x40` is `MSG_WAITALL` on PS4** — phone server `recv()` would block/stall waiting to fill the buffer |
| `MSG_NOSIGNAL` | `0x4000` | `0x20000` | `ps4/syscall_wrap_ps4.cpp` (`--wrap=sendto`, `sendmsg`) + `SO_NOSIGPIPE` (`0x800`) in `src/net/server.cpp` | Disconnecting a phone mid-`send()` raises `SIGPIPE` and kills the game |
| `MSG_WAITALL` / `MSG_EOR` / `MSG_TRUNC` / `MSG_CTRUNC` | `0x100` / `0x80` / `0x20` / `0x8` | `0x40` / `0x8` / `0x10` / `0x20` | `ps4/syscall_wrap_ps4.cpp` (`--wrap=sendto`, `recvfrom`, `sendmsg`, `recvmsg`) | Wrong message flags passed to kernel (`MSG_EOR` acts as `MSG_DONTWAIT`, etc.) |
| `TCP_KEEPIDLE` / `TCP_KEEPINTVL` / `TCP_KEEPCNT` | `4` / `5` / `6` | `0x100` / `0x200` / `0x400` | `ps4/syscall_wrap_ps4.cpp` (`--wrap=setsockopt`, `getsockopt`) | `libcurl` TCP keepalive options fail with `ENOPROTOOPT` or hit wrong TCP option |
| `IP_TTL` / `IP_MULTICAST_IF` / `IP_MULTICAST_TTL` / `IP_ADD_MEMBERSHIP` / `IPV6_V6ONLY` | `2` / `32` / `33` / `35` / `26` | `4` / `9` / `10` / `12` / `27` | `ps4/syscall_wrap_ps4.cpp` (`--wrap=setsockopt`, `getsockopt`) | IPv4/IPv6 socket options in `libcurl`/`FFmpeg` fail or set the wrong option |
| `SOCK_NONBLOCK` / `SOCK_CLOEXEC` | `0x800` / `0x80000` | `0x20000000` / `0x10000000` | OpenOrbis `libc.a` `socket()` strips `0x80800` on `EINVAL` and falls back to `fcntl(F_SETFL, 4)` / `F_SETFD` | Handled by OpenOrbis' `socket()` fallback |
| `F_DUPFD_CLOEXEC` | `1030` (`0x406`) | `17` (`0x11`) | Not used in game; OpenOrbis `fcntl()` tries `0x406` then `F_SETFD` | Unused by GoldenNote |
| `POLLWRNORM` | `0x100` | `0x4` | Not used (we use `POLLIN`/`POLLOUT`/`POLLERR`/`POLLHUP`/`POLLNVAL`, which match) | Unused by GoldenNote |
| `PTHREAD_SCOPE_SYSTEM` / `PTHREAD_SCOPE_PROCESS` | `0` / `1` | `2` / `0` | Not used (`pthread_attr_setscope` is never called) | Unused by GoldenNote |
| `errno` (`EAGAIN=35`, `EWOULDBLOCK=35`, `EINPROGRESS=36`, `EPIPE=32`, all 83 checked) | Matches FreeBSD 9 | Matches FreeBSD 9 | None needed (`__errno_location` jumps to `libkernel`'s `__error`) | — |
| `open` (`O_NONBLOCK=4`, `O_CREAT=0x200`, `O_TRUNC=0x400`, `O_APPEND=8`, `O_CLOEXEC=0x100000`) & `fcntl` (`F_GETFL=3`, `F_SETFL=4`, `F_SETFD=2`) | Matches FreeBSD 9 | Matches FreeBSD 9 | None needed | — |
| `SOL_SOCKET` (`0xffff`), `SO_REUSEADDR` (`4`), `SO_KEEPALIVE` (`8`), `SO_ERROR` (`0x1007`), `TCP_NODELAY` (`1`) | Matches FreeBSD 9 | Matches FreeBSD 9 | None needed | — |
| `PROT_*`, `MAP_*` (`sys/mman.h`) | Matches FreeBSD 9 | Matches FreeBSD 9 | None needed | — |
| `PTHREAD_CREATE_*`, `PTHREAD_MUTEX_*` (`pthread.h`) | Matches FreeBSD 9 | Matches FreeBSD 9 | None needed | — |
| `sysctl` / `FIONBIO` | Not present in OpenOrbis headers (`bits/ioctl.h` only has `LINUX_FIONBIO`) | FreeBSD `sysctl` / `0x8004667e` | PS4 uses `/dev/urandom` (`getentropy`) and `fcntl(O_NONBLOCK)` instead | — |

## OpenOrbis `libc.a` ENOSYS stubs

OpenOrbis' `libc.a` implements several Linux/POSIX functions as 6-instruction stubs that set `errno = ENOSYS (78)` and return `-1`. `tools/ps4-imports.py check` inspects every finished PS4 ELF with `llvm-objdump` and fails the build if any called `ENOSYS` stub appears outside the audited list below:

| Function | Callers in `GoldenNote-PS4.elf` | What it breaks | Status |
|---|---|---|---|
| `syscall` | `libc++abi` `PlatformThreadID()` (via `__cxa_guard_acquire`) | Returning `-1` gives every thread the same 32-bit ID, causing `libc++abi: __cxa_guard_acquire detected recursive initialization` whenever two threads initialize a function-local `static` together (e.g. `ThumbCache`'s two cover workers entering `curl_global_init`) | **Fixed** via `--wrap=syscall` in `ps4/syscall_wrap_ps4.cpp` (`SYS_gettid` -> `scePthreadGetthreadid()`; any other number logs once and returns `ENOSYS`) |
| `fstatat64` | `lstat64` <- FFmpeg `file_read_dir` | FFmpeg directory listing (`avio_open_dir`) fails with `ENOSYS` | Harmless — GoldenNote never opens directories through FFmpeg (song scanning uses `sceKernelGetdents` + `stat`) |
| `prctl` | FFmpeg `frame_worker_thread` (`PR_SET_NAME`) | FFmpeg decoder threads do not get OS debug names | Harmless — FFmpeg ignores the return value |
| `sched_getaffinity` | FFmpeg `av_cpu_count` | `av_cpu_count()` falls back to `1` core when `thread_count == 0` | Harmless — `player_ffmpeg.cpp` sets `codec->thread_count = 4` explicitly |
| `sysinfo` | `sysconf` <- `std::thread::hardware_concurrency()`, `dav1d_num_logical_processors` | `hardware_concurrency()` returns `0`; `dav1d` sees `1` core | Harmless — AV1 is disabled on PS4 and we do not size thread pools from `hardware_concurrency()` |
| `uname` | `gethostname` <- `Curl_gethostname` | `gethostname()` fails with `ENOSYS`; libcurl falls back to `""` | Harmless — only used by libcurl for NTLM/SMTP/FTP/Kerberos, not HTTPS |
