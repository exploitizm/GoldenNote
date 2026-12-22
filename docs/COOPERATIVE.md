# Cooperative Karaoke Games (Phase 3C)

GoldenNote's cooperative layer adds three team-focused game modes alongside the five Phase 3A
competitive modes: **Save the Show**, **Perfect Harmony**, and **Relay Karaoke**. Friends and
families work together towards shared musical objectives and cooperative ratings without
competitive elimination or negative individual awards.

All three modes integrate with existing Phase 2 local parties, Phase 3A microphone handovers,
Phase 3B gameplay modifiers & Chaos Mode, the phone companion, and atomic `party.dat` recovery.

---

## Modes & Requirements

| Mode | Singers | Simultaneous Mics | Accent | Formats / Variations |
| --- | :---: | :---: | --- | --- |
| **Save the Show** | 1–16 (solo survival supported) | 1–4 | Magenta & Gold | Single Song, Mini Concert (3), World Tour (5), Endless Show |
| **Perfect Harmony** | 2–4 active singers | 2–4 (independent) | Cyan & Violet | Sing Together, Duet Harmony, Harmony Challenge, Harmony Streak |
| **Relay Karaoke** | 2–16 | 1–4 (shared or own) | Green & Gold | Classic Relay, Rapid Relay, Team Relay, Endless Relay |

Perfect Harmony requires independent microphone inputs (USB, controller, or phone) so each singer's
pitch can be measured independently. Two singers sharing one physical microphone cannot be evaluated
independently for harmony.

---

## 1. Save the Show

### Crowd Energy Formula

Crowd Energy ranges from **0% to 100%** (stored internally in integer permille `0..1000` for
determinism across platforms).

- **Starting energy by difficulty**:
  - Casual: **75%** (1 Encore default, `gain × 1.25`, `drain × 0.65`)
  - Normal: **60%** (1 Encore default, `gain × 1.00`, `drain × 1.00`)
  - Hard: **50%** (0 Encores default, `gain × 0.85`, `drain × 1.30`)
  - Superstar: **40%** (0 Encores default, `gain × 0.72`, `drain × 1.60`)
- **Note evaluation**: Each settled, eligible note of duration $d$ seconds and weight $w \in \{1, 2\}$
  (golden = 2) is evaluated once using the normalized mean share $\bar{s}$ across all active singers
  assigned to that track:
  - Excellent ($\bar{s} \ge 0.85$): $+4.2\%$ (+$+1.5\%$ extra on golden notes) $\times \text{gain} \times w d$
  - Good ($\bar{s} \ge 0.65$): $+2.2\% \times \text{gain} \times w d$
  - Average ($\bar{s} \ge 0.45$): $+0.4\% \times \text{gain} \times w d$
  - Poor ($\bar{s} \ge 0.20$): $-3.2\% \times \text{drain} \times w d$
  - Missed ($\bar{s} < 0.20$): $-5.8\% \times \text{drain} \times w d$
- **Phrase streaks**: Consecutive phrases with $\ge 70\%$ accuracy award up to $+2.0\%$ per phrase;
  missed phrases ($< 35\%$) cost $3.0\% \times \text{drain}$.
- **Instrumental breaks & technical interruptions**: Energy loss pauses during instrumental breaks,
  empty vocal sections, and microphone dropouts.
- **Crowd states (with ±2% hysteresis)**:
  `0%` Show Over · `1–19%` Critical · `20–39%` Losing the Crowd · `40–59%` Warming Up ·
  `60–79%` Loving It · `80–99%` Going Wild · `100%` Standing Ovation.
- **Crowd Recovery (Comeback)**: Dropping below `25%` arms a comeback opportunity (15 s cooldown).
  Completing the next eligible phrase at $\ge 70\%$ awards a bounded $+12\%$ comeback boost.
- **Encore**: Reaching `0%` with an encore available restores energy to `30%` and arms a recovery
  phrase. Technical interruptions never consume an encore.
