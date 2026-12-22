# GoldenNote Consolidated Physical Acceptance Checklist

This checklist covers physical hardware verification that automated software tests cannot substitute for. **Do not mark any item as passed unless physically executed on the listed hardware.**

---

## Quick 15-Minute Smoke Session
Run these 5 checks before any live party or release sign-off:
1. **Desktop + Controller**: Launch on Windows or Linux, switch between keyboard and Xbox/DualSense controller, verify glyphs update dynamically with no hardcoded PlayStation prompts on keyboard.
2. **1-Mic Sequential Cup**: Start a 2-player GoldenNote Cup with 1 USB mic -> verify Singer A sings full song -> handover screen hides Singer A's score -> Singer B sings same song -> winner crowned.
3. **Multi-Act League**: Start an 8-player Superstar League with 2 USB/phone mics -> verify all 4 acts complete before standings update.
4. **Phone Companion**: Join with 1 Android Chrome + 1 iOS Safari phone -> verify live standings, next-singer banner, and audio continuity across round transitions.
5. **Thumbnail & Preview Stability**: Play 5 consecutive songs and return to Song Browser -> verify cover thumbnails and video previews continue loading cleanly.

---

## 1. Desktop (Windows & Linux)

| Check | Hardware / Setup | Actions | Expected Result | Failure Symptoms | Log Location | Pass/Fail |
|---|---|---|---|---|---|---|
| Windows KB/Mouse | Windows 10/11 PC, KB+Mouse | Navigate Home -> Party -> Championships -> Setup -> Karaoke | Keyboard prompts shown; mouse click & keyboard navigation responsive | Hardcoded Cross/Circle glyphs; stuck focus | `%APPDATA%\GoldenNote\logs\` | [ ] |
| Linux KB/Mouse | Linux desktop, KB+Mouse | Same navigation path | Keyboard prompts shown; clean return to menus | Missing glyphs; window focus freeze | `~/.local/share/GoldenNote/logs/` | [ ] |
| Controller Glyphs | Xbox, DualSense, DualShock 4, Nintendo Pro | Plug each controller, navigate menus | Matching glyphs (A/B, Cross/Circle, Nintendo layout) | Wrong glyphs or unrecognized buttons | App log (`input`) | [ ] |
| Controller Hot-Swap | 2 controllers + KB | Disconnect controller mid-menu; reconnect; press KB key | Seamless prompt switch; no crash or lost input | Frozen navigation; stale glyphs | App log (`input`) | [ ] |
| Displays & Resolutions | 720p, 1080p, 1440p, 4K, 3440×1440 | Switch display / resize window across Championship screens | Crisp text, no clipped panels or HUD collisions | Overlapping panels; unreadable text | Visual inspection | [ ] |
| Consecutive Songs & Previews | Local song library (10+ songs) | Play 10+ consecutive songs, cancel 1, return from Championship | Thumbnails and video previews remain responsive | Blank tiles; frozen preview decoder | App log (`video`, `thumbs`) | [ ] |

## 2. Microphones

| Check | Hardware / Setup | Actions | Expected Result | Failure Symptoms | Log Location | Pass/Fail |
|---|---|---|---|---|---|---|
| 1/2/4 USB Mics | 1, 2, and 4 USB microphones | Assign slots, sing simultaneously & sequentially | Independent pitch lanes and scores per slot | Cross-bleed; dropped mic slot | App log (`sing`) | [ ] |
| Controller Mic | DualSense / DS4 built-in mic | Select controller mic in Microphones screen | Audio detected and scored accurately | Silent capture; high latency | App log (`mic`) | [ ] |
| Shared Mic Handover | 1 USB mic, 2+ singers | Play 1-mic Cup and 4p/1m League | Clear handover screen; next singer named; prior score hidden | Premature exit; wrong active singer | App log (`game`) | [ ] |
| Mixed Phone + USB | 1 USB mic + 2 phone mics | Play 3-player round and 8-player League | All slots calibrated and scored independently | Drift or dropped phone frames | App log (`phone`, `sing`) | [ ] |
| Mid-Song Disconnect | 2 USB mics | Unplug mic 2 mid-song; plug back in | Grace/protection triggers; clean recovery or retry | Crash; corrupted score | App log (`audio`) | [ ] |
| Calibration | USB + Phone mic | Run calibration wizard | Measured round-trip delay within ±20 ms | Persistent sync offset | App log (`calibration`) | [ ] |
| Sequential Cup Fairness | 1 USB mic, 2 singers | Complete Bo3 Cup match | Same song/difficulty/track; fair first-singer alternation | Different tracks or skipped song 2 | App log (`champ`) | [ ] |
| Perfect Harmony Sync | 2–4 USB mics | Play Perfect Harmony in World Tour / Coop | Real-time harmony overlap responds to unison/duet singing | 0% overlap despite singing together | App log (`coop`) | [ ] |

## 3. Phone Companion (Android Chrome & iOS Safari)

| Check | Hardware / Setup | Actions | Expected Result | Failure Symptoms | Log Location | Pass/Fail |
|---|---|---|---|---|---|---|
| Simultaneous Phones | 2–4 phones (Android + iOS) | Join via QR, register up to 16 participants | Stable participant IDs; live standings & brackets | Mixed identities; missing players | Host phone log | [ ] |
| Wi-Fi Reconnect | Phone on LAN Wi-Fi | Toggle Wi-Fi off 5 s, then back on | Reconnects cleanly with same participant ID | Duplicate player; stuck loading | Browser console / host log | [ ] |
| Refresh / Lock / Tab | Android Chrome & iOS Safari | Refresh page, lock screen 10 s, switch tabs | Dashboard restores current stage & next singer | Stale round info; console errors | Browser console | [ ] |
| Live Notifications & Vibration | Phone with haptics enabled | Progress through Cup/League/Handover | Accurate "Up next" / opponent banner; haptics when supported | Stale banner; Mystery Song leaked | Visual / phone UI | [ ] |
| Mic Continuity | Phone acting as mic | Sing across 3 consecutive championship rounds | Audio streaming resumes cleanly each song | Silent mic after round 1 | Host phone log | [ ] |

## 4. Consoles (PS5 & PS4)

| Check | Hardware / Setup | Actions | Expected Result | Failure Symptoms | Log Location | Pass/Fail |
|---|---|---|---|---|---|---|
| Package Launch | Jailbroken PS5 (`PPSA99361.zip`) / PS4 (`GoldenNote-PS4.pkg`) | Install & launch title | Boots cleanly to Home screen | Crash on boot; missing assets | Console stdout / `/data/GoldenNote/` | [ ] |
| Console Prompts & Local Saves | DualSense (PS5) / DS4 (PS4) | Create party, play 2 championship rounds, exit & relaunch | PlayStation glyphs; `party.dat` v6 saves & recovers cleanly | Lost progress; corrupt save | `/data/GoldenNote/party.dat` | [ ] |
| Suspend & Resume | Console rest/suspend mode | Suspend mid-championship, resume | Championship enters safe recovery or resumes cleanly | Freeze; audio loss | Console log | [ ] |
| 16-Player Long Session | 16 registered participants | Play full 8–10 round event | Stable frame time, clean audio, readable from sofa distance | Stutters; clipped 16p tables | Frame stats / visual | [ ] |

---

## Phase 3E Audience & Companion Physical Acceptance

### Quick Smoke Test (5–10 minutes)
1. **Android Chrome + iOS Safari over Wi-Fi**: Start a local party, enable **Party → Audience → Audience participation**. Scan the `#party` QR code on one Android Chrome phone (join as **Spectator**) and one iOS Safari phone (join as **Both**). Confirm Spectator gets **zero** microphone permission prompts.
2. **Live reactions & Audience Buzz**: Tap all 5 reactions on the spectator phone while a song plays. Confirm immediate phone feedback, coalesced bursts and **Audience Buzz** meter on the TV (never obscuring lyrics/notes), and that enabling **Quiet mode** hides TV overlays immediately.
3. **Polls & Predictions**: Open a **Next-song ballot** and a **Challenge vote**, vote from the spectator phone, settle, and confirm the chosen song/modifier applies once. Start a Cup match, lock a prediction before Singer A starts, finish the match, and verify the **Spectator Prediction Leaderboard** updates once.
4. **End party & Highlights**: End the party and inspect **Party highlights** (Audience Awards separated from skill awards). Confirm returning to Home / starting a new party clears stale bursts, choices, and points.

