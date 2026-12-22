// GoldenNote - Tests of a room's rules: joining, songs, scores, dropping out, timeouts.
// Copyright (C) 2026 GoldenNote contributors
// SPDX-License-Identifier: GPL-3.0-or-later

import assert from "node:assert/strict";
import { test } from "node:test";
import * as limits from "../../src/limits.ts";
import { type Attachment, Room } from "../../src/room.ts";
import { type Console, SONG, scenario, World } from "./harness.ts";

scenario("the first console creates the room and is its host", (world) => {
  const a = world.join({}, 2);
  const welcome = a.find("welcome");
  assert.equal(welcome?.code, "BCDFG");
  assert.equal(welcome?.seat, 1);
  assert.match(a.secret, /^[0-9a-f]{32}$/);
  assert.equal(a.room.phase, "choosing");
  assert.equal(a.room.host, 1);
  assert.deepEqual(a.room.consoles[0]?.singers[1], { place: 2, name: [1, 7, 42] });
});

scenario("others join and everybody hears of it, but not of secrets", (world) => {
  const a = world.join();
  const b = world.join();
  assert.equal(b.seat, 2);
  assert.notEqual(a.secret, b.secret);
  assert.deepEqual(a.room, b.room);
  assert.equal(a.room.consoles.length, 2);
  assert.ok(!JSON.stringify([a.inbox, b.room]).includes(b.secret));
});

scenario("a fifth console and a ninth singer are refused", (world) => {
  const consoles = [world.join({}, 2), world.join({}, 2), world.join({}, 2)];
  const ninth = world.join({}, 3);
  assert.equal(ninth.error, "full");
  assert.equal(ninth.closeCode, 4007);
  consoles.push(world.join({}, 1));
  const fifth = world.join();
  assert.equal(fifth.closedWith, "full");
  assert.equal(consoles[0]?.room.consoles.length, 4);
});

scenario("connections without a hello are limited and hung up on", (world) => {
  const a = world.join();
  while (world.room.canConnect()) {
    world.connect();
  }
  assert.equal(world.consoles.length, limits.MAX_CONNECTIONS);
  world.wait(limits.HELLO_WAIT_MS);
  assert.equal(world.consoles[1]?.closedWith, "hello");
  assert.ok(world.room.canConnect());
  assert.equal(a.closedWith, undefined);
});

scenario("anything but a hello first is refused", (world) => {
  const a = world.connect();
  a.say({ t: "clock", c: 1 });
  assert.equal(a.closedWith, "hello");
  assert.ok(world.room.ended);
});

scenario("another protocol is told what fits, whatever else its hello holds", (world) => {
  world.join();
  const b = world.connect();
  b.say({ t: "hello", protocol: 2, surprise: true });
  assert.deepEqual(b.find("error"), {
    t: "error",
    code: "protocol",
    final: true,
    min: 1,
    max: 1,
  });
  assert.equal(b.closeCode, 4004);
});

scenario("another scoring version is refused and told which one", (world) => {
  world.join();
  const b = world.join({ scoring: 4 });
  assert.equal(b.closedWith, "scoring");
  assert.equal(b.find("error")?.min, 3);
});

scenario(
  "a game that is too old is refused",
  (world) => {
    const old = world.join({ game: "1.9.9" });
    assert.equal(old.closedWith, "game");
    assert.equal(old.find("error")?.min, "1.10.0");
  },
  "1.10.0",
);

scenario(
  "a game that is new enough may join",
  (world) => assert.equal(world.join({ game: "1.10.0" }).error, undefined),
  "1.10.0",
);

scenario("a whole song, from the proposal to the results and the next song", (world) => {
  const a = world.join();
  const b = world.join({}, 2);
  world.propose(a);
  assert.equal(b.room.phase, "preparing");
  assert.equal(b.room.round?.song, SONG);
  assert.deepEqual(b.choices, [], "nobody has chosen yet");
  assert.equal(a.stateOf(1), "have");
  assert.equal(a.stateOf(2), "asked");
  world.answer([b], "have");
  assert.equal(a.stateOf(2), "have");
  world.answer([a], "ready");
  assert.equal(a.room.phase, "preparing");
  world.answer([b], "ready");
  assert.equal(a.room.phase, "singing");
  assert.equal(a.room.round?.at, world.now + limits.START_LEAD_MS);
  world.wait(limits.START_LEAD_MS);

  for (let i = 1; i <= 20; ++i) {
    world.wait(500);
    a.live(i * 500, i * 10);
    b.live(i * 500 - 120, i * 20, {
      singers: [
        { place: 1, score: i * 20 },
        { place: 2, score: i * 5, phrases: [[i, 100]], pitch: [-30, null] },
      ],
    });
  }
  assert.equal(a.all("live").length, 20);
  assert.equal(b.all("live").length, 20);
  assert.deepEqual(a.find("live"), {
    t: "live",
    seat: 2,
    pos: 9880,
    state: "playing",
    singers: [
      { place: 1, score: 400, phrases: [], pitch: [] },
      { place: 2, score: 100, phrases: [[20, 100]], pitch: [-30, null] },
    ],
  });

  a.done(9000);
  assert.equal(b.stateOf(1), "done");
  assert.equal(b.room.phase, "singing");
  b.say({
    t: "done",
    round: 1,
    singers: [
      { place: 1, score: 500 },
      { place: 2, score: 101 },
    ],
  });
  assert.equal(a.room.phase, "choosing");
  assert.equal(a.room.last?.reason, "sung");
  assert.deepEqual(
    a.room.last?.singers.map((s) => [s.seat, s.place, s.score, s.done]),
    [
      [1, 1, 9000, true],
      [2, 1, 500, true],
      [2, 2, 101, true],
    ],
  );
  world.sing([a, b]);
  assert.equal(b.room.round?.round, 2);
  assert.equal(b.room.last, undefined);
});

