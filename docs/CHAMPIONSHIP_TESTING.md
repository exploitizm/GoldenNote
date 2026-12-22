# GoldenNote Championship Testing & Stabilisation Architecture

This document describes the production championship lifecycle, integration guarantees, and multi-layer test architecture established in Phase 3D.1.

## 1. Production Championship Lifecycle & Game Ownership

Every championship round or GoldenNote Cup match executes through the real party game engine (`game::Host` + `game::Session` + `SingSession` + `Referee` + `KaraokeScorer`).

### Explicit Ownership
- `champ::Session` persists three lifecycle-binding fields in `party.dat` v6 (with automatic migration from v5):
  - `next_performance_id`: monotonically increasing persisted performance identifier (`1, 2, 3, ...`, overflow-safe).
  - `active_performance_id`: the performance ID of the currently running championship-owned game (`0` when idle).
  - `active_game_seed`: the exact `game::Session::seed` of the championship-owned game (`0` when idle).
- `champ::Host::owns_game(const party::State &)` returns `true` if and only if `championship.active()`, `active_game_seed != 0`, and `s.game.seed == c.active_game_seed`.
- **Standalone isolation**: A standalone party game can never contribute results to an active championship, and `launch_active_round()` refuses to clobber an active standalone game.
- **Clean release**: Upon settling a championship performance (or abandoning/cancelling), `champ::Host::release_owned_game()` transitions the owned `game::Session` to `Stage::finished` (or `Stage::cancelled`), resets `referee`, `mod_session`, and `coop_session`, clears round-scoped modifiers so they never leak into subsequent standalone games or karaoke, and clears `active_performance_id` / `active_game_seed` while preserving completed `s.game.rounds` and `s.coop` summary state for display.

## 2. Sequential One-Microphone Duels (GoldenNote Cup & Standard 2P)

- `game::Mode::duel` supports both simultaneous play (2+ microphones: 1 act) and sequential full-song play (1 microphone: 2 acts on `Session::deal({0})`).
- Both singers receive the exact same song, vocal track (`lead_track`), difficulty, compatible modifier configuration, modifier seed, and independent scoring.
- Between Singer A and Singer B, `GamesScreen::Page::intro` serves as the microphone handover screen without prematurely revealing Singer A's final score.
- Across Best-of-3, Best-of-5, escalating, and tiebreak series, `launch_active_round()` deterministically alternates who sings first (`m->songs_played % 2`).
- Saving and reloading between Singer A and Singer B preserves Act 0's completed result so Singer A never has to repeat their performance.

## 3. Centralized Multi-Act Completion Routing

Post-song routing is centralized in `champ::Host::on_song_finished(...)` (shared by `KaraokeScreen` and all automated lifecycle tests):

| Underlying `s.game.stage` | Route | Behaviour |
|---|---|---|
| `Stage::intro` | `PostSongRoute::games_next_act` | Returns to `kGamesScreen` for next act / microphone handover; championship does not ingest yet |
| `Stage::interrupted` | `PostSongRoute::games_interrupted` | Returns to `kGamesScreen` recovery flow; earlier completed acts are preserved |
| `Stage::results` / `finished` (owned) | `PostSongRoute::championship` | Ingests final results once, releases owned game, updates standings/bracket/venues, returns to `kChampionshipScreen` |
| `Stage::results` / `finished` (unowned) | `PostSongRoute::games_results` | Standalone party game returns to `kGamesScreen` |

## 4. Monotonic Result Identifiers & Duplicate Prevention

- Every `launch_active_round()` allocates a fresh `perf_id = c.allocate_performance_id()`.
- `Session::apply_result()` performs transactional pre-validation before mutating `applied_keys`, `total_duration_s`, `played_songs`, or standings.
- Multi-song matches (Best-of-3, Best-of-5, tiebreaks, World Tour retries, repeated custom rounds, and multi-heat rounds) each receive distinct monotonic performance IDs, while repeated callbacks for the same performance (including after save/reload) are idempotently rejected.
- Retrying an interrupted act keeps the same `active_performance_id` and cannot award points twice.

## 5. Multi-Heat Participant Fairness

- `launch_active_round()` never silently truncates `active_ids` to a game mode's maximum singer count.
- Full-song competitive rounds (`standard`, `modifier_challenge`, `mystery_song`, `chaos_challenge`) run `Mode::last` (`rules.sections = 0`) for 3–16 singers (multi-act heats of `available_mics`), `Mode::duel` for 2 singers, and `Mode::save_show` for 1 singer.
- When a mode's per-song capacity is smaller than the active roster (e.g., 16-player `golden_duel`, `king_stage`, `save_show`, or short-song relay), `Session` partitions participants into balanced heats using persisted `heat_remaining` / `heat_accumulated` state, rotating starting order by `current_round` so registration order never biases selection.
- `Perfect Harmony` only runs when all singers can harmonize together or in even pairs (`mics >= participants` or `4p/2m`), substituting `Relay Karaoke` otherwise to prevent uncompletable solo acts.

## 6. Test Architecture & Invocation

