// GoldenNote - Tests against Cloudflare's local runtime with imitated consoles over WebSocket.
// Copyright (C) 2026 GoldenNote contributors
// SPDX-License-Identifier: GPL-3.0-or-later

import assert from "node:assert/strict";
import { randomBytes } from "node:crypto";
import { after, before, describe, test } from "node:test";
import { MAX_CONNECTIONS } from "../../src/limits.ts";
import { ImitatedConsole, pause, Refused } from "../../tools/console.ts";
import { type LocalServer, startServer } from "./server.ts";

let server: LocalServer;
before(async () => {
  server = await startServer();
});
after(() => server.stop());

const join = (code?: string, more: object = {}) =>
  ImitatedConsole.join(server.url, { ...(code ? { code } : {}), ...more });

async function fill(count: number): Promise<ImitatedConsole[]> {
  const host = await join();
  const consoles = [host];
  while (consoles.length < count) {
    consoles.push(await join(host.code));
  }
  await host.until(() => host.room?.consoles.length === count);
  return consoles;
}

const everybody = (consoles: ImitatedConsole[], condition: (c: ImitatedConsole) => boolean) =>
  Promise.all(consoles.map((c) => c.until(() => condition(c))));

async function start(consoles: ImitatedConsole[]): Promise<void> {
  consoles[0]?.propose();
  await everybody(consoles, (c) => c.room?.phase === "preparing");
  for (const console of consoles) {
    console.ready();
  }
  await everybody(consoles, (c) => c.room?.phase === "singing");
}

async function refusal(options: object, path = server.url): Promise<Refused> {
  try {
    await ImitatedConsole.connect(path, options);
  } catch (error) {
    assert.ok(error instanceof Refused, String(error));
    return error;
  }
  throw new Error("was let in");
}