scenario("only the host proposes, starts and cancels", (world) => {
  const a = world.join();
  const b = world.join();
  world.propose(b);
  assert.equal(b.error, "not_host");
  world.propose(a);
  b.inbox.pop();
  world.answer([b], "start");
  world.answer([b], "cancel");
  assert.equal(b.all("error").length, 3);
  assert.equal(a.room.phase, "preparing");
  world.answer([a], "cancel");
  assert.equal(b.room.phase, "choosing");
  assert.equal(b.room.last?.reason, "not_started");
  assert.deepEqual(b.room.last?.singers, []);
});

scenario("every console chooses for its own singers, and the results keep it", (world) => {
  const a = world.join();
  const b = world.join({}, 2);
  world.propose(a);
  b.ready([2, 0], [1, 2]);
  const ofB = [
    [2, 1, 2, 0],
    [2, 2, 1, 2],
  ];
  assert.deepEqual(a.choices, ofB, "seen as soon as they are made");
  assert.equal(a.stateOf(2), "ready");
  a.ready([3, 1]);
  assert.equal(a.room.phase, "singing");
  assert.deepEqual(b.choices, [[1, 1, 3, 1], ...ofB]);
  world.wait(limits.START_LEAD_MS);
  a.done(10);
  world.answer([b], "give_up");
  assert.deepEqual(
    a.room.last?.singers.map((s) => [s.seat, s.place, s.part, s.difficulty, s.name[0]]),
    [
      [1, 1, 3, 1, 0],
      [2, 1, 2, 0, 0],
      [2, 2, 1, 2, 1],
    ],
  );
});

scenario("choices can be changed until the start, not after it", (world) => {
  const a = world.join();
  const b = world.join({}, 2);
  world.propose(a);
  b.ready([1, 0], [1, 0]);
  b.ready([1, 0], [2, 0]);
  assert.deepEqual(a.choices, [
    [2, 1, 1, 0],
    [2, 2, 2, 0],
  ]);
  assert.equal(a.stateOf(2), "ready");
  // Saying the same again is no news and costs no saving.
  const heard = a.inbox.length;
  b.ready([1, 0], [2, 0]);
  assert.equal(a.inbox.length, heard);
  a.ready([1, 1]);
  assert.equal(a.room.phase, "singing");
  const atStart = a.choices;
  b.ready([9, 2], [9, 2]);
  assert.deepEqual(world.back(b).choices, atStart);
  assert.equal(b.error, "replaced");
});

scenario("the order in which singers are listed doesn't matter", (world) => {
  const a = world.join();
  const b = world.join({}, 2);
  world.propose(a);
  const singers = [
    { place: 2, part: 2, difficulty: 2 },
    { place: 1, part: 1, difficulty: 0 },
  ];
  b.say({ t: "ready", round: 1, singers });
  assert.deepEqual(a.choices, [
    [2, 1, 1, 0],
    [2, 2, 2, 2],
  ]);
});

scenario("a part for a singer the console doesn't have, or for nobody", (world) => {
  const a = world.join();
  const b = world.join({}, 2);
  world.propose(a);
  const choice = (place: number) => ({ place, part: 2, difficulty: 2 });
  const wrong = [[3], [1, 3], [1, 2, 3], [4]].map((places) => places.map(choice));
  for (const singers of wrong) {
    b.say({ t: "ready", round: 1, singers });
  }
  assert.deepEqual(
    b.all("error").map((e) => [e.code, e.final]),
    wrong.map(() => ["singers", false]),
  );
  assert.equal(a.stateOf(2), "asked");
  assert.deepEqual(a.choices, []);
  // A good choice stays when a bad one follows.
  b.ready([1, 0], [1, 0]);
  b.say({ t: "ready", round: 1, singers: wrong[0] });
  b.say({ t: "ready", round: 1, singers: [] });
  assert.equal(b.error, "format");
  assert.equal(a.stateOf(2), "ready");
  assert.deepEqual(a.choices, [
    [2, 1, 1, 0],
    [2, 2, 1, 0],
  ]);
});

/** The round's singers as seat and place. */
const singing = (console: Console) => console.room.round?.singers.map((s) => [s.seat, s.place]);

