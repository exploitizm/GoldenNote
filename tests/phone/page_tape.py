# GoldenNote - What a page in a browser heard and sent, to compare with what the PS5 got.
# Copyright (C) 2026 GoldenNote contributors
# SPDX-License-Identifier: GPL-3.0-or-later
"""On a busy PC Chromium's audio stumbles: sound is missing, and its audio clock stands still and
jumps. That is no fault of the page or the server, so they are not measured against an even tone
but against what the browser gave the page. The page itself stays as it is; a script beside it
writes down the notes from the audio thread, the clock's readings and every message sent."""

import json

from this_pc import console_ms

BEFORE = """
    window.tape = [];
    const send = WebSocket.prototype.send;
    WebSocket.prototype.send = function(text) {
        tape.push({sent: performance.now(), text});
        send.call(this, text);
    };
    const Node = AudioWorkletNode;
    window.AudioWorkletNode = class extends Node {
        constructor(...all) {
            super(...all);
            this.port.addEventListener("message", ({data}) => {
                if (!data.tone) tape.push({time: data[0] * 1000, hz: data[1], db: data[2]});
            });
        }
    };"""
AFTER = """() => {
    const toPhone = AudioClock.prototype.toPhone;
    AudioClock.prototype.toPhone = function(time, current, now) {
        const stamp = toPhone.call(this, time, current, now);
        Object.assign(tape.at(-1), {stamp, measured: now - current * 1000});
        return stamp;
    };
}"""


def true_offset(page):
    """How far the console's clock is ahead of the page's, and how wrong that can be (ms)."""
    best = None
    for _ in range(10):
        before = console_ms()
        inside = page.evaluate("() => performance.now()")
        after = console_ms()
        if not best or (after - before) / 2 < best[1]:
            best = (before + after) / 2 - inside, (after - before) / 2
    return best


class Tape:
    def __init__(self, page):
        # The microphone goes off first, so that this is all.
        self.lines = page.evaluate("() => { silence(); return tape; }")
        self.batches = []  # the messages with notes, and "left": when
        for line in self.lines:
            if "text" in line and "notes" in (message := json.loads(line["text"])):
                self.batches.append({**message, "left": line["sent"]})
        self.heard = [line for line in self.lines if "stamp" in line]

    def arriving(self):
        """What the PS5 keeps of it: (console ms, hz, db) of every note later than the one before,
        and the number of others."""
        notes, backwards, last = [], 0, 0
        for batch in self.batches:
            for time, hz, db in batch["notes"]:
                time += batch["offset"]
                if int(time * 1e6) <= last:
                    backwards += 1
                    continue
                last = int(time * 1e6)
                notes.append((time, hz, db))
        return notes, backwards

    def check_page(self):
        """The page sent everything it heard, in order, with the times its audio clock gave. Returns
        how many notes it gave up because more than twelve were waiting."""
        waiting, gave_up, first = [], 0, True
        for line in self.lines:
            if "stamp" in line:
                waiting.append([round(line["stamp"], 2), round(line["hz"], 2),
                                round(max(-120, line["db"]), 1)])
                if len(waiting) > 12:
                    waiting.pop(0)
                    gave_up += not first
            elif "text" in line and "notes" in (message := json.loads(line["text"])):
                notes = message["notes"]
                if first:  # what was heard before the clock was set isn't sent
                    waiting, first = waiting[-len(notes):], False
                assert len(notes) == len(waiting) and all(
                    abs(a - b) < .11 for sent, kept in zip(notes, waiting) for a, b in zip(sent, kept)
                ), f"the page heard {waiting} and sent {notes}"
                waiting = []
        for number, batch in enumerate(self.batches):
            assert batch["seq"] == number, f"batch {number} has number {batch['seq']}"
        self.check_stamps()
        return gave_up

    def check_stamps(self):
        """A note's time follows the audio clock, at most 20 ms behind, and only goes back when
        that clock did."""
        last = None
        for line in self.heard:
            behind = line["stamp"] - line["time"] - line["measured"]
            assert abs(behind) <= 20, f"a note's time is {behind:.1f} ms off the audio clock"
            if last and line["stamp"] <= last["stamp"]:
                moved = line["measured"] - (last["stamp"] - last["time"])
                assert moved < -20 or line["time"] <= last["time"], (
                    f"a note's time went back, but the audio clock moved by only {moved:.1f} ms")
            last = line

    def ages(self):
        """How old the notes were when they left (ms)."""
        return sorted(batch["left"] - note[0] for batch in self.batches for note in batch["notes"])
