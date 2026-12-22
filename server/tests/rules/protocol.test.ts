// GoldenNote - PROTOCOL.md and the server must say the same.
// Copyright (C) 2026 GoldenNote contributors
// SPDX-License-Identifier: GPL-3.0-or-later

import assert from "node:assert/strict";
import { readFileSync } from "node:fs";
import { test } from "node:test";
import { CODE_LETTERS } from "../../src/code.ts";
import * as limits from "../../src/limits.ts";
import { FINAL_ERRORS, readMessage } from "../../src/messages.ts";

const text = readFileSync(new URL("../../PROTOCOL.md", import.meta.url), "utf8");

const serverOnly = ["welcome", "room", "pong", "error"];

test("every example of a client's message is accepted", () => {
  const blocks = [...text.matchAll(/```json\n(.*?)```/gs)].flatMap((m) =>
    (m[1] ?? "").split(/\n(?=\{"t")/),
  );
  const inline = [...text.matchAll(/`(\{"t".*?\})`/g)].map((m) => m[1] ?? "");
  const kinds = new Set<string>();
  for (const example of [...blocks, ...inline].filter((e) => e.startsWith("{"))) {
    const message = JSON.parse(example) as { t: string; seat?: number; s?: number };
    if (!serverOnly.includes(message.t) && message.seat === undefined && message.s === undefined) {
      assert.ok(readMessage(message), example);
      kinds.add(message.t);
    }
  }
  assert.equal(kinds.size, 12, [...kinds].join());
});

test("codes, limits and errors are the server's", () => {
  assert.ok(text.includes(`\`${CODE_LETTERS}\``));
  for (const [code, close] of Object.entries(FINAL_ERRORS)) {
    const name = code === "left" ? "" : ` \`${code}\``;
    assert.ok(text.includes(`| ${close} |${name} |`), code);
  }
  assert.ok(text.includes(`| ${limits.MAX_MESSAGE_CHARS} characters;`));
  assert.ok(text.includes(`${limits.RATE_PER_S} a second, ${limits.RATE_BURST} at once`));
});

test("the largest message a client may need fits easily", () => {
  const singers = [1, 2, 3, 4].map((place) => ({
    place,
    score: limits.MAX_SCORE,
    phrases: Array(limits.MAX_PHRASES_PER_MESSAGE).fill([100, 100]),
    pitch: Array(limits.MAX_PITCHES_PER_MESSAGE).fill(-120),
  }));
  const live = { t: "live", round: 100, n: 1000, pos: 1_000_000, state: "playing", singers };
  assert.ok(readMessage(live));
  const size = JSON.stringify(live).length;
  assert.ok(size < limits.MAX_MESSAGE_CHARS / 2, `${size}`);
});
