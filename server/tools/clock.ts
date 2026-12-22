// GoldenNote - How a client finds the server's time: seven questions, the fastest answer counts.
// Copyright (C) 2026 GoldenNote contributors
// SPDX-License-Identifier: GPL-3.0-or-later

export const CLOCK_QUESTIONS = 7;

export interface ClockAnswer {
  /** Our time when asking and when the answer came, and the server's in between. */
  asked: number;
  answered: number;
  server: number;
}

/**
 * Server time minus ours. The answer is taken to have been given halfway. That is wrong by half
 * the difference between the way there and the way back, so by less than half the round trip;
 * the fastest round trip has met the least waiting and so the least difference.
 */
export function clockOffset(answers: ClockAnswer[]): number {
  const took = (a: ClockAnswer) => a.answered - a.asked;
  const fastest = answers.reduce((best, a) => (took(a) < took(best) ? a : best));
  return fastest.server - (fastest.asked + took(fastest) / 2);
}