// The tests take their time because the runtime's clock is the real one; they run side by side.
describe("a room in the real runtime", { concurrency: true }, () => {
  test("four consoles sing a whole song; one drops out and returns", async () => {
    const consoles = await fill(4);
    await Promise.all(consoles.map((c) => c.setClock()));
    const [a, b, c, d] = consoles;
    assert.ok(a && b && c && d);
    await start(consoles);
    const length = 12_000;
    const singing = [a, b, c].map((console) => console.sing(length));
    const lost = d.sing(length);
    await d.until(() => d.n === 6);
    await pause(100);
    d.socket.terminate();
    await a.until(() => a.room?.consoles[3]?.online === false);
    await lost;
    const back = await join(a.code, { back: { seat: d.seat, secret: d.secret } });
    assert.equal(back.seat, 4);
    assert.equal(back.n, 6);
    assert.equal(back.room?.phase, "singing");
    await back.setClock();
    const now = Date.now() + back.offset - (back.room?.round?.at ?? 0);
    singing.push(back.sing(length, Math.ceil(now / 500) * 500));
    await Promise.all(singing);
    const all = [a, b, c, back];
    await everybody(all, (console) => console.room?.phase === "choosing");
    for (const console of all) {
      assert.equal(console.error, undefined);
      assert.equal(console.room?.last?.reason, "sung");
      assert.deepEqual(
        console.room?.last?.singers.map((s) => [s.seat, s.score, s.done]),
        [1, 2, 3, 4].map((seat) => [seat, 9000 + seat, true]),
      );
    }
    // Nothing was lost on the way: 24 live messages of each of the two others.
    const fromOthers = a.inbox.filter((m) => m.t === "live" && (m.seat === 2 || m.seat === 3));
    assert.equal(fromOthers.length, 48);
  });

  test("a fifth console is refused", async () => {
    const consoles = await fill(4);
    const fifth = await join(consoles[0]?.code);
    assert.equal(fifth.error?.code, "full");
    await fifth.until(() => fifth.closeCode === 4007);
  });

  test("a room that sleeps forgets nothing, between songs and in one", async () => {
    const [a, b] = await fill(2);
    assert.ok(a && b);
    const asleep = async () => {
      const before = await server.counts(a.code);
      // Pings are answered by the runtime and must not keep the room awake.
      for (let i = 0; i < 13; ++i) {
        await pause(1_000);
        a.socket.send('{"t":"ping"}');
      }
      await a.until(() => a.inbox.at(-1)?.t === "pong");
      const after = await server.counts(a.code);
      assert.equal(after.messages, before.messages, "a ping woke the room");
      return before.built ?? 0;
    };

    let built = await asleep();
    a.propose();
    await everybody([a, b], (c) => c.room?.phase === "preparing");
    assert.equal((await server.counts(a.code)).built, built + 1, "the room didn't sleep");

    built = await asleep();
    a.ready(1, 1);
    a.ready(2, 0);
    await b.until(() => b.room?.round?.singers[0]?.part === 2);
    b.ready(1, 2);
    await everybody([a, b], (c) => c.room?.phase === "singing");
    assert.equal((await server.counts(a.code)).built, built + 1);

    await pause((a.room?.round?.at ?? 0) - Date.now());
    a.live(0, 111);
    b.live(0, 222);
    await a.until(() => a.count("live") === 1);
    const unsaved = (await server.counts(a.code)).rowsWritten;
    built = await asleep();
    b.n = 0;
    b.live(500, 333);
    a.done(112);
    await a.until(() => a.room?.consoles[0]?.state === "done");
    assert.equal((await server.counts(a.code)).built, built + 1);
    assert.equal(a.count("live"), 1, "a repeated number was taken after the sleep");
    assert.ok(unsaved);
    b.answer("give_up");
    await a.until(() => a.room?.phase === "choosing");
    assert.deepEqual(
      a.room?.last?.singers.map((s) => [s.score, s.part, s.difficulty]),
      [
        [112, 2, 0],
        [222, 1, 2],
      ],
      "a score known only to the socket was lost",
    );
  });

  test("a lost connection is noticed in a sleeping room", async () => {
    const [a, b] = await fill(2);
    assert.ok(a && b);
    const built = (await server.counts(a.code)).built ?? 0;
    await pause(12_000);
    b.socket.terminate();
    await a.until(() => a.room?.consoles[1]?.online === false);
    assert.equal((await server.counts(a.code)).built, built + 1);
  });

  test("joining at once after somebody left: always an answer", async () => {
    const host = await join();
    let last = await join(host.code);
    for (let i = 1; i <= 200; ++i) {
      // The end of the last one is heard of when the next one is there, as over a slow line.
      last.socket.pause();
      last.say({ t: "leave" });
      const next = await ImitatedConsole.connect(server.url, { code: host.code });
      last.socket.resume();
      await last.until(() => last.closeCode !== undefined);
      await next.hello().catch(() => assert.fail(`no answer, try ${i}`));
      assert.equal(next.error, undefined);
      assert.equal(next.seat, 2, `try ${i}`);
      last = next;
    }
    await host.until(() => host.room?.consoles.length === 2);
    assert.equal(host.room?.consoles[1]?.online, true);
  });

  for (const sleeps of [false, true]) {
    const name = `a seated console survives the late end of its older connection`;
    test(sleeps ? `${name}, after a sleep` : name, async () => {
      const [a, old] = await fill(2);
      assert.ok(a && old);
      old.socket.pause();
      old.socket.send("x".repeat(3_000));
      await a.until(() => a.room?.consoles[1]?.online === false);
      const again = await join(a.code, { back: { seat: old.seat, secret: old.secret } });
      assert.equal(again.seat, 2);
      await a.until(() => a.room?.consoles[1]?.online === true);
      const { built } = await server.counts(a.code);
      await pause(sleeps ? 12_000 : 100);
      old.socket.resume();
      await old.until(() => old.closeCode !== undefined);
      await pause(300);
      assert.equal((await server.counts(a.code)).built, (built ?? 0) + (sleeps ? 1 : 0));
      assert.equal(a.room?.consoles[1]?.online, true);
      await again.setClock();
      assert.equal(again.closeCode, undefined);
      await start([a, again]);
    });
  }

  test("the role of a lost host passes on by itself, also in a sleeping room", async () => {
    const [a, b] = await fill(2);
    assert.ok(a && b);
    a.socket.terminate();
    await b.until(() => b.room?.consoles[0]?.online === false);
    const lost = Date.now();
    // Nobody says anything: only the room's own alarm can do it.
    await b.until(() => b.room?.host === 2, 25_000);
    assert.ok(Date.now() - lost > 19_000, `after ${Date.now() - lost} ms`);
    const again = await join(a.code, { back: { seat: a.seat, secret: a.secret } });
    assert.equal(again.seat, 1);
    assert.equal(again.room?.host, 2);
    b.propose();
    await again.until(() => again.room?.phase === "preparing");
  });

  test("two rooms don't see each other", async () => {
    const [one, two] = await Promise.all([fill(2), fill(2)]);
    assert.ok(one[0] && one[1] && two[0] && two[1]);
    assert.notEqual(one[0].code, two[0].code);
    const before = two[0].inbox.length;
    await start(one);
    await pause((one[0].room?.round?.at ?? 0) - Date.now());
    one[0].live(0, 5);
    await one[1].until(() => one[1]?.count("live") === 1);
    const stranger = { seat: one[0].seat, secret: one[0].secret };
    const thief = await join(two[0].code, { back: stranger });
    assert.equal(thief.error?.code, "back");
    await pause(300);
    assert.equal(two[0].inbox.length, before);
    assert.equal(two[0].room?.phase, "choosing");
  });

  test("an empty room is gone, and its code with it", async () => {
    const a = await join();
    a.say({ t: "leave" });
    await a.until(() => a.closeCode === 4014);
    assert.equal((await refusal({ code: a.code })).code, "no_room");
    assert.match(server.log(), /room ended: 1 consoles, 0 songs/);
    assert.ok(!server.log().includes(a.code) && !server.log().includes(a.secret));
  });

  test("a connection that says nothing is hung up on", async () => {
    const a = await ImitatedConsole.connect(server.url);
    await a.until(() => a.closeCode === 4003, 12_000);
    assert.equal(a.error?.code, "hello");
  });

  test("more connections than a room can need are turned away", async () => {
    const a = await join();
    for (let i = 1; i < MAX_CONNECTIONS; ++i) {
      await ImitatedConsole.connect(server.url, { code: a.code });
    }
    const busy = await refusal({ code: a.code });
    assert.equal(busy.status, 409);
    assert.equal(busy.code, "busy");
  });

  test("garbage, binary and huge messages hurt only their sender", async () => {
    const [a, b, c] = await fill(3);
    assert.ok(a && b && c);
    for (let i = 0; i < 6; ++i) {
      b.socket.send(randomBytes(200), { binary: i % 2 === 0 });
    }
    await b.until(() => b.closeCode === 4000);
    c.socket.send("x".repeat(1_000_000));
    await c.until(() => c.closeCode === 4001);
    await a.until(() => a.room?.consoles.filter((x) => x.online).length === 1);
    assert.equal(a.closeCode, undefined);
  });

  test("other versions are told what fits", async () => {
    const a = await join(undefined, { hello: { game: "0.9.9" } });
    assert.equal(a.error?.code, "game");
    assert.equal(a.error?.min, "1.0.0");
    const b = await join(undefined, { hello: { protocol: 9 } });
    assert.equal(b.error?.code, "protocol");
  });

  test("what isn't a console is turned away at the door", async () => {
    const status = async (path: string, headers = {}) =>
      (await fetch(server.url + path, { headers })).status;
    assert.equal(await status("/"), 200);
    assert.equal(await status("/nothing"), 404);
    assert.equal(await status("/v1/create"), 426);
    assert.equal((await refusal({ headers: { Origin: "https://example.com" } })).status, 403);
    assert.equal((await refusal({ code: "XXXXX" })).code, "no_room");
    assert.equal((await refusal({ code: "nope" })).code, "no_room");
  });

  test("a used-up daily limit and a fault are told apart", async () => {
    const limit = await refusal({ headers: { "X-Test-Fault": "limit" } });
    assert.equal(limit.status, 503);
    assert.equal(limit.code, "limit");
    assert.ok(Number(limit.retryAfter) > 0 && Number(limit.retryAfter) <= 86_400);
    assert.equal((await refusal({ headers: { "X-Test-Fault": "other" } })).code, "broken");
  });
});

