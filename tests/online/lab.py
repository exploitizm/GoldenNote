# GoldenNote - What the online tests share: room servers, bad connections, and what each client saw.
# Copyright (C) 2026 GoldenNote contributors
# SPDX-License-Identifier: GPL-3.0-or-later
"""Every scenario has a room server of its own, with its own address and its own folder.

The server counts attempts per address (5 new rooms and 20 joins a minute), and the local runtime
keeps these counters in files under server/.wrangler/state, from one full minute of the clock to the
next. Two servers started from the same folder therefore share them, and a restarted one goes on
counting where the last one stopped. `--persist-to` gives each its own."""

import os
import queue
import random
import signal
import socket
import subprocess
import sys
import tempfile
import threading
import time
import traceback
import urllib.error
import urllib.request
from concurrent.futures import ThreadPoolExecutor
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
SERVER = ROOT / "server"
sys.path.insert(0, str(ROOT / "tests" / "phone"))
from this_pc import HOME, busy, own_port, watch  # noqa: E402

# How long anything may take that has to come at all. No test says anything about speed with it.
PATIENCE = 120
_ports = threading.Lock()


def port():
    with _ports:
        return own_port()


def knock(address, path="/v1/join", code="AAAAA"):
    """One try to get in, without a WebSocket library: (status, X-Room-Error)."""
    headers = {"Upgrade": "websocket", "Connection": "Upgrade", "X-Room-Key": code,
               "Sec-WebSocket-Version": "13", "Sec-WebSocket-Key": "dGhlIHNhbXBsZSBub25jZQ=="}
    try:
        with urllib.request.urlopen(urllib.request.Request(address + path, headers=headers), timeout=20) as answer:
            return answer.status, None
    except urllib.error.HTTPError as error:
        return error.code, error.headers.get("X-Room-Error")


class RoomServer:
    """The real server in Cloudflare's local runtime, with its real limits."""

    def __init__(self, folder):
        self.folder = Path(folder)
        self.port = port()
        self.http = f"http://{HOME}:{self.port}"
        self.ws = f"ws://{HOME}:{self.port}"
        self.process = None
        self.start()

    def start(self):
        # As `run.sh start`, which must not be run twice at the same moment.
        env = dict(os.environ,
                   PATH=f"{SERVER}/.tools/node/bin:{SERVER}/node_modules/.bin:{os.environ['PATH']}",
                   XDG_CONFIG_HOME=str(self.folder / "config"),
                   WRANGLER_SEND_METRICS="false", WRANGLER_SEND_ERROR_REPORTS="false",
                   WRANGLER_HIDE_BANNER="true", WRANGLER_LOG_PATH=str(self.folder / "logs"),
                   CLOUDFLARE_CF_FETCH_ENABLED="false")
        self.folder.mkdir(parents=True, exist_ok=True)
        with open(self.folder / "server.log", "a", encoding="utf-8") as log:
            self.process = subprocess.Popen(
                ["wrangler", "dev", "--local", "--ip", HOME, "--port", str(self.port),
                 "--inspector-ip", HOME, "--inspector-port", str(self.port + 1),
                 "--persist-to", str(self.folder / "state")],
                cwd=SERVER, env=env, stdin=subprocess.DEVNULL, stdout=log, stderr=log,
                start_new_session=True)
        end = time.monotonic() + PATIENCE
        while time.monotonic() < end and self.process.poll() is None:
            try:
                with urllib.request.urlopen(self.http, timeout=5) as answer:
                    if answer.status == 200:
                        return
            except OSError:
                time.sleep(.1)
        self.stop()
        raise RuntimeError("the room server didn't start:\n" + self.log())

    def log(self):
        text = (self.folder / "server.log").read_text(encoding="utf-8", errors="replace")
        return "\n".join(text.splitlines()[-30:])

    def stop(self):
        """The whole group: wrangler's child serves the port, and would go on doing it."""
        if self.process is None:
            return
        for how in (signal.SIGTERM, signal.SIGKILL):
            try:
                os.killpg(self.process.pid, how)
            except ProcessLookupError:
                break
            try:
                self.process.wait(timeout=5)
            except subprocess.TimeoutExpired:
                pass
        self.process.wait()
        self.process = None
        end = time.monotonic() + PATIENCE
        while time.monotonic() < end:
            with socket.socket() as probe:
                if probe.connect_ex((HOME, self.port)) != 0:
                    return
            time.sleep(.05)
        raise RuntimeError("something still answers on the stopped room server's port")