scenario("one of three sits out a song and is in again for the next", (world) => {
  const a = world.join();
  const b = world.join({}, 3);
  const everybody = a.room.consoles;
  world.propose(a);
  b.ready([2, 0], null, [1, 2]);
  assert.deepEqual(a.choices, [
    [2, 1, 2, 0],
    [2, 3, 1, 2],
  ]);
  a.ready();
  assert.equal(a.room.phase, "singing");
  assert.deepEqual(
    a.room.consoles.map((c) => c.singers),
    everybody.map((c) => c.singers),
    "seat and name stay",
  );
  world.wait(limits.START_LEAD_MS);
  const score = (place: number, points: number) => ({ place, score: points });
  b.live(0, 0, { singers: [score(1, 10), score(3, 30)] });
  assert.equal(a.all("live").length, 1);
  // Who doesn't sing sends nothing: such a message is dropped whole.
  b.live(0, 0, { singers: [score(1, 10), score(2, 20), score(3, 30)] });
  assert.equal(a.all("live").length, 1);
  a.done(5);
  b.say({ t: "done", round: 1, singers: [score(1, 100), score(2, 200), score(3, 300)] });
  assert.deepEqual(
    a.room.last?.singers.map((s) => [s.seat, s.place, s.name[0], s.score, s.done]),
    [
      [1, 1, 0, 5, true],
      [2, 1, 0, 100, true],
      [2, 3, 2, 300, true],
    ],
  );
  world.sing([a, b]);
  assert.deepEqual(singing(a), [
    [1, 1],
    [2, 1],
    [2, 2],
    [2, 3],
  ]);
});

scenario("who sits out can change until the start, also when nothing else does", (world) => {
  const a = world.join();
  const b = world.join({}, 3);
  world.propose(a);
  const tries: [Parameters<Console["ready"]>, number[]][] = [
    [[null, [1, 1], null], [2]],
    [
      [[1, 1], [1, 1], null],
      [1, 2],
    ],
    [[], [1, 2, 3]],
    [
      [null, [1, 1], [1, 1]],
      [2, 3],
    ],
    [[[1, 1], null, null], [1]],
  ];
  for (const [choices, places] of tries) {
    const heard = a.inbox.length;
    b.ready(...choices);
    assert.equal(b.error, undefined);
    assert.deepEqual(
      singing(a),
      places.map((place) => [2, place]),
    );
    b.ready(...choices);
    assert.equal(a.inbox.length, heard + 1, "the same again is no news");
  }
  a.ready();
  b.ready();
  assert.deepEqual(singing(b), [
    [1, 1],
    [2, 1],
  ]);
});

scenario("out in the middle of a song without one singer, and back again", (world) => {
  const a = world.join();
  const b = world.join({}, 2);
  world.propose(a);
  b.ready(null, [1, 2]);
  a.ready();
  world.wait(limits.START_LEAD_MS + 5_000);
  b.live(5_000, 0, { singers: [{ place: 2, score: 400 }] });
  b.drop();
  world.wait(40_000);
  const again = world.back(b, { singers: [1, 2, 3].map((place) => ({ place, name: [9, 9, 9] })) });
  assert.equal(again.seat, 2);
  assert.deepEqual(singing(again), [
    [1, 1],
    [2, 2],
  ]);
  assert.equal(again.room.consoles[1]?.singers.length, 2);
  again.live(45_000, 0, { singers: [{ place: 1, score: 1 }] });
  assert.equal(a.all("live").length, 1);
  again.live(45_000, 0, { singers: [{ place: 2, score: 900 }] });
  assert.equal(a.all("live").length, 2);
  a.done(1);
  again.say({ t: "done", round: 1, singers: [{ place: 2, score: 901 }] });
  assert.deepEqual(
    a.room.last?.singers.map((s) => [s.seat, s.place, s.score]),
    [
      [1, 1, 1],
      [2, 2, 901],
    ],
  );
});

scenario("nobody of a console wants to sing: it takes `ready` back and watches", (world) => {
  const a = world.join();
  const b = world.join({}, 2);
  world.propose(a);
  b.ready(null, [1, 1]);
  b.ready(null, null);
  assert.equal(b.error, "format", "a song without anybody isn't a choice");
  assert.deepEqual(singing(a), [[2, 2]]);
  world.answer([b], "give_up");
  assert.deepEqual(singing(a), []);
  world.answer([a], "ready");
  assert.equal(a.room.phase, "preparing");
  world.answer([a], "start");
  assert.equal(b.stateOf(2), "out");
  assert.deepEqual(singing(b), [[1, 1]]);
  world.wait(limits.START_LEAD_MS);
  a.live(0, 0);
  assert.equal(b.all("live").length, 1);
  a.done(7);
  assert.equal(b.room.last?.singers.length, 1);
  assert.equal(b.room.consoles[1]?.singers.length, 2);
  world.sing([a, b]);
  assert.equal(singing(b)?.length, 3);
});

scenario("whoever is no longer ready has no choice in the room either", (world) => {
  const a = world.join();
  const b = world.join();
  const c = world.join();
  world.propose(a);
  for (const spoil of [
    { t: "have", round: 1, have: false },
    { t: "have", round: 1, have: true },
    { t: "give_up", round: 1 },
  ]) {
    b.ready([2, 2]);
    assert.deepEqual(a.choices, [[2, 1, 2, 2]]);
    b.say(spoil);
    assert.deepEqual(a.choices, []);
  }
  b.ready([2, 2]);
  b.say({ t: "leave" });
  assert.deepEqual(a.choices, []);
  // A new song asks anew.
  c.ready([3, 0]);
  world.propose(a);
  assert.deepEqual(a.choices, []);
  assert.equal(a.stateOf(3), "asked");
});

