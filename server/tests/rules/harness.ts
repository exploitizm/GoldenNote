// GoldenNote - Imitated consoles around the bare room rules, with a clock the test turns.
// Copyright (C) 2026 GoldenNote contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// With `sleepy`, the room is thrown away after every single event and rebuilt from what the
// shell would have kept: the saved row and the attachment of the connection that acted.

import assert from "node:assert/strict";
import { randomBytes } from "node:crypto";
import { test } from "node:test";
import type { ServerMessage } from "../../src/messages.ts";
import { type Attachment, Room, type Rules } from "../../src/room.ts";

export const SONG = "0123456789abcdef0123456789abcdef";
export const CODE = "BCDFG";

type Kind = ServerMessage["t"];
type Of<K extends Kind> = Extract<ServerMessage, { t: K }>;

export class Console {
  readonly world: World;
  readonly id: number;
  readonly inbox: ServerMessage[] = [];
  closedWith: string | undefined;
  closeCode: number | undefined;
  seat = 0;
  secret = "";
  n = 0;

  constructor(world: World, id: number) {
    this.world = world;
    this.id = id;
  }

  raw(data: string | undefined): void {
    this.world.event(this.id, (room) => room.message(this.id, data, this.world.now));
  }

  say(message: object): void {
    this.raw(JSON.stringify(message));
  }

  hello(more: object = {}, singers = 1): this {
    this.say({
      t: "hello",
      protocol: 1,
      game: "1.2.0",
      scoring: 3,
      singers: Array.from({ length: singers }, (_, i) => ({ place: i + 1, name: [i, 7, 42] })),
      ...more,
    });
    const welcome = this.find("welcome");
    this.seat = welcome?.seat ?? 0;
    this.secret = welcome?.secret ?? "";
    this.n = welcome?.n ?? 0;
    return this;
  }

  /** The connection breaks without a word. */
  drop(): void {
    this.world.event(this.id, (room) => room.closed(this.id, this.world.now));
  }

  live(pos: number, score: number, more: object = {}): void {
    this.n += 1;
    this.say({
      t: "live",
      round: this.room.round?.round ?? 1,
      n: this.n,
      pos,
      state: "playing",
      singers: [{ place: 1, score, phrases: [[0, 88]], pitch: [10, null, 25] }],
      ...more,
    });
  }

  done(score: number): void {
    const round = this.room.round?.round ?? 0;
    this.say({ t: "done", round, singers: [{ place: 1, score }] });
  }

  /** Ready, with [part, difficulty] for each own singer in turn, or 1 and 1; null sits out. */
  ready(...choices: ([part: number, difficulty: number] | null)[]): void {
    const own = this.room.consoles.find((c) => c.seat === this.seat)?.singers ?? [];
    const singers = own.flatMap(({ place }, i) => {
      const choice = choices[i] === undefined ? [1, 1] : choices[i];
      return choice ? [{ place, part: choice[0], difficulty: choice[1] }] : [];
    });
    this.say({ t: "ready", round: this.room.round?.round ?? 1, singers });
  }

  find<K extends Kind>(kind: K): Of<K> | undefined {
    return this.inbox.findLast((message): message is Of<K> => message.t === kind);
  }

  all<K extends Kind>(kind: K): Of<K>[] {
    return this.inbox.filter((message): message is Of<K> => message.t === kind);
  }

  get room(): Of<"room"> {
    const room = this.find("room");
    assert.ok(room, "no room message yet");
    return room;
  }

  /** Everybody's choices as last heard: seat, place, part, difficulty. */
  get choices(): number[][] | undefined {
    const singers = this.room.round?.singers;
    return singers?.map((s) => [s.seat, s.place, s.part, s.difficulty]);
  }

  get error(): string | undefined {
    return this.find("error")?.code;
  }

  stateOf(seat: number): string | undefined {
    return this.room.consoles.find((c) => c.seat === seat)?.state;
  }
}

