// GoldenNote - The rules of one online room, without any network or provider code.
// Copyright (C) 2026 GoldenNote contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// The shell (object.ts) tells the room what happened: connect(), message(), closed(), timer(),
// each with the server's time. connect() gives the connection its number, which the shell keeps
// with the socket. Afterwards it carries out take(), saves stored() if needsSaving,
// keeps attachment() with the connection, calls timer() at wakeAt(), and forgets everything
// when the room has ended. A room rebuilt by Room.load() goes on as if nothing had happened.

import { makeSecret, type RandomBytes, sameSecret } from "./code.ts";
import * as limits from "./limits.ts";
import {
  type Choice,
  type ClientMessage,
  type ConsoleState,
  type EndReason,
  type ErrorMessage,
  FINAL_ERRORS,
  type FinalError,
  type Hello,
  type LastRound,
  type Live,
  type MildError,
  type Result,
  type RoomMessage,
  readHelloProtocol,
  readMessage,
  type ServerMessage,
  type Singer,
} from "./messages.ts";

export type Action =
  | { do: "send"; to: number; text: string }
  | { do: "close"; to: number; code: number; reason: string };

export interface Rules {
  random: RandomBytes;
  /** The oldest game version that may join, like "1.2.0". */
  minGame: string;
}

interface Seat {
  seat: number;
  secret: string;
  game: string;
  singers: Singer[];
  state: ConsoleState;
  /** When its connection was lost; undefined while it is online. */
  awaySince?: number;
  progress?: Progress;
}

/** How far a console is in the current round. */
interface Progress {
  round: number;
  n: number;
  pos?: number;
  /** Where and when the first position since (re)joining was heard, to check the pace. */
  basePos?: number;
  baseAt?: number;
  scores: [place: number, score: number][];
}

interface Round {
  round: number;
  song: string;
  phase: "preparing" | "singing";
  since: number;
  at?: number;
  firstDone?: number;
  /** Who sings, by seat and place. While preparing: of the consoles that are ready. */
  singers: Result[];
}

interface StoredRoom {
  version: 1;
  code: string;
  acted: number;
  nextRound: number;
  /** Never goes back: the end of a connection may be heard of when others have come since. */
  nextConnection: number;
  host: number;
  scoring?: number;
  seats: Seat[];
  round?: Round;
  last?: LastRound;
  counts: Counts;
}

export interface Counts {
  songs: number;
  /** Most consoles at once. */
  consoles: number;
  late: number;
  tooFast: number;
  malformed: number;
}

interface Connection {
  id: number;
  since: number;
  /** When it last sent anything, and when anything but a ping. */
  seen: number;
  acted: number;
  seat?: number;
  allowance: number;
  allowanceAt: number;
  late: number;
  tooFast: number;
  malformed: number;
}

/** What has to survive with a connection while the room sleeps. Small, plain data. */
export interface Attachment {
  connection: Connection;
  progress?: Progress;
}

function addCounts(counts: Counts, connection: Connection): void {
  counts.late += connection.late;
  counts.tooFast += connection.tooFast;
  counts.malformed += connection.malformed;
}

function compareVersions(a: string, b: string): number {
  const left = a.split(".").map(Number);
  const right = b.split(".").map(Number);
  for (let i = 0; i < 3; ++i) {
    const difference = (left[i] ?? 0) - (right[i] ?? 0);
    if (difference !== 0) {
      return difference;
    }
  }
  return 0;
}

export class Room {
  needsSaving = false;
  ended = false;
  private readonly rules: Rules;
  private readonly state: StoredRoom;
  private readonly connections = new Map<number, Connection>();
  private actions: Action[] = [];
  /** Something changed that the consoles haven't been told yet. */
  private untold = false;

  private constructor(rules: Rules, state: StoredRoom) {
    this.rules = rules;
    this.state = state;
  }

  static create(rules: Rules, code: string, now: number): Room {
    const room = new Room(rules, {
      version: 1,
      code,
      acted: now,
      nextRound: 1,
      nextConnection: 1,
      host: 0,
      seats: [],
      counts: { songs: 0, consoles: 0, late: 0, tooFast: 0, malformed: 0 },
    });
    room.needsSaving = true;
    return room;
  }