scenario("joining and leaving don't disturb a proposal", (world) => {
  const a = world.join();
  const b = world.join();
  const early = world.join({}, 2);
  // The host's game knew nothing of the last one yet, or of one that has gone.
  world.propose(a);
  assert.equal(a.error, undefined);
  assert.equal(a.stateOf(3), "asked");
  b.ready([2, 0]);
  const newcomer = world.join();
  assert.equal(newcomer.room.phase, "preparing");
  assert.equal(newcomer.stateOf(4), "idle");
  assert.deepEqual(newcomer.choices, [[2, 1, 2, 0]], "it sees what the others chose");
  newcomer.ready([1, 2]);
  assert.equal(a.stateOf(4), "idle", "it sings the next one");
  early.say({ t: "leave" });
  assert.equal(a.room.phase, "preparing");
  assert.equal(a.room.round?.round, 1);
  a.ready([1, 1]);
  assert.equal(a.room.phase, "singing", "nobody waits for the newcomer");
  assert.deepEqual(a.choices, [
    [1, 1, 1, 1],
    [2, 1, 2, 0],
  ]);
});

scenario("a console that is away when a song is proposed may come back in time", (world) => {
  const a = world.join();
  const b = world.join();
  const c = world.join();
  b.drop();
  c.drop();
  world.propose(a);
  world.answer([a], "ready");
  assert.equal(a.room.phase, "preparing");
  const again = world.back(b);
  assert.equal(again.stateOf(2), "asked");
  again.ready([2, 2]);
  assert.equal(a.room.phase, "preparing");
  // The one still away isn't one of the slow ones.
  world.answer([a], "start");
  assert.equal(a.room.phase, "singing");
  assert.equal(a.stateOf(3), "out");
  assert.deepEqual(a.choices, [
    [1, 1, 1, 1],
    [2, 1, 2, 2],
  ]);
});

scenario("choices survive a lost connection", (world) => {
  const a = world.join();
  const b = world.join();
  world.propose(a);
  b.ready([2, 2]);
  b.drop();
  world.answer([a], "ready");
  assert.equal(a.room.phase, "preparing");
  world.wait(5_000);
  world.back(b);
  assert.equal(a.room.phase, "singing");
  assert.deepEqual(a.choices?.[1], [2, 1, 2, 2]);
});

scenario("a console without the song: the others wait, the host may go on without it", (world) => {
  const a = world.join();
  const b = world.join();
  const c = world.join();
  world.propose(a);
  b.say({ t: "have", round: 1, have: false });
  world.answer([a, c], "ready");
  assert.equal(a.stateOf(2), "missing");
  assert.equal(a.room.phase, "preparing");
  world.answer([a], "start");
  assert.equal(a.room.phase, "singing");
  assert.equal(a.stateOf(2), "out");
  assert.deepEqual(
    a.room.round?.singers.map((s) => s.seat),
    [1, 3],
  );
  // The one without a part still sees the others.
  world.wait(limits.START_LEAD_MS + 500);
  a.live(500, 10);
  assert.equal(b.all("live").length, 1);
  b.n = 0;
  b.live(500, 10);
  assert.equal(a.all("live").length, 0);
});

scenario("the host can propose another song instead", (world) => {
  const a = world.join();
  const b = world.join();
  world.propose(a);
  world.propose(a, { song: SONG.replaceAll("0", "f") });
  assert.equal(b.room.round?.round, 2);
  b.say({ t: "ready", round: 1, singers: [{ place: 1, part: 1, difficulty: 1 }] });
  assert.equal(b.stateOf(2), "asked");
  assert.equal(world.room.counts.late, 1);
});

scenario("the host starts without a slow console, but not too early", (world) => {
  const a = world.join();
  const b = world.join();
  world.propose(a);
  world.answer([b], "have");
  world.answer([a], "start");
  assert.equal(a.error, "not_ready");
  world.answer([a], "ready");
  world.wait(5_000);
  world.answer([a], "start");
  assert.deepEqual(a.find("error"), {
    t: "error",
    code: "early",
    final: false,
    wait: limits.SLOW_WAIT_MS - 5_000,
  });
  assert.equal(a.room.round?.early, world.now + limits.SLOW_WAIT_MS - 5_000);
  world.wait(limits.SLOW_WAIT_MS - 5_000);
  world.answer([a], "start");
  assert.equal(a.room.phase, "singing");
  assert.equal(b.stateOf(2), "out");
  world.propose(a);
  assert.equal(a.error, "phase");
});

scenario("a preparation that never ends is given up", (world) => {
  const a = world.join();
  world.join();
  world.propose(a);
  world.wait(limits.PREPARE_LIMIT_MS);
  assert.equal(a.room.phase, "choosing");
  assert.equal(a.room.last?.reason, "not_started");
});

scenario("pause and stall are passed on", (world) => {
  const a = world.join();
  const b = world.join();
  world.sing([a, b]);
  a.live(0, 0, { state: "stalled" });
  assert.equal(b.find("live")?.state, "stalled");
  world.wait(2_000);
  a.live(0, 0, { state: "paused" });
  assert.equal(b.find("live")?.state, "paused");
});

