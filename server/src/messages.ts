// GoldenNote - The messages of protocol 1 and the strict readers for what clients send.
// Copyright (C) 2026 GoldenNote contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// A reader returns a fresh object with exactly the known fields, or undefined. Nothing of a
// client's text is ever passed on: what others get is written anew from these values.

import * as limits from "./limits.ts";

/** Two indices into the game's word lists and a number. */
export type Name = [number, number, number];

export interface Singer {
  place: number;
  name: Name;
}

/** What a console chose for one of its own singers. */
export interface Choice {
  place: number;
  part: number;
  difficulty: number;
}

export interface SingerPart extends Choice {
  seat: number;
}

export type Pitch = number | null;

export interface LiveSinger {
  place: number;
  score: number;
  phrases: [number, number][];
  pitch: Pitch[];
}

export interface FinalScore {
  place: number;
  score: number;
}

export type PlayState = "playing" | "paused" | "stalled";

export interface Hello {
  t: "hello";
  protocol: number;
  game: string;
  scoring: number;
  singers: Singer[];
  back?: { seat: number; secret: string };
}

export interface Live {
  t: "live";
  round: number;
  n: number;
  pos: number;
  state: PlayState;
  singers: LiveSinger[];
}

export type ClientMessage =
  | Hello
  | { t: "ping" }
  | { t: "clock"; c: number }
  | { t: "song"; song: string }
  | { t: "have"; round: number; have: boolean }
  | { t: "ready"; round: number; singers: Choice[] }
  | { t: "start"; round: number }
  | { t: "cancel"; round: number }
  | Live
  | { t: "done"; round: number; singers: FinalScore[] }
  | { t: "give_up"; round: number }
  | { t: "leave" };

/** What a console is doing in the current round; "idle" if it isn't part of one. */
export type ConsoleState =
  | "idle"
  | "asked"
  | "have"
  | "missing"
  | "ready"
  | "singing"
  | "done"
  | "gave_up"
  | "out";

export interface ConsoleInfo {
  seat: number;
  online: boolean;
  game: string;
  state: ConsoleState;
  singers: Singer[];
}

export interface RoundInfo {
  round: number;
  song: string;
  /** Preparing: the singers of the consoles that are ready. Singing: all who sing. */
  singers: SingerPart[];
  /** Preparing: from when the host may start without the slow ones, and when it's given up. */
  early?: number;
  until?: number;
  /** Singing: the server's time at which the song begins. */
  at?: number;
}

/** How the last round ended. */
export type EndReason = "sung" | "time" | "stopped" | "not_started";

export interface Result extends SingerPart {
  name: Name;
  score: number;
  done: boolean;
}

export interface LastRound {
  round: number;
  song: string;
  reason: EndReason;
  singers: Result[];
}

export interface RoomMessage {
  t: "room";
  phase: "choosing" | "preparing" | "singing";
  host: number;
  consoles: ConsoleInfo[];
  round?: RoundInfo;
  last?: LastRound;
}

/** Codes after which the connection is closed, with the WebSocket close code of each. */
export const FINAL_ERRORS = {
  malformed: 4000,
  too_big: 4001,
  too_fast: 4002,
  hello: 4003,
  protocol: 4004,
  game: 4005,
  scoring: 4006,
  full: 4007,
  back: 4008,
  replaced: 4009,
  silent: 4010,
  idle: 4011,
  limit: 4012,
  broken: 4013,
  left: 4014,
} as const;
export type FinalError = keyof typeof FINAL_ERRORS;

export type MildError = "format" | "not_host" | "phase" | "singers" | "not_ready" | "early";

export interface ErrorMessage {
  t: "error";
  code: FinalError | MildError;
  final: boolean;
  /** protocol, scoring, game: what would have fitted. */
  min?: number | string;
  max?: number;
  /** early: milliseconds to wait. limit: until when, as server time. */
  wait?: number;
  until?: number;
}

export type ServerMessage =
  | { t: "welcome"; protocol: number; code: string; seat: number; secret: string; n: number }
  | { t: "pong" }
  | { t: "clock"; c: number; s: number }
  | RoomMessage
  | (Omit<Live, "round" | "n"> & { seat: number })
  | ErrorMessage;

type Fields = Record<string, unknown>;

