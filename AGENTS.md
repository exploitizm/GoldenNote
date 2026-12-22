# AGENTS.md: rules for everyone working on this repository

This file is for people and for coding agents. Read it fully before you change
anything, then read the docs that cover the part you work on.

## The project in five lines

GoldenNote is a karaoke game for jailbroken PS5 and PS4 consoles and for PC
(Windows, Linux): a song's YouTube video plays, the lyrics and notes scroll by,
singers are scored on pitch, with the console's microphone or with phones. It
builds on ytps5, a native YouTube app for the PS5 (C++20, GPL-3.0-or-later). It
reads UltraStar charts and is *compatible* with AllKaraoke's songs, but it is
**not** a copy of AllKaraoke. Background: [README.md](README.md),
[docs/ARCHITECTURE.md](docs/ARCHITECTURE.md).

## Working on the code

- Say exactly what you did and did not verify. "Should work" is not verification.
- Anything that can only be checked on a console is written down as exact steps:
  what to build, what to upload where, what to press, what to look for, which
  log to send back.
- Do not reformat or refactor code outside your change.
- The UI is the game's own karaoke design ([docs/UI.md](docs/UI.md)), not ytps5's
  YouTube-TV layout. Do not add YouTube-app screens back.

## Repository layout

The game is **GoldenNote** (title ID `PPSA99361`), a fork of ytps5:

```
README.md, AGENTS.md, CLAUDE.md   project overview and rules
docs/                              our docs (ARCHITECTURE, UI, ONLINE, PC, PS4, ...) plus
                                   ytps5's inherited docs (AGC_RENDERER.md, platform/, ...)
src/yt/                            YouTube engine (innertube, decipher, auth, Player)
src/app/                           the game's screens
src/audio/, src/gfx/, src/ui/      mixer, renderer, UI kit
src/platform/ps5/                  console layer (audio out, pad, player, AGC, ...)
src/karaoke/                       platform-neutral karaoke logic (no ytps5 or console headers)
src/net/, src/online/              phones as microphones; online rooms
pc/, ps4/                          the PC (Linux, Windows) and PS4 builds
server/                            the online room server (Cloudflare Worker)
host/                              PC builds: snapshots, smoke, stubs
tests/unit/                        host GoogleTest suite (`make test-unit`)
tests/fixtures/charts/             test charts we wrote ourselves
tools/                             build, test and release scripts
tooling/                           the native toolchain pieces and name-only console import stubs
```

## Build and test

```bash
make deps              # toolchain, ps5-payload-sdk, ps5-opengl, PacBrew sysroot, dav1d
                       # (host needs clang-18, ninja, meson, nasm, python3, curl, git;
                       #  make lint needs clang-format-18 and clang-tidy-18)
make                   # console build -> dist/<TITLE>/ and dist/<TITLE>.zip
make pc                # the PC build (docs/PC.md); make run-pc starts it
make windows           # the Windows program, from WSL (docs/PC.md)
make ps4-deps && make ps4   # the PS4 package (docs/PS4.md)
make test-unit         # host GoogleTest suite, sanitizers on
make test-integration  # build/deploy tooling tests (python)
make test-online       # online rooms against a room server on this PC
make lint              # clang-format check + clang-tidy
make host-snapshots    # renders every screen as PNG into build/snapshots
```

`make lint` must keep passing. Run it **after committing**: part of it skips
untracked files. Rules:

- A new library, font, sound or piece of somebody else's code needs an entry in
  `licences/components.json` and its licence text, then `python3 tools/licences.py write`.
  `make` and `make lint` stop otherwise. A package given to anybody needs its
  corresponding source beside it (`tools/make-source-archive.sh`).
- Host tests must be deterministic, must not touch the network or a console, and
  run under AddressSanitizer/UBSan where the harness supports it.
- Logic goes in platform-neutral code with a host test. Console calls stay behind
  a small boundary in `src/platform/ps5/` (or `ps4/`).
- The console SDK and sysroot live under `.deps/` (`.deps/native/ps5-payload-sdk`,
  `.deps/pacbrew/<version>/sysroot`). Use them read-only.
- Several checkouts (git worktrees) may share one `.deps` and build at the same
  time. Use your own copy if you change a pinned dependency version,
  `PS5_OPENGL_PREFIX` or the set-up scripts: the shared folder holds one version of each.

## Coding style

- Lint tools: if `clang-format-18` / `clang-tidy-18` are not installed, make a
  venv and `pip install clang-format==18.1.8 clang-tidy==18.1.8`; point the
  scripts at them with `CLANG_FORMAT=` / `CLANG_TIDY=`, and run clang-tidy through
  `make tidy` or `make lint` (running `tools/run_clang_tidy.sh` directly misses
  the PacBrew include paths the Makefile supplies).
- C++20. Follow `.clang-format` (LLVM base, 4-space indent, 100 columns, Allman
  braces, `PointerAlignment: Right`, no include sorting) and `.clang-tidy`
  (clang-analyzer core and security checks, warnings are errors). Format what you write.
- `.editorconfig`: UTF-8, LF, final newline, 4 spaces (2 for JSON/YAML).
- Every new source file starts with a header like:

  ```cpp
  // GoldenNote - One-line description of the file.
  // Copyright (C) 2026 GoldenNote contributors
  // SPDX-License-Identifier: GPL-3.0-or-later
  ```

  Files copied from ytps5 keep their original header. Vendored third-party code
  keeps its upstream header and gets an entry in `THIRD_PARTY_NOTICES.md`.
- No exceptions or RTTI in console paths unless the surrounding ytps5 code
  already uses them; no allocation on the audio thread; the audio thread never
  blocks on a lock held by the frame thread.
- Comments say *why*. Match the tone of the surrounding code.
- The console's libc++ has **no floating-point `std::from_chars`/`to_chars`**;
  use `karaoke`'s locale-free decimal parser (`src/karaoke/chart.cpp`) or write
  numbers by hand. Never use locale-dependent `strtod`/`printf("%f")` for data.
- **Bump `kCacheVersion` in `src/karaoke/library.cpp`** whenever the chart
  parser's output or `SongInfo` changes, or old caches keep stale song data.
- **Don't list folders under `/data` with `readdir()` on the console.** It made full
  folders look empty: `/data` appears to refuse directory reads smaller than
  64 KiB. Use `karaoke::PosixFileSystem::list_directory`, which reads through
  `sceKernelGetdents`. PC tests can't catch this.
- `tools/build.sh` compiles every `.cpp` under `src/` into the console build;
  a file there must compile for the console even if nothing calls it yet.

## YouTube

Playback goes through ytps5's existing code. Do not add features that download,
save, cache to disk or redistribute videos or audio.

## Secrets and personal data

- **Never commit secrets or tokens**: `.env`, `yt-token.json`, `auth.json`,
  cookies, OAuth tokens, API keys, console dumps, keys, proprietary PRX/SPRX
  files, SDK binaries.
- Never put anybody's personal details (name, email, accounts, IP addresses,
  home folders) in code, docs, logs that leave the console, commit messages or
  requests to outside services. Write `<PS5_IP>`, `$HOME` or a relative path instead.
- Never commit `build/`, `dist/`, `.deps/`, `.hostdeps/`, recorded audio from the
  console, or other generated output.