- **Multi-song carry-over**: Energy carries across songs with bounded partial recovery between songs
  (`+15%` Casual, `+10%` Normal, `+5%` Hard, `+0%` Superstar, clamped to `100%`).

---

## 2. Perfect Harmony

### Musical Distinction

GoldenNote measures each singer against **their own assigned chart track** on a common calibrated
song timeline (`heard[slot]`). In **Sing Together** (unison), all singers match the same vocal
track. In **Duet Harmony**, each singer is evaluated against their own independent duet track —
singers performing different duet harmonies are never forced to sing the same pitch.

### Harmony Scoring Formula

Eligible overlap intervals are precomputed once when the song opens using a deterministic
sweep-line over all assigned singers' scored note boundaries (`counted_start_s` / `end_s`),
completely independent of singer ordering. Every elementary interval (`>= 20 ms`) where at least
two assigned singers have an active scored note enters the overlap set — including passages where
singers 2 and 3 overlap while singer 1 rests, or where one long note overlaps multiple shorter
notes. Solo duet passages, intentional rests, and disconnected/interrupted opportunities are
excluded and never break streaks.

$$\text{Harmony Score} = 0.60 \cdot \text{Team Accuracy} + 0.30 \cdot \text{Simultaneous Coverage} + 0.10 \cdot \text{Phrase Sync}$$

- **Team Accuracy** (60%): Mean of each active singer's individual duration-weighted accuracy.
  Adding silent singers lowers the mean and drops coverage to 0%, preventing one strong singer from
  carrying silent partners.
- **Simultaneous Coverage** (30%): Fraction of eligible overlapping vocal duration where *all*
  assigned singers simultaneously hold on-pitch `Scorer::hits()` stretches on their own tracks
  (singers hitting different halves of the same note yield 0% simultaneous coverage).
- **Phrase Sync** (10%): Fraction of symmetrically grouped overlapping phrases achieving `>= 65%`
  simultaneous coverage. If a chart has no overlapping phrases, weights redistribute cleanly
  (`70/30` or `100%` team accuracy) without fabricating timing measurements.

**Targets by difficulty**: Casual 40% · Normal 60% · Hard 75% · Superstar 90%.

**Harmony Streak milestones**: 5 *In Sync* · 10 *Great Together* · 20 *Perfect Ensemble* ·
35 *Incredible Harmony* · 50 *Golden Harmony*.

---

## 3. Relay Karaoke

Reuses Phase 3A's chart-aware section planning, handover countdowns, and configurable handover grace
period (default `0.8 s`, configurable `0.4–1.5 s`).

$$\text{Team Accuracy} = \frac{\sum \text{earned eligible }\mu\text{s}}{\sum \text{available eligible }\mu\text{s}} \times 10\,000$$

- **Shared Relay Streak**: Continues across singer handovers whenever each closed section achieves
  $\ge 55\%$ accuracy.
- **Bounded Team Recovery**: When enabled, if a singer scores $< 45\%$ on a section, the next singer
  can earn a bounded cooperative bonus (`+150` points per recovery, capped at `+300` total) by
  scoring $\ge 75\%$ on the following section. Individual recorded contributions are never altered.
- **Participant attribution**: Works for 2–16 singers across 1–4 microphones (including participants
  5–16 on a single shared microphone).

---

## Shared Objectives, Ratings & Positive Awards

Each cooperative performance generates **1 primary objective** and up to **3 optional objectives**

---

## Multi-Heat & Multi-Act Cooperative Aggregation (Phase 3E / 2.2)

When a cooperative championship round splits participants across multiple heats (e.g. 16 singers in 4 Save the Show heats, 4 singers on 2 mics in Perfect Harmony, or a short follow-up Relay Karaoke heat) or multiple acts within a heat, `coop::HeatAggregate` (persisted in `party.dat` v7 alongside performance IDs) aggregates every eligible performance once:

