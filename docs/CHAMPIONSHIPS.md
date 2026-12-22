# Championships, Tournaments, Leagues & World Tour (Phase 3D)

GoldenNote's Phase 3D Championship system links existing competitive party games (Phase 3A),
gameplay modifiers & Chaos Mode (Phase 3B), and cooperative modes (Phase 3C) into structured
multi-round events designed for living-room sofa play across Linux, Windows, PS5, and PS4.

Championships are completely optional: ordinary quick-play, local party queues, standalone party
games, and online rooms continue working independently.

---

## Navigation

```text
Home
 └── Party
      ├── Start a party / Party dashboard
      ├── Party games (Phase 3A & 3C)
      └── Championships (Phase 3D)
           ├── GoldenNote Cup
           ├── Superstar League
           ├── Party Decathlon
           ├── World Tour
           ├── Custom Championship
           ├── Saved Presets
           └── Resume Championship (when active or interrupted)
```

---

## 1. GoldenNote Cup (Knockout Tournament)

- **Participants**: 2–16 singers (supports all non-power-of-two counts with automatic bracket sizes
  of 2, 4, 8, or 16).
- **Seeding & Byes**: Standard tournament seeding places top seeds as far apart as possible and
  awards fair first-round byes to top seeds when `N < bracket_size` (two byes never meet). Optional
  shuffled seeding uses a persisted xorshift64* seed for exact reproducibility across saves.
- **Match Formats**:
  - Single Song (Bo1)
  - Best of 3 (Bo3)
  - Best of 5 (Bo5)
  - Escalating (Bo1 early rounds, Bo3 semifinals, Bo5 Grand Final)
- **Third-Place Playoff**: Optional bronze match between semifinal losers (`N >= 4`).
- **Microphone Support**:
  - **2+ microphones**: Simultaneous Golden Duel gameplay.
  - **1 microphone**: Sequential performances of the same song under equivalent conditions.
- **Tie Resolution**: Respects GoldenNote's `kTieMargin` (10 points). Draws trigger a tiebreak
  song up to `kMaxTiebreaks = 3`, followed by an explicit deterministic fallback:
  1. Higher cumulative match accuracy sum
  2. Higher tournament average accuracy
  3. Higher initial seed
  Winners are never chosen randomly, and automatic tiebreak loops cannot run indefinitely.
- **Bracket Readability**: 16-player brackets page cleanly between Top Half and Bottom Half for
  early rounds so names and scores remain readable from sofa distance. Eliminated singers remain in
  the party with full phone spectator support.

---

## 2. Superstar League

- **Participants**: 2–16 singers across 1–4 microphones (shared microphone rotation supported),
  2–12 configurable rounds, Individual or Team variants.
- **Formats**:
  - **Classic League**: All participants perform the same song per round with normalized comparison.
  - **Challenge League**: Cycles compatible Phase 3B modifiers (Standard, Blind Karaoke,
    Disappearing Notes, Mystery Song, Combo Rush, Golden Fever, Chaos Mode).
- **Placement Scoring** (stored internally in integer tenths `points_x10` to eliminate floating-point
  rounding drift):

| Position | Points | `points_x10` |
| :---: | :---: | :---: |
| 1st | 12 | 120 |
| 2nd | 10 | 100 |
| 3rd | 8 | 80 |
| 4th | 7 | 70 |
| 5th | 6 | 60 |
| 6th | 5 | 50 |
| 7th | 4 | 40 |
| 8th | 3 | 30 |
| 9th+ | 1 | 10 |

- **Fair Tie Sharing**: Singers within `kTieMargin` (10 accuracy points) share the exact average of
  the occupied placement slots (e.g., tied 1st/2nd earn `(120 + 100) / 2 = 110` = `11.0` pts each).
- **Accuracy Scoring**: Optional accuracy-based league scoring awards `0..100.0` points directly
  from normalized accuracy.
- **Double-Points Finale**: Optional 2× finale multiplier (bounded so earlier rounds always matter).
- **Standings**: Displays current rank, movement delta (`+N` / `-N`), total points, rounds played,
  round wins, average accuracy, remaining rounds, points still available, and a clear explanation of
  how the winner was determined.

---

## 3. Party Decathlon (Flagship Mixed-Mode Event)

| Preset | Rounds | Experience |
| --- | :---: | --- |
| Quick Party | 3 | Short casual session |
| Party Mix | 5 | Balanced mixed-mode night |
| Big Night | 8 | Extended multi-mode competition |
| Decathlon | 10 | Full 10-round championship |
| Chaos Championship | 6 | Modifier-heavy showcase |

