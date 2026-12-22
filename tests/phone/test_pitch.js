// GoldenNote - Synthetic pitch and frame clock checks.
// Copyright (C) 2026 GoldenNote contributors
// SPDX-License-Identifier: GPL-3.0-or-later

const assert = require("node:assert/strict");
const Yin = require("../../assets/phone/pitch.js");
let worst = 0, count = 0, seed = 17;
for (const rate of [44100, 48000, 96000]) {
    for (let hz = -10; hz <= 1000; hz += 10) {
        if (hz > 0 && hz < 80) continue;
        const detector = new Yin(rate);
        const signal = Float32Array.from({length: rate / 5}, (_, i) =>
            hz < 0 ? (seed = (seed * 16807) % 2147483647) / 2147483647 - .5 :
                .4 * Math.sin(2 * Math.PI * i * hz / rate));
        let frames = 0;
        for (let i = 0; i < signal.length; i += 128) {
            detector.push(signal.subarray(i, i+128), i / rate, ([stamp, measured]) => {
                assert(Math.abs(stamp - (.0153 + frames++ * .010)) < .001);
                if (hz <= 0) return assert.equal(measured, 0);
                const cents = Math.abs(1200 * Math.log2(measured / hz));
                assert(cents <= 20, [rate, hz, measured, cents].join(" "));
                worst = Math.max(worst, cents);
                count++;
            });
        }
        assert.equal(frames, 17);
    }
}
console.log(count, "voiced frames, worst cents", worst);

for (const rate of [44100, 48000]) {
    const probe = new Yin.Probe(rate);
    const samples = Float32Array.from({length: rate / 2}, (_, i) =>
        i >= .28 * rate && i < .285 * rate ? .1 * Math.sin(2000 * Math.PI * i / rate) : 0);
    let heard = false;
    for (let i = 0; i < samples.length; i += 128)
        probe.push(samples.subarray(i, i+128), i / rate, ({tone: [time, power, purity]}) => {
            if (power > .003 && purity > .9) {
                assert(Math.abs(time - .28) < .002);
                heard = true;
            }
        });
    assert(heard);
}
