// GoldenNote - When a note was sung: the phone's audio clock, its own clock and the console's.
// Copyright (C) 2026 GoldenNote contributors
// SPDX-License-Identifier: GPL-3.0-or-later

// Audio time to phone time. Messages from the audio thread arrive a little late and
// unevenly; the audio clock runs evenly but drifts. So follow the difference slowly, and
// jump only when the audio really stood still.
class AudioClock {
    constructor() {
        this.anchor = null;
    }

    forget() {
        this.anchor = null;
    }

    // `time` is the note's audio time, `current` the audio time now (s), `now` the phone's (ms).
    toPhone(time, current, now) {
        const measured = now - current * 1000;
        this.anchor ??= measured;
        const shift = measured - this.anchor;
        this.anchor += Math.abs(shift) > 20 ? shift : shift * .1;
        return this.anchor + time * 1000;
    }
}

// How far the console's clock is ahead of the phone's (ms). Of seven questions the one
// answered fastest is best: the answer was made about halfway, and half the round trip is
// the most it can be wrong.
async function measureClock(ask, now, tries = 7) {
    let best = null;
    for (let i = 0; i < tries; i++) {
        const before = now();
        const server = await ask();
        const rtt = now() - before;
        if (!Number.isFinite(server)) throw Error("no time from the PS5");
        if (!best || rtt < best.rtt) best = {rtt, offset: server - before - rtt / 2};
    }
    return best;
}

function noteName(hz) {
    if (!(hz > 0)) return "–";
    const midi = Math.round(69 + 12 * Math.log2(hz / 440));
    return "C C♯ D D♯ E F F♯ G G♯ A A♯ B".split(" ")[midi % 12];
}

if (typeof module !== "undefined") module.exports = {AudioClock, measureClock, noteName};
