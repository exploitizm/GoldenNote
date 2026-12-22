#!/usr/bin/env python3
# GoldenNote - Online rooms played by two and three game windows on this PC.
# Copyright (C) 2026 GoldenNote contributors
# SPDX-License-Identifier: GPL-3.0-or-later
"""The real game without a visible window, hands-free (pc_online.hpp). Part of `make test-online`;
alone, after PC_TEST=1 bash tools/build-pc.sh:

    python3 tests/online/run_pc_online.py [scenario]..."""

import json
import os
import subprocess
import sys
import threading
import time
from pathlib import Path

from lab import PATIENCE, ROOT, Client, Relay, RoomServer, all_well, run

SMOKE_BIN = Path(os.environ.get("SMOKE_BIN", str(ROOT / "build" / "pc" / "smoke")))
# A window gives up by itself first, so that its last words are a report and not a signal.
WINDOW_LIMIT = 2 * PATIENCE
# Consoles start a song this close together, ms.
START_LIMIT = 50


def make_extended_songs(songs_dir: Path) -> None:
    # Song 1: ~42 s, for a 20 s outage in the middle, time to return and to sing on, and a
    # second outage over the last note.
    # UltraStar beat duration = 15 / BPM seconds. At BPM=60: 1 beat = 0.25 s -> 166 beats = 42.0 s.
    notes1 = []
    for i in range(41):
        beat = i * 4
        notes1.append(f": {beat} 3 0 la\n")
        if i % 4 == 3:
            notes1.append(f"- {beat + 3}\n")
    songs = [
        ("Alpha Long", "Test Band", "PKext000001", 60, "".join(notes1)),
        ("Beta Short", "Test Band", "PKext000002", 240, ": 0 4 0 One\n: 6 4 0 two\n- 12\n: 14 4 0 three\n: 20 4 0 four\n"),
    ]
    for title, artist, vid, bpm, notes in songs:
        folder = songs_dir / f"{artist} - {title}"
        folder.mkdir(parents=True, exist_ok=True)
        chart = (
            f"#TITLE:{title}\n"
            f"#ARTIST:{artist}\n"
            f"#LANGUAGE:English\n"
            f"#BPM:{bpm}\n"
            f"#GAP:500\n"
            f"#VIDEO:v={vid}\n"
            f"{notes}"
            f"E\n"
        )
        (folder / "song.txt").write_text(chart, encoding="utf-8")


def make_test_songs(songs_dir: Path) -> None:
    songs = [
        ("Alpha Dawn", "Test Band", "PKonline001", ": 0 4 0 One\n: 6 4 0 two\n- 12\n: 14 4 0 three\n: 20 4 0 four\n"),
        ("Beta Noon", "Test Band", "PKonline002", ": 0 6 0 Sun\n: 8 4 0 rise\n- 14\n: 16 6 0 bright\n"),
        ("Gamma Dusk", "Test Band", "PKonline003", ": 0 4 0 Night\n: 6 6 0 fall\n- 14\n: 16 4 0 calm\n"),
    ]
    for title, artist, vid, notes in songs:
        folder = songs_dir / f"{artist} - {title}"
        folder.mkdir(parents=True, exist_ok=True)
        chart = (
            f"#TITLE:{title}\n"
            f"#ARTIST:{artist}\n"
            f"#LANGUAGE:English\n"
            f"#BPM:240\n"
            f"#GAP:500\n"
            f"#VIDEO:v={vid}\n"
            f"{notes}"
            f"E\n"
        )
        (folder / "song.txt").write_text(chart, encoding="utf-8")


def window(role, songs, data, report, server="", code_file=None, extra=(), transport="", voice="",
           binary=None):
    env = dict(os.environ, ONLINE_TEST_LIMIT_S=str(WINDOW_LIMIT))
    if transport:
        env["ONLINE_WS_TRANSPORT"] = transport
    if voice:
        env["ONLINE_TEST_VOICE"] = voice
    env.setdefault("SDL_VIDEODRIVER", "offscreen")
    env.setdefault("SDL_AUDIODRIVER", "dummy")
    env.setdefault("LIBGL_ALWAYS_SOFTWARE", "1")
    command = [binary or SMOKE_BIN, "--songs", songs, "--data", data, "--online-role", role, "--online-report", report]
    if server:
        command += ["--online-server", server]
    if code_file:
        command += ["--online-code-file", code_file]
    return Client(role, [*command, *extra], env)