  /** Rebuilds a room that slept from stored() and the attachments of its open connections. */
  static load(rules: Rules, stored: string, attachments: Attachment[], now: number): Room {
    const room = new Room(rules, JSON.parse(stored) as StoredRoom);
    for (const { connection, progress } of attachments) {
      room.state.nextConnection = Math.max(room.state.nextConnection, connection.id + 1);
      const isOld = attachments.some(
        ({ connection: c }) =>
          c.seat !== undefined && c.seat === connection.seat && c.id > connection.id,
      );
      if (isOld) {
        // Its console has come back on another one. Its end must not count as that one's.
        continue;
      }
      room.connections.set(connection.id, connection);
      const seat = room.seatOf(connection);
      // The attachment may be from before this round: another console's message started it.
      const known = seat?.progress;
      if (seat && progress && progress.round === known?.round && progress.n >= known.n) {
        seat.progress = progress;
        room.applyScores(seat);
      }
    }
    // After a crash or an update of the server the connections are gone without a word.
    const connected = new Set([...room.connections.values()].map((c) => c.seat));
    for (const seat of room.state.seats) {
      if (seat.awaySince === undefined && !connected.has(seat.seat)) {
        seat.awaySince = now;
        room.changed();
      }
    }
    return room;
  }

  stored(): string {
    return JSON.stringify(this.state);
  }

  attachment(id: number): Attachment | undefined {
    const connection = this.connections.get(id);
    if (!connection) {
      return undefined;
    }
    const progress = this.seatOf(connection)?.progress;
    return progress ? { connection, progress } : { connection };
  }

  /** What has to be sent and closed, in this order. Empties the list. */
  take(): Action[] {
    const actions = this.actions;
    this.actions = [];
    return actions;
  }

  /** Connections carry their own share, as only that survives without a save per message. */
  get counts(): Readonly<Counts> {
    const counts = { ...this.state.counts };
    for (const connection of this.connections.values()) {
      addCounts(counts, connection);
    }
    return counts;
  }

  canConnect(): boolean {
    return !this.ended && this.connections.size < limits.MAX_CONNECTIONS;
  }

  // What happens ---------------------------------------------------------------------------

  /** Returns the number of the new connection, which no other one of this room ever gets. */
  connect(now: number): number {
    const id = this.state.nextConnection;
    this.state.nextConnection += 1;
    // At once: the room may sleep before anything else is worth saving.
    this.needsSaving = true;
    this.connections.set(id, {
      id,
      since: now,
      seen: now,
      acted: now,
      allowance: limits.RATE_BURST,
      allowanceAt: now,
      late: 0,
      tooFast: 0,
      malformed: 0,
    });
    this.settle(now);
    return id;
  }

  /** The provider answered a ping of this connection without waking the room. */
  heard(id: number, at: number): void {
    const connection = this.connections.get(id);
    if (connection) {
      connection.seen = Math.max(connection.seen, at);
    }
  }

  /** `data` is undefined for anything that isn't text. */
  message(id: number, data: string | undefined, now: number): void {
    const connection = this.connections.get(id);
    if (!connection || this.ended) {
      return;
    }
    connection.seen = now;
    if (!this.allow(connection, now)) {
      return;
    }
    if (data !== undefined && data.length > limits.MAX_MESSAGE_CHARS) {
      this.refuse(connection, "too_big", now);
    } else {
      this.read(connection, data, now);
    }
    this.settle(now);
  }

  closed(id: number, now: number): void {
    const connection = this.connections.get(id);
    if (connection) {
      this.lose(connection, now);
    }
    this.settle(now);
  }

  timer(now: number): void {
    this.settle(now);
  }

