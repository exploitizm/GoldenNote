# UI design

GoldenNote's look and screens. Workers build UI from this file only. Decisions:
D-013 (direction and copying boundary), D-015 (the choices below, 2026-12-11).

## Direction

A **party karaoke game**, not a video app: readable from the sofa, quick to get
from "pick a song" to singing. It replaces ytps5's YouTube-TV layout entirely.

The boundary: genre conventions shared by karaoke games are fine (a song browser
with covers, scrolling note bars on pitch lanes, a lyric line that highlights as
it's sung, a colour per singer, score bars, a results screen). AllKaraoke's own
layouts, artwork, colours, fonts, animations, sounds and wording are not copied,
and no one works from its screenshots. Everything here is our own design.

## GoldenNote Disco

Use the script logo on Home. The four-colour ribbon and star artwork fills the
stage on Home and sits under an 84% plum wash on secondary pages. Leave the
stage out of karaoke so the video, lanes and lyrics have the whole screen.
Golden hits get a four-point sparkle unless note names or reduced motion are on.

  | Role | Colour |
  | --- | --- |
  | Page and shadowed edge | `#310832` / `#210523` |
  | Panel | `#48154b` at 85% or solid |
  | Primary text | `#ffebc9` |
  | Secondary text | `#e1bbd6` |
  | Focus, primary actions, golden notes | `#ffd00a` |
  | Links and highlights | `#18d1c9` |
  | Solid button shadow | `#ff406c` |
  | **Singer 1** (blue SingStar mic) | electric blue `#3d8bff` |
  | **Singer 2** (red SingStar mic) | hot red `#ff3d5a` |
  | **Singer 3** (D-027; provisional) | green `#3ddc84` |
  | **Singer 4** (D-027; provisional) | violet `#b07bff` |
  | Error / warning | `#ff5c5c` / `#ffb547` |

- Focused menu pills have a gold face, plum type and a 10 px coral shadow.
  Keep the cream ring, dark hairline and gold glow on song covers for contrast.
  Use 96 px page margins.
- The LAN microphone page uses the same logo and button colours, system fonts,
  and the assigned singer colour for the badge, pitch and meter.
- **Bottom hints (T-029):** one shared row at the bottom right (ending at the
  96 px right margin) on every menu screen, drawn with the last keyboard or gamepad layout
  used on desktop and DualSense button glyphs on console
  (`ui::draw_hints`), 25 px labels, and `text_quiet` (`#f4d5dc`). Swapped confirm/back buttons apply everywhere.
  In the song browser, the grid stops cleanly above a quiet footer strip so no
  peeking tiles or clipped initials touch the hints or status line.
- **Type and smallest text (T-029):** ytps5's bundled Google Sans Flex (with
  Noto Sans fallback for Greek and Cyrillic). Big and bold for song titles and
  lyrics; **minimum 24 px** on the 1920 × 1080 virtual canvas (except proportional
  labels inside controller button glyphs such as L1/R1). Long names, Greek,
  Cyrillic and four-singer views shorten with "…" (`Font::fit`) and never overlap.
- **Settings panels (T-029):** the list and detail content sit on calm solid
  panels (`#48154b`), while the
  stage stays visible around the margins. Soft panel-coloured fades at the top
  and bottom edges of scrolling lists prevent sliced row pieces at rest and
  mid-scroll.
- **Shapes:** rounded rectangles (generous radius), pill buttons, thin coloured
  outlines on panels.
- **Sounds:** our own short UI cues through the mixer's `ui` bus (ytps5's cue
  system); nothing taken from other games.

## Screens

1. **Home**: the Disco logo above seven choices (**Sing**, **Online**, **Microphones**,
   **Settings**, **Party**, **Profiles**, **Quit**), and a mic status strip at the bottom showing Singers 1
   to 4, what they sing with and whether it works, in their colours.
2. **Song browser**: a grid of song tiles. Each tile: the song's **YouTube
   thumbnail** as cover (16:9, rounded), title (bold), artist, a small language
   tag. While a thumbnail loads (or if it fails), the tile shows a generated
   placeholder: a gradient in two palette colours derived from the title, with the
   title's initials. Focus: glow + scale. The top bar contains search, Filters, Sort and Surprise me.
   The [discovery guide](DISCOVERY.md) covers the controls and metadata. Behind the grid: the
   dimmed stage. **After ~1 s on a tile, that song's video starts as a muted
   or quiet, blurred, darkened preview behind the grid** from `#PREVIEWSTART`, and
   fades out when focus moves. (T-014: no real blur, since the console's renderer
   has none; a small stream enlarged and darkened instead.)