def read(report):
    result = json.loads(report.read_text(encoding="utf-8"))
    assert result["ok"], f"{report.name}: {result}"
    return result


class Offline:
    """The same three songs without a room. All who want to compare with it share one run."""

    def __init__(self):
        self.lock = threading.Lock()
        self.result = None

    def get(self, folder):
        with self.lock:
            if self.result is None:
                songs = folder / "offline_songs"
                make_test_songs(songs)
                report = folder / "offline.json"
                all_well([window("offline", songs, folder / "offline_data", report)], WINDOW_LIMIT + 30)
                self.result = read(report)
            return self.result


offline = Offline()


def offline_alone(folder, say):
    result = offline.get(folder)
    scores = [r["local_score"] for r in result["rounds"]]
    assert len(scores) == 3 and min(scores) > 0, f"expected three positive scores: {scores}"
    say(f"scores {scores}; frame {result['avg_frame_us']:.0f} us (p95 {result['p95_frame_us']:.0f} us)")


def pair(relay_options=None, transports=None):
    """Two windows sing three songs in a row: equal scores everywhere, and at the same time."""
    def scenario(folder, say):
        songs = folder / "songs"
        make_test_songs(songs)
        server = RoomServer(folder / "server")
        relay = Relay(server.port, **relay_options) if relay_options else None
        try:
            address = relay.ws if relay else server.ws
            roles = ("host", "guest")
            tr_map = transports or {}
            all_well([window(role, songs, folder / role, folder / f"{role}.json", address, folder / "code.txt",
                             transport=tr_map.get(role, ""))
                      for role in roles], WINDOW_LIMIT + 30)
        finally:
            if relay:
                relay.close()
            server.stop()
        host, guest = (read(folder / f"{role}.json") for role in roles)
        expected = [r["local_score"] for r in offline.get(folder)["rounds"]]
        assert len(host["rounds"]) == len(guest["rounds"]) == 3, f"three songs: {host} {guest}"
        apart = []
        for number, (h, g, score) in enumerate(zip(host["rounds"], guest["rounds"], expected), 1):
            assert h["local_score"] == g["local_score"] == score, (
                f"song {number}: {h['local_score']} and {g['local_score']}, offline {score}")
            assert h["room_scores"] == g["room_scores"], (
                f"song {number}: the windows show {h['room_scores']} and {g['room_scores']}")
            # A song begins with a frame, and a busy PC may take long for one.
            slow = sum(max(0, r["start_frame_ms"] - 17) for r in (h, g))
            apart.append(abs(h["start_ms"] - g["start_ms"]))
            assert apart[-1] < START_LIMIT + slow, (
                f"song {number} began {apart[-1]} ms apart, allowed {START_LIMIT} + {slow} for slow frames")
        say(f"3 songs, scores {expected}, began {apart} ms apart; "
            f"frame {host['avg_frame_us']:.0f} us (p95 {host['p95_frame_us']:.0f} us)")
    return scenario