  /** When timer() has to be called next if nothing else happens. */
  wakeAt(): number | undefined {
    if (this.ended) {
      return undefined;
    }
    const times = [this.lastActed() + limits.IDLE_LIMIT_MS];
    for (const connection of this.connections.values()) {
      if (connection.seat === undefined) {
        times.push(connection.since + limits.HELLO_WAIT_MS);
      }
    }
    for (const seat of this.state.seats) {
      if (seat.awaySince !== undefined && !this.isNeeded(seat)) {
        times.push(seat.awaySince + limits.RETURN_WAIT_MS);
      }
    }
    const host = this.awayHost();
    if (host?.awaySince !== undefined && this.state.seats.some((s) => s.awaySince === undefined)) {
      times.push(host.awaySince + limits.HOST_WAIT_MS);
    }
    const round = this.state.round;
    if (round?.phase === "preparing") {
      times.push(round.since + limits.PREPARE_LIMIT_MS);
    } else if (round?.at !== undefined) {
      times.push(round.at + limits.SONG_LIMIT_MS);
      if (round.firstDone !== undefined) {
        times.push(round.firstDone + limits.END_WAIT_MS);
      }
      const singing = this.state.seats.filter((seat) => seat.state === "singing");
      if (singing.every((seat) => seat.awaySince !== undefined)) {
        times.push(...singing.map((seat) => (seat.awaySince ?? 0) + limits.LOST_IN_SONG_MS));
      }
    }
    return Math.min(...times);
  }

  // Connections ----------------------------------------------------------------------------

  private seatOf(connection: Connection): Seat | undefined {
    return this.state.seats.find((seat) => seat.seat === connection.seat);
  }

  private lastActed(): number {
    return Math.max(this.state.acted, ...[...this.connections.values()].map((c) => c.acted));
  }

  private allow(connection: Connection, now: number): boolean {
    const back = (Math.max(0, now - connection.allowanceAt) / 1000) * limits.RATE_PER_S;
    connection.allowance = Math.min(limits.RATE_BURST, connection.allowance + back);
    connection.allowanceAt = now;
    if (connection.allowance >= 1) {
      connection.allowance -= 1;
      return true;
    }
    connection.tooFast += 1;
    if (connection.tooFast >= limits.MAX_TOO_FAST) {
      this.refuse(connection, "too_fast", now);
      this.settle(now);
    }
    return false;
  }

  private send(connection: Connection, message: ServerMessage): void {
    this.actions.push({ do: "send", to: connection.id, text: JSON.stringify(message) });
  }

  private complain(
    connection: Connection,
    code: MildError,
    more: Partial<ErrorMessage> = {},
  ): void {
    this.send(connection, { t: "error", code, final: false, ...more });
  }

  /** Says why, closes, and treats the connection as lost. */
  private refuse(
    connection: Connection,
    code: FinalError,
    now: number,
    more: Partial<ErrorMessage> = {},
  ): void {
    this.send(connection, { t: "error", code, final: true, ...more });
    this.hangUp(connection, code);
    this.lose(connection, now);
  }

  private hangUp(connection: Connection, code: FinalError): void {
    this.actions.push({
      do: "close",
      to: connection.id,
      code: FINAL_ERRORS[code],
      reason: code,
    });
  }

  private forget(connection: Connection): void {
    if (this.connections.delete(connection.id)) {
      addCounts(this.state.counts, connection);
    }
  }

  private lose(connection: Connection, now: number): void {
    const seat = this.seatOf(connection);
    this.state.acted = this.lastActed();
    this.forget(connection);
    if (seat) {
      seat.awaySince = now;
      this.changed();
    }
  }

  private read(connection: Connection, data: string | undefined, now: number): void {
    let value: unknown;
    try {
      value = JSON.parse(data ?? "");
    } catch {
      value = undefined;
    }
    if (connection.seat === undefined) {
      const protocol = readHelloProtocol(value);
      if (
        protocol !== undefined &&
        (protocol < limits.PROTOCOL_MIN || protocol > limits.PROTOCOL_MAX)
      ) {
        const range = { min: limits.PROTOCOL_MIN, max: limits.PROTOCOL_MAX };
        this.refuse(connection, "protocol", now, range);
        return;
      }
    }
    const message = readMessage(value);
    if (message?.t === "ping") {
      this.send(connection, { t: "pong" });
      return;
    }
    connection.acted = now;
    const seat = this.seatOf(connection);
    if (!seat) {
      if (message?.t === "hello") {
        this.hello(connection, message, now);
      } else {
        this.refuse(connection, "hello", now);
      }
      return;
    }
    if (!message || message.t === "hello") {
      connection.malformed += 1;
      if (connection.malformed > limits.MAX_MALFORMED) {
        this.refuse(connection, "malformed", now);
      } else {
        this.complain(connection, "format");
      }
      return;
    }
    this.act(connection, seat, message, now);
  }