### Extended Manual Checklist

| Scenario | Devices / Setup | Action | Expected Result | Log Location | Status |
|---|---|---|---|---|---|
| 4 Phone Mics + Spectators | 4 phones on Mic + 4–12 spectators on Wi-Fi | Sing full song while spectators react & vote | Zero mic dropouts; tab switch on Mic phone keeps capture running; bounded latency | `yt.log` (`pace`, `mic restarts`) | [ ] |
| USB / Controller Mic Handover | 1 USB mic + DualSense/DS4 + 1 phone mic | Sequential Cup + Relay Karaoke handovers | Clean handover prompts, no premature score leak, accurate attribution | `yt.log` / `/data/GoldenNote.log` | [ ] |
| Save the Show vs Audience Buzz | 2–4 mics + reacting spectators | Play Save the Show with reactions active | Gameplay Crowd Energy has full HUD priority; Audience Buzz hidden/separated | Visual / `yt.log` | [ ] |
| Windows / Linux Controller Hot-Swap | Xbox + PlayStation + Nintendo + Keyboard | Hot-swap controller mid-party & in Audience screen | Prompts switch cleanly; every Audience toggle and poll control reachable | `yt.log` | [ ] |
| PS5 & PS4 Gameplay + Suspend/Resume | PS5 (`dist/PPSA99361.zip`) / PS4 (`dist/GoldenNote-PS4.pkg`) | Play 2 rounds, suspend/close mid-round, relaunch, select **Resume** | Reopens handover/retry cleanly; open poll safely cancelled with notice; settled points kept | PS5 `/mnt/sandbox/PPSA99361_000/download0/hui/dev/yt.log`, PS4 `/data/GoldenNote.log` | [ ] |
| Sofa-Distance Readability | 720p, 1080p, 1440p, 4K, 3440×1440 TV/monitor | View Audience dashboard, live bursts, lyrics + modifiers, Party Highlights | Zero overlap with lyrics/notes, legible at 3 m, reduced motion respected | Visual inspection | [ ] |

