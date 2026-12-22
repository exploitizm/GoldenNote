# The room server

Brings GoldenNote consoles together: a room with a five-letter code, a common start signal, and everybody's
scores and notes while they sing. It never gets sound, video, lyrics, song titles or anybody's name. The plan
behind it is [docs/ONLINE.md](../docs/ONLINE.md); how the game talks to it is [PROTOCOL.md](PROTOCOL.md).

It is made for Cloudflare Workers with one Durable Object per room, and runs the same way on a PC. **The server
is online at `wss://ps5karoke-rooms.ps5karoke.workers.dev`.** PS5, PS4, Linux and Windows builds use this address by
default (from [src/online/server_address.hpp](../src/online/server_address.hpp)); the PS4 talks to it through its own
WebSocket client, as OpenOrbis's libcurl has none.

To build with another server address or none on any of PS5, Linux (`make pc`) or Windows (`make windows`):

```bash
make GOLDENNOTE_ONLINE_SERVER=wss://your-server.example   # custom address
make GOLDENNOTE_ONLINE_SERVER=                            # empty ("Not available yet")
```

## Use

Everything goes through one script. The first time, it fetches Node.js (fixed version, checksum checked) and
the packages into `server/`; nothing is installed on the PC, no `sudo`, and no account is needed.

| You want to | Command |
| --- | --- |
| run the server on this PC | `bash server/run.sh start` |
| have somebody to play with | `bash server/run.sh guest` makes a room and prints its code, `bash server/run.sh guest BCDFG` joins one |
| check everything | `bash server/run.sh check` (about a minute) |
| only run the tests | `bash server/run.sh test` |
| put the code into shape | `bash server/run.sh format` |
| measure what a song costs | `bash server/run.sh measure` (sings four minutes in real time) |
| see all licences | `bash server/run.sh licences` |

The server listens on `http://127.0.0.1:8787` for this PC only; Ctrl+C ends it. `LAN=1 bash server/run.sh start` opens
it to the home network for a first try with a console. Under WSL the PC's firewall and network settings decide
whether the console reaches it. Connections on the PC are not encrypted (`ws://`).

A guest has every song, is always ready (part 1, normal), sings 60 seconds, and as the host it proposes a song every
time somebody is there and starts without whoever is away or lacks the song. If its host is away for 20 seconds it becomes the host itself. `SERVER=<address>` sends it to another server.

## Deploying updates

Only the owner of the Cloudflare account does this, on their own PC; nobody else needs a password or token.

1. Make a free account at cloudflare.com. No credit card: without one, nothing can ever cost money.
2. `bash server/run.sh check`, then `bash server/run.sh login`. The browser opens and asks for permission. The permission is kept in
   `server/.tools/config`, which git ignores.
3. `bash server/run.sh deploy`. The first time it asks for a name for the free `workers.dev` address. It prints the address.
4. Try it: `SERVER=https://<address> bash server/run.sh guest`, and in a second window the same with the code.

A later version goes online with the same `deploy`. Connections break at that moment; consoles come back to their
places by themselves. To shut out old games, raise `MIN_GAME` in [wrangler.jsonc](wrangler.jsonc) and deploy.

**Checked on Cloudflare's pages on 2026-12-14** (not with an account):
- The free plan still has what `docs/ONLINE.md` says: 100,000 requests and 13,000 GB-s for rooms a day, 100,000 requests for the worker, 100,000 rows written, SQLite rooms.
  Everything resets at midnight UTC.
- The counters per address (`ratelimits`): their page names no plan and no price. They count per Cloudflare location, approximately. If `deploy` refuses them, that is the reason.
- When the worker's requests are used up, Cloudflare answers with a page "Error 1027"; the game shows "Online play isn't available right now". When the rooms' part is used up, "operations may fail with
  an error"; the server looks for certain words in it (`errorKind` in [src/provider.ts](src/provider.ts)). Whether running rooms are cut off isn't written there.

## What a song costs

Measured 2026-12-13 with `measure`: the real server in Cloudflare's local runtime, imitated consoles, a song of four
minutes in real time, rooms and consoles counted by the runtime. Costs follow the rules as written down in
`docs/ONLINE.md`: 20 incoming messages are one request, a room counts 0.128 GB for the time it is awake. Joins and
timers count as one request each.

| One song, 4 minutes | Messages in | Room requests | Room awake | GB-s | Rows written | Songs a day, free |
| --- | --- | --- | --- | --- | --- | --- |
| Estimate in `docs/ONLINE.md`, 4 consoles | 2,000 | 100 | | 30 | | about 400 |
| **2 consoles, 2 messages a second** | 982 | 49 | 257 s | 32.9 | 12 | **395** |
| **4 consoles, 2 messages a second** | 1,964 | 98 | 257 s | 32.9 | 20 | **395** |
| 2 consoles, 1 message a second | 502 | 25 | 257 s | 32.9 | 12 | 395 |
| 4 consoles, 1 message a second | 1,004 | 50 | 257 s | 32.9 | 20 | 395 |

