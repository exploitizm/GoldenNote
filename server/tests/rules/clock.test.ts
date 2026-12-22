// GoldenNote - How good the clock gets over an imitated network (the table in PROTOCOL.md).
// Copyright (C) 2026 GoldenNote contributors
// SPDX-License-Identifier: GPL-3.0-or-later

import assert from "node:assert/strict";
import { test } from "node:test";
import { CLOCK_QUESTIONS, type ClockAnswer, clockOffset } from "../../tools/clock.ts";

const TRUE_OFFSET = 123_456.5;
const RUNS = 5_000;

/** A repeatable generator of numbers from 0 to below 1 (mulberry32). */
function generator(seed: number): () => number {
  let state = seed;
  return () => {
    state = (state + 0x6d2b79f5) >>> 0;
    let x = Math.imul(state ^ (state >>> 15), state | 1);
    x ^= x + Math.imul(x ^ (x >>> 7), x | 61);
    return ((x ^ (x >>> 14)) >>> 0) / 4_294_967_296;
  };
}

interface Network {
  roundTrip: number;
  /** Mean extra waiting in each direction; now and then far more (exponential). */
  jitter: number;
  /** Which part of the plain round trip the way to the server takes. */
  there: number;
}

/** Sorted sizes of the error in ms after asking `questions` times. */
function errors(network: Network, questions: number): number[] {
  const random = generator(network.roundTrip);
  const wait = () => -Math.log(1 - random()) * network.jitter;
  const result: number[] = [];
  for (let run = 0; run < RUNS; ++run) {
    let now = random() * 1000;
    const answers: ClockAnswer[] = [];
    for (let i = 0; i < questions; ++i) {
      const asked = now;
      const there = asked + network.roundTrip * network.there + wait();
      const answered = there + network.roundTrip * (1 - network.there) + wait();
      // Both clocks are read in whole milliseconds.
      answers.push({
        asked: Math.floor(asked),
        answered: Math.floor(answered),
        server: Math.floor(there + TRUE_OFFSET),
      });
      now = answered;
    }
    result.push(Math.abs(clockOffset(answers) - TRUE_OFFSET));
  }
  return result.sort((a, b) => a - b);
}

const at = (sorted: number[], share: number) => sorted[Math.floor(sorted.length * share)] ?? 0;

for (const [roundTrip, jitter, limit] of [
  [20, 3, 4],
  [100, 15, 15],
  [250, 40, 40],
] as const) {
  test(`clock at ${roundTrip} ms round trip`, (t) => {
    const even = errors({ roundTrip, jitter, there: 0.5 }, CLOCK_QUESTIONS);
    const once = errors({ roundTrip, jitter, there: 0.5 }, 1);
    const uneven = errors({ roundTrip, jitter, there: 0.65 }, CLOCK_QUESTIONS);
    const show = (e: number[]) => `${at(e, 0.5).toFixed(1)} / ${at(e, 0.95).toFixed(1)} ms`;
    t.diagnostic(
      `jitter ${jitter} ms each way; error median / 95 %: ` +
        `${show(even)}; asked once ${show(once)}; 65:35 route ${show(uneven)}`,
    );
    assert.ok(at(even, 0.95) < limit);
    assert.ok(at(even, 0.95) < at(once, 0.95));
    assert.ok(at(uneven, 0.5) < 0.15 * roundTrip + limit);
  });
}