scenario("a console that gives up is not waited for", (world) => {
  const a = world.join();
  const b = world.join();
  world.sing([a, b]);
  world.wait(3_000);
  b.live(3_000, 300);
  world.answer([b], "give_up");
  assert.equal(a.stateOf(2), "gave_up");
  a.done(5_000);
  assert.equal(a.room.phase, "choosing");
  assert.deepEqual(
    a.room.last?.singers.map((s) => [s.score, s.done]),
    [
      [5_000, true],
      [300, false],
    ],
  );
});

scenario("late, repeated and impossible messages are dropped and counted", (world) => {
  const a = world.join();
  const b = world.join();
  world.propose(a);
  a.live(0, 0);
  world.answer([a, b], "ready");
  a.live(0, 0);
  assert.equal(world.room.counts.late, 2, "before the start");
  world.wait(limits.START_LEAD_MS + 10_000);
  a.live(10_000, 500);
  assert.equal(b.all("live").length, 1);
  a.say({ t: "live", round: 1, n: a.n, pos: 10_500, state: "playing", singers: [] });
  assert.equal(a.error, "format");
  a.n -= 1;
  a.live(10_500, 500);
  a.live(10_500, 499);
  a.live(10_000 - limits.POS_BACK_MS - 1, 500);
  a.live(10_000 + limits.POS_AHEAD_MS + 1, 500);
  a.live(10_500, 500, { singers: [{ place: 2, score: 1 }] });
  a.live(10_500, 500, { round: 7 });
  assert.equal(b.all("live").length, 1);
  assert.equal(world.room.counts.late, 8);
  world.wait(500);
  a.live(10_500, 510);
  assert.equal(b.all("live").length, 2);
});

scenario("a lost console keeps its place and returns between songs", (world) => {
  const a = world.join();
  const b = world.join();
  b.drop();
  assert.equal(a.room.consoles[1]?.online, false);
  world.wait(limits.RETURN_WAIT_MS - 1);
  const again = world.back(b);
  assert.equal(again.seat, 2);
  assert.equal(again.secret, b.secret);
  assert.equal(a.room.consoles[1]?.online, true);
  again.drop();
  world.wait(limits.RETURN_WAIT_MS);
  assert.equal(a.room.consoles.length, 1);
  assert.equal(world.back(b).closedWith, "back");
  assert.equal(world.join().seat, 2);
});

scenario("a wrong secret takes nobody's place", (world) => {
  const a = world.join();
  const b = world.join({ back: { seat: 1, secret: "0".repeat(32) } });
  assert.equal(b.closedWith, "back");
  assert.equal(a.closedWith, undefined);
});

scenario("a second connection with the secret replaces the first", (world) => {
  const a = world.join();
  const b = world.join();
  const again = world.back(b);
  assert.equal(b.closedWith, "replaced");
  assert.equal(again.seat, 2);
  b.drop();
  assert.equal(a.room.consoles[1]?.online, true);
  // Between songs this is how singers change, but not beyond what fits.
  const two = [1, 2].map((place) => ({ place, name: [0, 0, place] }));
  const more = world.back(b, { singers: two });
  assert.equal(more.closedWith, undefined);
  assert.equal(a.room.consoles[1]?.singers.length, 2);
});

scenario("the late end of an older connection doesn't touch the newer one", (world) => {
  const a = world.join();
  let b = world.join();
  for (const how of ["replaced", "too_big", "malformed"]) {
    const old = b;
    if (how === "too_big") {
      old.raw("x".repeat(limits.MAX_MESSAGE_CHARS + 1));
    } else if (how === "malformed") {
      for (let i = 0; i <= limits.MAX_MALFORMED; ++i) {
        old.raw("{");
      }
    }
    b = world.back(old);
    assert.equal(old.closedWith, how);
    old.raw('{"t":"leave"}');
    old.drop();
    old.drop();
    assert.equal(a.room.consoles[1]?.online, true, how);
    b.say({ t: "clock", c: 1 });
    assert.ok(b.find("clock"), how);
  }
  // Nor does it when somebody else has the seat since.
  b.say({ t: "leave" });
  const c = world.join();
  assert.equal(c.seat, b.seat);
  b.drop();
  assert.equal(a.room.consoles[1]?.online, true);
  assert.equal(c.closedWith, undefined);
});

test("a rebuilt room that still finds an old connection counts only the newer one", () => {
  for (const turn of [(list: Attachment[]) => list, (list: Attachment[]) => list.toReversed()]) {
    const world = new World(false);
    const a = world.join();
    const b = world.join();
    const old = world.room.attachment(b.id);
    const again = world.back(b);
    const kept = [world.room.attachment(a.id), old, world.room.attachment(again.id)];
    const attachments = turn(structuredClone(kept.filter((x) => x !== undefined)));
    assert.equal(attachments.length, 3);
    const rules = { random: (count: number) => new Uint8Array(count), minGame: "0.0.0" };
    const room = Room.load(rules, world.room.stored(), attachments, world.now);
    room.closed(b.id, world.now);
    assert.deepEqual(room.take(), []);
    assert.equal(room.needsSaving, false);
    room.message(again.id, '{"t":"clock","c":1}', world.now);
    assert.equal(room.take().length, 1);
    assert.equal(room.connect(world.now), again.id + 1);
  }
});