/** The value as an object that has all of `required`, perhaps `optional`, and nothing else. */
function fields(value: unknown, required: string[], optional: string[] = []): Fields | undefined {
  if (typeof value !== "object" || value === null || Array.isArray(value)) {
    return undefined;
  }
  const keys = Object.keys(value);
  const known = keys.every((key) => required.includes(key) || optional.includes(key));
  return known && required.every((key) => keys.includes(key)) ? (value as Fields) : undefined;
}

function isInt(value: unknown, min: number, max: number): value is number {
  return Number.isInteger(value) && (value as number) >= min && (value as number) <= max;
}

function isHex32(value: unknown): value is string {
  return typeof value === "string" && /^[0-9a-f]{32}$/.test(value);
}

/** Reads a list with `min` to `max` entries; one bad entry spoils it. */
function list<T>(
  value: unknown,
  min: number,
  max: number,
  read: (entry: unknown) => T | undefined,
): T[] | undefined {
  if (!Array.isArray(value) || value.length < min || value.length > max) {
    return undefined;
  }
  const result: T[] = [];
  for (const entry of value) {
    const item = read(entry);
    if (item === undefined) {
      return undefined;
    }
    result.push(item);
  }
  return result;
}

function allDifferent<T>(entries: T[], key: (entry: T) => number): boolean {
  return new Set(entries.map(key)).size === entries.length;
}

function isPlace(value: unknown): value is number {
  return isInt(value, 1, limits.MAX_SINGERS_PER_CONSOLE);
}

function isSeat(value: unknown): value is number {
  return isInt(value, 1, limits.MAX_CONSOLES);
}

function isRound(value: unknown): value is number {
  return isInt(value, 1, limits.MAX_NUMBER);
}

function readName(value: unknown): Name | undefined {
  if (!Array.isArray(value) || value.length !== 3) {
    return undefined;
  }
  const [first, second, number] = value as unknown[];
  return isInt(first, 0, limits.MAX_NAME_WORD) &&
    isInt(second, 0, limits.MAX_NAME_WORD) &&
    isInt(number, 0, limits.MAX_NAME_NUMBER)
    ? [first, second, number]
    : undefined;
}

function readSinger(value: unknown): Singer | undefined {
  const f = fields(value, ["place", "name"]);
  const name = readName(f?.name);
  return f && name && isPlace(f.place) ? { place: f.place, name } : undefined;
}

function readChoice(value: unknown): Choice | undefined {
  const f = fields(value, ["place", "part", "difficulty"]);
  return f &&
    isPlace(f.place) &&
    isInt(f.part, 1, limits.MAX_PART) &&
    isInt(f.difficulty, 0, limits.MAX_DIFFICULTY)
    ? { place: f.place, part: f.part, difficulty: f.difficulty }
    : undefined;
}

function readPhrase(value: unknown): [number, number] | undefined {
  if (!Array.isArray(value) || value.length !== 2) {
    return undefined;
  }
  const [phrase, percent] = value as unknown[];
  return isInt(phrase, 0, limits.MAX_PHRASE) && isInt(percent, 0, 100)
    ? [phrase, percent]
    : undefined;
}

function readLiveSinger(value: unknown): LiveSinger | undefined {
  const f = fields(value, ["place", "score"], ["phrases", "pitch"]);
  if (!f || !isPlace(f.place) || !isInt(f.score, 0, limits.MAX_SCORE)) {
    return undefined;
  }
  const phrases = list(f.phrases ?? [], 0, limits.MAX_PHRASES_PER_MESSAGE, readPhrase);
  const pitch = f.pitch ?? [];
  if (
    !phrases ||
    !Array.isArray(pitch) ||
    pitch.length > limits.MAX_PITCHES_PER_MESSAGE ||
    !pitch.every((p) => p === null || isInt(p, -limits.MAX_PITCH, limits.MAX_PITCH))
  ) {
    return undefined;
  }
  return { place: f.place, score: f.score, phrases, pitch: [...pitch] as Pitch[] };
}

function readFinalScore(value: unknown): FinalScore | undefined {
  const f = fields(value, ["place", "score"]);
  return f && isPlace(f.place) && isInt(f.score, 0, limits.MAX_SCORE)
    ? { place: f.place, score: f.score }
    : undefined;
}

/**
 * Only the version, so that a client of another protocol can be told so, whatever the rest of
 * its hello looks like.
 */
