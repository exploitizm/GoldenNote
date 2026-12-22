// GoldenNote - The phone page's clocks against simulated ones with a known offset and drift.
// Copyright (C) 2026 GoldenNote contributors
// SPDX-License-Identifier: GPL-3.0-or-later

const assert = require("node:assert/strict");
const {AudioClock, measureClock, noteName} = require("../../assets/phone/timing.js");

let seed = 5;
const random = () => (seed = (seed * 16807) % 2147483647) / 2147483647;

(async () => {
    // True time is the console's. The phone started later and runs 100 ppm fast (four times
    // what a bad phone does); its timer shows whole milliseconds, as Safari's does. Answers
    // take 2 to 30 ms each way, not the same there and back.
    let t = 5e6;
    const phone = () => Math.floor((t - 4.2e6) * 1.0001);
    const toConsole = p => p / 1.0001 + 4.2e6;
    const ask = async () => {
        t += 2 + 28 * random() ** 3;
        const answer = t;
        t += 2 + 28 * random() ** 3;
        return answer;
    };
    let worst = 0;
    for (let round = 0; round < 500; round++) {
        const {offset, rtt} = await measureClock(ask, phone);
        assert(rtt >= 3);
        for (let i = 0; i < 100; i++) { // ten seconds until the next measurement
            t += 100;
            const p = (t - 4.2e6) * 1.0001;
            worst = Math.max(worst, Math.abs(p + offset - toConsole(p)));
        }
    }
    // Half a round trip's unevenness is what a network can always hide.
    assert(worst < 12, "console time off by " + worst);

    // The same on a quiet home network: up to 1 ms uneven.
    worst = 0;
    const quiet = async () => {
        t += 1.5 + random();
        const answer = t;
        t += 1.5 + random();
        return answer;
    };
    for (let round = 0; round < 500; round++) {
        const {offset} = await measureClock(quiet, () => (t - 4.2e6) * 1.0001);
        t += 10000;
        const p = (t - 4.2e6) * 1.0001;
        worst = Math.max(worst, Math.abs(p + offset - toConsole(p)));
    }
    assert(worst < 2, "quiet network: off by " + worst);

    // Audio clock: 50 ppm slow, messages 0 to 8 ms late, for two minutes.
    const audio = new AudioClock();
    let error = 0;
    for (let i = 0; i < 12000; i++) {
        const true_ms = 1000 + i * 10;
        const late = 8 * random();
        const current = (true_ms + late - 1000) * .99995 / 1000;
        const stamp = audio.toPhone((true_ms - 1000) * .99995 / 1000, current, true_ms + late);
        if (i > 100) error = Math.max(error, Math.abs(stamp - true_ms));
    }
    assert(error < .5, "audio clock off by " + error);
    // Half a second of stopped audio is followed at once.
    assert(Math.abs(audio.toPhone(200, 200, 200700) - 200700) < .5);

    await assert.rejects(measureClock(async () => NaN, phone));
    assert.deepEqual([440, 261.6, 27.5, 0, NaN].map(noteName), ["A", "C", "A", "–", "–"]);
    console.log("clocks: quiet network worst", worst.toFixed(2), "ms, audio worst", error.toFixed(3), "ms");
})().catch(error => {
    console.error(error);
    process.exit(1);
});