export class World {
  now = 1_800_000_000_000;
  room: Room;
  readonly consoles: Console[] = [];
  private readonly sleepy: boolean;
  private readonly rules: Rules;
  private saved = "";
  private readonly attachments = new Map<number, Attachment>();

  constructor(sleepy: boolean, minGame = "0.0.0") {
    this.sleepy = sleepy;
    this.rules = { random: (count) => randomBytes(count), minGame };
    this.room = Room.create(this.rules, CODE, this.now);
    this.saved = this.room.stored();
    this.room.needsSaving = false;
  }

  connect(): Console {
    const console = new Console(this, this.consoles.length + 1);
    this.consoles.push(console);
    this.event(console.id, (room) => {
      assert.equal(room.connect(this.now), console.id, "a number was used twice");
    });
    return console;
  }

  join(more: object = {}, singers = 1): Console {
    return this.connect().hello(more, singers);
  }

  back(lost: Console, more: object = {}): Console {
    return this.join({ back: { seat: lost.seat, secret: lost.secret }, ...more });
  }

  event(id: number, what: (room: Room) => void): void {
    what(this.room);
    for (const action of this.room.take()) {
      const console = this.consoles[action.to - 1];
      assert.ok(console && console.closedWith === undefined, "message to a closed connection");
      if (action.do === "send") {
        assert.ok(action.text.length < 4096, `message of ${action.text.length} characters`);
        console.inbox.push(JSON.parse(action.text) as ServerMessage);
      } else {
        console.closedWith = action.reason;
        console.closeCode = action.code;
        this.attachments.delete(action.to);
      }
    }
    if (this.room.needsSaving) {
      this.saved = this.room.stored();
      this.room.needsSaving = false;
    }
    const attachment = this.room.attachment(id);
    if (attachment) {
      const text = JSON.stringify(attachment);
      assert.ok(text.length < 1024, `attachment of ${text.length} characters`);
      this.attachments.set(id, JSON.parse(text) as Attachment);
    } else {
      this.attachments.delete(id);
    }
    if (this.sleepy && !this.room.ended) {
      const attachments = structuredClone([...this.attachments.values()]);
      this.room = Room.load(this.rules, this.saved, attachments, this.now);
      assert.equal(this.room.needsSaving, false, "a rebuilt room differs from the saved one");
    }
  }

  /** Time passes; timers go off when they are due, pings are answered by the provider. */
  wait(ms: number, quiet: Console[] = []): void {
    const end = this.now + ms;
    for (;;) {
      const next = this.room.wakeAt();
      const at = Math.min(end, Math.max(this.now, next ?? end));
      this.now = at;
      for (const console of this.consoles) {
        if (console.closedWith === undefined && !quiet.includes(console)) {
          this.room.heard(console.id, at);
        }
      }
      if (next === undefined || next > end) {
        return;
      }
      this.event(0, (room) => room.timer(at));
      const after = this.room.wakeAt();
      assert.ok(after === undefined || after > at, "a timer that goes off for ever");
    }
  }

  propose(host: Console, more: object = {}): void {
    host.say({ t: "song", song: SONG, ...more });
  }

  answer(consoles: Console[], t: "ready" | "have" | "start" | "cancel" | "give_up"): void {
    for (const console of consoles) {
      const round = console.room.round?.round ?? 0;
      if (t === "ready") {
        console.ready();
        continue;
      }
      console.say(t === "have" ? { t, round, have: true } : { t, round });
    }
  }

  /** Everybody is ready and the start time has come. */
  sing(consoles: Console[]): void {
    const [host] = consoles;
    assert.ok(host);
    this.propose(host);
    this.answer(consoles, "ready");
    assert.equal(host.room.phase, "singing");
    this.wait((host.room.round?.at ?? 0) - this.now);
  }
}

/** The same test with a room that stays in memory and one that never does. */
export function scenario(name: string, run: (world: World) => void, minGame?: string): void {
  test(name, () => run(new World(false, minGame)));
  test(`${name} (asleep after every event)`, () => run(new World(true, minGame)));
}