class Relay:
    """A TCP relay in front of a server that can be slow, be cut, or give answers of its own."""

    def __init__(self, target_port, rtt_ms=0, jitter_ms=0, stall_prob=0.0, stall_s=(.10, .20)):
        self.target_port = target_port
        self.one_way_s = rtt_ms / 2000
        self.jitter_s = jitter_ms / 2000
        self.stall_prob = stall_prob
        self.stall_s = stall_s
        self.lock = threading.Lock()
        self.is_cut = False
        self.closed = False
        self.sockets = set()
        self.answers = []  # raw HTTP, one for each of the next connections
        self.tries = []  # when each connection came
        self.listener = socket.socket()
        self.listener.setsockopt(socket.SOL_SOCKET, socket.SO_REUSEADDR, 1)
        self.port = port()
        self.listener.bind((HOME, self.port))
        self.listener.listen(64)
        self.ws = f"ws://{HOME}:{self.port}"
        threading.Thread(target=self._accept, daemon=True).start()

    def cut(self, answers=()):
        """Ends all connections. New ones break, too, or get these answers until they are used up."""
        with self.lock:
            self.answers = list(answers)
            self.is_cut = not answers
            sockets = list(self.sockets)
        for s in sockets:
            self._end(s)

    def restore(self):
        with self.lock:
            self.is_cut = False

    def close(self):
        self.closed = True
        self._end(self.listener)
        self.cut()

    @staticmethod
    def _end(s):
        # close() alone wouldn't wake a thread that is reading from it.
        try:
            s.shutdown(socket.SHUT_RDWR)
        except OSError:
            pass
        s.close()

    def _accept(self):
        seed = 42
        while not self.closed:
            try:
                client, _ = self.listener.accept()
            except OSError:
                return
            with self.lock:
                self.tries.append(time.monotonic())
                is_cut = self.is_cut
                answer = self.answers.pop(0) if self.answers else None
            if is_cut:
                self._end(client)
                continue
            if answer is not None:
                threading.Thread(target=self._answer, args=(client, answer), daemon=True).start()
                continue
            try:
                server = socket.create_connection((HOME, self.target_port), timeout=20)
                server.settimeout(None)
            except OSError:
                self._end(client)
                continue
            for s in (client, server):
                s.setsockopt(socket.IPPROTO_TCP, socket.TCP_NODELAY, 1)
            with self.lock:
                self.sockets |= {client, server}
            seed += 1
            for source, sink, its_seed in ((client, server, seed), (server, client, seed + 1000)):
                threading.Thread(target=self._pipe, args=(source, sink, random.Random(its_seed)),
                                 daemon=True).start()

    def _answer(self, client, answer):
        try:
            client.settimeout(20)
            request = b""
            while b"\r\n\r\n" not in request:
                more = client.recv(4096)
                if not more:
                    break
                request += more
            client.sendall(answer)
        except OSError:
            pass
        self._end(client)

    def _pipe(self, source, sink, rng):
        waiting = queue.Queue()

        def send():
            while (item := waiting.get()) is not None:
                at, data = item
                time.sleep(max(0, at - time.monotonic()))
                try:
                    sink.sendall(data)
                except OSError:
                    break
            for s in (source, sink):
                self._end(s)
            with self.lock:
                self.sockets -= {source, sink}

        threading.Thread(target=send, daemon=True).start()
        while True:
            try:
                data = source.recv(4096)
            except OSError:
                data = b""
            if not data:
                waiting.put(None)
                return
            delay = self.one_way_s + rng.uniform(-self.jitter_s, self.jitter_s)
            if rng.random() < self.stall_prob:
                delay += rng.uniform(*self.stall_s)  # as a lost packet that is sent again
            waiting.put((time.monotonic() + max(0, delay), data))


