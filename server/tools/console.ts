// GoldenNote - An imitated console: the client half of PROTOCOL.md in a few lines.
// Copyright (C) 2026 GoldenNote contributors
// SPDX-License-Identifier: GPL-3.0-or-later

import WebSocket from "ws";
import type { ErrorMessage, RoomMessage, ServerMessage } from "../src/messages.ts";
import { CLOCK_QUESTIONS, type ClockAnswer, clockOffset } from "./clock.ts";

export const SONG = "0123456789abcdef0123456789abcdef";

/** The connection was refused before it became a WebSocket. */
export class Refused extends Error {
  readonly status: number;
  readonly code: string;
  readonly retryAfter: string | undefined;

  constructor(status: number, code: string, retryAfter: string | undefined) {
    super(`${status} ${code}`);
    this.status = status;
    this.code = code;
    this.retryAfter = retryAfter;
  }
}

export interface Options {
  /** Join this room; without it a new one is created. */
  code?: string;
  back?: { seat: number; secret: string };
  singers?: number;
  headers?: Record<string, string>;
  hello?: object;
}

export class ImitatedConsole {
  readonly socket: WebSocket;
  readonly inbox: ServerMessage[] = [];
  room: RoomMessage | undefined;
  error: ErrorMessage | undefined;
  closeCode: number | undefined;
  code = "";
  seat = 0;
  secret = "";
  /** Number of the last live message. */
  n = 0;
  /** Server time minus ours. */
  offset = 0;
  sent = 0;
  private readonly singers: number;
  private readonly options: Options;
  private readonly waiting = new Set<() => void>();

  private constructor(socket: WebSocket, options: Options) {
    this.socket = socket;
    this.options = options;
    this.singers = options.singers ?? 1;
    socket.on("message", (data) => this.read(String(data)));
    socket.on("close", (code) => {
      this.closeCode = code;
      this.wake();
    });
    socket.on("error", () => {});
  }

  /** Opens the WebSocket only. */
  static async connect(url: string, options: Options = {}): Promise<ImitatedConsole> {
    const address = `${url.replace(/^http/, "ws")}/v1/${options.code ? "join" : "create"}`;
    const headers = { ...options.headers, ...(options.code ? { "X-Room-Key": options.code } : {}) };
    const socket = new WebSocket(address, { headers });
    const console = new ImitatedConsole(socket, options);
    await new Promise<void>((resolve, reject) => {
      socket.once("open", resolve);
      socket.once("error", reject);
      socket.once("unexpected-response", (request, response) => {
        const { "x-room-error": code, "retry-after": retryAfter } = response.headers;
        reject(new Refused(response.statusCode ?? 0, String(code ?? ""), retryAfter));
        request.destroy();
      });
    });
    return console;
  }

  /** Opens, says hello and waits for the welcome or a refusal. */
  static async join(url: string, options: Options = {}): Promise<ImitatedConsole> {
    const console = await ImitatedConsole.connect(url, options);
    await console.hello();
    return console;
  }

  /** Says hello on an open connection and waits for the welcome or a refusal. */
  async hello(): Promise<void> {
    const { back, hello } = this.options;
    this.say({
      t: "hello",
      protocol: 1,
      game: "1.0.0",
      scoring: 1,
      singers: this.places.map((place) => ({ place, name: [place - 1, 3, 27] })),
      ...(back ? { back } : {}),
      ...hello,
    });
    await this.until(() => this.room !== undefined || this.closeCode !== undefined);
  }

  private get places(): number[] {
    return Array.from({ length: this.singers }, (_, i) => i + 1);
  }

  say(message: object): void {
    this.sent += 1;
    this.socket.send(JSON.stringify(message));
  }

