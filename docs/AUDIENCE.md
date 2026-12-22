# GoldenNote Phase 3E — Audience Participation, Live Voting & Spectator Challenges

GoldenNote's Audience layer lets guests in the room participate from their phones without needing a microphone or singer slot. All nine features are **optional**, **off by default** (`audience::Settings::enabled = false`), and strictly **isolated from singing performance scoring**.

---

## 1. Host & Guest Flows

### Host controls (TV / PC / Console)
- Open **Party** → **Audience** on the party dashboard (Home is unchanged).
- **Master toggle**: `Audience participation: On / Off` (default `Off`, preserving pre-3E behaviour).
- **Immediate Quiet mode**: hides TV reaction bursts and the Audience Buzz meter without ending the party.
- **Individual feature toggles**: Live reactions, Audience voting, Next-song ballot, Audience challenges, Crowd energy meter, Prediction game, Audience awards, Party highlights recap, Automatic polls, and Poll timer (`10–90 s`, default `25 s`).
- **Live poll management**: discreet live preview showing active question, vote count, and countdown, plus **Close & settle poll** and **Cancel / veto poll**.
- **Moderation**: mute or unmute any connected guest from the Audience screen.
- All controls work with keyboard, mouse, Xbox, Nintendo-style, and PlayStation prompts via the existing input abstraction.

### Guest controls (Phone `#party` companion)
- Scan the existing party dashboard QR code (`#party`) — no second identity system, no account, and no internet connection required.
- Join as **Spectator** (`watch: 1`) without any microphone permission prompt. Spectators stay out of performer schedules, singer minimums, team assignments, microphone allocation, and scoring.
- Switch between **Spectator** and **Singer** at safe boundaries from **Profile** (blocked while assigned to an active singing turn/round).
- Changing tabs between **Now**, **Browse**, **Queue**, **Mic**, **Scores**, and **Profile** never stops an active microphone stream.
- Refreshing within the same server session preserves guest identity and prior ballots. If the TV/server restarts, the phone explains how to scan the new QR code to rejoin.

---

## 2. The Nine Audience Features

| # | Feature | Default | Key Rules & Bounds |
|---|---|---:|---|
| 3.1 | **Phone spectator mode** | On with `#party` | Stable `party::Id`, zero mic prompt, excluded from schedules/mics/scoring, safe role switch |
| 3.2 | **Live reactions** | On when Audience On | 5 curated reactions (`applause`, `heart`, `cheer`, `star`, `fire`), max 4/5 s per guest, max 40/5 s per party, coalesced into ≤12 bursts (3 s TTL), never replayed on reconnect, separate from legacy latest-song `cheer` |
| 3.3 | **Audience voting** | On when Audience On | Timed polls for favourite performance/singer/team, private ballots, 1 ballot/identity with change-before-close, self-vote & own-team blocked, shared awards on tie, skipped if 0 votes |
| 3.4 | **Audience song choice** | Off (explicit host opt-in) | 2–4 eligible candidates from approved queue/favourites/library, never reorders unrelated queue entries, disabled while Mystery Song is active, revalidated before launch |
| 3.5 | **Audience challenges** | Off (explicit host opt-in) | 2–4 compatible modifiers from the existing modifier compatibility matrix, always includes **Normal Play**, disabled on locked events, host veto, applies once symmetrically across equivalent heats, never leaks into online rooms or later parties |
| 3.6 | **Crowd energy (Audience Buzz)** | On when Audience On | Driven by recent accepted reactions and distinct participants in a 12 s window, normalized for room size, per-guest influence capped, smooth decay to a small floor that holds while anyone reacted in the window, hidden when quiet or empty, **hidden during Save the Show** so gameplay Crowd Energy retains full priority, reduced-motion safe |
| 3.7 | **Prediction game** | On when Audience On | Opens before eligible duels/Cup matches/team contests, **locks before first performance starts** (including sequential 1-mic matches), settles once from authoritative final outcome (+1 correct, 0 miss, void on cancel/unresolved draw), separate spectator leaderboard with shared ties |
| 3.8 | **Audience awards** | On when Audience On | Positive-only awards (**Crowd Favourite**, **Most Entertaining Performance**, **Best Duet**, **Audience MVP**) strictly backed by valid ballots/measured stats, shared ties, clearly labelled separately from skill awards |
| 3.9 | **Party highlights** | On when Audience On | Skippable end-of-party recap (songs, singers, audience participation, top celebrated performances, Audience Awards, prediction leaders), empty-state handling, keeps party & championship scopes distinct, zero audio/media recording |

