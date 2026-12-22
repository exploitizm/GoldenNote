#!/usr/bin/env python3
# GoldenNote - The connection of online rooms against the real server, with sanitizers.
# Copyright (C) 2026 GoldenNote contributors
# SPDX-License-Identifier: GPL-3.0-or-later
"""The game's network thread without a window, once with AddressSanitizer and
UndefinedBehaviorSanitizer and once with ThreadSanitizer. Part of `make test-online`; alone:

    python3 tests/online/run_stage_a.py [scenario]..."""

import os
import shutil
import subprocess
import sys
import time
from concurrent.futures import ThreadPoolExecutor

from lab import PATIENCE, ROOT, Client, Relay, RoomServer, all_well, http, knock, run

SANITIZERS = {"asan": "address,undefined", "tsan": "thread"}


def program(sanitizer):
    return ROOT / "build" / "tests" / f"stage_a_{sanitizer}"


def build():
    sources = ["tests/online/stage_a_client.cpp", "host/ws_host.cpp", "src/core/save_file.cpp",
               *sorted(str(f.relative_to(ROOT)) for f in (ROOT / "src/online").glob("*.cpp")),
               *(f"src/karaoke/{name}.cpp" for name in
                 ("chart", "file_system", "fingerprint", "library", "text_fold", "timing")),
               "src/third_party/yyjson/yyjson.c", "src/update/self_update_sha256.c"]
    cxx = os.environ.get("HOST_CXX", "clang++")
    cc = os.environ.get("HOST_CC", "clang")
    cache = ["ccache"] if shutil.which("ccache") and os.environ.get("USE_CCACHE") != "0" else []

    def compile_one(job):
        sanitizer, source = job
        target = ROOT / "build/tests/online" / sanitizer / (source.replace("/", "_") + ".o")
        target.parent.mkdir(parents=True, exist_ok=True)
        language = ([cc, "-std=c11", "-w"] if source.endswith(".c") else
                    [cxx, "-std=c++20", "-pthread", "-Wall", "-Wextra", "-Werror"])
        subprocess.run([*cache, *language, "-O1", "-g", f"-fsanitize={SANITIZERS[sanitizer]}",
                        "-fno-sanitize-recover=all", "-Isrc", "-I.hostdeps/include", "-c", source,
                        "-o", str(target)], cwd=ROOT, check=True)
        return str(target)

    with ThreadPoolExecutor(os.cpu_count()) as pool:
        for sanitizer, flags in SANITIZERS.items():
            objects = list(pool.map(compile_one, [(sanitizer, source) for source in sources]))
            subprocess.run([cxx, f"-fsanitize={flags}", "-pthread", *objects, "-L.hostdeps/lib", "-lcurl",
                            "-lssl", "-lcrypto", "-lm", "-o", str(program(sanitizer))], cwd=ROOT, check=True)


def client(sanitizer, *arguments, transport=""):
    env = dict(os.environ, ONLINE_WS_TRANSPORT=transport) if transport else None
    return Client(f"{sanitizer} client", [program(sanitizer), *arguments], env)


def core(sanitizer, transport=""):
    """Creating, joining, songs, results, a full room, a seat taken over, the host leaving."""
    def scenario(folder, say):
        server = RoomServer(folder / "server")
        try:
            all_well([client(sanitizer, "core", server.ws, transport=transport)], 4 * PATIENCE)
        finally:
            server.stop()
    return scenario


def song(sanitizer, what, answers=(), speed_up=1, guest_away=False, first=lambda server: None, transport=""):
    """A song in which `what(server, relay)` happens to the host; `answers` is what it must hear."""
    def scenario(folder, say):
        server = RoomServer(folder / "server")
        relay = Relay(server.port)
        singers = None
        try:
            first(server)
            singers = client(sanitizer, "song", relay.ws, relay.ws if guest_away else server.ws,
                             speed_up, int(guest_away), *answers, transport=transport)
            singers.wait_for("SINGING")
            relay.tries.clear()
            begin = time.monotonic()
            what(server, relay)
            all_well([singers], 4 * PATIENCE)
            tries = [at - begin for at in relay.tries]
            say(f"tries to return after {', '.join(f'{at:.1f}' for at in tries)} s")
            if guest_away:
                assert abs(tries[0] - tries[1]) > .001, f"both came at the same moment: {tries}"
            else:
                pauses = [b - a for a, b in zip([0, *tries], tries)]
                assert min(pauses) >= .99 / speed_up, f"too fast: {tries}"
        except RuntimeError as error:
            if singers and "---" not in str(error):
                raise RuntimeError(f"{error}\n{singers.tell()}") from error
            raise
        finally:
            if singers:
                singers.stop()
            relay.close()
            server.stop()
    return scenario


def outage(_, relay):
    relay.cut()
    time.sleep(20)
    relay.restore()


def restart(server, _):
    server.stop()
    server.start()


# Everything that isn't final for a seat, as raw HTTP: from our server, and from whoever answers
# for it when it can't.
ANSWERS = [(http(429, "wait", 60), "http 429 wait"), (http(502), "http 502"), (http(409, "busy"), "http 409 busy"),
           (http(404), "http 404"), (http(503, "broken"), "http 503 broken"), (http(429), "http 429"),
           (http(200), "http 200")]


def answered(_, relay):
    relay.cut(answers=[raw for raw, _ in ANSWERS])


def use_up(server):
    """Other consoles of the same home: until the server refuses everybody of this address."""
    # The counters start anew with every full minute, and the host needs some seconds to notice.
    while time.time() % 60 > 45:
        time.sleep(.1)
    for _ in range(30):
        if knock(server.http) == (429, "wait"):
            return
    raise RuntimeError("the server let 30 wrong codes pass")


def crowded_home(server, relay):
    use_up(server)
    relay.cut()
    relay.restore()


def too_many_rooms(transport=""):
    def scenario(folder, say):
        server = RoomServer(folder / "server")
        try:
            while time.time() % 60 > 45:
                time.sleep(.1)
            all_well([client("asan", "rooms", server.ws, transport=transport)], 4 * PATIENCE)
        finally:
            server.stop()
    return scenario


SCENARIOS = [
    ("core-asan", core("asan")),
    ("core-tsan", core("tsan")),
    ("outage-asan", song("asan", outage)),
    ("outage-tsan", song("tsan", outage)),
    ("server-restart", song("asan", restart, guest_away=True)),
    ("answers-asan", song("asan", answered, [said for _, said in ANSWERS], speed_up=20)),
    ("answers-tsan", song("tsan", answered, [said for _, said in ANSWERS], speed_up=20)),
    ("limits-return", song("asan", crowded_home, ["http 429 wait"])),
    ("limits-create", too_many_rooms()),
    ("core-asan-co", core("asan", transport="connect-only")),
    ("core-tsan-co", core("tsan", transport="connect-only")),
    ("outage-asan-co", song("asan", outage, transport="connect-only")),
    ("outage-tsan-co", song("tsan", outage, transport="connect-only")),
    ("server-restart-co", song("asan", restart, guest_away=True, transport="connect-only")),
    ("answers-asan-co", song("asan", answered, [said for _, said in ANSWERS], speed_up=20, transport="connect-only")),
    ("answers-tsan-co", song("tsan", answered, [said for _, said in ANSWERS], speed_up=20, transport="connect-only")),
    ("limits-return-co", song("asan", crowded_home, ["http 429 wait"], transport="connect-only")),
    ("limits-create-co", too_many_rooms(transport="connect-only")),
]


if __name__ == "__main__":
    build()
    sys.exit(run(SCENARIOS, sys.argv[1:]))