def extended(transport=""):
    """Two and three singers, a phone that joins in the room, a connection that is gone for 20 s in
    a song and again over its last note, a window that comes while a song is prepared, and a video
    that breaks."""
    def scenario(folder, say):
        songs = folder / "songs"
        make_extended_songs(songs)
        server = RoomServer(folder / "server")
        relay = Relay(server.port)
        code, ready, sing = (folder / f"{name}.txt" for name in ("code", "ready", "sing"))
        reports = {role: folder / f"{role}.json" for role in ("host", "guest", "late_joiner")}
        over = threading.Event()

        def bad_line():
            while not sing.exists():
                if over.wait(.05):
                    return
            # The song has 42 s. Gone from 2 to 22, and from 39.5 to 44: `done` falls into that.
            for pause, what in ((2, relay.cut), (20, relay.restore), (17.5, relay.cut), (4.5, relay.restore)):
                if over.wait(pause):
                    return
                what()

        line = threading.Thread(target=bad_line)
        line.start()
        try:
            both = ["--online-rounds", "2", "--online-singers", "2", "--online-scenario", "extended"]
            all_well([
                window("host", songs, folder / "host", reports["host"], server.ws, code,
                       [*both, "--online-ready-file", ready, "--online-sing-file", sing], transport=transport),
                window("guest", songs, folder / "guest", reports["guest"], relay.ws, code,
                       [*both, "--online-add-phone", "1", "--online-fail-video-round", "2"], transport=transport),
                window("late_joiner", songs, folder / "late", reports["late_joiner"], server.ws, code,
                       ["--online-ready-file", ready], transport=transport),
            ], WINDOW_LIMIT + 30)
        finally:
            over.set()
            line.join()
            relay.close()
            server.stop()
        host, guest, late = (read(report) for report in reports.values())
        assert host["phone_joined_seen"] and guest["phone_joined_seen"], "nobody saw the new phone"
        assert late["stayed_in_room"], f"the late one didn't stay in the room: {late}"
        assert guest["video_fail_recovered"], f"the broken video: {guest}"
        assert len(host["rounds"]) == len(guest["rounds"]) == 2, f"two songs: {host} {guest}"
        scores, others = (r["rounds"][0]["room_scores"] for r in (host, guest))
        assert len(scores) == 5 and min(score for _, score in scores) > 0, f"five singers with points: {scores}"
        assert scores == others, f"the windows show {scores} and {others}"
        say(f"5 singers, two outages, scores {[score for _, score in scores]}; late joiner and broken video")
    return scenario


def sit_out(transport=""):
    """One and three singers. The second of the three says Ready with the others, then sits out the
    first song, and is back in the next one."""
    def scenario(folder, say):
        songs = folder / "songs"
        make_test_songs(songs)
        server = RoomServer(folder / "server")
        try:
            both = ["--online-rounds", "2", "--online-scenario", "sit-out"]
            all_well([window(role, songs, folder / role, folder / f"{role}.json", server.ws, folder / "code.txt",
                             [*both, "--online-singers", singers], transport=transport)
                      for role, singers in (("host", "1"), ("guest", "3"))], WINDOW_LIMIT + 30)
        finally:
            server.stop()
        host, guest = (read(folder / f"{role}.json")["rounds"] for role in ("host", "guest"))
        expected = [r["local_score"] for r in offline.get(folder)["rounds"]]
        assert len(host) == len(guest) == 2, f"two songs: {host} {guest}"
        for number, (h, g, score, count) in enumerate(zip(host, guest, expected, (3, 4)), 1):
            scores = h["room_scores"]
            assert len(scores) == count, f"song {number}: {count} sing, not {scores}"
            assert scores == g["room_scores"], f"song {number}: the windows show {scores} and {g['room_scores']}"
            # All sing the same.
            assert {points for _, points in scores} == {score}, f"song {number}: {scores}, offline {score}"
            names = {name for name, _ in scores}
            # What each heard from the other while singing, and that it was nobody else.
            assert set(h["heard"]) | set(g["heard"]) == names and not set(h["heard"]) & set(g["heard"]), (
                f"song {number}: live scores of {h['heard']} and {g['heard']}, sung by {names}")
        first, second = ({name for name, _ in r["room_scores"]} for r in host)
        absent = sorted(second - first)
        assert len(absent) == 1 and host[0]["sat_out"] == guest[0]["sat_out"] == absent, f"who sat out: {host} {guest}"
        assert host[1]["sat_out"] == guest[1]["sat_out"] == [], f"still out in the second song: {host} {guest}"
        say(f"3 of 4 sang the first song, 4 the second; scores {expected[:2]}")
    return scenario


