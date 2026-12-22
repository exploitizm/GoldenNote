# Local parties

## Host a night

1. Open **Profiles** from Home. Choose **New profile**, enter a display name, then
   set a colour, icon and preferred difficulty. **Use for Sing** selects the lead
   profile and its favourites. **Shared favourites** switches back. During ordinary
   setup use the right bumper (Page Down on PC) to select profiles for individual
   microphone slots. A slot left blank has no personal record.
2. Choose **Party** on Home. Select a name, request policy and rotation with the
   arrows, or choose **Start party** for open requests, fair turns, three queued
   requests per guest, no duplicates and a 15-second countdown.
3. Under **Singers**, add a guest or choose an existing local profile and **Join
   party**. Select a guest to rename them, save them locally or remove them.
   Participants can join without a microphone. Under **Microphones**, assign
   each source to one of the four singer numbers. A person can change slots
   without moving a microphone or its calibration.
4. **Add songs** opens the normal browser. Search, filter, favourite and use
   Surprise me as usual. Confirm a song to queue it, move it to the front or go
   to Up next. Open an entry to change singers, difficulty and duet parts. In
   ordinary Sing setup the right bumper also offers queue actions while a party
   is live. Pending requests appear separately under **Requests**.
5. Choose **Up next**. Check the assignments, start now or let the timer run.
   A missing or muted required input holds the countdown. Assign another
   microphone, change singers or choose **Sing without scoring**. An unassigned
   suggestion plays as an unscored open mic. To keep waiting, pause the countdown.
6. Use Space, Options or a click on the video to pause. From Pause, press the
   right bumper, Page Down or click **Party controls** to manage requests,
   the queue, settings and volumes without closing the player. Back returns
   to Pause. Resume, restart or skip there. A skip earns no credit. Ordinary
   video errors advance after five seconds with automatic progression enabled.
   Sign-in errors need a host decision.
7. Results show the scores, records and next turn. Use Back to return to the
   dashboard. An empty queue returns there after five seconds. Leaving for
   Home keeps the session. **End party** requires confirmation. View the
   leaderboard and song history or save a text summary before starting another.

Use up and down or the wheel to move, Confirm or a click to choose, and Back
or right-click to return. Left and right adjust values. On the queue, drag the
three-line handle across visible rows. The entry menu also has Play next,
Move up or down and Move to bottom. The existing F2, F3, F4 and stick and face
button shortcuts in [Discovery](DISCOVERY.md) are unchanged.

**Party games** on the dashboard opens eight competitive and cooperative modes for the same
singers: see [Party games](GAMES.md) and [Cooperative games](COOPERATIVE.md). **Championships**
links them into tournaments, leagues, Party Decathlon, World Tour, and custom multi-round events:
see [Championships](CHAMPIONSHIPS.md). **Audience** adds optional phone spectator reactions,
timed voting, song/challenge ballots, Crowd Energy, predictions, audience awards, and end-of-party
highlights while keeping all performance scoring strictly separate: see [Audience](AUDIENCE.md).

## Join from a phone

Connect to the same home network. Scan the **party dashboard** QR code or type
the complete address including `#party`. Check the address against the screen
before accepting the local certificate warning. The microphone-only code in
Microphones still opens the original phone page.

Choose a name, colour, icon and participation mode. Browse by title or artist.
Under Filters enter an exact language name or choose decade, duration, duets,
recent additions or favourites. Open a result to sing, invite a participant,
choose a duet partner or suggest it. Use Queue to withdraw your pending request,
move your own turn back, decline a part or vote. Applaud the latest performance
under Now. Spectators can browse and vote. Votes have no effect on score or order.

Mic opens the normal phone microphone connection. Tap **Start singing** and
grant permission only when ready. Pitch, level and timing stay on the existing
transport. No voice recording is sent. Changing tabs inside the page leaves
capture running. After a lock, return to Mic and tap to restart if prompted.
Refresh in the same browser and origin to recover your identity. Leaving
explicitly ends the association. Phone invitations are for guests only.
Hosting and administrative actions stay on the game device.

## How the session works

- First come and Manual follow the approved list. In Manual the host arranges
  that list. Fair turns chooses the eligible entry with the fewest completed
  turns, then the longest wait since performing, then list order. A group
  uses the most recently served singer among those with the largest count.
  Assigned turns precede open suggestions. Moving a song to the front
  overrides rotation. Pending, missing and absent-singer entries remain
  visible. The next turn is calculated separately from the displayed list.
  Wait estimates use chart lengths and countdowns, so later turns may change.
- Completed turns count towards rotation even when unscored. Ranked scores
  require scorable notes and a heard voice. Best, integer average and total
  are separate by difficulty. Equal values share a place. A first score or
  improvement counts as a personal best for the same song ID, part and level.
  Golden Voice recognises the highest individual score per difficulty.
  Karaoke Marathon counts turns, Record Breaker counts personal bests and
  Crowd Favourite counts applause for a performance. Ties share awards.
- The existing shared scores, played history, settings, calibration and
  `favourites-default.txt` remain in place. Nothing is assigned retroactively.
  Shared history continues to track completed songs. Named profiles keep
  separate bests, twenty recent IDs, counts and approximate song time.
  Their hearts use the existing favourites format with an ID suffix.
  Phone favourites are local to that browser, up to 100 IDs.
