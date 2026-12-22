# GoldenNote - Starts the game's phone test and says what score the notes it was sent are worth.
# Copyright (C) 2026 GoldenNote contributors
# SPDX-License-Identifier: GPL-3.0-or-later

import math
import os
import queue
import subprocess
import tempfile
import threading
from types import SimpleNamespace

from test_server import Phone
from this_pc import HANG, HOME, NET, busy, own_port


class Game:
    """The program, the lines it writes to its pipe, and where the phones find its server. It
    chooses among six ports of ours, as the real one does among its own."""

    def __init__(self, program, option="--phone-test", **environment):
        reader, writer = os.pipe()
        self.log = tempfile.TemporaryFile("w+")
        self.process = subprocess.Popen(
            [program, option, str(writer)], pass_fds=(writer,), stderr=self.log,
            env={**os.environ, "PHONE_HOME": HOME, "PHONE_PORT": str(own_port()), **environment})
        os.close(writer)
        self.lines = queue.Queue()
        threading.Thread(target=self.read, args=(os.fdopen(reader),), daemon=True).start()
        self.links = []
        self.server = self.new_link()

    def read(self, pipe):
        with pipe:
            for line in pipe:
                self.lines.put(line.strip())
        self.lines.put(None)

    def line(self, wait=True):
        """The next one; None if there is none yet and `wait` is off."""
        try:
            line = self.lines.get(wait, HANG if wait else None)
        except queue.Empty:
            if not wait:
                return None
            self.process.kill()
            raise AssertionError(f"the game says nothing any more\n{self.text()}") from None
        assert line is not None, f"the game ended early\n{self.text()}"
        return line

    def number(self):
        return int(self.line())

    def new_link(self):
        link = self.line()
        assert link.startswith("https://"), link
        self.links.append(link)
        host = link.split("/")[2]
        address, port = host.split(":")
        return SimpleNamespace(host=host, code=link[-8:], origin="https://" + host,
                               target=(address, int(port)))

    def text(self):
        self.log.seek(0)
        return self.log.read()

    def finish(self):
        code = self.process.wait(HANG)
        text = self.text()
        assert code == 0 and "Sanitizer" not in text, f"exit code {code}\n{text}"
        for secret in ("/?c=", "PRIVATE", NET, *(link[-8:] for link in self.links), *Phone.identities):
            assert secret not in text, "a secret is in the log"


class Sung:
    """What one phone sent: (when the note was heard, its frequency, when it left the phone), all
    in ms on the console's clock."""

    def __init__(self):
        self.notes = []

    def add(self, notes, sent_ms):
        self.notes += [(time, hz, sent_ms) for time, hz, *_ in notes]

    def points(self, song, start_ms, delay_ms, late_ms):
        """What docs/SCORING.md gives for it at Normal, every note being a line of its own. `song`:
        (from, to, MIDI number) of each note in ms. A note that left over `late_ms` after it was
        heard doesn't count."""
        length = sum(end - begin for begin, end, _ in song)
        points = 0
        for begin, end, midi in song:
            counted = begin + min(60, (end - begin) / 3)
            credit, last, covered = 0, -math.inf, counted
            for time, hz, sent in self.notes:
                if time <= last or sent - time > late_ms:
                    continue
                last = time
                # A note stands for 5 ms on either side of it, and no moment counts twice.
                at = time - start_ms - delay_ms
                sure, covered = max(at - 5, covered), max(min(at + 5, end), covered)
                if hz and covered > sure:
                    off = abs((69 + 12 * math.log2(hz / 440) - midi + 6) % 12 - 6)
                    credit += (covered - sure) * min(1, max(0, (1.5 - off) / .5))
            share = min(1, credit / (end - counted))
            accuracy = min(1, max(0, (share - .4) / .5))
            points += 9000 * share * (end - begin) / length + 1000 * accuracy / len(song)
        return points

    def check(self, score, song, start_ms, delay_ms):
        """The game waits 300 ms for what is on its way (SingSession), so what left within 200
        ms must count, and what left after 600 ms can't. 130 points are the 50 ms that may be
        lost with a connection."""
        low, high = (self.points(song, start_ms, delay_ms, late) for late in (200, 600))
        assert low - 130 < score < high + 130, (
            f"score {score} for notes worth {low:.0f} to {high:.0f}. {busy()}")
        return high