3. **Song setup**: big cover + title; **up to four singer slots** (blue, red, green,
   violet; the second row appears once somebody has Singer 3 or 4): each with on/off, mic
   choice and, for duets, which part. Duets start as parts 1, 2, 1, 2 and everybody changes
   their own freely. One difficulty for all. **Start**.
4. **Karaoke screen** (built for **two singers from the start**): the video full
   screen, slightly darkened. Singer 1's note track in the top third, Singer 2's
   in the bottom third (a single singer uses one track, vertically centred).
   Each track: horizontal pitch lanes, notes as rounded bars in the singer's
   colour (gold for golden notes, outlined for freestyle), the singer's live
   pitch drawn as a glowing line/trail on top, a "now" marker. Lyrics in the
   middle band: the current line large with the sung part filling with the
   singer's colour, the next line smaller below. Per-singer score at the side of
   each track; a thin progress bar at the very top. Pause menu: resume, restart, lyrics timing,
   quit.
   **Lyrics timing in the pause menu** (T-066): the value stands on the button ("Lyrics timing:
   20 ms earlier"). Left, right or Cross replaces the menu by a small panel in the free middle,
   and the song runs on for 8 seconds after each step, so that one can judge it; then it waits.
   Cross or Circle leads back to the menu. Scoring goes on while the song runs. Online the same
   panel comes up and nothing stops.
   **Layout after the first TV test (2026-12-12; T-025):** the video must be easy to see.
   No boxes: soft scrims from the screen's edges and outlined text. One singer: slim note
   track at the top, lyrics in the bottom fifth. Two: tracks at the top and bottom edges,
   lyrics above the lower one. The middle stays free. This replaces "top third", "middle
   band" and "slightly darkened" above.
   **Three or four singers** (D-027, T-023): never more than two note tracks. Singers of
   the same part share one: neutral note bars, golden ones stay gold; each singer's own pitch
   line in their colour on a dark edge, with their number just before the "now" line; hits are
   thin stripes below the bar. Lines that lie on each other take turns on top. Scores stand in
   fixed rows at the left, messages ("Phone away") beside them. Solo song: one track at the top,
   large lyrics at the bottom. Duet: one track per part, up to four singers on one. Numbers go
   with the colours everywhere, so colour is never the only difference.
   **Note names** (T-071; Setting under Singing: Off, Song's notes, Song's and yours; default Song's
   and yours): pitched note bars carry their pitch-class name (`C C# D ... B`, 24 px outlined,
   placed on the bar or just above short bars, skipped on repeated neighbours, rap/free notes and
   dense overlaps, moving with Lyrics timing). Beside each singer's score (or in their board row for
   three or four singers), their sung note appears in their colour with a shape mark comparing
   against the note at the moment it was sung: a checkmark within the difficulty's tolerance, or an
   up/down arrow taking the shorter way around the octave. The name holds briefly across boundary
   jitter and clears 0.5 s after singing stops. Off reproduces the bare track.
   **The others online** (T-070; Setting under Singing: Show others' singing, On at first): what the
   others sing comes about a second late, so it is drawn that much behind "now", at a delay that
   follows the slowest piece slowly (0.6 to 2 s) and never jumps; a line ends where nothing is known
   yet, with the singer's mark. Once the first piece has come, "now" glides right (from x 770 to
   1000; 900 to 1080 for three or four singers) to leave the lines room; before that, and for older
   versions that send none, the picture is today's. Their lines are thinner than one's own (3.5 px on
   a dark 7.5 px edge, no glow) and drawn under it, each in a colour none of the singers here has
   (orange, pink, lime, aqua, peach, grey-blue, tan) with a letter that is never a note name
   (H J K L M N P), the same mark beside their name in the ranking. A line lights up (brighter, with
   a glow) where it lies on a note within that singer's difficulty. Two at most: one opponent always;
   of several, the one directly above and the one directly below the singers here in the ranking
   (two from one side when the other has none), chosen anew only when a line of lyrics ends. On a
   track of their part; another part gets a slim second track below a single singer's (calm grey
   bars, x 300 to 1820, y 276 to 368); with two or more singers here only the ranking. Lyrics timing
   moves the lines with the notes.
