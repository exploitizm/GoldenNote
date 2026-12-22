# Party games

Five competitions for the people at a [local party](PARTY.md): **Pass the Mic**, **Golden Duel**,
**Battle of the Bands**, **King of the Stage** and **Last Singer Standing**, plus three
[cooperative modes](COOPERATIVE.md): **Save the Show**, **Perfect Harmony** and **Relay Karaoke**.
They use the party's singers, queue, microphones and phones. Ordinary singing is unchanged while no
game is on.

Optional [gameplay modifiers and Chaos Mode](MODIFIERS.md) can be combined with ordinary local
karaoke and all compatible party games. Multi-round tournaments, leagues, Party Decathlon, World
Tour, and custom events are documented in [Championships](CHAMPIONSHIPS.md).

## Start one

1. Home → **Party** → **Start with party games**, or **Party games** on the dashboard of a party
   that is running.
2. Choose a card. The page shows how to play, how to win, what is missing and about how long it
   takes. Left and right change an option; the box on the right explains the one in focus.
3. **Singers** chooses who takes part or adds a guest. **Teams** (Battle of the Bands) names and
   colours the teams, moves singers, shuffles or balances them. **Microphones ready** leads to the
   Microphones screen and back.
4. **Start**. Before each round the game asks for a song or finds one, then introduces who sings
   with which microphone. Choose a singer there to give them the next connected microphone.

| Action | Keyboard | Controller | Mouse |
| --- | --- | --- | --- |
| Move, choose, back | Arrows, Enter, Escape | D-pad or stick, Confirm, Back | Point, click, right-click |
| Change an option | Left, Right | Left, Right | Click steps forward |
| Pause a song | Space | Options | Click the video |
| Party controls while paused | Page Down | Right bumper | Click the line |

From the second song of a game on, the introduction starts by itself after ten seconds if the
party's **Auto advance** is on and every microphone is there. Any input stops that countdown.
Back leaves the game waiting; the dashboard offers **Continue**.

| Mode | Singers | Microphones at once |
| --- | --- | --- |
| Pass the Mic | 2 to 16 | 1 |
| Golden Duel | 2 | 2 |
| Battle of the Bands | 4 to 16, at least two in each team | 1 (4 for duets side by side) |
| King of the Stage | 3 to 16 | 2 |
| Last Singer Standing | 3 to 16 | 1 (more sing at the same time) |

## What counts

The game reads each note's share from the ordinary scorer ([SCORING.md](SCORING.md)) and never
scores pitch itself. A note is worth its length, golden ones double. Everybody in a round sings
the same part at the same difficulty.

    accuracy = weighted time sung right / weighted time on offer        (0 to 10 000)

- A share under 20 % of a note counts as a miss for everyone: that much a noisy room hits by
  chance.
- A difference of at most 10 points is a tie. Nothing is ever decided by the dice.
- A note is judged once, when its end has passed on the song's own clock for every microphone in
  use. Breaks, pauses, buffering, frame rate and a late phone change nothing.
- While a microphone is **gone**, the notes it missed count for nobody on that part. A **muted**
  one counts as silence. If less than a quarter of a singer's notes is left the act has no result
  and the host decides (Pass the Mic gives that singer another turn instead).
- A whole song sung alone on one microphone that never went away is also an ordinary performance:
  it counts in the singer's profile and may become a personal or shared best. Parts of songs,
  relays and disturbed songs never do. Party rankings and history are not touched by games.

### Pass the Mic

The song is cut between lyric lines into turns of equal weight, as many for each singer. A turn
has at least three notes, never cuts a held note or a word, and changes go into breaks first.
**Classic** turns last about the chosen time, **Chaos** takes two to five lines, **Surprise** is
Classic in random order with the next name shown only at the warning. Notes that begin within the
**grace** after the turn before count for nobody. Highest accuracy over all own turns wins. If a
song has room for fewer singers, the others sing in the next one; rounds are added until everybody
has had at least two weighted seconds. Duets use the part with more to sing. The order of listed singers
starts with whoever has had the fewest turns.

### Golden Duel

Both sing the same notes. The advantage is the difference of the two accuracies over the whole
song so far; a quarter of the song ahead pins the meter. The winner is who is ahead at the last
note. Matches: one song, best of three or five. A level song is followed by a deciding one, stays a
draw, or gives both a point. Three undecided songs in a row end the match level.

### King of the Stage

The winner stays, the other joins the end of the line. The first in line comes next, but not the
same opponent twice in a row while others wait. The streak counts wins in a row, the first one
included. A champion who reaches the limit steps down unbeaten and joins the end. On a draw the
crown stays, the two sing again (at most three times), or both step down; a draw never lengthens a
streak. It ends after a number of songs, a streak, a time, or when the host says so; a song that is
on is finished. Longest streak wins, then most wins, then fewest defeats. **Keep going** continues
with everything kept.

### Last Singer Standing

Everybody still in sings the same song, in groups when there are fewer microphones, or one equal
part each. Only when all have sung is the lowest accuracy at risk. **Classic**: that singer leaves.
**Lives**: loses one. **Quick Knockout**: the chosen share leaves, always leaving two for the final.
Singers level with the last safe one are safe. If that saves everyone, the tied ones sing off or
nobody leaves; after three such rounds in a row the rest share the win. The last two meet in a
final, side by side with two microphones. **Gets harder** goes from Easy to Normal at half the
singers to Hard in the final, the same for everyone. Who is out stays in the party and on their
phone.

### Battle of the Bands