- **Single-heat preservation**: When only 1 heat/act runs, the finalized `coop::SavedState` is identical to the single heat's output.
- **Order invariance & integer determinism**: Every aggregation uses 64-bit integer arithmetic with round-to-nearest `(num + den/2) / den` and merges contributions sorted by stable `party::Id`. Reordering independent heats yields identical scores, ratings, objectives, awards, and World Tour progression.
- **Save the Show**:
  - Final and average crowd energy are **participant-weighted** across heats so an undersized leftover heat never has the weight of a full 4-singer group.
  - **Every-heat required invariant**: If *any* heat suffers `show_failed` (crowd energy hits 0%), the aggregated round fails (`show_failed = true`, `primary_passed = false`, `rating = Rating::none`). An earlier failed heat cannot be erased by a later passing heat.
  - Encores used, recoveries, and standing ovations sum cumulatively; `peak_energy_pm` takes the max and `low_energy_pm` takes the min.
- **Perfect Harmony**:
  - Retains exact `overlap_hit_us`, `overlap_total_us`, `synced_phrases`, and `total_overlap_phrases` across all heats.
  - Team accuracy is the mean across all distinct participants' duration-weighted accuracies; simultaneous coverage is `sum(overlap_hit_us) / sum(overlap_total_us)`; phrase sync is `sum(synced_phrases) / sum(total_overlap_phrases)`.
  - `best_harmony_streak` takes the maximum streak across heats.
- **Relay Karaoke**:
  - Retains exact `earned_us` and `available_us` across all merged contributions so short follow-up heats contribute proportionally to their actual vocal duration.
  - `completed_sections`, `total_sections`, `successful_handovers`, and `team_recoveries` sum cumulatively; the team recovery bonus remains strictly bounded at `+300` points total across the round.
  - `best_relay_streak` takes the maximum streak across heats; `everybody_sings` requires every distinct participant across all heats to contribute.
- **Legacy v6 recovery**: If an older `party.dat` v6 save was captured mid-multi-heat without `HeatAggregate`, `champ::Host::resume_session()` detects the incomplete state and cleanly restarts the cooperative round from Heat 1 with an explicit notice rather than fabricating metrics.
validated against the selected song and participant count.

- Completing the primary objective unlocks a cooperative rating based on the normalized cooperative
  metric plus a small optional-objective bonus:
  - **Bronze**: Primary objective completed (`< 5,500`)
  - **Silver**: `5,500+`
  - **Gold**: `7,000+`
  - **Platinum**: `8,200+`
  - **GoldenNote**: `9,200+`
- **Positive-only awards** (awarded only when recorded statistics support them): *Golden Team*,
  *Standing Ovation*, *Comeback Heroes*, *Encore Legends*, *Crowd Champions*, *Perfect Harmony*,
  *In Perfect Sync*, *Unstoppable Relay*, *Flawless Handover*, and *Everybody Sings*.

---

## Modifier Compatibility & Built-in Presets

| Modifier | Save the Show | Perfect Harmony | Relay Karaoke |
| --- | :---: | :---: | :---: |
| Blind Karaoke | Yes | Yes | Yes |
| Disappearing Notes | Yes | Yes | Yes |
| Sudden Death | Conditional (shared team lives) | Conditional (shared team lives) | Conditional (shared team lives) |
| Combo Rush | Yes | Yes | Yes (continuous across handovers) |
| Mystery Song | Yes | Yes (eligible tracks) | Yes |
| Golden Fever | Yes (no double-counting) | Yes | Yes |
| Memory Lane | Yes | Yes | Yes |
| Perfect or Nothing | Yes | Yes | Yes |
| Chaos Mode | Yes | Yes | Yes |

### Built-in Cooperative Presets

1. **Family Night** — Save the Show, Casual, 1 Encore, no visual modifiers.
2. **Stadium Tour** — Save the Show, 5-song World Tour with escalation + Golden Fever.
3. **Perfect Pair** — Perfect Harmony, Duet Harmony, Normal.
4. **Vocal Ensemble** — Perfect Harmony, Sing Together (3–4 singers), Normal.
5. **Around the Room** — Relay Karaoke, Classic Relay, shared mic.
6. **Relay Rush** — Rapid Relay + Combo Rush + Team Recovery.
7. **Mystery Concert** — 3-song Save the Show Mini Concert + Mystery Song.
8. **Cooperative Chaos** — Save the Show + Chaos Mode.

