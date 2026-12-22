# GoldenNote - Four imitated phones calibrated in one go by the real server and measurement.
# Copyright (C) 2026 GoldenNote contributors
# SPDX-License-Identifier: GPL-3.0-or-later
"""Usage: pc_calibrate.py <program>. Real: the server with TLS, its thread, the audio thread's
clicks and the measurement. Imitated: the phones, the room and each phone's delay."""

import random
import sys
import threading

from pc_game import Game
from test_server import Phone
from this_pc import busy, console_ms, tell_when_it_fails

tell_when_it_fails()
DELAYS = (353, 180, 291, 412)
LOUD, NOISE = 2000000, 10000  # power * 1e8, as the page sends it
# The game judges a click 1120 ms after it left (RoundTrip::update); 200 ms for the way there.
WINDOW = 1120 - 200

game = Game(sys.argv[1], "--calibrate")
clicks, over = [], threading.Event()
in_time = [set() for _ in DELAYS]  # the clicks each phone heard and told of soon enough


def sing(index, phone):
    """Every 50 ms what the page would have measured since the last time."""
    noise = random.Random(index)
    start, upto = console_ms(), None
    for i in range(10000):
        now = console_ms()
        upto = upto or now
        batch = dict(seq=i, offset=0, rtt=1, notes=[[round(now - 5, 2), 0, -60]])
        tones, told = [], set()
        while upto < now - 5 and len(tones) < 120:
            since = [(upto - click - DELAYS[index], click) for click in clicks[-2:]]
            heard = [click for ms, click in since if 0 <= ms < 5]
            told.update(click for ms, click in since if 0 <= ms < 1)  # from its beginning
            echo = any(37 <= ms < 42 for ms, _ in since)
            power = LOUD if heard else LOUD * .6 if echo else noise.randint(NOISE // 2, NOISE)
            tones.append([round(upto, 2), int(power), .96 if heard else .15])
            upto += 1
        if tones:  # as the page: no empty list
            batch["tones"] = tones
        try:
            phone.send(batch)
        except OSError:
            return  # the game has its results, or they will show what is missing
        in_time[index].update(click for click in told if console_ms() < click + WINDOW)
        if over.wait(max(0, (start + (i + 1) * 50 - console_ms()) / 1000)):
            return


phones = [Phone(game.server) for _ in DELAYS]
threads = [threading.Thread(target=sing, args=pair, daemon=True) for pair in enumerate(phones)]
for thread in threads:
    thread.start()
results = []
while (words := game.line().split()) != ["done"]:
    if words[0] == "click":
        clicks.append(int(words[1]) / 1000)
    else:
        results.append([int(word) for word in words])
over.set()
for thread in threads:
    thread.join()
for phone in phones:
    phone.close()
print("Calibrated together:", ", ".join(
    f"{ms} ms for {DELAYS[phone]} ({good} of 11 clicks)" for phone, _, ms, good in results))
game.finish()
assert len(clicks) == 12, clicks
assert [r[0] for r in results] == [0, 1, 2, 3], results
for phone, state, ms, good in results:
    # The first click only wakes the TV up.
    could = len(in_time[phone] - {clicks[0]})
    assert state == 2 and abs(ms - DELAYS[phone]) <= 2 and good >= could, (
        f"phone {phone + 1} told of {could} of 11 clicks in time: {results}. {busy()}")