Quick: Solo Showdown, Duet Battle, Grand Finale. Classic: Solo, Relay, Mystery, Duet, Finale.
Championship: Solo, Relay, Captain's Choice, Duet, Mystery, Solo, Finale. Custom repeats the chosen
kinds. A round is worth 1000 points, the finale 2000:

    points = half the prize x own accuracy / both accuracies + half the prize for the winner

A team's accuracy is the mean of its singers on stage, or in a relay of all its parts together, so
a bigger team gains nothing. Who sings: fewest performances first, then the longest wait. Relays
alternate between the teams. A duet battle runs side by side with four microphones, team by team
with two or three, and as a shared song with one. Level at the end: up to three tiebreakers, or a
shared win. MVP is each team's highest average, then most performances. Most consistent is the
smallest spread among singers with two or more performances and an average of 40 % or more.

## When something goes wrong

- A microphone disappears: the song pauses and names the singer. Go on (with or without it),
  take another free microphone, restart the song or stop the round.
- The video fails or the host stops the song: **Sing it again**, another song, or **Leave this
  round out**, which costs nobody anything.
- Somebody leaves the party: a team mate steps in, the line closes up, or the round is drawn up
  anew. A duel waits for the host.
- GoldenNote closes: the party's recovery page offers the game. The broken song starts anew on
  request; nothing plays by itself, and finished rounds are neither lost nor counted again.

## Phones

The companion's **Now** page shows the game, the round and song, who is on stage and next, the
standings or both teams, and the rules. On every page a band says **Your turn in 3** or **Your turn.
Sing!** with the microphone's number. Phones that can vibrate do so once at that moment; Profile
turns it off. While a song is on the phone asks about every 1.3 seconds and counts down by itself
in between. The host sends the whole page only when something changed, else a few numbers. Notes
from a phone microphone use their own connection and never wait for this.

## How it is built

| File | What it does |
| --- | --- |
| `src/app/game.*` | Modes, options, the saved `Session`: stages, rounds, who sings, ties, winners |
| `src/app/game_referee.*` | Cuts songs into turns, checks a song fits, judges notes |
| `src/app/game_host.*` | Song search, starting and ending an act, records, what phones are told |
| `src/app/game_hud.*`, `game_art.*` | What shows over the song, and the shared pictures |
| `src/app/games_screen.cpp` | The pages |

- A `Session` is a list of `Round`s; a round has one song, a `Cast` entry per singer and `Act`s sung
  one after the other. `may_go()` lists every allowed change of stage, so a repeated event does
  nothing. `finish_act()` is the only way in for results and takes only the act that is on.
- A new mode needs a row in `modes()`, its options, who sings (`draw_up`, `field`) and what a round
  decides (`settle`, `over`). Songs, microphones, saving, phones and the referee work from the round
  as it is. A change to the singing itself belongs in the referee or the karaoke screen and can be
  combined with any of them.
- `party.dat` keeps the game beside the party, so a result and the records it made are saved in one
  atomic write: before a song, after it and at every decision, never during it. Files with a game
  start with `GoldenNote party 2`. Without one the first format is written, which older versions
  read; they leave the second one alone and say it is unreadable. The last 60 rounds are kept in
  detail; totals are kept with the singers.
- Turns are cut once, when the song opens. The referee allocates nothing while somebody sings.

## Checks

`make test-unit` plays every mode on every number of microphones with made-up voices
(`tests/unit/game_*_test.cpp`), including an evening of all five with two interruptions and 300 sung
rounds with sixteen singers. `make test-party` checks the phone page. The whole app with four
made-up phones:

```bash
make host-snapshots SNAPSHOT_ARGS="build/phase3a/1080 games 1920 1080"
```

It fails if a game does not end as it should, and leaves a picture of each page.

## On real devices

Nothing here has been sung by people yet. Build and install as in [PARTY.md](PARTY.md).

1. **PC, two USB microphones.** Assign them to Singer 1 and 2 and calibrate. Golden Duel, one song:
   one sings, one is silent. Only the singer's points rise and the meter moves to their side. Both
   hum through a break: nothing moves. Swap and repeat.
2. **One microphone.** Pass the Mic with four people, Classic, 0.8 s grace. Check that the card names
   the next one early enough to hand over and that the colour changes with the first note. Repeat
   with Chaos; if handing over is too hurried, try 1.5 s and note which feels fair.
3. **Phones.** Join with an iPhone and an Android phone, one also as a microphone. Pass the Mic with
   **Own microphones**: the band counts down with the TV, Android vibrates once, pitch keeps
   arriving while the page changes. Lock a phone in the middle of its part: the song pauses within
   a few seconds and names its singer. Unlock, go on, and check nobody lost points for the gap.
4. **Stereo adapter or controller microphone.** Pull it out during a duel, take **Another microphone**,
   finish, and check that the interrupted singer's song is not in their personal bests.
5. **PS5 and PS4.** With a DualSense or a DualShock 4 headset and one phone play each mode once, the
   Battle with four singers. Watch that lyrics and notes stay smooth with the meter and the card
   up, read the pages from the sofa, and try swapped Confirm/Back and reduced motion.
6. **Closing.** Close the title from the system menu during the second round of Last Singer Standing.
   Start it, **Resume**, check the round and lives, sing it again and check it counted once.
7. Two hours of King of the Stage, **When you say so**: note sound, memory and frame times at the
   start and the end.
8. Logs: the PC data folder's `yt.log`; on PS5 `/mnt/sandbox/PPSA99361_000/download0/hui/dev/yt.log`
   while it runs; on PS4 `/data/GoldenNote.log`. Take out names and addresses before sharing.