| Layer | Location | Command |
|---|---|---|
| Fast championship rules & 1,000-sim | `tests/unit/championship_test.cpp` | `make test-unit GTEST_ARGS='--gtest_filter=*Cup*:*League*:*Decathlon*:*WorldTour*:*Custom*:*Persistence*:*Stress*'` |
| Production lifecycle & recovery | `tests/unit/championship_lifecycle_test.cpp` | `make test-unit GTEST_ARGS='--gtest_filter=ChampionshipDefectRepro*:ChampionshipLifecycle*:ChampionshipRecovery*:ChampionshipAudit*'` |
| Production 1,000-championship / 10,000-round stress | `tests/unit/championship_stress_test.cpp` | `make test-unit GTEST_ARGS='--gtest_filter=ChampionshipProductionStress*'` |
| Dedicated `GOLDENNOTE_UPDATE_FEED` test build | `tools/test-update-feed.sh` | `bash tools/test-update-feed.sh` |
| Desktop self-play & 5-resolution gallery + clips | `tests/pc_selfplay.hpp`, `tools/run-desktop-selfplay.py` | `python3 tools/run-desktop-selfplay.py --binary build/pc/smoke --platform linux --out build/phase3e/desktop_matrix_linux.json` |
| Illustrative UI state snapshots (non-self-play) | `host/championship_3d1_snapshots.hpp` | `bash tools/generate-phase3d1-gallery.sh` |
| Phone companion (ASan/UBSan, TSan, Node, Playwright) | `tests/phone/` | `make test-phone test-party` |
| Online compatibility (35 scenarios incl. `pitch-old`) | `tests/online/` | `OLD_SMOKE_BIN=/path/to/pre-t070/smoke make test-online` |

> **Note on snapshots vs real application self-play**: `host/championship_3d1_snapshots.hpp` renders illustrative UI state snapshots by constructing state directly and does **not** establish end-to-end application self-play. Real input-driven desktop self-play is executed through `tests/pc_selfplay.hpp` (`build/pc/smoke --selfplay <scenario>` on Linux and `smoke.exe --selfplay <scenario>` on native Windows), driving real SDL keyboard/mouse events, real `FakeMic` PCM grains → `PitchDetector` → `KaraokeScorer` → `Referee` → `Host::on_song_finished`, and cold-restart `party.dat` recovery.

### Centralized UI Resume (`champ::Host::resume_session`)
- Both `PartyScreen` and `ChampionshipScreen` (`Page::hub`, `Page::recovery`, and `start_next_song()`) route resumption through `champ::Host::resume_session()`.
- Reopens an active championship-owned `s.game` directly at `GamesScreen` (`Page::song`, `Page::intro` handover, or `Page::interrupted` retry) without calling `launch_active_round()` or allocating a replacement performance ID.
- Recovers settled-but-unapplied results once, never replays an already-applied performance ID, never clobbers an active standalone party game, rechecks microphone and library media availability, and never auto-starts singing on reload.

### Reproducing Stress Failures
The production stress suite uses deterministic seed `0x3d1574e550` and prints full counters (attempted, completed, abandoned, rounds, songs, acts, sequential duels, tiebreaks, interruptions, recoveries, duplicates rejected, launch/result failures, deadlocks, max save size, max phone payload size, elapsed time) on completion or failure.

### Known Recovery Boundaries
- Saving mid-song (during live playback) cannot preserve partial in-progress pitch frames; on reload, `Session::recover()` marks the championship `Stage::interrupted` and `game::Session::recover()` marks the active act `Stage::interrupted` so the host can cleanly retry the interrupted act while preserving all earlier completed acts and heats.

## Phase 3F connected desktop and spectator test

Run from the repository root in a graphical Linux session with the phone test
Python environment, Playwright Chromium, SDL3 and FFmpeg. Use a fresh frames
directory for each recording. The desktop runner uses fixture charts, two
synthetic microphone streams and a temporary party. Only the test build contains
the input driver and optional framebuffer capture.

```sh
PC_TEST=1 bash tools/build-pc.sh
python3 tools/run-desktop-selfplay.py --binary build/pc/smoke --platform linux --out build/phase3f/desktop_matrix_linux.json
mkdir -p build/phase3f/paired/frames
GN_TEST_FRAMES="$PWD/build/phase3f/paired/frames" "${PHONE_PYTHON:-python3}" tools/test-connected-party.py --out build/phase3f/paired
bash tools/generate-phase3f-gallery.sh --record
```

The connected scenario runs separately from the 16 desktop scenarios. Two
isolated Chromium contexts join the SDL application's companion service as
spectators. They make different predictions, observe the lock and vote for
the same song. One reacts, reloads, checks its ballot and confirms the winning
option. The driver waits for that confirmation before continuing. It checks
the winning song during playback, consumption of the pending choice, the
winner and return to the dashboard. No browser action sets a score.

Open `build/phase3f/gallery.html`. The paired video uses wall-clock timestamps
and samples only the application framebuffer at about five frames per second.
Browser video timing is approximate. The desktop stills use staged UI data.
Use the [physical acceptance checklist](PHYSICAL_ACCEPTANCE.md) for microphone
latency, actual sound, controller transitions and console performance.
