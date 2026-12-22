// GoldenNote - Tests of the strict message readers, the codes and the address keys.
// Copyright (C) 2026 GoldenNote contributors
// SPDX-License-Identifier: GPL-3.0-or-later

import assert from "node:assert/strict";
import { randomBytes } from "node:crypto";
import { test } from "node:test";
import { CODE_LETTERS, isCode, makeCode, makeSecret, sameSecret } from "../../src/code.ts";
import { readMessage } from "../../src/messages.ts";

const song = "0123456789abcdef0123456789abcdef";
const singer = { place: 1, name: [0, 1023, 99] };
const good: Record<string, object> = {
  hello: {
    t: "hello",
    protocol: 1,
    game: "01.002.000",
    scoring: 1,
    singers: [singer],
    back: { seat: 4, secret: song },
  },
  ping: { t: "ping" },
  clock: { t: "clock", c: 0 },
  song: { t: "song", song },
  have: { t: "have", round: 1, have: false },
  ready: { t: "ready", round: 1, singers: [{ place: 4, part: 9, difficulty: 2 }] },
  start: { t: "start", round: 1 },
  cancel: { t: "cancel", round: 1 },
  live: {
    t: "live",
    round: 1,
    n: 1,
    pos: -60_000,
    state: "paused",
    singers: [{ place: 4, score: 10_000, phrases: [[0, 100]], pitch: [null, -2000, 2000] }],
  },
  done: { t: "done", round: 1, singers: [{ place: 1, score: 0 }] },
  give_up: { t: "give_up", round: 1 },
  leave: { t: "leave" },
};

/** Every copy of `value` in which one spot is replaced by something that doesn't belong there. */
function* spoiled(value: unknown): Generator<unknown> {
  yield* [undefined, "1", 1.5, -1e9, 1e300, {}, [], [[]], true, "playing\0"];
  if (Array.isArray(value)) {
    for (const [i, entry] of value.entries()) {
      for (const bad of spoiled(entry)) {
        yield value.with(i, bad);
      }
    }
    yield [...value, ...Array<unknown>(20).fill(value[0])];
  } else if (typeof value === "object" && value !== null) {
    for (const [key, entry] of Object.entries(value)) {
      for (const bad of spoiled(entry)) {
        yield { ...value, [key]: bad };
      }
    }
    yield { ...value, extra: 1 };
  }
}

/** What may be read all the same: optional fields left out, empty lists, the other answer. */
const harmless: Record<string, (text: string) => boolean> = {
  hello: (text) => !text.includes('"back"'),
  have: (text) => text.includes('"have":true'),
  live: (text) =>
    ['"phrases":[[0,100]]', '"pitch":[null,-2000,2000]'].some((whole) => !text.includes(whole)) &&
    !/"(phrases|pitch)":([^[]|\[[^\]n[])/.test(text),
};

for (const [kind, message] of Object.entries(good)) {
  test(`${kind}: the good one is read, every spoiled one refused`, () => {
    const through = (value: unknown) => readMessage(JSON.parse(JSON.stringify(value) ?? "null"));
    assert.deepEqual(through(message), message);
    for (const bad of spoiled(message)) {
      const text = JSON.stringify(bad) ?? "";
      if (text !== JSON.stringify(message) && through(bad) !== undefined) {
        assert.ok(harmless[kind]?.(text), `accepted ${text}`);
      }
    }
  });
}

test("the same singer twice is refused", () => {
  const hello = good.hello as { singers: object[] };
  assert.equal(readMessage({ ...hello, singers: [singer, singer] }), undefined);
  const choice = { place: 1, part: 1, difficulty: 1 };
  assert.equal(readMessage({ t: "ready", round: 1, singers: [choice, choice] }), undefined);
});

test("random bytes and random JSON are never read as a message", () => {
  for (let i = 0; i < 20_000; ++i) {
    const text = randomBytes(i % 60).toString("latin1");
    let value: unknown;
    try {
      value = JSON.parse(text);
    } catch {
      continue;
    }
    assert.equal(readMessage(value), undefined);
  }
});

test("codes are five clear letters, evenly spread", () => {
  const counts = new Map<string, number>();
  for (let i = 0; i < 20_000; ++i) {
    const code = makeCode((count) => randomBytes(count));
    assert.ok(isCode(code));
    for (const letter of code) {
      counts.set(letter, (counts.get(letter) ?? 0) + 1);
    }
  }
  const expected = 100_000 / CODE_LETTERS.length;
  assert.equal(counts.size, CODE_LETTERS.length);
  for (const count of counts.values()) {
    assert.ok(Math.abs(count - expected) < expected * 0.08, `${count} of ${expected}`);
  }
  for (const bad of ["", "BCDF", "BCDFGH", "bcdfg", "BCDF0", "BCDFO", "BCDF ", "NEW"]) {
    assert.ok(!isCode(bad), bad);
  }
});

test("secrets", () => {
  const secret = makeSecret((count) => randomBytes(count));
  assert.match(secret, /^[0-9a-f]{32}$/);
  assert.ok(sameSecret(secret, secret));
  assert.ok(!sameSecret(secret, secret.slice(1)));
  assert.ok(!sameSecret(secret, `x${secret.slice(1)}`));
  assert.ok(!sameSecret(secret, ""));
});