- **Scoring Normalization**: `championship_scoring.cpp` converts mode-specific results (Standard,
  Pass the Mic, Golden Duel, Battle of the Bands, King of the Stage, Last Singer Standing, Modifier
  & Chaos challenges, and Cooperative bonus rounds) into comparable `points_x10`.
- **Cooperative Bonus Rounds**: Award a transparent shared bonus (`+1.0` to `+6.0` pts based on
  cooperative rating) to every participating singer without unfairly distorting relative rankings.
- **Dynamic Planning & Substitutions**: `championship_planner.cpp` avoids repeating consecutive
  round types or incompatible challenges, persists generated plans and RNG seeds, and substitutes
  unavailable rounds (e.g., replacing Perfect Harmony with Relay Karaoke if only 1 mic is connected)
  with a visible explanation (`substitution_note`). Upcoming previews never leak Mystery Song
  titles or artists.

---

## 4. World Tour (Cooperative 5-Venue Campaign)

Reuses Phase 3C cooperative engines (**Save the Show**, **Perfect Harmony**, **Relay Karaoke**) plus
compatible modifiers across five original procedural venues:

| # | Venue | Theme | Sets | Challenge Focus |
| :-: | --- | --- | :-: | --- |
| 1 | **The Open Mic** | Warm acoustic coffeehouse | 2 | Introductory Save the Show & Relay |
| 2 | **Neon Lounge** | Electric synth nightclub | 2 | Synchronisation, Perfect Harmony & Combo Rush |
| 3 | **Skyline Theatre** | Grand velvet & gold stage | 3 | Shared microphone relays & Golden Fever |
| 4 | **Festival Grounds** | Sunset outdoor mainstage | 3 | Blind Karaoke, Golden Fever & Chaos endurance |
| 5 | **GoldenNote Arena** | Sold-out world stadium | 3 | Ultimate 3-set cooperative stadium finale |

- **1-Microphone Playability**: Automatically adapts Perfect Harmony sets to Relay Karaoke or Save
  the Show when fewer than 2 independent microphones are connected.
- **Difficulties**: Casual, Normal, Hard, Expert.
- **Progression**: Venue stars (1–3 per venue), venue retries, optional **Assisted Advance** on
  Casual/Normal so casual parties are never permanently blocked, and mid-tour difficulty changes —
  all transparently flagged in the final tour summary (`assisted_progression`, `total_retries`,
  `difficulty_changed`).
- **Record Isolation**: World Tour progress stays strictly separate from standard karaoke personal
  bests and competitive trophies, with positive-only awards.

---

## 5. Custom Championships & Saved Presets

- **Controller-Friendly Editor**: Add, duplicate, remove, reorder, and cycle modes on up to 20
  rounds; configure singers, difficulty, and finale weight; validate before starting.
- **Saved Presets (`championships.dat`)**: Stores up to 24 custom presets atomically with an
  FNV-1a checksum (`GoldenNote championships 1\n`). Supports Load, Rename, Duplicate, and Delete
  with confirmation. Gracefully validates missing songs, unavailable mics, invalid modifiers, and
  participant counts without requiring manual file editing.

---

## 6. Architecture & Lifecycle State Machine

| File | Responsibility |
| --- | --- |
| `src/app/championship.*` | Core model, enums, explicit `Stage` state machine (`may_go()`), `Session` |
| `src/app/championship_bracket.*` | GoldenNote Cup bracket generation, byes, Bo1/Bo3/Bo5/Escalating, tiebreaks |
| `src/app/championship_league.*` | Superstar League placement/accuracy scoring, exact tie sharing, standings |
| `src/app/championship_planner.*` | Decathlon/League/Custom round planning, compatibility & runtime substitutions |
| `src/app/championship_scoring.*` | Cross-mode scoring normalization adapters & positive award computation |
| `src/app/championship_campaign.*` | World Tour 5-venue cooperative campaign, stars, retries, assisted progression |
| `src/app/championship_store.*` | Custom Championship `PresetStore`, validation, atomic `championships.dat` |
| `src/app/championship_host.*` | Bridge to `party::State`, `game::Host`, 8 song policies, phone companion JSON |
| `src/app/championship_hud.*` | Compact in-song championship HUD & procedural emblems/venue art |
| `src/app/championship_screen.cpp` | All 18 championship screens (keyboard, mouse, Xbox, DualSense, DS4, Switch) |

- **Idempotency**: `Session::apply_result()` records an `idempotency_key` in `applied_keys`;
  repeated callbacks or duplicate completion events are rejected safely.
- **Online Isolation**: Championships never activate during ordinary online rooms
  (`!online_mode` guard in `karaoke_screen.cpp`).

---

## 7. Persistence (`party.dat` v5/v6) & Recovery