def memory(transport=""):
    """Ten rooms in a row keep no more memory than one; without the PC's software OpenGL, whose
    buffers grow."""
    def scenario(folder, say):
        program = ROOT / "build" / "tests" / f"online_mem_check_{transport or 'default'}"
        program.parent.mkdir(parents=True, exist_ok=True)
        objects = ROOT / "build" / "pc" / "obj"
        parts = [*sorted((objects / "src/online").glob("*.cpp.o")), objects / "host/ws_host.cpp.o",
                 objects / "src/third_party/yyjson/yyjson.c.o", objects / "src/core/save_file.cpp.o",
                 *(objects / f"src/karaoke/{name}.cpp.o" for name in
                   ("chart", "timing", "library", "fingerprint", "text_fold", "file_system")),
                 objects / "src/update/self_update_sha256.c.o"]
        subprocess.run([os.environ.get("HOST_CXX", "clang++"), "-std=c++20", "-O2", "-pthread", "-Isrc",
                        "tests/online/mem_check.cpp", *map(str, parts), "-lcurl", "-lssl", "-lcrypto",
                        "-o", str(program)], cwd=ROOT, check=True)
        server = RoomServer(folder / "server")
        try:
            env = dict(os.environ, ONLINE_WS_TRANSPORT=transport) if transport else None
            client = Client("ten rooms", [program, server.ws], env)
            all_well([client], 2 * PATIENCE)
        finally:
            server.stop()
        say(next(line for _, line in client.lines if line.startswith("delta=")))
    return scenario


# The window of the game before T-070 (OLD_SMOKE_BIN=build/.../smoke of `main`): it sends no pitch.
OLD_SMOKE_BIN = os.environ.get("OLD_SMOKE_BIN", "")


def make_pitch_song(songs_dir: Path) -> None:
    # Nine seconds of notes, all C4 (chart pitch 0): the voices are measured against nothing else.
    notes = "".join(f": {beat} 7 0 la\n" + ("- " + str(beat + 7) + "\n" if beat % 32 == 24 else "")
                    for beat in range(0, 144, 8))
    folder = songs_dir / "Test Band - Pitch Line"
    folder.mkdir(parents=True, exist_ok=True)
    (folder / "song.txt").write_text(
        "#TITLE:Pitch Line\n#ARTIST:Test Band\n#LANGUAGE:English\n#BPM:240\n#GAP:500\n"
        f"#VIDEO:v=PKpitch0001\n{notes}E\n", encoding="utf-8")


