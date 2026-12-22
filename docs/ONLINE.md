# Online rooms

**Approved by the user, 2026-12-13 (D-036, D-037).** GoldenNote has its own online play; playing
with AllKaraoke's players is no longer a goal. **The room server is online since 2026-12-14 at
`wss://ps5karoke-rooms.ps5karoke.workers.dev`** (Cloudflare Workers + Durable Objects). Prices below
were read from the providers' pages on 2026-12-13.

## How a build gets its server address

- **Default:** [src/online/server_address.hpp](../src/online/server_address.hpp) sets
  `wss://ps5karoke-rooms.ps5karoke.workers.dev` for PS5, PS4, Linux and Windows builds without any extra
  make option.
- **Custom or empty:** pass `GOLDENNOTE_ONLINE_SERVER=<url>` (or empty `GOLDENNOTE_ONLINE_SERVER=`)
  to `make`, `make ps4`, `make ps4-diag`, `make pc` or `make windows`. Tests, snapshots and smoke runs never connect to the
  default server.

## The idea that makes it cheap

**Send scores and notes, never sound or video.** Every console plays the YouTube video itself
and scores its own singers. The server introduces the consoles to each other, gives the
start signal and passes small messages on.

- About 2 messages a second per console, a few hundred bytes each.
- Delay hardly matters: a message says at which point of the song it belongs.
- No voice recording ever leaves a home. Singers don't hear each other. Voice chat is not
  planned: it needs far more bandwidth, moderation and echo handling.

## Where it runs

**Recommendation: Cloudflare Workers with Durable Objects (one small program per room) and D1 (a
database for leaderboards).**

| Free plan, per day | Allowance |
| --- | --- |
| Requests to Workers | 100,000 |
| Requests to rooms | 100,000; 20 incoming WebSocket messages count as one |
| Room time | 13,000 GB-s, about **28 hours of active rooms** (128 MB each); rooms that sleep cost nothing |
| Database | 5 million rows read, 100,000 written, 5 GB in all |

Measured on the PC (T-041): a four-minute song with four consoles is about 1,960 messages, that
is 98 requests, and 32.9 GB-s; with two consoles the time is the same. The free plan then carries
**about 395 songs a day**, around 350 with choosing in between. Over the limit, requests fail until midnight UTC instead of costing money. The next
step is 5 US dollars a month, with 400,000 GB-s included (about 13,000 such songs).

| Alternative | Why not first |
| --- | --- |
| Direct connection between consoles | Free, but home routers often block it, and it needs a server for meeting anyway. No leaderboards |
| Small rented server | A few euros a month from the first day, and somebody must maintain and secure it |
| Supabase | Free plan has 200 connections, but pauses a project after a week without use |
| One player's console as the server | Needs an open port in the home router |

A provider's free `workers.dev` address is enough; an own domain is optional.
**No lock-in:** the messages are our own and documented, the server's logic is plain TypeScript
in `server/` of this repository, and it also runs on a PC. That is how it is tested.

The account is the user's. Workers never get its password or tokens.

## How playing together works (first version)

1. **Online** on Home: *Create room* or *Join room* with a five-letter code. No accounts.
2. Two consoles, later four; each with its own singers (controller or phones, T-039).
3. The host picks a song. A room can only sing songs that **everybody already has**: consoles
   compare a fingerprint of the chart (its notes and times, not its file name).
4. Each console chooses who of its singers sings this song: at least one. Whoever sits out keeps seat and
   name in the room and is in again for the next song.
   All open the video and say "ready". The server names a start time; consoles know their
   clock's offset to the server as the phones do to the console (T-038: about a millisecond at
   home, some tens over the internet, which is enough).
5. During the song: names, scores and the others' pitch as lines on one's own notes (T-070: each
   console sends what its singers sang every 50 ms in `live`, about 10 values a message; drawing
   only, docs/UI.md screen 4). If somebody's video
   stalls, the others sing on; scores are compared at the same point of the song.
6. Results together, then the next song. A console that drops out can come back.

**Before that, something simpler and cheaper: challenges.** "Beat my run": a score with its
curve over the song is stored and the friend sings against it at any time. It needs no
simultaneous players and gives online life to a game with few players.

## Community songs

At startup with automatic song updates enabled, or on a manual check, the worker fetches
[the catalogue](https://exploitizm.github.io/GoldenNote-songs/catalogue.json)
over HTTPS. It sends no game account data. The game can check for songs even
when online rooms are off. Turn off Community catalogue in Settings to stop these checks.
Charts live in `community/` under the game data folder,
separate from personal songs.

For large updates the worker fetches packs in catalogue order. For small changes
it requests individual charts. It verifies file sizes, SHA-256 hashes and scoring
fingerprints before replacing the local index. The scanner lists only files in
that index. Old and partially downloaded files can remain on disk for reuse.

## Later features

| Feature | Cheapest way | Cost | Needs first |
| --- | --- | --- | --- |
| **Leaderboards** weekly, monthly, all time | One table; periods by date, in UTC | 0 in the free plan | T-037: otherwise a loud TV wins |
| **Automatic updates** | GitHub Releases. The updater from ytps5 is still in the code, turned off (D-014) | 0 | Public repository, T-034, signed releases |
| News, song of the week | One small file | 0 | nothing |

**Leaderboards, honestly:**
- A board is per song fingerprint, difficulty, part and scoring version, else scores can't be
  compared. Old boards are closed when the scoring rules change.
- The game is open source, so a score can be faked. Friends' boards first. For public boards the
  best runs also send their notes (a few KB, no sound) so that they can be checked.
- Names: chosen from word lists ("Neon Fox 27") rather than typed freely. No rude names, no
  moderation, no personal data.

**Updates, honestly:** whoever controls the update feed controls every console. Releases are
signed with a key that never lies on a server, the console checks the signature, asks before
installing, and never updates by itself during play.

## Privacy and abuse

- A console is known by a random number made on first use, with a secret. No PSN name, no mail, no
  IP address in our tables. "Delete my online data" in Settings. The provider does see IP
  addresses, as with every website.
- Online is off until the player turns it on, with one screen that says what is sent.
- Limits on sizes, rates, rooms and codes as in T-038. Versions are checked when joining.
- Nothing of the jailbreak, the console's serial number or other titles is ever sent.

## Steps

| Task | What | After |
| --- | --- | --- |
| T-041 | Room server in `server/`, run and tested on the PC with imitated consoles; message format; measured cost per song | can start now |
| T-042 | Chart fingerprint, stable across file names, versions and AllKaraoke ids | can start now |
| T-043 | Online in the game: connection, clock, rooms, the others' scores; two PC windows play each other | T-040, T-039, T-041, T-042 |
| T-044 | Challenges and friends' boards | T-043, T-037 |
| T-045 | Public weekly, monthly and all-time boards with checked runs | T-044 |
| T-046 | Signed updates through GitHub Releases | T-034, public repository |
| T-047 | Own song sources | the user's decision |

The first real test needs two players with consoles, or the user's PS5 against the PC version.

## Sources

[Workers pricing](https://developers.cloudflare.com/workers/platform/pricing/),
[Durable Objects pricing](https://developers.cloudflare.com/durable-objects/platform/pricing/),
[D1 pricing](https://developers.cloudflare.com/d1/platform/pricing/),
[Supabase pricing](https://supabase.com/pricing),
[Supabase Realtime limits](https://supabase.com/docs/guides/realtime/limits)