- **Time awake is what runs out**, not messages: 13,000 GB-s a day are 395 songs, while 100,000 requests would do for about
  1,000 and 100,000 rows for 5,000. So two messages a second stay: sending half as many saves nothing. Only if
  Cloudflare's bill shows less awake time than this would one a second be worth a thought.
- The 257 s are the song, 4 s until the start, 3 s for opening the video, and the 10 s before a room falls asleep,
  counted in full, which is the dear reading of the rules.
- In these numbers every console but the last changes its part or difficulty once. Each change is one message and one row;
  it makes no difference to the songs a day.
- Joining costs 2 (4) requests to the worker, 3 (6) to the room and 10 (18) rows, with clocks set, for 2 (4) consoles.
  One row per console after the first is the number of its connection (measured 2026-12-14; the song itself costs the same).
- Between songs a room sleeps. Every action there (join, proposal, a lost host's role passing on) wakes it for up to 10 s, 1.3 GB-s. With three of
  them per song it's about 350 songs a day.
- A console sends about 170 bytes a message (40 KB a song) and gets 240 KB a song in a room of four.

## Safety

What the server does:
- Every message goes through strict readers ([src/messages.ts](src/messages.ts)): size, kind, fields, ranges. What others get
  is written anew from the values, so no text of a client's ever reaches another.
- Position, score and message numbers must follow what came before; rate, connections, consoles and singers are limited
  ([src/limits.ts](src/limits.ts)).
- Five new rooms and twenty joins a minute per address (a /64 for IPv6). A wrong code counts four times, so
  guessing gets five tries a minute. There are 2.5 million codes: with 50 rooms open, one address needs about a week
  on average to hit one, and then the room shows a stranger on the screen.
- The address is only the key of Cloudflare's counters. Rooms don't get it, nothing stores it. Our log has one line at
  the end of a room with counts. Cloudflare's own request log is turned off in `wrangler.jsonc`. Codes travel in a header
  instead of the address. Room data is deleted when the room ends.

What it can't do:
- The counters are kept per Cloudflare location and are not exact. Somebody with many addresses gets more tries.
- **A flood of requests can use up the free day** for everybody: refused requests count too, as our program
  must run to refuse them. It costs no money, but online play rests until midnight UTC. Holding it off before the program runs takes
  Cloudflare's firewall rules, which as far as we know need an own domain.
- How many rooms one address keeps open at the same time isn't limited, only how fast it makes them. An unused room ends after
  30 minutes and sleeps until then.
- Scores come from the consoles. Somebody can send false ones; in a room among friends that is accepted.

## How it works

```text
src/room.ts       the rules: what happened in, messages and timers out. No provider, no network, no clock
src/messages.ts   kinds of messages and their readers
src/limits.ts     all limits
src/code.ts       codes and secrets
src/object.ts     shell for one room on Cloudflare: sockets, storage, alarm, sleeping
src/index.ts      front door: /v1/create, /v1/join, counters, refusals
src/provider.ts   bindings; telling "used up" from "broken"
tools/            fetching Node.js, the imitated console, guest, measuring, licences
tests/rules/      without network; most tests run a second time with the room rebuilt after every event
tests/runtime/    against workerd, Cloudflare's runtime, over real WebSockets
types/            three type-check projects; the one for the rules doesn't know Cloudflare at all
```

**Moving elsewhere** means writing another `object.ts` and `index.ts` (about 350 lines); rules, messages and their tests stay.

**Numbers of connections.** The end of a connection may become known long after it was closed, when its console is back
on a new one. So the room counts its connections, never uses a number twice and saves the count with the room. And a socket the room
has closed or lost loses its number, so that whatever still comes from it belongs to nobody.

**Sleeping.** A room that has heard nothing for ten seconds is thrown away while its sockets stay open, and is rebuilt
with the next message. So the room is saved as one row whenever something changes that others are told. What changes
with every message (position, score, number, rate) travels with the socket, which costs no rows. Pings are answered by
Cloudflare without waking the room.

## Licences

The server is GPL-3.0-or-later like the game. What goes online is only our own code; no package is bundled. For
building and testing, with exact versions in `package.json` and all 171 packages in `package-lock.json`:

| Package | For | Licence |
| --- | --- | --- |
| wrangler | running on the PC, going online | MIT or Apache-2.0 |
| miniflare, workerd (with it) | tests in the real runtime | MIT, Apache-2.0 |
| @cloudflare/workers-types | types | MIT or Apache-2.0 |
| typescript | type check | Apache-2.0 |
| @biomejs/biome | format and lint | MIT or Apache-2.0 |
| esbuild | bundling for tests | MIT |
| ws, @types/ws, @types/node | imitated consoles | MIT |

The others, which these bring along, are under MIT, Apache-2.0, ISC, 0BSD, BSD-2-Clause, BSD-3-Clause, CC0-1.0, and
LGPL-3.0-or-later (libvips, an image library miniflare brings along and we don't use). All may be combined with GPL-3.0-or-later.
`check` fails when a package with another licence comes in; `bash server/run.sh licences` lists all.
Node.js itself is MIT and is only fetched, not passed on.