test("storage that is used up in the middle: told in words, and the places survive", async () => {
  const own = await startServer();
  try {
    const a = await ImitatedConsole.join(own.url);
    await fetch(`${own.url}/test/storage`, { method: "DELETE" });
    a.propose();
    await a.until(() => a.closeCode === 4012);
    assert.equal(a.error?.code, "limit");
    assert.ok((a.error?.until ?? 0) > Date.now());
    assert.equal((await refusal({}, own.url)).code, "limit");
    assert.equal((await refusal({ code: a.code }, own.url)).code, "limit");
    await fetch(`${own.url}/test/storage`, { method: "POST" });
    const { seat, secret, code } = a;
    const again = await ImitatedConsole.join(own.url, { code, back: { seat, secret } });
    assert.equal(again.seat, 1);
    assert.equal(again.room?.phase, "choosing");
  } finally {
    await own.stop();
  }
});

test("creating too many rooms and guessing codes is slowed down", async () => {
  const own = await startServer({ create: 2, join: 20 });
  try {
    const a = await ImitatedConsole.join(own.url);
    await ImitatedConsole.join(own.url);
    const third = await refusal({}, own.url);
    assert.equal(third.status, 429);
    assert.equal(third.retryAfter, "60");
    for (let i = 0; i < 5; ++i) {
      assert.equal((await refusal({ code: "ZZZZZ" }, own.url)).code, "no_room");
    }
    assert.equal((await refusal({ code: a.code }, own.url)).code, "wait");
  } finally {
    await own.stop();
  }
});
