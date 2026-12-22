# Contributing

New to the repository? Start with [AGENTS.md](AGENTS.md): it holds GoldenNote's
rules for people and coding agents (layout, build and test, style, what may be
committed) and wins where this file disagrees. How the game is put together is
in [docs/ARCHITECTURE.md](docs/ARCHITECTURE.md); the screens and look in
[docs/UI.md](docs/UI.md).

## Before committing a change

1. Add a focused unit or integration test for behaviour the change touches.
   Host tests are deterministic and touch neither the network nor a console.
2. Run `make test` (unit tests with sanitizers, and the build tooling tests).
3. Run `make` for the PS5. It checks the generated `runtime/libc.prx` against
   `runtime/libc.prx.sha256`. If the change touches code the other builds
   compile, also run `make pc`, `make windows`, `make ps4` and `make ps4-diag`.
4. For a change to a screen, look at it with `make host-snapshots`
   (`build/snapshots/`).
5. Commit, then run `make lint` (clang-format and clang-tidy; part of it skips
   untracked files, so run it after committing). It must pass.
6. Behaviour that can only be checked on a console is written down as exact
   steps, with the firmware and loader it was seen on.

Never commit `.env`, `build/`, `dist/`, `.deps/`, `.hostdeps/`, the generated
`runtime/libc.prx`, Sony's modules (PRX/SPRX files), SDK binaries, game files,
console dumps, keys, tokens or credentials, or anybody's personal details.

## AllKaraoke and YouTube

- GoldenNote reads the same UltraStar charts as AllKaraoke, but **nothing from
  AllKaraoke** goes in: no code, art, sounds, fonts, UI design, text or name,
  and none of its charts, also not as test fixtures. AllKaraoke's repository
  has no licence. Test charts are ones we write ourselves
  (`tests/fixtures/charts/`). The full rule is in [AGENTS.md](AGENTS.md).
- Playback goes through the existing YouTube code. No feature may download,
  save, cache to disk or redistribute videos or audio.

## Licence and file headers

GoldenNote is GPL-3.0-or-later ([LICENSE](LICENSE)); a contribution is made
under the same licence. Every new file that can hold a comment starts with the
GoldenNote header (adapt the comment syntax and the one-line description):

```cpp
// GoldenNote - One-line description of the file.
// Copyright (C) 2026 GoldenNote contributors
// SPDX-License-Identifier: GPL-3.0-or-later
```

Files inherited from ytps5 (`youtube-tv - …`, `ps5-homebrew-ui - …`) or from
`ps5-native-app-boilerplate` keep their original header. Vendored upstream code
under `src/third_party/` and `third_party/` keeps its upstream licence header
and is listed in [THIRD_PARTY_NOTICES.md](THIRD_PARTY_NOTICES.md). A new
library, font, sound or piece of somebody else's code also needs an entry in
`licences/components.json` and its licence text, then
`python3 tools/licences.py write`; `make` and `make lint` stop otherwise.

## Other rules

- Changes to `tooling/native/` need a deterministic host check and a narrowly
  scoped regression test. Changes the console's loader sees also need results
  from a console before a release.
- Release tags are the exact `contentVersion` from
  `sce_sys/param.json` (`NN.NNN.NNN`, without a `v`): the updater compares the
  tag with it.