def http(status, error=None, retry_after=None, body="<html>an answer of the provider's</html>"):
    """An answer for Relay.cut(). Without `error` it is the provider's and not our server's."""
    lines = [f"HTTP/1.1 {status} Whatever", f"Content-Length: {len(body)}", "Connection: close"]
    if error:
        lines.append(f"X-Room-Error: {error}")
    if retry_after is not None:
        lines.append(f"Retry-After: {retry_after}")
    return ("\r\n".join(lines) + "\r\n\r\n" + body).encode()


class Client:
    """A running program of ours. Its output is kept with the time of each line, so that a failure
    can say what it saw, and whether it was waiting for something or standing still."""

    def __init__(self, name, command, env=None):
        self.name = name
        self.lines = []
        self.changed = threading.Condition()
        self.begin = time.monotonic()
        self.process = subprocess.Popen([str(part) for part in command], cwd=ROOT, env=env, text=True,
                                        stdin=subprocess.DEVNULL, stdout=subprocess.PIPE,
                                        stderr=subprocess.STDOUT, errors="replace")
        self.reader = threading.Thread(target=self._read, daemon=True)
        self.reader.start()

    def _read(self):
        for line in self.process.stdout:
            with self.changed:
                self.lines.append((time.monotonic() - self.begin, line.rstrip("\n")))
                self.changed.notify_all()
        with self.changed:
            self.changed.notify_all()

    def wait_for(self, text, timeout=PATIENCE):
        """Until it has written a line with `text` in it."""
        end = time.monotonic() + timeout
        with self.changed:
            while not any(text in line for _, line in self.lines):
                left = end - time.monotonic()
                if left <= 0 or not self.reader.is_alive():
                    raise RuntimeError(f"{self.name} never said {text!r}")
                self.changed.wait(min(left, .5))

    def tell(self):
        now = time.monotonic() - self.begin
        code = self.process.poll()
        if code is not None:
            state = f"ended with {code}" if code >= 0 else f"ended by {signal.Signals(-code).name}"
        else:
            quiet = now - (self.lines[-1][0] if self.lines else 0)
            state = f"still running, last line {quiet:.0f} s ago"
            # Games say something every 5 s as long as their frame loop turns.
            state += f"; its threads: {self._threads()}" if quiet > 12 else " (its loop turns)"
        rows = "\n".join(f"  {at:6.1f} {line}" for at, line in self.lines[-60:])
        return f"--- {self.name}: {state}\n{rows}"

    def _threads(self):
        found = []
        for task in sorted(Path(f"/proc/{self.process.pid}/task").glob("*")):
            try:
                name = (task / "comm").read_text().strip()
                state = (task / "stat").read_text().rsplit(") ", 1)[1][0]
                found.append(f"{name}:{state}:{(task / 'wchan').read_text().strip() or '-'}")
            except OSError:
                pass
        return " ".join(found)

    def stop(self):
        if self.process.poll() is None:
            self.process.kill()
        self.process.wait()
        self.reader.join(timeout=10)