def test_voice(voice, song_s):
    """The same as test_voice() in pc_online.hpp: semitones above C4, or None."""
    if song_s < 0:
        return None
    block = int(song_s / .5)
    if voice == "A":
        return None if block % 2 else (0., 2., -2.)[block // 2 % 3]
    return None if block % 3 == 2 else (4., 1.)[block % 3]


def compare_pitch(heard, voice, edge=.05):
    """What one window received against what the other sang: (checked, wrong, holes, fits).
    Moments within `edge` seconds of a change of the voice are not judged. `fits`: the shifts in ms
    with which nothing is wrong either, as a measure of how far off in time the pieces are."""
    times = [t for t, _ in heard]
    holes = [(a, b) for a, b in zip(times, times[1:]) if b - a != 50]

    def judge(shift_ms):
        checked = wrong = 0
        for t, tenths in heard:
            s = (t - shift_ms) / 1000
            if abs(s - round(s / .5) * .5) < edge:
                continue
            want = test_voice(voice, s)
            checked += 1
            if want is None:
                wrong += tenths != -9999
            else:
                wrong += tenths == -9999 or abs(tenths - round(want * 10)) > 1
        return checked, wrong

    fits = [shift for shift in range(-200, 201, 10) if judge(shift)[1] == 0]
    checked, wrong = judge(0)
    return checked, wrong, holes, (fits[0], fits[-1]) if fits else None


def pitch(transport="", old_host=False):
    """Two windows with different imitated voices: each sees the pitch the other sang, to within
    50 ms and 0.1 semitone, without holes. With `old_host` the host is the game before T-070, which
    sends no pitch: the new one shows only the ranking, and both end well."""
    def scenario(folder, say):
        if old_host and not OLD_SMOKE_BIN:
            say("skipped: OLD_SMOKE_BIN is not set")
            return
        songs = folder / "songs"
        make_pitch_song(songs)
        server = RoomServer(folder / "server")
        try:
            clients = [window(role, songs, folder / role, folder / f"{role}.json", server.ws, folder / "code.txt",
                              ["--online-rounds", "1"], transport=transport, voice=voice,
                              binary=OLD_SMOKE_BIN if old_host and role == "host" else None)
                       for role, voice in (("host", "A"), ("guest", "B"))]
            all_well(clients, WINDOW_LIMIT + 30)
        finally:
            server.stop()
        host, guest = (read(folder / f"{role}.json") for role in ("host", "guest"))
        assert len(host["rounds"]) == len(guest["rounds"]) == 1, f"one song: {host} {guest}"
        h, g = host["rounds"][0], guest["rounds"][0]
        assert h["room_scores"] == g["room_scores"], f"the windows show {h['room_scores']} and {g['room_scores']}"
        if old_host:
            assert g["pitch_heard"] == [], f"an older game sends no pitch: {g['pitch_heard'][:5]}"
            say(f"old host and new guest: scores {g['room_scores']}, no pitch, no error")
            return
        parts = []
        for name, report, voice in (("host", h, "B"), ("guest", g, "A")):
            heard = report["pitch_heard"]
            checked, wrong, holes, fits = compare_pitch(heard, voice)
            assert len(heard) >= 120, f"{name} heard only {len(heard)} pieces"
            assert not holes, f"{name}: holes in what came: {holes[:5]}"
            assert checked > 100 and wrong == 0, (
                f"{name}: {wrong} of {checked} moments differ from the other's voice (fitting shifts {fits})")
            parts.append(f"{name} heard {len(heard)} x 50 ms from {heard[0][0]} to {heard[-1][0]} ms, "
                         f"{checked} judged, 0 wrong; also right if shifted {fits[0]:+d} to {fits[1]:+d} ms")
        say("; ".join(parts))
    return scenario


CO_BOTH = {"host": "connect-only", "guest": "connect-only"}
CO_MIXED = {"host": "connect-only", "guest": ""}

SCENARIOS = [
    ("offline", offline_alone),
    ("pair", pair()),
    # 150 ms there and back, and now and then a pause as after a lost packet.
    ("pair-slow-line", pair({"rtt_ms": 150, "jitter_ms": 15, "stall_prob": .04})),
    # Pauses so long that several messages arrive at once.
    ("pair-bad-line", pair({"rtt_ms": 150, "jitter_ms": 15, "stall_prob": .2, "stall_s": (.5, 1.2)})),
    ("extended", extended()),
    ("sit-out", sit_out()),
    ("memory", memory()),
    ("pair-co", pair(transports=CO_BOTH)),
    ("pair-mixed", pair(transports=CO_MIXED)),
    ("pair-slow-line-co", pair({"rtt_ms": 150, "jitter_ms": 15, "stall_prob": .04}, transports=CO_BOTH)),
    ("pair-bad-line-co", pair({"rtt_ms": 150, "jitter_ms": 15, "stall_prob": .2, "stall_s": (.5, 1.2)}, transports=CO_BOTH)),
    ("extended-co", extended(transport="connect-only")),
    ("sit-out-co", sit_out(transport="connect-only")),
    ("memory-co", memory(transport="connect-only")),
    ("pitch", pitch()),
    ("pitch-co", pitch(transport="connect-only")),
    ("pitch-old", pitch(old_host=True)),
]


if __name__ == "__main__":
    if not SMOKE_BIN.exists():
        sys.exit(f"Missing {SMOKE_BIN}; build it with PC_TEST=1 bash tools/build-pc.sh")
    sys.exit(run(SCENARIOS, sys.argv[1:]))
