// GoldenNote - Measures what a song costs on Cloudflare: real runtime, imitated consoles, real time.
// Copyright (C) 2026 GoldenNote contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// Usage: measure.ts [song length in seconds, 240]. Counts come from the runtime; what they cost
// follows the published rules, see PRICES.

import { type LocalServer, startServer } from "../tests/runtime/server.ts";
import { ImitatedConsole, pause } from "./console.ts";

const PRICES = {
  /** Incoming WebSocket messages that count as one request to a room. */
  messagesPerRequest: 20,
  /** A room is billed as 128 MB for the time it is awake. */
  gigabytes: 0.128,
  /** An idle room stays awake this long before it sleeps; taken as billed (the dear reading). */
  untilSleepS: 10,
  freePerDay: { workerRequests: 100_000, roomRequests: 100_000, gbS: 13_000, rows: 100_000 },
};

interface Cost {
  messages: number;
  kilobytesIn: number;
  kilobytesOutPerConsole: number;
  workerRequests: number;
  roomRequests: number;
  awakeS: number;
  gbS: number;
  rows: number;
}

type Counts = Record<string, number>;

function cost(before: Counts, after: Counts, outPerConsole: number): Cost {
  const grown = (key: string) => (after[key] ?? 0) - (before[key] ?? 0);
  const messages = grown("messages");
  const awakeS = grown("awakeMs") / 1000;
  return {
    messages,
    kilobytesIn: grown("bytesIn") / 1000,
    kilobytesOutPerConsole: outPerConsole / 1000,
    workerRequests: grown("connections"),
    roomRequests: grown("connections") + grown("alarms") + messages / PRICES.messagesPerRequest,
    awakeS,
    gbS: awakeS * PRICES.gigabytes,
    rows: grown("rowsWritten") + grown("alarmsSet"),
  };
}

const size = (consoles: ImitatedConsole[]) =>
  consoles.reduce((sum, c) => sum + JSON.stringify(c.inbox).length, 0) / consoles.length;

/** One room: create, join, set clocks, sing one song, read the results, sleep. */
async function measure(
  server: LocalServer,
  count: number,
  everyMs: number,
  lengthMs: number,
): Promise<{ joining: Cost; song: Cost }> {
  const host = await ImitatedConsole.join(server.url);
  const consoles = [host];
  while (consoles.length < count) {
    consoles.push(await ImitatedConsole.join(server.url, { code: host.code }));
  }
  await Promise.all(consoles.map((c) => c.setClock()));
  const joined = await server.counts(host.code);
  const joinedSize = size(consoles);

  host.propose();
  await Promise.all(consoles.map((c) => c.until(() => c.room?.phase === "preparing")));
  await Promise.all(consoles.map((c) => c.setClock()));
  for (const console of consoles) {
    console.say({ t: "have", round: 1, have: true });
  }
  // Opening the video takes a moment.
  await pause(3_000);
  // Everybody changes their mind once; the last one can't, as the song starts when all are ready.
  const last = consoles.at(-1);
  for (const console of consoles.slice(0, -1)) {
    console.ready();
    console.ready(1, 2);
  }
  // Connections overtake each other: the changes must be in before the last one starts the song.
  await last?.until(() => {
    const changed = last.room?.round?.singers.filter((singer) => singer.difficulty === 2);
    return changed?.length === count - 1;
  });
  last?.ready();
  await Promise.all(consoles.map((c) => c.until(() => c.room?.phase === "singing")));
  await Promise.all(consoles.map((c) => c.sing(lengthMs, 0, everyMs)));
  await Promise.all(consoles.map((c) => c.until(() => c.room?.phase === "choosing")));
  const sung = await server.counts(host.code);
  // The ten seconds before it sleeps belong to the song.
  const asleep = { ...sung, awakeMs: (sung.awakeMs ?? 0) + PRICES.untilSleepS * 1000 };
  const result = {
    joining: cost({}, joined, joinedSize),
    song: cost(joined, asleep, size(consoles) - joinedSize),
  };
  for (const console of consoles) {
    console.socket.terminate();
  }
  return result;
}

const seconds = Number(process.argv[2] ?? 240);
const cases = [2, 4].flatMap((count) => [500, 1000].map((everyMs) => ({ count, everyMs })));
console.log(`Singing ${seconds} s in ${cases.length} rooms at once, in real time ...`);
const server = await startServer();
const results = await Promise.all(
  cases.map(async (c) => ({
    ...c,
    ...(await measure(server, c.count, c.everyMs, seconds * 1000)),
  })),
);
await server.stop();

const row = (cells: (string | number)[]) =>
  console.log(
    `| ${cells.map((c) => (typeof c === "number" ? String(Math.round(c * 10) / 10) : c)).join(" | ")} |`,
  );
const free = PRICES.freePerDay;
row([
  "Part",
  "Consoles",
  "Every",
  "Messages in",
  "KB in",
  "KB out to each",
  "Worker requests",
  "Room requests",
  "Awake s",
  "GB-s",
  "Rows written",
  "Songs a day",
]);
row(Array<string>(12).fill("---"));
for (const { count, everyMs, joining, song } of results) {
  for (const [part, c] of [
    ["joining", joining],
    ["song", song],
  ] as const) {
    const songs = Math.min(
      free.roomRequests / c.roomRequests,
      free.gbS / c.gbS,
      free.rows / c.rows,
    );
    row([
      part,
      count,
      `${everyMs} ms`,
      c.messages,
      c.kilobytesIn,
      c.kilobytesOutPerConsole,
      c.workerRequests,
      c.roomRequests,
      c.awakeS,
      c.gbS,
      c.rows,
      part === "song" ? String(Math.floor(songs)) : "",
    ]);
  }
}
process.exit(0);