  /** Asks the clock seven times, one after the other, and keeps the fastest answer. */
  async setClock(): Promise<void> {
    const answers: ClockAnswer[] = [];
    while (answers.length < CLOCK_QUESTIONS) {
      const asked = Date.now();
      const seen = this.inbox.length;
      this.say({ t: "clock", c: asked });
      await this.until(() => this.inbox.slice(seen).some((m) => m.t === "clock"));
      const answer = this.inbox.slice(seen).find((m) => m.t === "clock");
      if (answer?.t === "clock") {
        answers.push({ asked, answered: Date.now(), server: answer.s });
      }
    }
    this.offset = clockOffset(answers);
  }

  propose(song = SONG): void {
    this.say({ t: "song", song });
  }

  /** Ready, with part and difficulty for those who sing; again to change them. */
  ready(part = 1, difficulty = 1, places = this.places): void {
    const singers = places.map((place) => ({ place, part, difficulty }));
    this.say({ t: "ready", round: this.room?.round?.round ?? 0, singers });
  }

  answer(t: "start" | "cancel" | "give_up"): void {
    this.say({ t, round: this.room?.round?.round ?? 0 });
  }

  /** The same score for each own singer who sings this song. */
  scores(score: number): { place: number; score: number }[] {
    const singing = this.room?.round?.singers.filter((singer) => singer.seat === this.seat) ?? [];
    return singing.map(({ place }) => ({ place, score }));
  }

  live(pos: number, score: number): void {
    this.n += 1;
    const pitch = Array.from({ length: 10 }, (_, i) => (i === 4 ? null : 120 + i));
    this.say({
      t: "live",
      round: this.room?.round?.round ?? 0,
      n: this.n,
      pos,
      state: "playing",
      singers: this.scores(score).map((s) => ({ ...s, phrases: [[this.n >> 3, 93]], pitch })),
    });
  }

  done(score: number): void {
    this.say({ t: "done", round: this.room?.round?.round ?? 0, singers: this.scores(score) });
  }

  /** Sings from the given position to the end, in step with the start time. */
  async sing(lengthMs: number, from = 0, everyMs = 500): Promise<void> {
    const at = (this.room?.round?.at ?? 0) - this.offset;
    const score = (pos: number) => Math.floor((9000 * pos) / lengthMs);
    for (let pos = from; pos < lengthMs; pos += everyMs) {
      await pause(at + pos - Date.now());
      if (this.closeCode !== undefined || this.room?.phase !== "singing") {
        return;
      }
      this.live(pos, score(pos));
    }
    await pause(at + lengthMs - Date.now());
    this.done(9000 + this.seat);
  }

  async until(condition: () => boolean, ms = 10_000): Promise<void> {
    const end = Date.now() + ms;
    while (!condition()) {
      const left = end - Date.now();
      if (left <= 0) {
        throw new Error(`waited in vain; last message: ${JSON.stringify(this.inbox.at(-1))}`);
      }
      await new Promise<void>((resolve) => {
        const done = () => {
          clearTimeout(timer);
          this.waiting.delete(done);
          resolve();
        };
        const timer = setTimeout(done, left);
        this.waiting.add(done);
      });
    }
  }

  count(t: ServerMessage["t"]): number {
    return this.inbox.filter((message) => message.t === t).length;
  }

  private read(text: string): void {
    const message = JSON.parse(text) as ServerMessage;
    this.inbox.push(message);
    switch (message.t) {
      case "welcome":
        this.code = message.code;
        this.seat = message.seat;
        this.secret = message.secret;
        this.n = message.n;
        break;
      case "room":
        if (message.round?.round !== this.room?.round?.round && message.phase === "preparing") {
          this.n = 0;
        }
        this.room = message;
        break;
      case "error":
        this.error = message;
        if (message.final) {
          // Don't wait for the server's end of the line: give the close frame a moment, then go.
          setTimeout(() => this.socket.terminate(), 200);
        }
        break;
      default:
        break;
    }
    this.wake();
  }

  private wake(): void {
    for (const done of [...this.waiting]) {
      done();
    }
  }
}

export function pause(ms: number): Promise<void> {
  return new Promise((resolve) => setTimeout(resolve, Math.max(0, ms)));
}