  // Joining --------------------------------------------------------------------------------

  private hello(connection: Connection, hello: Hello, now: number): void {
    if (compareVersions(hello.game, this.rules.minGame) < 0) {
      this.refuse(connection, "game", now, { min: this.rules.minGame });
      return;
    }
    const scoring = this.state.scoring;
    if (scoring !== undefined && hello.scoring !== scoring) {
      this.refuse(connection, "scoring", now, { min: scoring, max: scoring });
      return;
    }
    const seat = hello.back
      ? this.takeBack(connection, hello, hello.back, now)
      : this.takeNew(connection, hello, now);
    if (!seat) {
      return;
    }
    connection.seat = seat.seat;
    seat.game = hello.game;
    delete seat.awaySince;
    this.state.scoring = hello.scoring;
    if (this.state.host === 0) {
      this.state.host = seat.seat;
    }
    const online = this.state.seats.filter((s) => s.awaySince === undefined).length;
    this.state.counts.consoles = Math.max(this.state.counts.consoles, online);
    this.send(connection, {
      t: "welcome",
      protocol: hello.protocol,
      code: this.state.code,
      seat: seat.seat,
      secret: seat.secret,
      n: seat.progress?.n ?? 0,
    });
    this.changed();
  }

  private singersBeside(seat?: Seat): number {
    return this.state.seats.reduce((sum, s) => sum + (s === seat ? 0 : s.singers.length), 0);
  }

  private takeNew(connection: Connection, hello: Hello, now: number): Seat | undefined {
    // A seat that the current song knows stays empty until it's over, or two would share scores.
    const inSong = this.state.round?.singers.map((singer) => singer.seat) ?? [];
    const taken = [...this.state.seats.map((s) => s.seat), ...inSong];
    const free = Array.from({ length: limits.MAX_CONSOLES }, (_, i) => i + 1).find(
      (number) => !taken.includes(number),
    );
    if (free === undefined || this.singersBeside() + hello.singers.length > limits.MAX_SINGERS) {
      this.refuse(connection, "full", now);
      return undefined;
    }
    const seat: Seat = {
      seat: free,
      secret: makeSecret(this.rules.random),
      game: hello.game,
      singers: hello.singers,
      state: "idle",
    };
    this.state.seats.push(seat);
    this.state.seats.sort((a, b) => a.seat - b.seat);
    return seat;
  }

  private takeBack(
    connection: Connection,
    hello: Hello,
    back: { seat: number; secret: string },
    now: number,
  ): Seat | undefined {
    const seat = this.state.seats.find((s) => s.seat === back.seat);
    if (!seat || !sameSecret(seat.secret, back.secret)) {
      this.refuse(connection, "back", now);
      return undefined;
    }
    if (!this.state.round) {
      // Between songs this is also how a console changes its singers.
      if (this.singersBeside(seat) + hello.singers.length > limits.MAX_SINGERS) {
        this.refuse(connection, "full", now);
        return undefined;
      }
      seat.singers = hello.singers;
    }
    for (const other of [...this.connections.values()]) {
      if (other.seat === seat.seat) {
        this.refuse(other, "replaced", now);
      }
    }
    if (seat.progress) {
      // The game may have been started anew, so position and score may begin again.
      const { round, n, scores } = seat.progress;
      seat.progress = { round, n, scores };
    }
    return seat;
  }

  private leave(connection: Connection, seat: Seat): void {
    this.hangUp(connection, "left");
    this.forget(connection);
    this.removeSeat(seat);
  }

  private removeSeat(seat: Seat): void {
    this.state.seats = this.state.seats.filter((s) => s !== seat);
    if (this.state.round?.phase === "preparing") {
      this.dropChoices(this.state.round, seat);
    }
    this.changed();
  }

  // Songs ----------------------------------------------------------------------------------

