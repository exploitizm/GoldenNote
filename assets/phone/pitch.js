// GoldenNote - Streaming YIN for AudioWorklet and the offline tone test.
// Copyright (C) 2026 GoldenNote contributors
// SPDX-License-Identifier: GPL-3.0-or-later

class Yin {
    constructor(rate) {
        this.rate = rate;
        this.d = Math.max(1, Math.round(rate / 16000));
        const r = rate / this.d;
        this.first = Math.max(2, Math.floor(r / 1100));
        this.last = Math.ceil(r / 70);
        this.length = Math.max(Math.round(.032 * r), 2 * (this.last + 1));
        this.hop = Math.round(.010 * r);
        this.remaining = this.length;
        this.window = new Float32Array(2 * this.length);
        this.diff = new Float64Array(this.last + 2);
        this.cmnd = new Float64Array(this.last + 2);
        this.pos = this.head = this.phase = 0;

        // Blackman-windowed sinc, cutoff 0.375 of the decimated rate.
        const half = this.d === 1 ? 0 : 11 * this.d;
        this.delay = (half + (this.length * this.d - 1) / 2) / rate;
        this.history = new Float32Array(2 * (2 * half + 1));
        this.filter = new Float32Array(2 * half + 1);
        let sum = 0;
        for (let i = -half; i <= half; ++i) {
            const a = Math.PI * i / (half || 1);
            const b = Math.PI * .75 * i / this.d;
            sum += this.filter[i + half] = (.42 + .5 * Math.cos(a) + .08 * Math.cos(2*a))
                * (i ? Math.sin(b) / b : 1);
        }
        for (let i = 0; i < this.filter.length; i++) this.filter[i] /= sum;
    }

    push(samples, start, emit) {
        const taps = this.filter.length;
        for (let i = 0; i < samples.length; ++i) {
            this.history[this.head] = this.history[this.head + taps] = samples[i];
            this.head = (this.head + 1) % taps;
            if (++this.phase < this.d) continue;
            this.phase = 0;
            let v = 0;
            for (let j = 0; j < taps; ++j) v += this.filter[j] * this.history[this.head + j];
            this.window[this.pos] = this.window[this.pos + this.length] = v;
            this.pos = (this.pos + 1) % this.length;
            if (--this.remaining) continue;
            this.remaining = this.hop;
            const begin = globalThis.performance?.now();
            const hz = this.analyse();
            emit([start + i / this.rate - this.delay, hz, this.db,
                begin == null ? null : performance.now() - begin]);
        }
    }

    analyse() {
        const {window: x, pos, length, first, last, diff, cmnd} = this;
        let power = 0;
        for (let j = pos; j < pos + length; j++) power += x[j] * x[j];
        this.db = 10 * Math.log10(Math.max(1e-12, power / length));
        if (this.db < -50) return 0;

        let sum = 0;
        for (let lag = 1; lag <= last + 1; lag++) {
            let delta = 0;
            for (let j = pos; j < pos + length - last - 1; j++) {
                const v = x[j] - x[j + lag];
                delta += v * v;
            }
            diff[lag] = delta;
            sum += delta;
            cmnd[lag] = sum ? delta * lag / sum : 1;
        }
        for (let k = first; k <= last; k++) {
            if (cmnd[k] >= .12) continue;
            while (k < last && cmnd[k+1] < cmnd[k]) ++k;
            const curvature = diff[k-1] + diff[k+1] - 2 * diff[k];
            const shift = curvature > 0 ? (diff[k-1] - diff[k+1]) / (2 * curvature) : 0;
            return this.rate / this.d / (k + Math.max(-.5, Math.min(.5, shift)));
        }
        return 0; // Only voiced pitches go on the wire.
    }
}

// During a requested measurement only, reduce each millisecond to energy and
// the fraction of power at 1 kHz across the last four cycles. No samples or phase leave here.
class Probe {
    constructor(rate) {
        this.rate = rate;
        this.history = [];
        this.n = this.ms = this.x = this.y = this.energy = 0;
    }
    push(samples, start, emit) {
        for (let i = 0; i < samples.length; ++i) {
            const angle = 2000 * Math.PI * this.n / this.rate;
            const v = samples[i];
            this.x += v * Math.cos(angle);
            this.y += v * Math.sin(angle);
            this.energy += v * v;
            if (++this.n < Math.round((this.ms + 1) * this.rate / 1000)) continue;
            const count = this.n - Math.round(this.ms++ * this.rate / 1000);
            this.history.push([this.x, this.y, this.energy, count]);
            this.x = this.y = this.energy = 0;
            if (this.history.length < 4) continue;
            let x = 0, y = 0, e = 0, size = 0;
            for (const [a, b, p, length] of this.history) {
                x += a; y += b; e += p; size += length;
            }
            const first = this.history.shift();
            emit({tone: [start + (i + 1 - size) / this.rate, Math.min(1, first[2] / first[3]),
                e ? Math.min(1, 2 * (x*x + y*y) / (size * e)) : 0]});
        }
    }
}

if (typeof registerProcessor === "function") {
    registerProcessor("singer", class extends AudioWorkletProcessor {
        constructor() {
            super();
            this.yin = new Yin(sampleRate);
            this.port.onmessage = e => this.probe = e.data ? new Probe(sampleRate) : null;
            this.emit = note => this.port.postMessage(note);
        }
        process(inputs) {
            const mono = inputs[0][0];
            if (mono && this.probe) this.probe.push(mono, currentTime, this.emit);
            if (mono) this.yin.push(mono, currentTime, this.emit);
            return true; // Output stays silent.
        }
    });
} else if (typeof module !== "undefined") {
    module.exports = Yin;
    module.exports.Probe = Probe;
}