- `party.dat` writes **v6** (`GoldenNote party 6\n`) when championship state or championship history
  is present, persisting explicit championship game ownership (`active_game_seed`,
  `active_performance_id`), monotonic performance identifiers (`next_performance_id`), and multi-heat
  fairness state (`heat_remaining`, `heat_accumulated`, `heat_duration_s`). Existing v1, v2, v3, v4,
  and v5 saves remain 100% readable (v5 saves migrate `next_performance_id` safely on load).
- Future unsupported versions, truncated files, oversized collections, and checksum mismatches are
  rejected safely without overwriting valid data.
- **Crash Recovery**: `Session::recover()` transitions any interrupted live performance
  (`performance`, `song_selection`, `round_intro`, `tiebreak`) to `Stage::interrupted`. An
  interrupted performance **never** automatically counts as completed, and resuming restores the
  exact bracket, scores, opponents, RNG seed, completed acts/heats, and planned schedule.
- See [CHAMPIONSHIP_TESTING.md](CHAMPIONSHIP_TESTING.md) for the production lifecycle, multi-act
  routing, and stress-testing architecture, and [PHYSICAL_ACCEPTANCE.md](PHYSICAL_ACCEPTANCE.md)
  for the consolidated physical hardware acceptance checklist.

---

## 8. Phone Companion Integration

The existing browser companion (`#party`, no app install required) automatically renders a compact
**Championship Dashboard** whenever a championship is active or completed:
- Event name, format, round number, and current stage label
- Personalised notifications (`Your match vs ...`, `Semifinal`, `Grand Final`, `Unlocked venue`)
- Personal rank with movement arrows (`↑`/`↓`), points, team assignment, and next opponent
- Standings table (up to all 16 participants), bracket summary, World Tour venue stars, upcoming
  challenges (with Mystery Song redaction preserved), and earned awards
- Keyed strictly by stable participant ID, bounded payload (`< 2 KiB` typical), and zero disruption
  to phone microphone audio streaming.

---

## 9. Consolidated Regression & Physical Hardware Acceptance Checklist (Phases 3A–3D)

Automated suites verify deterministic scoring, lifecycle transitions, persistence, phone protocol,
Chromium browser rendering, sanitizers, and headless screenshots/clips. The following checklist
covers physical hardware validation across Phases 3A–3D:

1. **Windows (`dist/windows/GoldenNote/GoldenNote.exe`) & Linux (`build/pc/GoldenNote`)**:
   - Launch with `--songs` and `--data` folders containing solo and duet charts.
   - Verify keyboard shortcuts, mouse clicks/hover, dynamic button prompts when switching between
     keyboard, Xbox, DualSense, DualShock 4, and Nintendo-style controllers (never PlayStation
     glyphs on desktop keyboard mode).
   - Verify song thumbnails and video previews continue updating across consecutive championship
     songs.
2. **PS5 (`dist/PPSA99361.zip`) & PS4 (`dist/GoldenNote-PS4.pkg`)**:
   - Deploy/install using established procedures (`docs/PARTY.md`, `docs/PS4.md`).
   - Play one GoldenNote Cup match, one Superstar League round, one Party Decathlon mix, and one
     World Tour venue; verify 60 fps readability from sofa distance with Reduced Motion ON and OFF.
   - Test console suspension/app close mid-round and relaunch to verify `Interrupted Championship`
     recovery preserves bracket, scores, and schedule.
3. **Real USB, Controller & Mixed Phone Microphones**:
   - Test 2–4 USB/controller mics in Golden Duel and Perfect Harmony (duet tracks evaluated
     independently).
   - Test 1 shared USB/controller mic in GoldenNote Cup (sequential matches), 8-player Pass the Mic,
     8-player Relay Karaoke, and World Tour (1-mic fallback).
   - Mix physical USB/controller mics with Android Chrome and iOS Safari phone microphones; verify
     uninterrupted pitch streaming while viewing the Championship Dashboard and Cooperative Results.
4. **16-Player Championships & Long-Running Parties**:
   - Register 16 participants (mix of local profiles, guests, and phones), run a 16-player
     GoldenNote Cup (verify bracket paging Top/Bottom Half) and a 16-player Superstar League
     (verify standings paging and participant 5–16 HUD/phone attribution).
   - Run consecutive games and championships in a single multi-hour party; monitor frame times,
     audio stability, and memory.
5. **Online Room Isolation**:
   - Enable local modifiers (including Mystery Song) and have an active local championship; enter an
     online room and verify local modifiers, Mystery Song redaction, and championship HUD never
     activate online, and restore cleanly when returning to local play.
6. **Logs**:
   - PC: `<data_dir>/yt.log`
   - PS5: `/mnt/sandbox/PPSA99361_000/download0/hui/dev/yt.log`
   - PS4: `/data/GoldenNote.log`