  private act(
    connection: Connection,
    seat: Seat,
    message: Exclude<ClientMessage, { t: "hello" | "ping" }>,
    now: number,
  ): void {
    switch (message.t) {
      case "clock":
        this.send(connection, { t: "clock", c: message.c, s: now });
        return;
      case "leave":
        this.leave(connection, seat);
        return;
      case "song":
        this.propose(connection, seat, message, now);
        return;
      default:
        break;
    }
    const round = this.state.round;
    if (!round || message.round !== round.round) {
      connection.late += 1;
      return;
    }
    const isHost = seat.seat === this.state.host;
    switch (message.t) {
      case "have":
        if (round.phase === "preparing" && seat.state !== "idle") {
          seat.state = message.have ? "have" : "missing";
          this.dropChoices(round, seat);
          this.changed();
        }
        return;
      case "ready":
        if (round.phase === "preparing" && seat.state !== "idle") {
          this.ready(connection, seat, round, message.singers);
        }
        return;
      case "start":
        if (!isHost) {
          this.complain(connection, "not_host");
        } else if (round.phase === "preparing") {
          this.startByHost(connection, seat, round, now);
        }
        return;
      case "cancel":
        if (!isHost) {
          this.complain(connection, "not_host");
        } else if (round.phase === "preparing") {
          this.finish("not_started");
        } else {
          this.finish("stopped");
        }
        return;
      case "live":
        this.live(connection, seat, round, message, now);
        return;
      case "done":
        if (seat.state === "singing") {
          this.noteScores(seat, message.singers);
          for (const singer of this.ownSingers(seat)) {
            singer.done = true;
          }
          seat.state = "done";
          round.firstDone ??= now;
          this.changed();
        }
        return;
      case "give_up":
        if (seat.state === "singing") {
          seat.state = "gave_up";
          this.changed();
        } else if (round.phase === "preparing" && seat.state !== "idle") {
          seat.state = "missing";
          this.dropChoices(round, seat);
          this.changed();
        }
        return;
    }
  }

  private propose(
    connection: Connection,
    seat: Seat,
    message: Extract<ClientMessage, { t: "song" }>,
    now: number,
  ): void {
    if (seat.seat !== this.state.host) {
      this.complain(connection, "not_host");
      return;
    }
    if (this.state.round?.phase === "singing") {
      this.complain(connection, "phase");
      return;
    }
    const number = this.state.nextRound;
    this.state.nextRound += 1;
    this.state.round = {
      round: number,
      song: message.song,
      phase: "preparing",
      since: now,
      singers: [],
    };
    delete this.state.last;
    for (const s of this.state.seats) {
      // Also those who are away: they may be back in time, and the host can start without them.
      s.state = "asked";
      s.progress = { round: number, n: 0, scores: [] };
    }
    // Nobody can propose a song they don't have.
    seat.state = "have";
    this.changed();
  }

  /**
   * May come again with other choices until the song starts. Whoever of the console's singers
   * isn't named sits this song out; nothing else of the room changes for them.
   */
  private ready(connection: Connection, seat: Seat, round: Round, choices: Choice[]): void {
    const singers: Result[] = [];
    for (const { place, name } of seat.singers) {
      const choice = choices.find((c) => c.place === place);
      if (choice) {
        singers.push({ seat: seat.seat, ...choice, name, score: 0, done: false });
      }
    }
    if (singers.length === 0 || singers.length !== choices.length) {
      this.complain(connection, "singers");
      return;
    }
    const isSame = (a: Result) =>
      singers.some(
        (b) => b.place === a.place && b.part === a.part && b.difficulty === a.difficulty,
      );
    const before = this.ownSingers(seat);
    if (seat.state === "ready" && before.length === singers.length && before.every(isSame)) {
      return;
    }
    this.dropChoices(round, seat);
    round.singers.push(...singers);
    round.singers.sort((a, b) => a.seat - b.seat || a.place - b.place);
    seat.state = "ready";
    this.changed();
  }

  private dropChoices(round: Round, seat: Seat): void {
    round.singers = round.singers.filter((singer) => singer.seat !== seat.seat);
  }

  private startByHost(connection: Connection, seat: Seat, round: Round, now: number): void {
    if (seat.state !== "ready") {
      this.complain(connection, "not_ready");
      return;
    }
    const slow = this.state.seats.some(
      (s) => s.awaySince === undefined && (s.state === "asked" || s.state === "have"),
    );
    const wait = round.since + limits.SLOW_WAIT_MS - now;
    if (slow && wait > 0) {
      this.complain(connection, "early", { wait });
      return;
    }
    this.start(round, now);
  }