test("a number isn't given out again, even if the row with it was never saved", () => {
  const world = new World(false);
  world.join();
  const before = world.room.stored();
  const b = world.join();
  const kept = world.room.attachment(b.id);
  assert.ok(kept);
  const rules = { random: (count: number) => new Uint8Array(count), minGame: "0.0.0" };
  assert.equal(Room.load(rules, before, [kept], world.now).connect(world.now), b.id + 1);
});

scenario("out in the middle of a song and back again", (world) => {
  const a = world.join();
  const b = world.join();
  world.sing([a, b]);
  world.wait(5_000);
  a.live(5_000, 100);
  b.live(5_000, 400);
  b.drop();
  assert.equal(a.stateOf(2), "singing");
  // Far longer than between songs: a place in a running song is kept.
  for (let i = 1; i <= 120; ++i) {
    world.wait(1_000);
    a.live(5_000 + i * 1_000, 100 + i);
  }
  const again = world.back(b, { singers: [{ place: 3, name: [9, 9, 9] }] });
  assert.equal(again.find("welcome")?.n, 1);
  assert.equal(again.room.phase, "singing");
  assert.equal(again.room.round?.at, a.room.round?.at);
  assert.equal(a.room.consoles[1]?.singers[0]?.place, 1, "singers stay during a song");
  // The game was started anew there: lower score, another position.
  again.live(125_000, 50);
  assert.equal(a.find("live")?.seat, 2);
  a.done(7_000);
  again.done(60);
  assert.deepEqual(
    a.room.last?.singers.map((s) => s.score),
    [7_000, 60],
  );
});

scenario("a console that stays away doesn't hold up the results", (world) => {
  const a = world.join();
  const b = world.join();
  world.sing([a, b]);
  world.wait(1_000);
  b.live(1_000, 250);
  b.drop();
  world.wait(limits.LOST_IN_SONG_MS - 5_000);
  a.done(8_000);
  assert.equal(a.room.phase, "singing");
  world.wait(5_000);
  assert.equal(a.room.phase, "choosing");
  assert.deepEqual(
    a.room.last?.singers.map((s) => [s.score, s.done]),
    [
      [8_000, true],
      [250, false],
    ],
  );
  assert.equal(world.back(b).room.last?.singers.length, 2);
});

scenario("after the first is done the others have a minute", (world) => {
  const a = world.join();
  const b = world.join();
  world.sing([a, b]);
  a.done(8_000);
  world.wait(limits.END_WAIT_MS - 1);
  assert.equal(a.room.phase, "singing");
  b.live(50_000, 300);
  world.wait(1);
  assert.equal(b.room.last?.reason, "time");
  assert.equal(b.room.last?.singers[1]?.score, 300);
});

scenario("the host can stop a song", (world) => {
  const a = world.join();
  const b = world.join();
  world.sing([a, b]);
  b.live(0, 10);
  world.answer([a], "cancel");
  assert.equal(b.room.last?.reason, "stopped");
  assert.equal(b.room.last?.singers[1]?.score, 10);
});

scenario("no song lasts for ever", (world) => {
  const a = world.join();
  const b = world.join();
  world.sing([a, b]);
  for (let i = 1; i <= 21; ++i) {
    world.wait(60_000);
  }
  assert.equal(a.room.last?.reason, "time");
});

scenario("the next console becomes host when the host leaves", (world) => {
  const a = world.join();
  const b = world.join();
  const c = world.join();
  a.say({ t: "leave" });
  assert.equal(a.closeCode, 4014);
  assert.equal(b.room.host, 2);
  assert.equal(world.back(a).closedWith, "back", "left is left");
  world.propose(b);
  assert.equal(c.room.phase, "preparing");
});

for (const phase of ["choosing", "preparing"]) {
  scenario(`a host who is away for 19 s while ${phase} stays host`, (world) => {
    const a = world.join();
    const b = world.join();
    if (phase === "preparing") {
      world.propose(a);
    }
    a.drop();
    world.wait(19_000);
    assert.equal(b.room.host, 1);
    const again = world.back(a);
    world.wait(60_000);
    assert.equal(again.room.host, 1);
    assert.equal(again.room.phase, phase);
    world.propose(again);
    assert.equal(again.error, undefined);
  });

  scenario(`a host who is away for 21 s while ${phase} has passed the role on`, (world) => {
    const a = world.join();
    const b = world.join();
    const c = world.join();
    if (phase === "preparing") {
      world.propose(a);
      b.ready([2, 0]);
    }
    a.drop();
    world.wait(limits.HOST_WAIT_MS - 1);
    assert.equal(c.room.host, 1);
    world.wait(1_001);
    assert.equal(c.room.host, 2);
    assert.equal(c.room.phase, phase, "the proposal stands");
    assert.equal(c.room.consoles[0]?.online, false, "the seat is kept");
    const again = world.back(a);
    assert.equal(again.seat, 1);
    assert.equal(again.room.host, 2, "it doesn't get the role back");
    world.answer([again], "cancel");
    world.propose(again);
    assert.equal(again.error, "not_host");
    world.wait(30_000);
    assert.equal(again.room.host, 2);
    if (phase === "preparing") {
      assert.equal(again.stateOf(1), "have");
      world.answer([again, c], "ready");
      assert.equal(b.room.phase, "singing");
    }
  });
}

