# Gameplay Modifiers & Chaos Mode (Phase 3B)

GoldenNote's optional modifier framework layers visual, scoring, survival, song-selection and
dynamic Chaos challenges onto ordinary local karaoke, compatible Phase 3A competitive party games,
Phase 3C [cooperative games](COOPERATIVE.md), and Phase 3D [championships](CHAMPIONSHIPS.md).
Local modifiers never activate during ordinary online room performances, while saved local
preferences remain intact when returning to local play.
All modifiers are **disabled by default**; when none are enabled, standard karaoke scoring,
personal bests, and Phase 3A competition rules remain unchanged.

## The Nine Challenges

| Modifier | Category | Accent | Default Behaviour |
| --- | --- | --- | --- |
| **Blind Karaoke** | Visual | Purple | Progressively hides words (Easy), phrases (Normal), lines (Hard), or all lyrics (Expert). UTF-8 safe; pitch and timing still score normally. GoldenNote does not verify spoken words. |
| **Disappearing Notes** | Visual | Cyan | Periodically hides target pitch bars and note names with an advance warning. Hidden notes remain fully scoreable against their original targets. Optional live pitch trail. |
| **Sudden Death** | Survival | Red | Start with 3 lives (1–5 configurable). Completed eligible lyric lines below the accuracy threshold (25/45/65/80%) cost 1 life. Short (<0.4 s), freestyle, and interrupted lines never cost lives. Optional life recovery on consecutive excellent lines. |
| **Combo Rush** | Scoring | Orange | Consecutive qualifying notes build a combo multiplier: 0–4 → ×1.0, 5–9 → ×1.5, 10–24 → ×2.0, 25–49 → ×3.0, 50–99 → ×4.0, 100+ → ×5.0. Casual allows mistakes before breaking; Standard resets; Hardcore raises the accuracy bar. |
| **Mystery Song** | Selection | Violet | Conceals song title and artist behind metadata-backed clues (Language, Decade, Genre, Duration, Artist initial, Title word count, Duet) before reveal. Phone companion suppresses identifying info server-side until reveal. |
| **Golden Fever** | Scoring | Gold | Schedules 1–6 highlighted vocal sections (avoiding intros/outros) where ordinary notes become double-weighted. Existing golden notes stay 2× (never 4×). |
| **Memory Lane** | Visual | Blue | Previews upcoming lyric phrases briefly, then hides them during singing (Easy keeps the first word visible). Enforces minimum reading duration and hides next-line previews. |
| **Perfect or Nothing** | Scoring | White/Pink | Only notes meeting the threshold (70/80/90/95%) earn duration-weighted challenge points; misses earn 0. Standard accuracy is preserved separately. |
| **Chaos Mode** | Dynamic | Rainbow | Seeded `ChaosDirector` schedules compatible modifiers throughout the song with advance warnings and cooldowns (Mild / Party / Extreme intensities, optional final challenge). Never dynamically enables Sudden Death or Mystery Song mid-song. |

## Compatibility Matrix

| Modifier | Solo | Pass the Mic | Golden Duel | Battle of the Bands | King of the Stage | Last Singer Standing |
| --- | :---: | :---: | :---: | :---: | :---: | :---: |
| Blind Karaoke | Yes | Yes | Yes | Yes | Yes | Yes |
| Disappearing Notes | Yes | Yes | Yes | Yes | Yes | Yes |
| Sudden Death | Yes | Conditional | Yes | Conditional | Yes | Classic/KO only (blocked in Lives format) |
| Combo Rush | Yes | Yes | Yes | Yes | Yes | Conditional |
| Mystery Song | Yes | Yes | Yes | Yes | Yes | Yes |
| Golden Fever | Yes | Yes | Yes | Yes | Yes | Yes |
| Memory Lane | Yes | Yes | Yes | Yes | Yes | Yes |
| Perfect or Nothing | Yes | Yes | Yes | Yes | Yes | Yes |
| Chaos Mode | Yes | Yes | Yes | Yes | Yes | Conditional |

Pairwise conflicts blocked by `mods::check_pair()`:
- **Blind Karaoke + Memory Lane**: both control lyric visibility.
- **Expert Blind Karaoke + Expert Disappearing Notes**: removes all guidance.
- **Chaos Mode + any chaos-eligible direct modifier**: Chaos schedules them automatically.