  private start(round: Round, now: number): void {
    round.phase = "singing";
    round.at = now + limits.START_LEAD_MS;
    for (const seat of this.state.seats) {
      if (seat.state === "ready") {
        seat.state = "singing";
      } else if (seat.state !== "idle") {
        seat.state = "out";
      }
    }
    this.state.counts.songs += 1;
    this.changed();
  }

  private ownSingers(seat: Seat): Result[] {
    return this.state.round?.singers.filter((singer) => singer.seat === seat.seat) ?? [];
  }

  private noteScores(seat: Seat, scores: { place: number; score: number }[]): void {
    const progress = seat.progress;
    if (progress) {
      for (const singer of this.ownSingers(seat)) {
        singer.score = scores.find((s) => s.place === singer.place)?.score ?? singer.score;
      }
      progress.scores = this.ownSingers(seat).map((singer) => [singer.place, singer.score]);
    }
  }

  private applyScores(seat: Seat): void {
    if (seat.progress && seat.progress.round === this.state.round?.round) {
      for (const [place, score] of seat.progress.scores) {
        const singer = this.ownSingers(seat).find((s) => s.place === place);
        if (singer) {
          singer.score = score;
        }
      }
    }
  }

  private live(connection: Connection, seat: Seat, round: Round, message: Live, now: number): void {
    const progress = seat.progress;
    if (
      !progress ||
      seat.state !== "singing" ||
      now < (round.at ?? 0) - limits.START_TOLERANCE_MS ||
      message.n <= progress.n ||
      !this.fits(seat, progress, message, now)
    ) {
      connection.late += 1;
      return;
    }
    progress.n = message.n;
    progress.pos = message.pos;
    progress.basePos ??= message.pos;
    progress.baseAt ??= now;
    this.noteScores(seat, message.singers);
    const text = JSON.stringify({
      t: "live",
      seat: seat.seat,
      pos: message.pos,
      state: message.state,
      singers: message.singers,
    } satisfies ServerMessage);
    for (const other of this.connections.values()) {
      if (other !== connection && other.seat !== undefined) {
        this.actions.push({ do: "send", to: other.id, text });
      }
    }
  }

  /** Whether position and scores can follow what this console said before. */
  private fits(seat: Seat, progress: Progress, message: Live, now: number): boolean {
    const own = this.ownSingers(seat);
    if (!message.singers.every((s) => own.some((singer) => singer.place === s.place))) {
      return false;
    }
    const { pos, basePos, baseAt } = progress;
    if (pos === undefined || basePos === undefined || baseAt === undefined) {
      return true;
    }
    return (
      message.pos >= pos - limits.POS_BACK_MS &&
      message.pos - basePos <= now - baseAt + limits.POS_AHEAD_MS &&
      message.singers.every(
        (s) => s.score >= (own.find((singer) => singer.place === s.place)?.score ?? 0),
      )
    );
  }

  private finish(reason: EndReason): void {
    const round = this.state.round;
    if (round) {
      const singers = reason === "not_started" ? [] : round.singers;
      this.state.last = { round: round.round, song: round.song, reason, singers };
      delete this.state.round;
      for (const seat of this.state.seats) {
        seat.state = "idle";
      }
      this.changed();
    }
  }

  // Timeouts and what follows from a change ------------------------------------------------

  /** A lost console that still has a part in the song keeps its place until the song is over. */
  private isNeeded(seat: Seat): boolean {
    return this.state.round?.phase === "singing" && this.ownSingers(seat).length > 0;
  }

