# The room protocol, version 1

How a console talks to GoldenNote's room server. This file is enough to build a client from; where it
and the server disagree, that is a bug. A complete small client is
[tools/console.ts](tools/console.ts), and `bash server/run.sh guest <code>` is somebody to play
with.

**In one paragraph:** a console opens a WebSocket, says `hello`, and is told its seat. From then on
the server sends one message, `room`, whenever anything about the room changes, and it always
holds **everything**. A client never adds up changes; it draws the last `room` it got. The host
proposes a song, every console says `ready` with part and difficulty for those of its singers who sing, `room` names
a start time, consoles send `live` twice a second, then `done`, and `room` has the results.

- [Connecting](#connecting)
- [What the client sends](#what-the-client-sends)
- [What the server sends](#what-the-server-sends)
- [A song from start to end](#a-song-from-start-to-end)
- [The clock](#the-clock)
- [When something is missing](#when-something-is-missing)
- [Errors](#errors)
- [Limits](#limits)
- [Later versions](#later-versions)

## Ground rules

- WebSocket text messages, each one JSON object with its kind in `t`. JSON, because at two messages
  a second of some 200 bytes nothing would be gained by anything else (see the cost table in
  [README.md](README.md)).
- **All numbers are whole numbers.** No fractions, no exponents. Server times are milliseconds since
  1970 and need 64 bits.
- The server refuses unknown fields, missing fields and values out of range. The client must do
  the opposite: **ignore fields, kinds, states and error codes it doesn't know.**
- There is no free text. Names are numbers into the game's word lists, songs are fingerprints.

## Connecting

| Address | For |
| --- | --- |
| `wss://<server>/v1/create` | a new room; the caller becomes its host |
| `wss://<server>/v1/join` | an existing one; with the header `X-Room-Key: BCDFG` |
| `https://<server>/` | a test: `{"server":"PS5Karoke","protocol":[1,1]}` |

A code has five letters out of `BCDFGHJKMNPQRSTVWXZ`, always capitals. Offer only these for typing
in. It goes into the header, never into the address, because addresses end up in logs. Don't
send `Origin`; such requests are refused.

If all is well the answer is status 101. Otherwise the status alone says what to show; the same
is in the header `X-Room-Error` and in the body as `{"code":"no_room"}`:

| Status | Code | Meaning, and what the client does |
| --- | --- | --- |
| 404 | `no_room` | No room has this code. Ask for the code again |
| 429 | `wait` | Too many attempts from this address. Wait a minute (`Retry-After`, seconds) |
| 409 | `busy` | Too many connections to this room. Try again in ten seconds |
| 503 | `limit` | The free day is used up. "Online play is full for today", until `Retry-After` seconds from now (midnight UTC) |
| 503 | `broken` | A fault. Try again later |
| 403, 404 `not_found`, 426 | | The client did something wrong |
| anything else, or no `X-Room-Error` | | The provider answered instead of the server, for example with 429 and an HTML page when the whole day's requests are used up. Show "Online play isn't available right now", don't retry by yourself within a minute |

### Hello and welcome

The first message, within 10 seconds:

```json
{
  "t": "hello",
  "protocol": 1,
  "game": "1.2.0",
  "scoring": 3,
  "singers": [{ "place": 1, "name": [12, 7, 42] }, { "place": 2, "name": [3, 88, 5] }]
}
```

| Field | Values |
| --- | --- |
| `protocol` | 1 |
| `game` | the game's version: three numbers of up to three digits; leading zeros don't matter |
| `scoring` | 1 to 9999. Raise it whenever the same singing could give another score. All consoles of a room must have the same |
| `singers` | 1 to 4, each with a different `place` (1 to 4, the singer's place on this console) |
| `name` | word of list one (0 to 1023), word of list two (0 to 1023), number (0 to 99) |
| `back` | only when returning: `{"seat":2,"secret":"..."}` |

The answer:

```json
{
  "t": "welcome",
  "protocol": 1,
  "code": "BCDFG",
  "seat": 2,
  "secret": "0f3a5c7e9b1d2f4a6c8e0b1d3f5a7c9e",
  "n": 0
}
```

- `seat`: 1 to 4, the console's number in this room. A singer is known to all by `seat` and `place`.
- `secret`: 32 hex digits. Keep it, with code and seat, for returning. Never show, log or send it
  anywhere else.
- `n`: the number of the last `live` message the server knows of; go on with `n` + 1.

A `room` message follows at once. Otherwise an [error](#errors) comes and the connection closes.

## What the client sends

`round` is always the number from the last `room`. A message with another round, or one that
doesn't fit the moment, is dropped silently: it was overtaken by something, and `room` tells what.

| `t` | Who, when | Example |
| --- | --- | --- |
| `hello` | all, first | above |
| `clock` | all | `{"t":"clock","c":81235}`: `c` is any number from 0 to 2^53-1 and comes back |
| `ping` | all, every 20 s | `{"t":"ping"}`, **exactly these 12 characters**: then the provider answers without waking the room |
| `song` | host, unless a song is running | see below |
| `have` | asked consoles | `{"t":"have","round":3,"have":true}` |
| `ready` | asked consoles, when the video can start; again to change a choice | see below |
| `start` | host | `{"t":"start","round":3}`: start without the slow ones |
| `cancel` | host | `{"t":"cancel","round":3}`: drop the proposal, or end the running song for all |
| `live` | singing consoles, twice a second | see below |
| `done` | singing consoles, once, at the end | `{"t":"done","round":3,"singers":[{"place":1,"score":8731}]}` |
| `give_up` | singing consoles | `{"t":"give_up","round":3}`: the video is broken or the players had enough. The last `live` scores count |
| `leave` | all | `{"t":"leave"}`: gone for good, the seat is free. The server closes with 4014 |

### `song`

```json
{ "t": "song", "song": "0123456789abcdef0123456789abcdef" }
```

- `song`: the chart's fingerprint (T-042), 32 lower-case hex digits. The host proposes nothing else; part and
  difficulty are everybody's own business.
- Every console that has a seat at that moment is asked, also one that is away just then. Whoever joins or leaves
  doesn't make the proposal invalid.
- A second `song` while one is prepared replaces it, under a new round number. Everybody is asked anew and chooses anew.

### `ready`

```json
{
  "t": "ready",
  "round": 3,
  "singers": [
    { "place": 1, "part": 2, "difficulty": 0 },
    { "place": 2, "part": 1, "difficulty": 2 }
  ]
}
```

- `singers`: who of this console sings this song: **at least one** of its singers, each once, in any order, and nobody
  else's. `part`: 1 to 9, the chart's
  voice (P1, P2); `difficulty`: 0 easy, 1 normal, 2 hard. The server doesn't know the chart, so it can't tell
  whether it has that part.
- **Whoever isn't named sits this one song out**: they aren't in `round.singers`, nor in the results, and `live` and `done`
  must not name them. Seat and name stay in the room, and for the next song everybody is asked anew. If nobody of a
  console wants to sing, it sends `give_up` instead of `ready` and watches.
- To change a choice, also who sings, send the whole `ready` again, as long as `phase` is `preparing`. The last one counts. Saying the
  same again does nothing.
- **The song starts as soon as the last console is ready**, so send `ready` when the players have confirmed their
  choice and not already when the video is loaded. A change that comes too late is dropped: what `room` says with
  `phase` `singing` is what counts, also for one's own singers.
- `have` (true or false) or `give_up` after `ready` takes it back, and the choices with it.

### `live`

```json
{
  "t": "live",
  "round": 3,
  "n": 57,
  "pos": 28450,
  "state": "playing",
  "singers": [
    {
      "place": 1,
      "score": 2210,
      "phrases": [[8, 93]],
      "pitch": [43, 45, null, 45, 62, 70, 70, 71, 70, 70]
    }
  ]
}
```

| Field | Values |
| --- | --- |
| `n` | 1 to 1,000,000, higher each time, from 1 again in each round |
| `pos` | the chart's time in ms up to which everything below holds; -60,000 to 1,200,000 |
| `state` | `playing`, `paused` or `stalled` (the video is loading) |
| `singers` | those of this console who sing, each `place` at most once, at least one. If one of them doesn't, the message is dropped |
| `score` | 0 to 10,000, never lower than before |
| `phrases` | may be left out. Phrases finished since the last message: number in the singer's part (0 to 9999) and accuracy in percent (0 to 100). At most 4 |
| `pitch` | may be left out. For drawing only: the sung pitch every 50 ms, the last one at `pos`, in tenths of a semitone in the chart's own pitch (-2000 to 2000), `null` where nobody sings. At most 16; ten for half a second |

While paused or stalled, send one `live` when it begins, then one every 5 seconds; that is enough.

## What the server sends

### `room`

The whole truth, after joining and after every change:

```json
{
  "t": "room",
  "phase": "singing",
  "host": 1,
  "consoles": [
    {
      "seat": 1,
      "online": true,
      "game": "1.2.0",
      "state": "singing",
      "singers": [{ "place": 1, "name": [12, 7, 42] }]
    },
    {
      "seat": 2,
      "online": false,
      "game": "1.2.0",
      "state": "singing",
      "singers": [{ "place": 1, "name": [3, 88, 5] }]
    }
  ],
  "round": {
    "round": 3,
    "song": "0123456789abcdef0123456789abcdef",
    "at": 1797127345678,
    "singers": [
      { "seat": 1, "place": 1, "part": 1, "difficulty": 1 },
      { "seat": 2, "place": 1, "part": 2, "difficulty": 0 }
    ]
  }
}
```

| Field | Values |
| --- | --- |
| `phase` | `choosing`, `preparing` or `singing` |
| `host` | the host's seat |
| `consoles` | by seat. `online` false: lost its connection and may come back |
| `state` | `idle`: not part of the round; `asked`: hasn't answered; `have`; `missing`: doesn't have the song; `ready`; `singing`; `done`; `gave_up`; `out`: was too slow or doesn't have the song, watches |
| `round` | only while preparing and singing |
| `round.singers` | by seat and place. While preparing: part and difficulty of those who will sing, of every console that is `ready`, as they choose; empty at first. While singing: all who sing. A singer in `consoles` who isn't here, though their console is `ready` or `singing`, sits this song out |
| `round.at` | only while singing: the server time at which the song begins |
| `round.early`, `round.until` | only while preparing: from when the host may `start` without the slow ones; when the proposal lapses |
| `last` | only while choosing, after a song: the results |

```json
"last":{"round":3,"song":"0123456789abcdef0123456789abcdef","reason":"sung","singers":[
  {"seat":1,"place":1,"part":1,"difficulty":1,"name":[12,7,42],"score":8731,"done":true},
  {"seat":2,"place":1,"part":2,"difficulty":0,"name":[3,88,5],"score":4020,"done":false}]}
```

`singers`: those who sang. `reason`: `sung`; `time`: a time limit ended it; `stopped`: the host did; `not_started`: the proposal was
dropped (`singers` is empty). `done` false: the score is the last one heard, not a final one. Take
names and scores from here, not from `consoles`: somebody may have left since.

### `live`

What another console sent, with its `seat` and without `round` and `n`. `phrases` and `pitch` are always
there, perhaps empty:

```json
{
  "t": "live",
  "seat": 2,
  "pos": 28300,
  "state": "playing",
  "singers": [{ "place": 1, "score": 1980, "phrases": [], "pitch": [12, 12, 13] }]
}
```

`pos` is usually a little behind one's own. Compare scores at the same point: keep the others' scores
with their positions and look up one's own at that position.

### `clock`, `pong`, `error`

```json
{"t":"clock","c":81235,"s":1797127345678}
{"t":"pong"}
{"t":"error","code":"early","final":false,"wait":15000}
```

## A song from start to end

```text
host                       server                        guest
 | song ------------------> |                              |
 | <--- room (preparing) -- | -- room (preparing) -------> |
 |                          | <------------- have true --- |
 |   open the video, pause it at its start, set the clock  |
 | ready (own choices) ---> |                              |
 | <--- room (choices) ---- | ---- room (choices) -------> |
 |                          | <---- ready (own choices) -- |
 | <-- room (singing, at) - | -- room (singing, at) -----> |
 |   at `at` by the server's clock: let the video run      |
 | live, live, ... -------> | -- live (seat 1) ----------> |
 | <--------- live (seat 2) | <------- live, live, ... --- |
 | done ------------------> | <----------------- done ---- |
 | <- room (choosing, last) | -- room (choosing, last) --> |
```

1. On `preparing` with one's own state `asked`: look the fingerprint up. If it's missing, answer `have`
   false and say so on the screen. If it's there, answer `have` true (the host is counted as having
   it), open the video, stop at the beginning, [set the clock](#the-clock), let the players
   choose who sings, part and difficulty, then send `ready` with them. Show the others' choices from `round.singers`. If the
   video can't be played, send `have` false, even after `ready`.
2. As soon as **all asked consoles are online and ready**, the server starts by itself. The host may send
   `start` once it is ready itself and
   nobody online is still `asked` or `have`, or 20 seconds (`early`) have passed. Whoever isn't
   ready then is `out` and sees the others' scores. A console that lacks the song therefore stops the
   automatic start: ask the host whether to go on without it or choose another song.
3. `at` is **4 seconds ahead**. It is the moment at which the video starts where the game starts this
   chart (its `#START`, if it has one). A console that learns of it too late (returning, slow) jumps
   to the place where the others are: `now - at` after that start.
4. `live` from `at` on. Send `done` when the song's last note is over, with the final scores of those who sing.
5. The round ends when every console is `done`, has given up, has left, or has been away for 30 seconds;
   at the latest 60 seconds after the first `done`, and 21 minutes after `at`.
6. In between, `room` messages keep coming (somebody drops out, is done). Only act on changes of
   `phase` and `round.round`.

Whoever joins while a song is prepared or sung is `idle`, holds nobody up, gets the others' `live`, and takes part in the
next one. The host can propose the same song again to include them.

## The clock

Once after `welcome`, again while preparing each song, and after returning:

1. Seven times, **one after the other**: note the own steady clock, send `clock`, note it again when the
   answer comes.
2. Take the answer with the shortest round trip. `offset = s - (asked + answered) / 2`.
3. The song begins at the own time `at - offset`.

Use a steady clock (`CLOCK_MONOTONIC`), not the time of day. Nothing needs correcting during a song: two
quartz clocks drift by about 10 ms in four minutes. Use other `c` values each time to match answers.

How far the result is off, from 5,000 imitated runs each (`tests/rules/clock.test.ts`), half of them
better than the first number and 95 % better than the second:

| Round trip | Jitter, mean each way | Seven questions | One question | Seven, 65:35 uneven route |
| --- | --- | --- | --- | --- |
| 20 ms | 3 ms | 0.5 / 1.5 ms | 1.0 / 4.5 ms | 3.0 / 4.0 ms |
| 100 ms | 15 ms | 1.5 / 6.0 ms | 5.0 / 23.0 ms | 15.0 / 19.5 ms |
| 250 ms | 40 ms | 4.5 / 16.0 ms | 13.5 / 58.5 ms | 37.5 / 50.5 ms |

A route that takes longer one way than the other can't be noticed by asking; the error is half the
difference. It only moves the moment at which the consoles start. Scores don't depend on it: they are
made at home, and `pos` says where they belong.

## When something is missing

| What happens | What the client does |
| --- | --- |
| No answer to `hello` for 10 s | Close, show "The server doesn't answer" |
| Nothing at all, also no `pong`, for 45 s | Take the connection for dead and return (below) |
| The connection breaks | Return: connect to `/v1/join` with the code and `hello` with `back`, after 1, 2, 4, 8 s, then every 10 s. During a song keep singing and scoring meanwhile |
| No `live` from another console for 3 s | Show its last score greyed. `online` false comes when the server knows more |
| The host is away | Show it. After 20 s `host` names somebody else, perhaps this console: then offer choosing, starting and cancelling |
| The last `clock` answers are missing | Use what came, at least one; none within 3 s: ask again |
| `room` with `phase` `choosing` while still singing | The round is over for all: stop and show `last` |
| The game itself was restarted | If code, seat and secret were saved it can return just the same. Position and score may start anew; `n` goes on from `welcome` |

**Returning.** The seat is kept for 90 seconds between songs, and during a song until the song is over.
The answer is a `welcome` with the same seat, then `room`. If the old connection is still open somewhere it
is closed with `replaced`: whoever gets that must **not** return by itself, or two consoles
throw each other out for ever. Between songs the singers in the new `hello` replace the old ones, which is also
the way to change singers; while a song is prepared or sung they are ignored. Error `back` means the place
is gone; join without `back`.

**The host.** Look at `host` in every `room`: the role can move at any time, to the lowest seat that is online.

- When the host leaves, at once.
- When it has been away for 20 seconds while a song is chosen or prepared. A proposal stands, and the new host may
  `start` or `cancel` it. The old host's seat is still kept for 90 seconds, but returning doesn't bring the role back.
  If nobody else is online, the role stays until somebody is.
- During a song it keeps the role, however long it is away. If it has been away for 20 seconds or more when the song ends, the
  role moves then.

The 20 seconds count from when the server knows that the connection is gone. One that died without a word (power
cut) it only knows of when the network reports it; pings are watched only as described below.

**The end of a room:** when everybody has left or been away for 90 seconds, or after 30 minutes without any message
other than `ping`.

A connection that has sent nothing, not even a ping, for 60 seconds is closed as `silent` when a song is proposed, and
while one is prepared or running with the next message of anybody's.

## Errors

`final` true: the server closes right after it, with the close code below and the code's name as reason. **Close
your own side then**; don't wait for the connection to end by itself. `final` false: the message was not carried
out, all else goes on.

| Close | Final code | Meaning, and what the client does |
| --- | --- | --- |
| 4000 | `malformed` | More than 5 messages that made no sense. A bug in the client |
| 4001 | `too_big` | A message over 2048 characters. A bug |
| 4002 | `too_fast` | 200 messages over the rate limit. A bug |
| 4003 | `hello` | The first message was no valid `hello`, or took over 10 s. A bug |
| 4004 | `protocol` | `min` and `max` are the protocols the server speaks. "Please update the game" if one's own is lower, else "The server isn't ready for this version yet" |
| 4005 | `game` | Older than `min`, a version such as `"1.2.0"`. "Please update the game" |
| 4006 | `scoring` | The room scores by version `min` (= `max`). "The others play another version", and which one is older |
| 4007 | `full` | Four consoles or eight singers are in the room, or seats are still kept for somebody |
| 4008 | `back` | Wrong secret, or the place is gone. Join without `back` |
| 4009 | `replaced` | The same console connected again elsewhere. Don't return |
| 4010 | `silent` | Nothing heard for 60 s. Return |
| 4011 | `idle` | Half an hour without use. The room is gone |
| 4012 | `limit` | The free day is used up; `until` is the server time of its end. The seats remain, but only for 90 seconds |
| 4013 | `broken` | A fault in the server. Return |
| 4014 | | After `leave`, without an `error` message |
| other | | Network or provider: return |

| Code, not final | After | Meaning |
| --- | --- | --- |
| `format` | any | Not understood. A bug |
| `not_host` | `song`, `start`, `cancel` | Only the host may; perhaps the role has just moved |
| `phase` | `song` | A song is running. `cancel` it first |
| `singers` | `ready` | The list names somebody who isn't one of this console's singers in `room`. A bug; what was chosen before stays |
| `not_ready` | `start` | The host isn't ready itself |
| `early` | `start` | Others are still loading; allowed in `wait` ms |

## Limits

| What | Limit |
| --- | --- |
| Consoles, singers per console, singers in all | 4, 4, 8 |
| Message to the server | 2048 characters; the largest sensible one has about 700 |
| Message from the server | below 4096 bytes |
| Rate per connection | 5 a second, 30 at once. More are dropped without an answer |
| Connections per room | 12 |
| New rooms, per address | 5 a minute |
| Joining, per address | 20 a minute; a wrong code counts as four |
| `live`: `pos` | may fall back by 2 s and run ahead of real time by 5 s; otherwise the message is dropped |
| `live`: start | from 1 s before `at` |

A dropped message isn't reported, as nobody could do anything about it. The next one makes up for it, since
`score` and `pos` are totals; only the `phrases` and `pitch` in it are lost to the others' screens.

All limits with their names are in [src/limits.ts](src/limits.ts).

## Later versions

- The client names one protocol in `hello`. The server speaks all from `min` to `max` at the same time, for at
  least three months after a new one appears, as consoles update late.
- **Without a new version** the server may add: fields to its messages, kinds of messages, states, reasons, error
  codes. That is why clients ignore what they don't know (an unknown `state` counts as `idle`, an unknown
  final error as `broken`).
- **A new version is needed** when clients may send something new, when a field changes its meaning, range or
  unit, or when one goes away. Consoles of different versions may share a room only if the
  server can translate between them; else the newcomer gets `protocol`.
- The word lists for names may only grow at the end. A client shows "Singer 2" for a number it doesn't know.
- `hello` keeps `t` and `protocol` for ever, so that every server can refuse every client in words.
- The addresses start with `/v1/`; that changes only if connecting itself does.