def all_well(clients, timeout):
    """Waits until every client has ended well. As soon as one hasn't, the others needn't go on: they
    would only wait for it. Then, and after `timeout`, says in which state each of them was."""
    end = time.monotonic() + timeout
    wrong = None
    while wrong is None:
        codes = [c.process.poll() for c in clients]
        if any(codes):
            wrong = "; ".join(f"{c.name} failed" for c, code in zip(clients, codes) if code)
        elif None not in codes:
            return
        elif time.monotonic() > end:
            waiting = [c.name for c, code in zip(clients, codes) if code is None]
            wrong = f"{' and '.join(waiting)} didn't end within {timeout} s"
        else:
            time.sleep(.05)
    time.sleep(.5)  # for what it still writes
    states = "\n".join(c.tell() for c in clients)
    for c in clients:
        c.stop()
    raise RuntimeError(f"{wrong}\n{states}")


class Places:
    """How many scenarios run at once. A server and its clients take up to 800 MB, and all of them
    together brought a PC with 16 GB to a standstill on which others were working, too."""

    MOST = 6
    EACH_MB = 800
    LEAVE_MB = 3000

    def __init__(self):
        self.changed = threading.Condition()
        self.began = []

    def _is_free(self):
        if not self.began:
            return True  # one always goes
        try:
            with open("/proc/meminfo", encoding="ascii") as file:
                free = next(int(line.split()[1]) // 1024 for line in file if line.startswith("MemAvailable"))
        except (OSError, StopIteration):
            free = 0
        growing = sum(time.monotonic() - at < 20 for at in self.began)
        return len(self.began) < self.MOST and free - (growing + 1) * self.EACH_MB > self.LEAVE_MB

    def take(self):
        with self.changed:
            while not self._is_free():
                self.changed.wait(1)
            place = time.monotonic()
            self.began.append(place)
            return place

    def give_back(self, place):
        with self.changed:
            self.began.remove(place)
            self.changed.notify_all()


def run(scenarios, names=()):
    """Runs (name, function(folder, say)) side by side, as many as this PC can bear, the first ones
    first; every one has a folder and servers of its own. `names`: only these. Returns the exit
    code."""
    unknown = set(names) - {name for name, _ in scenarios}
    if unknown:
        print(f"unknown: {', '.join(sorted(unknown))}; there are {', '.join(n for n, _ in scenarios)}")
        return 2
    scenarios = [s for s in scenarios if not names or s[0] in names]
    subprocess.run(["bash", "server/run.sh", "setup"], cwd=ROOT, check=True, stdout=subprocess.DEVNULL)
    begin = time.monotonic()
    begin_ms = time.monotonic_ns() / 1e6
    show = threading.Lock()
    places = Places()

    def one(scenario):
        name, function = scenario
        place = places.take()
        started = time.monotonic()
        said = []
        error = None
        with tempfile.TemporaryDirectory(prefix="goldennote_online_", ignore_cleanup_errors=True) as folder:
            try:
                function(Path(folder), said.append)
            except Exception as problem:  # every scenario reports, whatever happens to the others
                known = isinstance(problem, (RuntimeError, AssertionError))
                error = str(problem) if known and str(problem) else traceback.format_exc()
                logs = [f"--- server, {log.parent.name}\n" + "\n".join(log.read_text(errors="replace").splitlines()[-15:])
                        for log in Path(folder).rglob("server.log")]
                error = "\n".join([error, *logs])
        places.give_back(place)
        with show:
            print(f"[{'FAILED' if error else 'OK'}] {name} ({time.monotonic() - started:.0f} s)"
                  + "".join(f"\n       {line}" for line in said), flush=True)
            if error:
                print(error + "\n" + busy(begin_ms), flush=True)
        return name if error else None

    with ThreadPoolExecutor(len(scenarios)) as pool:
        failed = [name for name in pool.map(one, scenarios) if name]
    took = time.monotonic() - begin
    result = "FAILED: " + ", ".join(failed) if failed else f"all {len(scenarios)} scenarios passed"
    print(f"==> [online] {result} in {took:.0f} s")
    return 1 if failed else 0


__all__ = ["HOME", "PATIENCE", "ROOT", "Client", "Relay", "RoomServer", "all_well", "http", "knock",
           "run", "watch"]