  private settle(now: number): void {
    if (this.ended) {
      return;
    }
    for (const connection of [...this.connections.values()]) {
      if (connection.seat === undefined && now >= connection.since + limits.HELLO_WAIT_MS) {
        this.refuse(connection, "hello", now);
      } else if (now >= connection.seen + limits.SILENT_MS && this.isWatching()) {
        this.refuse(connection, "silent", now);
      }
    }
    this.settleRound(now);
    for (const seat of [...this.state.seats]) {
      const away = seat.awaySince;
      if (away !== undefined && now >= away + limits.RETURN_WAIT_MS && !this.isNeeded(seat)) {
        this.removeSeat(seat);
      }
    }
    this.settleRound(now);
    this.settleHost(now);
    if (now >= this.lastActed() + limits.IDLE_LIMIT_MS) {
      for (const connection of [...this.connections.values()]) {
        this.refuse(connection, "idle", now);
      }
      this.state.seats = [];
    }
    if (this.state.seats.length === 0 && this.connections.size === 0) {
      this.ended = true;
    }
    this.tellAll();
  }

  /** The host if the others can't do without it: it is away and no song is running. */
  private awayHost(): Seat | undefined {
    const host = this.state.seats.find((seat) => seat.seat === this.state.host);
    const isSinging = this.state.round?.phase === "singing";
    return host?.awaySince !== undefined && !isSinging ? host : undefined;
  }

  /** Passes the role on when the host is gone, or away for too long while somebody is there. */
  private settleHost(now: number): void {
    const online = this.state.seats.find((s) => s.awaySince === undefined);
    const isGone = !this.state.seats.some((seat) => seat.seat === this.state.host);
    const awaySince = this.awayHost()?.awaySince;
    const isLate = awaySince !== undefined && now >= awaySince + limits.HOST_WAIT_MS;
    const next = isGone ? (online ?? this.state.seats[0]) : isLate ? online : undefined;
    if (next) {
      this.state.host = next.seat;
      this.changed();
    }
  }

  /**
   * A silent connection only matters when others wait for it: while a song is prepared or sung.
   * Between songs a console whose pings are late does no harm.
   */
  private isWatching(): boolean {
    return this.state.round !== undefined;
  }

  private settleRound(now: number): void {
    const round = this.state.round;
    if (!round) {
      return;
    }
    const part = this.state.seats.filter((seat) => seat.state !== "idle");
    if (round.phase === "preparing") {
      if (part.length > 0 && part.every((s) => s.state === "ready" && s.awaySince === undefined)) {
        this.start(round, now);
      } else if (part.length === 0 || now >= round.since + limits.PREPARE_LIMIT_MS) {
        this.finish("not_started");
      }
      return;
    }
    const singing = part.filter((seat) => seat.state === "singing");
    const lost = (seat: Seat) =>
      seat.awaySince !== undefined && now >= seat.awaySince + limits.LOST_IN_SONG_MS;
    if (singing.every(lost)) {
      this.finish("sung");
    } else if (
      now >= (round.at ?? 0) + limits.SONG_LIMIT_MS ||
      (round.firstDone !== undefined && now >= round.firstDone + limits.END_WAIT_MS)
    ) {
      this.finish("time");
    }
  }

  // Telling everybody ----------------------------------------------------------------------

  /** Marks the room as changed: it will be saved and told to everybody once. */
  private changed(): void {
    this.needsSaving = true;
    this.untold = true;
  }

  private tellAll(): void {
    if (!this.untold) {
      return;
    }
    this.untold = false;
    const text = JSON.stringify(this.describe());
    for (const connection of this.connections.values()) {
      if (connection.seat !== undefined) {
        this.actions.push({ do: "send", to: connection.id, text });
      }
    }
  }

  private describe(): RoomMessage {
    const { round, last } = this.state;
    const message: RoomMessage = {
      t: "room",
      phase: round?.phase ?? "choosing",
      host: this.state.host,
      consoles: this.state.seats.map((seat) => ({
        seat: seat.seat,
        online: seat.awaySince === undefined,
        game: seat.game,
        state: seat.state,
        singers: seat.singers,
      })),
    };
    if (round) {
      message.round = {
        round: round.round,
        song: round.song,
        singers: round.singers.map(({ seat, place, part, difficulty }) => ({
          seat,
          place,
          part,
          difficulty,
        })),
      };
      if (round.at !== undefined) {
        message.round.at = round.at;
      } else {
        message.round.early = round.since + limits.SLOW_WAIT_MS;
        message.round.until = round.since + limits.PREPARE_LIMIT_MS;
      }
    }
    if (last) {
      message.last = last;
    }
    return message;
  }
}