---

## 3. Fairness, Privacy & Transport Limits

- **Strict score isolation**: Audience activity never alters pitch accuracy, competitive records, personal bests, rankings, elimination, tiebreaks, cooperative objectives, Save the Show energy, venue stars, or championship points.
- **Privacy**: Individual ballots and prediction picks are never exposed to other guests in phone JSON or TV overlays; each guest receives only their own `myVote` / `myPick`. Mystery Song titles and artists are redacted. All display names are rendered via `textContent` (no `innerHTML`).
- **Transport limits**: Authoritative decisions run on the party frame thread (`party::Controller::pump`, 4 calls/frame, 32 pending calls, 24 connections shared with phone microphones, 16 MiB `party.dat` cap). No per-reaction broadcasts; phone polling remains bounded. Audio thread performs zero networking, persistence, or UI work.
- **Restart & persistence (`party.dat` v8, compatible with v1–v7)**: When audience participation is enabled or persisted, writes `party.dat` v8 (keeping v1–v7 formats untouched when audience is off). Persists only bounded state needed for settled awards, accepted future choices (`pending_song_id`, `pending_challenge_mask`), exactly-once prediction points (`settled_prediction_keys`), and monotonic scoped identities (`next_contest_key`, `next_perf_uid`, `auto_poll_opp`, `last_auto_poll_opp`, `applied_challenge_mask`). Transient bursts, reservations, and rate windows are dropped on reload. Any open poll or open prediction is safely cancelled/voided on restart with a visible explanation. Backwards-compatible with `party.dat` v1–v7 saves.

### Phase 3E.1 Hardening Summary (A1–A8)
- **A1 (Automatic polls)**: `settings.auto_polls` now triggers `maybe_open_auto_poll()` from `party::Controller::save()` on eligible post-song/post-round opportunities, rotating deterministically across enabled poll types (`song_choice`, `challenge_modifier`, `favourite_performance`, `favourite_team`, `favourite_singer`), at most once per opportunity. Closed or vetoed polls do not reopen for the same opportunity.
- **A2 (Scoped prediction identities)**: Replaced colliding `100000 + match.id` keys with monotonic persisted `next_contest_key` plus `(owner_kind, owner_id, owner_session)` scoping so successive Cups, rematches, and late callbacks never collide.
- **A3 (Prediction coverage)**: Predictions now open, lock before performance, settle once, and void on draws/cancellations for standalone Golden Duels, Battle of the Bands, Cup matches, and championship team contests.
- **A4 (Favourite-team voting)**: Dedicated **Open favourite team vote** action alongside performance and singer ballots, using real team names and membership with host-enforced own-team exclusion and clear disabled reasons (never silently falling back to singer polls).
- **A5 / A6 (Reserve / commit / release)**: Winning song and challenge ballots are validated and reserved before launch, committed only after launch succeeds, and released on failure so choices are never silently lost or leaked. Normal party queue playback, standalone party games, and championships all consume pending songs and challenges; audience-applied modifier bits are tracked in `applied_challenge_mask` and cleared on completion/end without overwriting host preferences.
- **A7 (Locked-event validation)**: Shared `is_event_locked_for_challenge()` and `target_mode_for_challenge()` helpers enforce eligibility identically at poll creation, phone vote acceptance, settlement, and launch.
- **A8 (Scoped performance history)**: Monotonic party-wide `next_perf_uid` scoped by `(owner_kind, owner_id)` ensures sequential acts of one round share reactions while distinct queue entries, standalone games, championship performances, and intentional repeats never merge.

---

## 4. Verification & Reproducing Tests

```bash
# Unit tests (all 9 features, score isolation, bounded traffic stress)
make test-unit GTEST_ARGS='--gtest_filter=AudiencePhase3E*'

# Protocol & real Playwright Chromium multi-context tests
PHONE_PYTHON=/tmp/gn-tools-venv/bin/python make test-party

# Record live phone progression clip from real Chromium
/tmp/gn-tools-venv/bin/python tools/record-phone-progression.py

# Real input-driven desktop self-play matrix (Linux / Windows)
python3 tools/run-desktop-selfplay.py --binary build/pc/smoke --platform linux --out build/phase3e/desktop_matrix_linux.json
```