export function readHelloProtocol(value: unknown): number | undefined {
  if (typeof value !== "object" || value === null) {
    return undefined;
  }
  const { t, protocol } = value as Fields;
  return t === "hello" && isInt(protocol, 0, limits.MAX_NUMBER) ? protocol : undefined;
}

function readHello(value: unknown): Hello | undefined {
  const f = fields(value, ["t", "protocol", "game", "scoring", "singers"], ["back"]);
  const singers = list(f?.singers, 1, limits.MAX_SINGERS_PER_CONSOLE, readSinger);
  if (
    !f ||
    !singers ||
    !allDifferent(singers, (singer) => singer.place) ||
    !isInt(f.protocol, 0, limits.MAX_NUMBER) ||
    typeof f.game !== "string" ||
    !/^\d{1,3}\.\d{1,3}\.\d{1,3}$/.test(f.game) ||
    !isInt(f.scoring, 1, limits.MAX_SCORING)
  ) {
    return undefined;
  }
  const hello: Hello = {
    t: "hello",
    protocol: f.protocol,
    game: f.game,
    scoring: f.scoring,
    singers,
  };
  if (f.back !== undefined) {
    const back = fields(f.back, ["seat", "secret"]);
    if (!back || !isSeat(back.seat) || !isHex32(back.secret)) {
      return undefined;
    }
    hello.back = { seat: back.seat, secret: back.secret };
  }
  return hello;
}

function readSong(value: unknown): ClientMessage | undefined {
  const f = fields(value, ["t", "song"]);
  return f && isHex32(f.song) ? { t: "song", song: f.song } : undefined;
}

function readReady(value: unknown): ClientMessage | undefined {
  const f = fields(value, ["t", "round", "singers"]);
  const singers = list(f?.singers, 1, limits.MAX_SINGERS_PER_CONSOLE, readChoice);
  return f && singers && isRound(f.round) && allDifferent(singers, (singer) => singer.place)
    ? { t: "ready", round: f.round, singers }
    : undefined;
}

function readLive(value: unknown): Live | undefined {
  const f = fields(value, ["t", "round", "n", "pos", "state", "singers"]);
  const singers = list(f?.singers, 1, limits.MAX_SINGERS_PER_CONSOLE, readLiveSinger);
  return f &&
    singers &&
    allDifferent(singers, (singer) => singer.place) &&
    isRound(f.round) &&
    isInt(f.n, 1, limits.MAX_NUMBER) &&
    isInt(f.pos, limits.MIN_POS_MS, limits.MAX_POS_MS) &&
    (f.state === "playing" || f.state === "paused" || f.state === "stalled")
    ? { t: "live", round: f.round, n: f.n, pos: f.pos, state: f.state, singers }
    : undefined;
}

function readDone(value: unknown): ClientMessage | undefined {
  const f = fields(value, ["t", "round", "singers"]);
  const singers = list(f?.singers, 1, limits.MAX_SINGERS_PER_CONSOLE, readFinalScore);
  return f && singers && isRound(f.round) && allDifferent(singers, (singer) => singer.place)
    ? { t: "done", round: f.round, singers }
    : undefined;
}

/** A message whose JSON has been parsed already. */
export function readMessage(value: unknown): ClientMessage | undefined {
  if (typeof value !== "object" || value === null) {
    return undefined;
  }
  const t = (value as Fields).t;
  switch (t) {
    case "hello":
      return readHello(value);
    case "song":
      return readSong(value);
    case "ready":
      return readReady(value);
    case "live":
      return readLive(value);
    case "done":
      return readDone(value);
    case "ping":
    case "leave":
      return fields(value, ["t"]) ? { t } : undefined;
    case "clock": {
      const f = fields(value, ["t", "c"]);
      return f && isInt(f.c, 0, Number.MAX_SAFE_INTEGER) ? { t, c: f.c } : undefined;
    }
    case "have": {
      const f = fields(value, ["t", "round", "have"]);
      return f && isRound(f.round) && typeof f.have === "boolean"
        ? { t, round: f.round, have: f.have }
        : undefined;
    }
    case "start":
    case "cancel":
    case "give_up": {
      const f = fields(value, ["t", "round"]);
      return f && isRound(f.round) ? { t, round: f.round } : undefined;
    }
    default:
      return undefined;
  }
}