## Record Protection & Challenge Scoring

- Performances with any modifier active are **excluded from standard personal bests**.
- Challenge personal bests are stored in `challenges.dat` (and `party.dat` v3 during parties),
  keyed by player ID, song ID, configuration hash, difficulty, and scoring version
  (`kModifierScoringVersion = 1`).
- Scoring is strictly deterministic, frame-rate independent, and evaluates each note at most once
  when sealed. Challenge points are capped at `1,000,000,000` to prevent overflow.

## Built-in Presets

1. **Classic Karaoke** — All modifiers disabled.
2. **Memory Test** — Blind Karaoke (Normal).
3. **Sing By Ear** — Disappearing Notes (Normal, live trail off).
4. **Arcade Night** — Combo Rush + Golden Fever.
5. **Survival** — Sudden Death (3 lives, Normal).
6. **Perfectionist** — Perfect or Nothing (Hard, 90%).
7. **Mystery Night** — Mystery Song (Classic reveal).
8. **Absolute Chaos** — Extreme Chaos Mode + Mystery Song.

Custom presets (up to 24) and challenge records (up to 200) are stored atomically with an FNV-1a
checksum in `challenges.dat`.

## Persistence & Save Migration

- `GoldenNote party 1\n` (Phase 2) and `GoldenNote party 2\n` (Phase 3A) remain fully readable;
  missing modifier fields default to disabled.
- Saves with no active modifiers continue writing `GoldenNote party 2\n` for backward
  compatibility.
- Saves with active modifiers or challenge records write `GoldenNote party 3\n`.
- Corrupted or out-of-range files are rejected safely without overwriting existing data.

## Phone Companion Integration

When modifiers are active, `game::Host::phone()` emits a bounded `modifiers` JSON object with:
- Enabled modifier names.
- Active challenge warning/countdown (`warn`, `warnIn`) or active period (`active`, `activeLeft`).
- Per-player lives, combo, multiplier, and Perfect count.
- Server-side visibility flags (`hideLyrics`, `hidePitches`, `hideMystery`). When Mystery Song is
  unrevealed, `song` and `artist` are withheld on the server before JSON serialization.

## Architecture

| File | Responsibility |
| --- | --- |
| `src/app/modifiers.*` | Definitions, config, compatibility matrix, presets, `PresetStore` |
| `src/app/modifier_schedule.*` | Deterministic PRNG, lyric masking, Chaos Director, mystery clues |
| `src/app/modifier_session.*` | Runtime evaluation, challenge scoring, lifecycle, phone JSON |
| `src/app/modifier_hud.*` | Shape-drawn icons, badges, warning banners, combo/lives/precision HUD |
| `src/app/challenges_screen.cpp` | 3×3 modifier grid, Presets tab, keyboard/controller/mouse UI |
| `tests/unit/modifiers_test.cpp` | Unit tests and 500-round stress simulation |

## Verification Baseline

- `make test-unit` (Linux, ASan/UBSan, `-Wall -Wextra -Wpedantic -Werror`): **750 passed, 3 skipped, 0 failed**.
- Existing Phase 3A 300-round simulation: **1531 ms**, save size **16,598 bytes**.
- Existing referee update: **0.0003 ms**.
- New 500-round Phase 3B stress simulation: passed with zero invalid multipliers, overflow, or duplicate scoring.

## Manual Hardware Verification Steps

1. **PC / Console build**: Build for target platform (`make pc`, `make windows`, `make`, `make ps4`).
2. **Visual modifiers**: Enable Blind Karaoke (Normal) and sing a song with accented/multilingual lyrics; confirm words mask cleanly without shifting layout. Enable Disappearing Notes and confirm hidden notes still award points.
3. **Scoring & survival**: Test Combo Rush multiplier progression, Golden Fever double-weight banners, Perfect or Nothing precision badge, and Sudden Death life loss/recovery. Confirm standard personal bests do not update while modifiers are active.
4. **Chaos Mode**: Play a song with Party Chaos and confirm warnings appear before transitions, cooldowns feel readable, and restarting reproduces the same schedule.
5. **Phone companion**: Connect a phone during a modified party game and verify active challenges, warnings, lives/combos, and that Mystery Song hides title/artist until reveal.
6. **Save recovery**: Close mid-game with modifiers active, relaunch, resume, and verify modifiers and completed rounds recover intact.