scenario("the new host starts without the old one, whose seat is kept for 90 s", (world) => {
  const a = world.join();
  const b = world.join();
  world.propose(a);
  world.answer([b], "ready");
  a.drop();
  world.wait(limits.HOST_WAIT_MS);
  assert.equal(b.room.host, 2);
  world.answer([b], "start");
  assert.equal(b.room.phase, "singing");
  assert.equal(b.stateOf(1), "out");
  world.wait(limits.RETURN_WAIT_MS - limits.HOST_WAIT_MS - 1);
  assert.equal(b.room.consoles.length, 2);
  world.wait(1);
  assert.equal(b.room.consoles.length, 1);
});

scenario("during a song the host keeps the role, however long it is away", (world) => {
  const a = world.join();
  const b = world.join();
  world.sing([a, b]);
  a.drop();
  world.wait(25_000);
  assert.equal(b.room.host, 1);
  const again = world.back(a);
  assert.equal(again.room.host, 1);
  again.drop();
  world.wait(25_000);
  assert.equal(b.room.host, 1);
  // Once the song is over nobody has to wait for a host who has long been away.
  b.done(100);
  world.wait(limits.LOST_IN_SONG_MS);
  assert.equal(b.room.phase, "choosing");
  assert.equal(b.room.host, 2);
  assert.equal(b.room.consoles.length, 2);
});

scenario("with nobody there the role waits for whoever comes first", (world) => {
  const a = world.join();
  const b = world.join();
  a.drop();
  b.drop();
  world.wait(50_000);
  const first = world.back(b);
  assert.equal(first.room.host, 2);
  const alone = world.back(a);
  assert.equal(alone.room.host, 2);
  first.drop();
  alone.drop();
  world.wait(50_000);
  assert.equal(world.back(first).room.host, 2, "nobody took it");
});

scenario("the role goes to the lowest seat that is online", (world) => {
  const a = world.join();
  const b = world.join();
  const c = world.join();
  b.drop();
  world.wait(5_000);
  a.drop();
  world.wait(limits.HOST_WAIT_MS);
  assert.equal(c.room.host, 3);
});

scenario("leaving during a song keeps the score and frees the seat afterwards", (world) => {
  const a = world.join();
  const b = world.join();
  world.sing([a, b]);
  world.wait(1_000);
  b.live(1_000, 70);
  b.say({ t: "leave" });
  const c = world.join();
  assert.equal(c.seat, 3, "seat 2 still belongs to a score");
  assert.equal(c.stateOf(3), "idle");
  a.done(100);
  assert.equal(c.room.last?.singers[1]?.score, 70);
  assert.equal(world.join().seat, 2);
});

scenario("leaving while a song is prepared doesn't hold up the others", (world) => {
  const a = world.join();
  const b = world.join();
  world.propose(a);
  world.answer([a], "ready");
  b.say({ t: "leave" });
  assert.equal(a.room.phase, "singing");
  assert.equal(a.room.round?.singers.length, 1);
});

scenario("whoever joins during a song watches and sings the next one", (world) => {
  const a = world.join();
  world.sing([a]);
  const b = world.join();
  assert.equal(b.room.phase, "singing");
  assert.equal(b.stateOf(b.seat), "idle");
  world.answer([b], "ready");
  world.answer([b], "give_up");
  assert.equal(b.stateOf(b.seat), "idle");
  a.live(0, 0);
  assert.equal(b.all("live").length, 1);
  a.done(1);
  world.sing([a, b]);
  assert.equal(b.stateOf(b.seat), "singing");
});

scenario("a dead connection is noticed when others wait for it", (world) => {
  const a = world.join();
  const b = world.join();
  world.wait(limits.SILENT_MS * 3, [b]);
  assert.equal(b.closedWith, undefined, "between songs it does no harm");
  world.propose(a);
  assert.equal(b.closedWith, "silent");
  assert.equal(a.room.consoles[1]?.online, false);
});

scenario("an empty room ends, at once or after the return time", (world) => {
  const a = world.join();
  const b = world.join();
  a.say({ t: "leave" });
  b.drop();
  assert.equal(world.room.ended, false);
  world.wait(limits.RETURN_WAIT_MS);
  assert.ok(world.room.ended);
  assert.equal(world.room.wakeAt(), undefined);
});

scenario("a room nobody uses ends", (world) => {
  const a = world.join();
  world.wait(limits.IDLE_LIMIT_MS - 1);
  a.say({ t: "clock", c: 5 });
  world.wait(limits.IDLE_LIMIT_MS - 1);
  assert.equal(world.room.ended, false);
  world.wait(1);
  assert.equal(a.closedWith, "idle");
  assert.ok(world.room.ended);
});

scenario("the clock answers with the server's time", (world) => {
  const a = world.join();
  a.say({ t: "clock", c: 123 });
  assert.deepEqual(a.find("clock"), { t: "clock", c: 123, s: world.now });
  a.say({ t: "ping" });
  assert.ok(a.find("pong"));
});

