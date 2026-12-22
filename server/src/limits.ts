// GoldenNote - Every limit of the room server in one place. PROTOCOL.md repeats them for the game.
// Copyright (C) 2026 GoldenNote contributors
// SPDX-License-Identifier: GPL-3.0-or-later

export const PROTOCOL_MIN = 1;
export const PROTOCOL_MAX = 1;

// A room
export const MAX_CONSOLES = 4;
export const MAX_SINGERS_PER_CONSOLE = 4;
export const MAX_SINGERS = 8;
/** Open sockets of one room, including those that haven't said hello yet. */
export const MAX_CONNECTIONS = 12;

// Values
export const MAX_NAME_WORD = 1023;
export const MAX_NAME_NUMBER = 99;
export const MAX_SCORING = 9999;
export const MAX_PART = 9;
export const MAX_DIFFICULTY = 2;
export const MAX_SCORE = 10_000;
export const MIN_POS_MS = -60_000;
export const MAX_POS_MS = 1_200_000;
export const MAX_NUMBER = 1_000_000;
export const MAX_PHRASE = 9999;
export const MAX_PHRASES_PER_MESSAGE = 4;
export const MAX_PITCHES_PER_MESSAGE = 16;
export const MAX_PITCH = 2000;

// Messages
export const MAX_MESSAGE_CHARS = 2048;
/** Messages a connection may send at once, and how fast that allowance comes back. */
export const RATE_BURST = 30;
export const RATE_PER_S = 5;
/** After this many dropped for being too fast, the connection is closed. */
export const MAX_TOO_FAST = 200;
export const MAX_MALFORMED = 5;

// Times, in milliseconds
export const HELLO_WAIT_MS = 10_000;
/** A silent connection is taken for dead; clients ping every 20 s. */
export const SILENT_MS = 60_000;
/** How long a console that lost its connection keeps its place between songs. */
export const RETURN_WAIT_MS = 90_000;
/** How long the host may be away, unless a song is running, before another console becomes host. */
export const HOST_WAIT_MS = 20_000;
/** From when on the host may start without the slow ones. */
export const SLOW_WAIT_MS = 20_000;
export const PREPARE_LIMIT_MS = 180_000;
export const START_LEAD_MS = 4_000;
/** Live messages may come this much before the start, for clocks that are a little off. */
export const START_TOLERANCE_MS = 1_000;
/** How long the others are waited for after the first one is done. */
export const END_WAIT_MS = 60_000;
/** How long a lost console is waited for once all others are done. */
export const LOST_IN_SONG_MS = 30_000;
export const SONG_LIMIT_MS = 1_260_000;
export const IDLE_LIMIT_MS = 1_800_000;
/** A song's position may run ahead of real time by this much, and jump back by this much. */
export const POS_AHEAD_MS = 5_000;
export const POS_BACK_MS = 2_000;