---

## Record Isolation, Persistence & Phone Companion

- **Record protection**: Cooperative performances never overwrite standard personal bests,
  competitive trophies, or Phase 3B solo challenge records. Cooperative records are stored separately
  in `party.dat` v4 (bounded to 100 entries).
- **Persistence (`party.dat` v4)**: Written with header `GoldenNote party 4\n` only when cooperative
  state is present. `v1`, `v2`, and `v3` saves remain 100% readable and unchanged when no cooperative
  data is used. Interrupted songs restore from the last valid completed-song checkpoint without
  duplicating objectives or points.
- **Phone companion**: Uses a single authoritative `coop::phone_json()` serializer shared between
  live `RuntimeSession` and persisted `SavedState`, so objectives, awards, ratings, crowd state,
  harmony coverage, relay stats, and personal contributions persist seamlessly from gameplay into
  song/round/final results, phone reconnections, and reloaded sessions while respecting Mystery Song
  redaction and spectator roles.

---

## Phase 3B Stabilization Fixes Included

1. **Online modifier isolation**: A single authoritative `modifiers_permitted()` gate in
   `karaoke_screen.cpp` ensures local gameplay modifiers, Chaos Mode schedules, Mystery Song
   reveals, lyric/pitch masking, challenge HUD overlays, and challenge persistence never activate
   during ordinary online rooms while preserving saved local modifier preferences.
2. **Modifier HUD & phone participant attribution**: `mods::hud::ActiveHudSlot` decouples
   participant indices (`0..15`) from physical microphone slots (`0..3`), displaying at most 4 active
   singers with their name and colour tag and updating immediately across relay handovers (including
   participants 5–16). `ModifierSession::phone_json_for_id()` keys phone stats by authoritative
   participant ID so waiting players never receive another participant's or act's statistics.

---

## Physical Hardware Verification Checklist

Automated tests verify deterministic scoring, lifecycle, persistence, phone protocol, and headless
rendering. The following checks require physical hardware:

1. **Windows (`dist/windows/GoldenNote/GoldenNote.exe`) & Linux (`build/pc/GoldenNote`)**:
   - Launch with `--songs` and `--data` folders containing solo and duet charts.
   - Test keyboard, mouse, DualSense, DualShock 4, Xbox, and Nintendo controllers across Party Games
     category tabs (*All Games / Competitive / Cooperative*), Setup, and Cooperative Results.
2. **PS5 (`dist/PPSA99361/`) & PS4 (`dist/GoldenNote-PS4.pkg`)**:
   - Deploy to `/data/homebrew/PPSA99361/` (PS5) or install PKG via GoldHEN (PS4).
   - Verify 60 fps readability from sofa distance with Save the Show crowd effects ON and Reduced
     Motion ON.
3. **Shared Physical Microphones & Multiple USB Microphones**:
   - Play 8-player Relay Karaoke on 1 shared USB/controller microphone with `0.8 s` grace; verify
     handover timing and participant 5+ HUD attribution.
   - Play 2–4 player Perfect Harmony with separate calibrated USB/controller microphones; verify
     duet parts evaluate independently.
4. **Android & iPhone Phone Microphones (Mixed Sessions)**:
   - Join `#party` from Android Chrome and iOS Safari alongside physical microphones.
   - Verify live Crowd Energy / Harmony / Relay updates, Mystery Song redaction before reveal,
     Android vibration + iOS visual turn cues, and uninterrupted mic capture across tab switches.
5. **Logs**:
   - PC: `<data_dir>/yt.log`
   - PS5: `/mnt/sandbox/PPSA99361_000/download0/hui/dev/yt.log`
   - PS4: `/data/GoldenNote.log`
