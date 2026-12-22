# GoldenNote - Loopback duet with a silent third mic, a brief disconnect and a latecomer; then
# four phones at once.
# Copyright (C) 2026 GoldenNote contributors
# SPDX-License-Identifier: GPL-3.0-or-later
"""Usage: pc_sing.py [program]. Phones are imitated; the server, TLS and the scoring are real.
Every score is compared with what the notes are worth that were sent in time, so a PC that lets
the phones wait changes both. The phone that goes comes back when the game has missed it."""

import itertools
import sys
import time

from pc_game import Game, Sung
from test_server import Phone
from this_pc import busy, console_ms, tell_when_it_fails, watch

tell_when_it_fails()
program = sys.argv[1] if len(sys.argv) > 1 else "build/pc/smoke"


def wait_until(ms):
    time.sleep(max(0, (ms - console_ms()) / 1000))


def send(phone, batch, over_ms):
    """False if the song was over when the game hung up: it doesn't wait for a late phone."""
    try:
        phone.send(batch)
    except OSError:
        if console_ms() < over_ms:
            raise
        return False
    return True


SONG = [(500, 4500, 69)]  # as in pc_sing.hpp
DELAY = 280

game = Game(program)
server = game.server
phones = [Phone(server) for _ in range(3)]
sung = [Sung() for _ in range(3)]
began = None    # the song on the console's clock, as the game says
missed = False  # the game has seen that the first phone is gone
tones = []      # when how many calibration readings were sent
start = console_ms()
for i in itertools.count():
    if i == 20:
        phones.append(Phone(server))  # during the song: connected, but no place yet
    if i == 46:
        phones[0].close()
    if i >= 50 and not missed:
        missed = game.line(wait=False) == "away"
        if missed:
            phones[0] = Phone(server, identity=phones[0].identity)
            assert phones[0].singer == 1
    for n, phone in enumerate(phones):
        if n == 0 and i >= 46 and not missed:
            continue
        notes = [[round(start + 50 * i - j * 10, 2), 440 if n != 2 else 0, -30 if n != 2 else -120]
                 for j in range(5, 0, -1)]
        batch = dict(seq=i, offset=0, rtt=1, notes=notes)
        if n == 3:
            batch["tones"] = [[round(start + 50 * i - j, 2), 1000, .9] for j in range(50, 0, -1)]
            tones.append((console_ms(), 50))
        if send(phone, batch, (began or start) + 4900) and n < 3:
            sung[n].add(notes, console_ms())
    if began is None:
        began = game.number() / 1000
    elif i >= 50 and console_ms() > began + 4900:
        break
    wait_until(start + (i + 1) * 50)
assert missed, f"the game never missed the first phone. {busy(start)}"
a, b, silent, returned, readings = (game.number() for _ in range(5))
worth = [round(s.check(score, SONG, began, DELAY)) for s, score in zip(sung, (a, b, silent))]
# The game listens for them during the first three seconds.
in_time = sum(count for at, count in tones if at < began + 2900 - 2 * watch.worst(start))
print("PC scores", a, b, silent, "worth", *worth, "rejoined", returned, "calibration readings",
      readings, "at least", in_time)
assert silent == 0 and returned
assert 0 < in_time <= readings, f"{readings} readings of {in_time}. {busy(start)}"
# The latecomer was told that it isn't singing; the others kept their places.
while phones[3].message().get("waiting") != 1:
    pass
# Switched off and on twice in a row: the same port, another code. A port still in use would
# make it take the next one.
again = game.new_link()
assert again.host == server.host and again.code != server.code, (
    f"server did not return: port {server.target[1]}, then {again.target[1]}. {busy(start)}")
for phone in phones:
    phone.close()
game.finish()


# Four singers with different delays on the two parts of a duet. Every note is a quarter of the
# points. The first sings all, the second loses its connection for the third note, the third
# sings the first two, and the fourth gets only the last one right.
PITCHES = ((9, 12, 7, 9), (4, 2, 5, 0))
DELAYS = (120, 280, 200, 350)  # ms, as in pc_sing.hpp
EXPECTED = (10000, 7500, 5000, 2500)


def sing(singer, song_ms):
    """The frequency this singer sings at a moment of the song, 0 for none."""
    note, into = divmod(song_ms - 500, 1000)
    if not 0 <= note < 4 or into >= 750 or (singer == 2 and note > 1):
        return 0
    pitch = PITCHES[singer % 2][int(note)] + (3 if singer == 3 and note < 3 else 0)
    return round(440 * 2 ** ((pitch - 9) / 12), 2)


game = Game(program, PHONE_CROWD="1")
phones = [Phone(game.server) for _ in range(4)]
assert [phone.singer for phone in phones] == [1, 2, 3, 4]
for phone in phones:
    phone.send(dict(seq=0, offset=0, rtt=1, notes=[[round(console_ms(), 2), 0, -120]]))
start = game.number() / 1000
sung = [Sung() for _ in range(4)]
told = [0] * 4  # up to when, in ms of the song on the console
away = missed = False
for i in itertools.count(1):
    wait_until(start + i * 50)
    if i * 50 > 5100:  # the last note was heard; the game ends at about 5400
        break
    heard = i * 50 - DELAYS[1]
    missed = missed or away and game.line(wait=False) == "away"
    if not away and not missed and heard >= 2350:
        phones[1].close()
        away = True
    elif away and missed and heard >= 3350:
        phones[1] = Phone(game.server, identity=phones[1].identity, seq=i)
        assert phones[1].singer == 2
        away = False
        told[1] = min(i * 50, 3350 + DELAYS[1]) - 50
    for n, phone in enumerate(phones):
        if n == 1 and away:
            continue
        notes = []
        while told[n] + 10 <= i * 50 and len(notes) < 12:
            told[n] += 10
            hz = sing(n, told[n] - DELAYS[n])
            notes.append([round(start + told[n], 2), hz, -25 if hz else -120])
        if send(phone, dict(seq=i, offset=0, rtt=1, notes=notes), start + 5000):
            sung[n].add(notes, console_ms())
assert missed, f"the game never missed the second phone. {busy(start)}"
scores = [game.number() for _ in range(4)]
returned = game.number()
for n, (score, right) in enumerate(zip(scores, EXPECTED)):
    song = [(500 + 1000 * k, 1250 + 1000 * k, 60 + PITCHES[n % 2][k]) for k in range(4)]
    worth = sung[n].check(score, song, start, DELAYS[n])
    assert abs(worth - right) < 100, f"singer {n + 1} sent notes for {worth:.0f}, not {right}"
print("Four singers", *scores, "rejoined", returned)
assert returned, "the second phone did not come back"
for phone in phones:
    phone.close()
game.finish()