- The installation's data folder holds `party.dat`. A versioned, checksummed
  snapshot atomically replaces the previous file after changes. It includes
  profiles and the current or latest session together so a completion and its
  records recover together. Unknown or damaged files are preserved and writes
  disabled for that run. Back up the file before moving it aside. Exported
  summaries are `party.dat.<session ID>.txt`. They contain display names.
- On PS5 a failed title-storage write can switch party saves to
  `/data/GoldenNote/party-ps5.dat`. Once present, this file takes precedence
  on restart. If neither location works the game retries every five seconds.
  Keep the game open until a successful save before relying on recovery.
  An unreadable snapshot stays protected. Back it up before moving it aside.
- On restart choose Resume, Skip interrupted song, View session or Discard.
  Resume is paused. Check microphones and singers, then resume on the
  dashboard. No media position or connection credentials are restored.
  Previously registered guests remain local singers. Phones need a new scan
  after a server restart. Reassign their turns if joining under new identities.
- The frame thread owns party state. The HTTPS server accepts version 1 JSON
  POST requests on the party route using its existing LAN, origin, code,
  size and rate checks. It allows one pending response per connection.
  At most 32 calls wait, four are serviced per frame. Searches use
  SongBrowserModel over an immutable library on the server thread, returning
  20 metadata rows at a time. No chart or media is sent. Visible pages poll
  about every 2.5 seconds. Phone idle status after 15 seconds does not remove
  a local singer. The host can explicitly mark them absent by removing them.
- Limits are four singing slots, 24 server connections shared with microphones,
  128 stored people including guests, 200 queued or current entries, 5,000
  accepted submissions per party and a 16 MiB save. These are software caps,
  not measured console capacity. The LAN and room service are independent.

## Reproduce the checks

Run `make test-unit`, `make test-integration`, `make test-party`,
`make test-online`, `make pc`, `make windows`, `make windows-tests`,
`make host-snapshots`, `make lint`, `make` and `make ps4`.
For phone checks set PHONE_PYTHON to a Python interpreter with Playwright and
Chromium installed and NODE to the Node binary. Set SCREENSHOTS to an existing
directory for the phone pictures. The offline host snapshot run includes
a simulated player failure, automatic advance, pause controls and completion.
For a single size use `make host-snapshots SNAPSHOT_ARGS="build/party720 party 1280 720"`.

## Physical acceptance checklist

1. On Linux launch `build/pc/GoldenNote`. On Windows launch
   `dist/windows/GoldenNote/GoldenNote.exe`. Use fresh test folders with
   `--data` and `--songs`, then repeat with a backup copy of a Phase 1 data
   folder. Check shared hearts, history, scores and calibration before and after
   creating two identically named singers. Give them different colours. Sing
   as each, restart and check their personal records and hearts separately.
2. For PS5 run `make`, close the title and transfer the contents of
   `dist/PPSA99361/` by binary FTP to `/data/homebrew/PPSA99361/`.
   Launch GoldenNote. For PS4 run `make ps4`, place your own
   `libScePigletv2VSH.sprx` and `libSceShaccVSH.sprx` in
   `/data/GoldenNote/modules/`, then install `dist/GoldenNote-PS4.pkg`
   from USB using GoldHEN Package Installer. See [PS4 setup](PS4.md).
   On each console place a solo and duet in `/data/GoldenNote/songs/`
   and choose Settings → Songs → Rescan personal songs.
3. On each device repeat the host steps above with approval on. Use the
   D-pad, stick, right bumper, Confirm and Back. Test swapped buttons, reduced
   motion and a controller disconnect. On desktop repeat at 720p, 1080p,
   1440p and 4K with mouse, wheel and keyboard. Check focus, drag and QR edges.
4. Scan from iOS Safari and Android Chrome. Join one browser-only, one as
   Both, one spectator. Verify no permission dialog before Start singing.
   Search for an accented title, request a duet, approve it on the TV and
   check Now, Queue and Scores. Lock one phone for 30 seconds, unlock,
   refresh, disable Wi-Fi briefly and reconnect. Check for a single identity,
   one vote and the same request. Repeat with up to 16 physical devices.
5. Unmute the DualSense, use a DualShock 4 headset or connect USB microphones.
   Assign separate sources and calibrate. Fill the remaining slots with phone
   mics up to four. Sing into one at a time, checking meter, assignment,
   pitch line and delay. Browse on the mic phone during a song. Disconnect
   a required input during the next countdown, verify the hold and reassign.
   Check the duet vocal cues against the first note of each part.
6. Queue two solos and a duet. Pause, approve another request, change volume,
   return to the same paused song and restart. Skip one song. Confirm it adds
   no result. Check order, results and awards against the performances.
   Repeat for several hours and watch frame timing, audio and memory.
7. Close during playback with one request pending. Reopen, view the session,
   resume and confirm playback waits. Restart the interrupted song, complete
   it, close and reopen again. Verify exactly one result. End the party and
   export the summary. Test Discard with a separate disposable session.
8. For a failure record platform, resolution, input, song ID, queue position
   and media time. Collect the PC data folder's `yt.log`, live PS5
   `/mnt/sandbox/PPSA99361_000/download0/hui/dev/yt.log` or PS4
   `/data/GoldenNote.log` (older installs: see [PS4 setup](PS4.md)). Redact names,
   addresses and join codes before sharing the relevant lines.