scenario("a connection that talks too fast is first ignored, then closed", (world) => {
  const a = world.join();
  for (let i = 0; i < limits.RATE_BURST + 20; ++i) {
    a.say({ t: "clock", c: i });
  }
  assert.equal(a.all("clock").length, limits.RATE_BURST - 1);
  world.wait(1_000);
  a.say({ t: "clock", c: 0 });
  assert.equal(a.all("clock").length, limits.RATE_BURST);
  for (let i = 0; i < limits.MAX_TOO_FAST + limits.RATE_PER_S; ++i) {
    if (!a.closedWith) {
      a.say({ t: "clock", c: i });
    }
  }
  assert.equal(a.closedWith, "too_fast");
});

scenario("oversized messages close the connection, malformed ones after a few", (world) => {
  const a = world.join();
  const b = world.join();
  b.raw(`{"t":"ping"${" ".repeat(limits.MAX_MESSAGE_CHARS)}}`);
  assert.equal(b.closedWith, "too_big");
  a.raw(undefined);
  a.raw("{");
  a.raw("null");
  a.say({ t: "nothing" });
  a.hello();
  assert.equal(a.closedWith, undefined);
  assert.equal(a.all("error").length, limits.MAX_MALFORMED);
  a.say([]);
  assert.equal(a.closedWith, "malformed");
});

test("after a crash of the server everybody can come back to their places", () => {
  const world = new World(false);
  const a = world.join();
  const b = world.join();
  world.sing([a, b]);
  const { seat, secret } = b;
  const rules = { random: (count: number) => new Uint8Array(count), minGame: "0.0.0" };
  const room = Room.load(rules, world.room.stored(), [], world.now);
  assert.ok(room.needsSaving);
  const id = room.connect(world.now);
  assert.equal(id, 3);
  const hello = {
    protocol: 1,
    game: "1.0.0",
    scoring: 3,
    singers: [{ place: 1, name: [0, 0, 0] }],
  };
  room.message(id, JSON.stringify({ t: "hello", ...hello, back: { seat, secret } }), world.now);
  const sent = room.take().map((action) => (action.do === "send" ? action.text : ""));
  assert.match(sent[0] ?? "", /"welcome".*"seat":2/);
  assert.match(sent[1] ?? "", /"singing".*"online":false.*"online":true/);
});

/** A small repeatable generator, so that a failure can be repeated. */
function dice(seed: number): (sides: number) => number {
  let state = seed;
  return (sides) => {
    state = (Math.imul(state, 1_103_515_245) + 12_345) >>> 0;
    return (state >>> 8) % sides;
  };
}

function checkRoom(world: World): void {
  for (const console of world.consoles) {
    const room = console.closedWith === undefined ? console.find("room") : undefined;
    if (room) {
      const singers = room.consoles.reduce((sum, c) => sum + c.singers.length, 0);
      assert.ok(room.consoles.length <= limits.MAX_CONSOLES && singers <= limits.MAX_SINGERS);
      assert.ok(room.consoles.some((c) => c.seat === room.host));
      assert.equal(room.phase === "choosing", room.round === undefined);
      if (room.phase === "preparing") {
        const ready = room.consoles.filter((c) => c.state === "ready");
        assert.deepEqual(
          [...new Set(room.round?.singers.map((s) => s.seat))],
          ready.map((c) => c.seat),
          "choices of exactly those who are ready",
        );
      }
      const order = room.round?.singers.map((s) => s.seat * 10 + s.place) ?? [];
      assert.deepEqual(
        order,
        [...new Set(order)].sort((x, y) => x - y),
      );
      for (const { seat, place } of room.round?.singers ?? []) {
        // Somebody who has left since keeps the place in the song, but is no console any more.
        const own = room.consoles.find((c) => c.seat === seat)?.singers;
        assert.ok(!own || own.some((s) => s.place === place), "a singer nobody has");
      }
    }
  }
}

scenario("ten thousand random steps break nothing", (world) => {
  const roll = dice(41);
  const kinds = ["have", "ready", "start", "cancel", "live", "done", "give_up", "leave", "song"];
  for (let step = 0; step < 10_000 && !world.room.ended; ++step) {
    const open = world.consoles.filter((c) => c.closedWith === undefined);
    const console = open[roll(open.length)];
    const dice20 = roll(20);
    if (!console || (dice20 === 0 && world.room.canConnect())) {
      world.join({}, 1 + roll(3));
    } else if (dice20 === 1 && console.secret) {
      console.drop();
      console.closedWith = "dropped";
      world.back(console);
    } else if (dice20 < 5) {
      world.wait(roll(15_000));
    } else if (dice20 < 8) {
      world.propose(open.find((c) => c.seat === c.find("room")?.host) ?? console);
    } else if (dice20 < 9) {
      console.raw(JSON.stringify({ t: kinds[roll(9)], round: roll(3) }).slice(0, roll(40)));
    } else if (console.find("room")) {
      const round = console.room.round?.round ?? 1;
      const t = kinds[roll(roll(50) === 0 ? 8 : 4) + (roll(2) ? 0 : 4)] ?? "live";
      if (t === "live") {
        console.live(roll(20_000), roll(limits.MAX_SCORE));
      } else if (t === "done") {
        console.done(roll(limits.MAX_SCORE));
      } else if (t === "ready") {
        const choose = () => (roll(3) ? ([1 + roll(2), roll(3)] as [number, number]) : null);
        console.ready(choose(), choose(), choose());
      } else {
        console.say(t === "have" ? { t, round, have: roll(3) > 0 } : { t, round });
      }
    }
    checkRoom(world);
  }
});