5. **Results**: up to four cards, scores counting up in the singers' colours, places and a
   gold frame for the winner, a rating word of our own, accuracy per line as a small bar
   chart, buttons sing again / change setup / back to songs.
6. **Settings**: default difficulty, video quality, previews, YouTube sign-in (for the
   bot check), about / licences; **Microphones** leads to screen 7.
   **Lyrics timing** (T-066, under Singing): **Cross** starts a click, and marks run to a line as
   the notes do; left for earlier, right for later, 10 ms each, until each meets the line with
   the click. Square resets, Circle or Cross ends it. The steps themselves make no sound.
   **Note names** (T-071, under Singing): Off, Song's notes, Song's and yours (default).
   **Show others' singing** (T-070, under Singing): On (default) or Off; Off is today's picture.
7. **Microphones** (D-039, T-052): a card per input (controller, each phone) with its live
   level, its singer and its delay. Left / right gives it to a singer or to nobody, Cross
   calibrates it, a button calibrates all. Triangle: **Add a phone** (QR code). Reached from
   Home, song setup and Settings, and returns there.
   **On a computer** (T-032) there is a card per microphone with its real name ("left" and "right"
   for two on one device), up to four beside four phones. More than six inputs get one line each. A
   second button, **Add a microphone**, opens the list of devices: Cross uses one or takes it away,
   Circle goes back. The standard microphone is called "Microphone", with its real name below.
   Names are shortened with "…"; "left", "right" and the number of a second one of that name stay.
   "Unplugged" stands on the card, in song setup and on Home. If Windows forbids microphones, the
   line below the title says so and where to change it.
8. **Calibration**: one series of clicks for one or all inputs. Each is judged by itself; good
   results are saved at once, bad ones can be repeated alone. By hand in steps of 5 ms.
9. **Online** (T-043, T-059; off until a server address is built in): first a screen that says what is sent, then create,
   join (five letters on a grid), or return to a room. The room shows its code, up to four consoles with their singers, and
   what each is doing; "(sits out)" behind a name. The host picks in the normal song browser, everybody uses the normal
   song setup: singers can be turned on and off for this song, a phone that comes later shows "Next song", a card at the
   bottom left shows the others ("Ready, 2 of 3"). **Square** turns the selected singer off, elsewhere it lets the host
   start without the slow ones. While singing, the others are a small ranking at the right edge, and up to two of
   them sing as lines on the notes (screen 4, T-070). Results for up to eight in one list, equal places for equal points. No pause: the menu only resumes, changes the lyrics timing or gives up.
   **Video failures and YouTube sign-in** (T-069): setup, online setup, loading, singing and previews share the same error messages. Only a sign-in request prompts for sign-in. A network error during setup offers **Try again**, which requests fresh details even if the previous lookup failed. Starting during a lookup still joins that work. A server refusal reads "YouTube refused playback (403)". If playback needs missing player information, the message reads "YouTube playback details are missing". Other unavailable videos keep the general unavailable message. Online setup offers **Sign in** for a sign-in request (returning to the same song if still preparing, or to the room if it started, changed or closed; the seat stays meanwhile) and **Try again** / **Sit this one out** for the other failures. Signed in and still asked for a sign-in (age limit, private video, a token YouTube no longer takes), the same places say "YouTube doesn't play this video for this account" and offer **Try again** (online also **Sit this one out**), never **Sign in**; another account is Settings > Sign out, then Sign in. A sign-in that finishes while an account was already signed in also leads back and tries the song again. In the online setup the "Best on" line is left out, because the card with the other consoles takes its place. If YouTube asked for a sign-in while signed out, a quiet 25 px line in the song browser and on the Online screen points to Settings > Sign in until signed in, a video plays or a different failure replaces the request; a refused preview raises it once, when it happens, and any video that plays afterwards takes it down until YouTube asks again. The sign-in screen explains in one sentence that it uses YouTube's own sign-in on another device and any Google account works.

## Controls (DualSense)

D-pad / left stick: move focus. **X**: confirm (swappable with Circle as in
ytps5's settings). **Circle**: back. **L1/R1**: page in the song browser.
**Triangle** opens search in the browser. **Square** picks a surprise song
outside the keyboard. **R3** toggles a favourite in the browser or setup.
**Options** pauses an offline song. Settings → Singing → Vocal countdowns
controls the cue between vocal sections.