## Phase 3F party play

Use a disposable party and record the build, device, input type and outcome for each check.
Keep real names, phone links and join codes out of shared evidence.

- [ ] On Windows and Linux, enter Microphones with a keyboard. Check the calibration hint against the actual confirm key. Switch to a controller, unplug the focused mic, then reconnect it. Check focus and input prompts before measuring delay.
- [ ] Mix a USB mic and a phone. Queue a scored duet, mute one source and disconnect the other in turn. Verify the message identifies the affected singer, slot and action. Restore both sources. Check the last three countdown ticks against the visual countdown, including with sound effects muted. Move focus away and verify that resuming requires an explicit action.
- [ ] Run a sequential Cup. Verify each handover names the next singer without showing the previous score. Compare manual results with Auto-continue results enabled. A live poll holds the 12-second timer. Input cancels it. The timer must never launch singing directly.
- [ ] With sixteen singers, check the first and last standings at TV distance. Compare a podium with reduced motion on and off. Check that the reveal and podium sounds play once per entry and respect sound settings.
- [ ] From Android Chrome and iOS Safari, watch without granting microphone access, pick opposite predictions, react and vote. Refresh during the poll. Verify the selection persists, the winner matches the next song and another guest's selection remains private. Check small text, keyboard focus, scrolling and tap targets in portrait and landscape.
- [ ] On PS4 and PS5, repeat the handover and reconnect cases, then play a long party with a full audience. Record frame pacing, audio gaps and memory growth. Check the library thumbnails after several songs, after leaving Party and after suspend and resume.
