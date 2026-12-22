# GoldenNote - Phone Host: the real server program, real TLS clients, loopback only.
# Copyright (C) 2026 GoldenNote contributors
# SPDX-License-Identifier: GPL-3.0-or-later
"""Runs build/tests/phone_host_pc (built with the sanitizers) and talks to it as phones,
careless clients and attackers would. Grew out of T-027's test_server.py."""

import http.client
import json
import os
import random
import re
import select
import socket
import ssl
import struct
import subprocess
import tempfile
import threading
import time
import unittest
from pathlib import Path
from types import SimpleNamespace

from this_pc import HANG, HOME, NET, busy, console_ms, in_time, main, own_port, watch

ROOT = Path(__file__).resolve().parent.parent.parent
PROGRAM = ROOT / "build/tests/phone_host_pc"
FILES = {"/": "index.html", "/style.css": "style.css", "/phone.js": "phone.js",
         "/pitch.js": "pitch.js", "/timing.js": "timing.js", "/logo.png": "logo.png"}


class Server:
    """The program and what it printed. `port`: None for the list the game itself uses."""

    def __init__(self, port=0):
        port = own_port() if port == 0 else port
        self.notes = []
        self.log = []
        self.links = []
        self.answers = []
        self.news = threading.Condition()
        reader, writer = os.pipe()
        self.process = subprocess.Popen(
            [PROGRAM, ROOT / "assets/phone", HOME, "8", *([str(port)] if port else [])], text=True,
            stdin=subprocess.PIPE, stdout=subprocess.PIPE, stderr=subprocess.PIPE,
            env={**os.environ, "PHONE_TEST_FD":str(writer)}, pass_fds=(writer,))
        os.close(writer)
        self.readers = [threading.Thread(target=self.read, args=pair, daemon=True) for pair in (
            (os.fdopen(reader), self.take), (self.process.stdout, self.take),
            (self.process.stderr, self.log.append))]
        for thread in self.readers:
            thread.start()
        self.wait_for(lambda: self.links)

    def read(self, stream, taker):
        for line in stream:
            with self.news:
                taker(line.rstrip("\n"))
                self.news.notify_all()
        stream.close()

    def take(self, line):
        kind, rest = line.split(" ", 1)
        if kind == "note":
            phone, ns, hz, db = map(int, rest.split())
            self.notes.append((phone, ns / 1e6, hz / 100, db / 10))
        elif kind == "link":
            self.links.append(rest)
        else:
            self.answers.append(json.loads(rest))

    def wait_for(self, ready):
        with self.news:
            if not self.news.wait_for(ready, HANG):
                raise TimeoutError(f"{len(self.notes)} notes came\n" + "\n".join(self.log[-20:]))

    def say(self, line):
        self.process.stdin.write(line + "\n")
        self.process.stdin.flush()

    def status(self):
        time.sleep(.25)  # it is published ten times a second
        before = len(self.answers)
        self.say("status")
        self.wait_for(lambda: len(self.answers) > before)
        return self.answers[-1]

    def wait_status(self, check):
        """What has been sent is counted some time, on a busy PC later."""
        end = time.monotonic() + HANG
        while True:
            status = self.status()
            if check(status):
                return status
            if time.monotonic() > end:
                raise TimeoutError(json.dumps(status) + "\n" + "\n".join(self.log[-20:]))

    @property
    def link(self):
        return self.links[-1]

    @property
    def code(self):
        return self.link[-8:]

    @property
    def port(self):
        return int(self.host.split(":")[1])

    @property
    def target(self):
        return self.host.split(":")[0], self.port

    @property
    def host(self):
        return self.link.split("/")[2]

    @property
    def origin(self):
        return "https://" + self.host

    def quit(self):
        self.say("quit")
        code = self.process.wait(HANG)
        self.process.stdin.close()
        for thread in self.readers:
            thread.join(HANG)
        # Nothing in any log that would let somebody in or tell who sang.
        log = "\n".join(self.log)
        for secret in (self.code, self.host, "/?c=", "PRIVATE", *Phone.identities):
            assert secret not in log, "a secret is in the log"
        if code or any("Sanitizer" in line or "runtime error" in line for line in self.log):
            raise AssertionError("\n".join([f"exit code {code}"] + self.log[-60:]))


def context():
    ctx = ssl.SSLContext(ssl.PROTOCOL_TLS_CLIENT)
    ctx.check_hostname = False
    ctx.verify_mode = ssl.CERT_NONE
    return ctx


class Phone:
    """A phone's page: joins by WebSocket and sends batches."""
    count = 0
    identities = set()

    def __init__(self, server, address=HOME, identity=None, join=True, seq=0, code=None):
        Phone.count += 1
        self.server = server
        self.identity = identity or f"{Phone.count:016x}"
        Phone.identities.add(self.identity)
        self.raw = socket.create_connection(server.target, HANG, (address, 0))
        self.tls = context().wrap_socket(self.raw)
        self.seq = seq
        self.buffer = b""
        self.tls.sendall((f"GET /wss HTTP/1.1\r\nHost: {server.host}\r\nOrigin: {server.origin}\r\n"
                          "Connection: keep-alive, Upgrade\r\nUpgrade: websocket\r\n"
                          "Sec-WebSocket-Version: 13\r\n"
                          "Sec-WebSocket-Key: dGhlIHNhbXBsZSBub25jZQ==\r\n\r\n").encode())
        while b"\r\n\r\n" not in self.buffer:
            self.more()
        head, self.buffer = self.buffer.split(b"\r\n\r\n", 1)
        assert b" 101 " in head and b"s3pPLMBiTxaQ9kYGzzhZRbK+xOo=" in head, head
        if join:
            self.send(dict(code=code or server.code, id=self.identity, seq=seq))
            self.welcome = self.message()
            self.singer = self.welcome.get("singer")

    def more(self):
        data = self.tls.recv(4096)
        if not data:
            raise EOFError
        self.buffer += data

    def frame(self, payload, first=0x81):
        size = len(payload)
        head = bytes([first]) + (bytes([0x80 | size]) if size < 126 else b"\xfe" + struct.pack("!H", size))
        self.tls.sendall(head + b"abcd" + bytes(b ^ b"abcd"[i % 4] for i, b in enumerate(payload)))

    def send(self, value):
        self.frame(json.dumps(value).encode())

    def read(self):
        """The next frame from the server: (first byte, payload)."""
        while len(self.buffer) < 2 or len(self.buffer) < 2 + self.buffer[1]:
            self.more()
        first, size = self.buffer[0], self.buffer[1]
        payload, self.buffer = self.buffer[2:2 + size], self.buffer[2 + size:]
        return first, payload

    def message(self):
        while True:
            first, payload = self.read()
            if first == 0x81:
                return json.loads(payload)
            if first == 0x88:
                return {"close": struct.unpack("!H", payload)[0]}

    def closed(self):
        """The close code; 0 if the connection just ended."""
        end = time.monotonic() + HANG
        try:
            while time.monotonic() < end:
                message = self.message()
                if "close" in message:
                    return message["close"]
        except TimeoutError:
            pass
        except (EOFError, OSError):
            return 0
        raise AssertionError("the server left the connection open")

    def batch(self, times=None, offset=0, seq=None, hz=440, rtt=1):
        times = times or [console_ms()]
        self.send(dict(seq=self.seq if seq is None else seq, offset=round(offset, 3), rtt=round(rtt, 3),
                       notes=[[round(t, 3), hz, -12] for t in times]))
        self.seq += 1

    def close(self):
        self.tls.close()


class ServerCase(unittest.TestCase):
    def setUp(self):
        self.server = Server()
        self.addCleanup(self.server.quit)

    def phone(self, *args, **options):
        phone = Phone(self.server, *args, **options)
        self.addCleanup(phone.close)
        return phone

    def connect(self, address=HOME):
        raw = socket.create_connection(self.server.target, HANG, (address, 0))
        self.addCleanup(raw.close)
        return raw

    def tls(self, address=HOME):
        tls = context().wrap_socket(self.connect(address))
        self.addCleanup(tls.close)
        return tls

    def https(self):
        conn = http.client.HTTPSConnection(*self.server.target, context=context(), timeout=HANG,
                                           source_address=(HOME, 0))
        self.addCleanup(conn.close)
        return conn

    def ask(self, method, path, body=None, headers=None, connection=None):
        conn = connection or self.https()
        base = {"Host": self.server.host}
        if method == "POST":
            base.update({"Origin": self.server.origin, "Content-Type": "application/json"})
        base.update(headers or {})
        conn.putrequest(method, path, skip_host=True, skip_accept_encoding=True)
        if body is not None and "Content-Length" not in base and "Transfer-Encoding" not in base:
            base["Content-Length"] = str(len(body))
        for name, value in base.items():
            if value is not None:
                conn.putheader(name, value)
        conn.endheaders(body)
        response = conn.getresponse()
        data = response.read()
        if not connection:
            conn.close()
        return response.status, data, response.headers

    def raw(self, data, address=HOME):
        """Sends bytes over TLS and returns everything until the server closes."""
        tls = self.tls(address)
        answer = b""
        try:
            tls.sendall(data)
            while piece := tls.recv(4096):
                answer += piece
        except TimeoutError:
            raise
        except OSError:
            pass
        return answer


class Pages(ServerCase):
    def test_certificate(self):
        pem = ssl.get_server_certificate(self.server.target)
        with tempfile.TemporaryDirectory() as folder:
            path = Path(folder) / "certificate.pem"
            path.write_text(pem)
            text = subprocess.run(["openssl", "x509", "-in", path, "-noout", "-text"],
                                  check=True, capture_output=True, text=True).stdout
            for wanted in (f"IP Address:{re.escape(HOME)}\n", "Version: 3", "ASN1 OID: prime256v1",
                           "ecdsa-with-SHA256", "Key Usage: critical\\s+Digital Signature\n",
                           "TLS Web Server Authentication", "CA:FALSE", f"CN\\s*=\\s*{re.escape(HOME)}\n"):
                self.assertRegex(text, wanted)
            verify = subprocess.run(
                ["openssl", "verify", "-x509_strict", "-partial_chain", "-purpose", "sslserver",
                 "-verify_ip", HOME, "-trusted", path, path], capture_output=True, text=True)
            self.assertEqual(verify.returncode, 0, verify.stdout + verify.stderr)
            self.assertNotEqual(subprocess.run(
                ["openssl", "verify", "-partial_chain", "-verify_ip", NET + "2", "-trusted",
                 path, path], capture_output=True).returncode, 0)
            # A client that checks everything, and the openssl program as a client.
            strict = ssl.create_default_context(cafile=str(path))
            with socket.create_connection(self.server.target) as raw:
                with strict.wrap_socket(raw, server_hostname=HOME) as tls:
                    self.assertEqual(tls.version(), "TLSv1.3")
            client = subprocess.run(
                ["openssl", "s_client", "-connect", self.server.host, "-tls1_2",
                 "-CAfile", path, "-partial_chain", "-verify_return_error", "-verify_ip",
                 HOME, "-alpn", "h2,http/1.1"], input="", capture_output=True, text=True)
            self.assertIn("Verify return code: 0 (ok)", client.stdout)
            self.assertIn("ALPN protocol: http/1.1", client.stdout)
        dates = re.search(r"Not Before: (.*?)\n\s+Not After : (.*?)\n", text)
        start, end = (ssl.cert_time_to_seconds(d) for d in dates.groups())
        self.assertAlmostEqual(time.time() - start, 86400, delta=HANG)
        self.assertAlmostEqual(end - time.time(), 7 * 86400, delta=HANG)

    def test_every_start_has_another_key_and_code(self):
        other = Server()
        self.addCleanup(other.quit)
        keys = [ssl.get_server_certificate(s.target) for s in (self.server, other)]
        self.assertNotEqual(*keys)
        self.assertTrue(self.server.code != other.code)
        for server in (self.server, other):
            log = "\n".join(server.log)
            self.assertFalse(server.code in log)
            self.assertNotIn("PRIVATE", log)
            self.assertNotIn(NET, log)

    def test_files(self):
        for path, name in {**FILES, "/?c=" + self.server.code: "index.html",
                           "/?C=" + self.server.code.lower(): "index.html"}.items():
            status, data, headers = self.ask("GET", path)
            self.assertEqual((status, data), (200, (ROOT / "assets/phone" / name).read_bytes()), path)
            if name.endswith(".png"):
                self.assertLess(len(data), 65536)
                self.assertEqual(headers["Content-Type"], "image/png")
                continue
            kind = {"html": "text/html", "css": "text/css", "js": "text/javascript"}[name.split(".")[1]]
            self.assertEqual(headers["Content-Type"], kind + "; charset=utf-8")
            self.assertEqual(headers["Cache-Control"], "no-store")
            self.assertIn("default-src 'self'", headers["Content-Security-Policy"])
        for path in ("/../server.py", "/index.html", "/?x", "/?c=ABC", "/?c=ABCDEFG-", "/key.pem",
                     "/%2e%2e/README.md", "//", "/phone.js/", "/post", "/join", "*"):
            self.assertEqual(self.ask("GET", path)[0], 404, path)
        before = console_ms()
        clock = float(self.ask("GET", "/clock")[1])
        self.assertTrue(before <= clock <= console_ms())
        self.server.wait_status(lambda s: s["pages"] == 3)

    def test_keep_alive_and_pipelining(self):
        conn = self.https()
        for _ in range(20):
            self.assertEqual(self.ask("GET", "/clock", connection=conn)[0], 200)
        request = f"GET /phone.js HTTP/1.1\r\nHost: {self.server.host}\r\n\r\n".encode()
        tls = self.tls()
        tls.sendall(request * 5)
        data = b""
        size = len((ROOT / "assets/phone/phone.js").read_bytes())
        while data.count(b"HTTP/1.1 200 OK") < 5 or len(data) < 5 * size:
            data += tls.recv(65536)
        self.server.wait_status(lambda s: s["requests"] == 25)
        self.assertEqual(self.server.status()["accepted"], 2)

    def test_limits(self):
        def post(path, body=b"{}", **headers):
            return self.ask("POST", path, body, {k.replace("_", "-"): v for k, v in headers.items()})[0]
        self.assertEqual(post("/post", b"", Content_Length="8193"), 413)
        self.assertEqual(post("/post", None, Content_Length=None), 413)
        self.assertEqual(post("/join", Origin=None), 403)
        self.assertEqual(post("/join", Origin="https://example.com"), 403)
        self.assertEqual(post("/join", Content_Type="text/plain"), 415)
        self.assertEqual(post("/elsewhere"), 404)
        self.assertEqual(post("/post", Transfer_Encoding="chunked"), 400)
        self.assertEqual(post("/post", Expect="100-continue"), 417)
        self.assertEqual(self.ask("GET", "/clock", headers={"Host": "other"})[0], 400)
        self.assertEqual(self.ask("GET", "/clock", headers={"Host": None})[0], 400)
        self.assertEqual(self.ask("GET", "/clock", headers={"Content-Length": "0"})[0], 400)
        for method in ("HEAD", "PUT", "OPTIONS", "CONNECT"):
            self.assertIn(b" 405 ", self.raw(f"{method} / HTTP/1.1\r\nHost: {self.server.host}\r\n\r\n".encode()))
        time.sleep(1)
        for body in (b"{", b"[]", b"\xff", b'{"id":"bad"}', b"[" * 1200 + b"]" * 1200, b""):
            self.assertEqual(post("/post", body), 400)
        self.assertEqual(self.ask("GET", "/wss", headers={"Origin": self.server.origin})[0], 400)

    def test_requests_are_rationed(self):
        """120 at once and then 40 a second. All are sent in one go, so that they come faster than
        that on any PC."""
        # From before the connection: the server takes the time once a round, so on a busy PC its
        # 40 a second may begin before we know that the handshake is over.
        start = console_ms()
        tls = self.tls()
        answer = self.send_and_read(
            tls, f"GET /clock HTTP/1.1\r\nHost: {self.server.host}\r\n\r\n".encode() * 2000)
        seconds = (console_ms() - start) / 1000
        tls.close()
        served = self.server.wait_status(lambda s: s["open"] == 0)["requests"]
        refused = answer.count(b"HTTP/1.1 429 ")
        self.assertEqual(refused, 1, f"{served} of 2000 served in {seconds:.2f} s, none refused")
        self.assertTrue(120 <= served <= 121 + 40 * seconds, f"{served} served in {seconds:.2f} s")

    @staticmethod
    def send_and_read(tls, data):
        """Sends and reads by turns until the server closes, and returns what it said. One thread
        does both: with two on one TLS socket, recv now and then says EAGAIN for no reason. Any
        error but those of a closed connection is the test's failure."""
        closed = (ConnectionResetError, BrokenPipeError, ssl.SSLEOFError, ssl.SSLZeroReturnError)
        tls.setblocking(False)
        left = memoryview(data)
        answer = b""
        while True:
            waits_to_read = waits_to_write = False
            try:
                piece = tls.recv(65536)
                if not piece:
                    return answer
                answer += piece
            except ssl.SSLWantReadError:
                waits_to_read = True
            except closed:
                return answer
            if left:
                try:
                    left = left[tls.send(left):]
                    continue
                except ssl.SSLWantWriteError:
                    waits_to_write = True
                except ssl.SSLWantReadError:
                    pass
                except closed:
                    left = left[:0]  # it has heard enough; its last words may still be here
                    continue
            if waits_to_read and not any(
                    select.select([tls], [tls] if waits_to_write else [], [], HANG)):
                raise TimeoutError("the server neither answers nor closes")


class Singing(ServerCase):
    def test_four_at_once_and_a_fifth(self):
        phones = [self.phone(f"{NET}{i + 1}") for i in range(4)]
        self.assertEqual([p.singer for p in phones], [1, 2, 3, 4])
        fifth = self.phone(NET + "9")
        self.assertEqual(fifth.welcome, {"error": "full"})
        self.assertEqual(fifth.closed(), 4001)

        sent, waited = {}, {}
        start = console_ms()

        def sing(index):
            # As the page does: one note every 10 ms, however late this thread wakes up. A late
            # batch holds older notes, never some from before the last batch's end.
            phone = phones[index]
            sent[index] = []
            waited[index] = []
            start = console_ms()
            for i in range(60):
                times = [round(start + 50 * i - 40 + 10 * k, 3) for k in range(5)]
                sent[index] += times
                phone.batch(times, hz=200 + index)
                left = console_ms()
                waited[index] += [left - t for t in times]
                time.sleep(max(0, start + (i + 1) * 50 - left) / 1000)
        threads = [threading.Thread(target=sing, args=(i,)) for i in range(4)]
        for thread in threads:
            thread.start()
        # Meanwhile others load the page; nobody waits.
        for _ in range(5):
            self.assertEqual(self.ask("GET", "/")[0], 200)
        for thread in threads:
            thread.join()
        status = self.server.wait_status(lambda s: sum(p["frames"] for p in s["phones"]) == 1200)
        for index, phone in enumerate(status["phones"]):
            got = [n for n in self.server.notes if n[0] == index]
            self.assertEqual({n[2] for n in got}, {200 + index})
            self.assertEqual(len(got), 300)
            for note, time_ms in zip(got, sent[index]):
                self.assertAlmostEqual(note[1], time_ms, delta=.01)
            self.assertEqual((phone["batches"], phone["lost"], phone["late"], phone["backwards"]),
                             (60, 0, 0, 0))
            # How old the notes were at the PS5, beside how old they were when they left.
            left = sorted(waited[index])[len(got) * 95 // 100]
            allowed = left + 30 + 4 * watch.worst(start)
            self.assertLess(phone["delay95"], allowed, f"95 % had left after {left:.0f} ms")
        self.assertEqual(status["full"], 1)
        self.assertEqual(status["dropped"], 0)

    def test_four_measure_at_once(self):
        """What four phones send while all are calibrated: notes and a number every millisecond,
        written as long as they get."""
        phones = [self.phone(f"{NET}{i + 1}") for i in range(4)]
        self.server.say("measure 15")
        for phone in phones:
            while phone.message()["measure"] != 1:
                pass
        largest = [0] * 4

        def report(index):
            phone = phones[index]
            # A phone's clock can be far on, so its times have many digits.
            offset = -86400000.123
            start, first = time.monotonic(), console_ms() - offset
            for i in range(80):
                now = first + 50 * i
                batch = dict(seq=i, offset=offset, rtt=123.45,
                             notes=[[round(now - 50 + 10 * k, 2), 1046.55, -119.9] for k in range(5)],
                             tones=[[round(now - 50 + k + .01, 2), 12345678, .987] for k in range(50)])
                largest[index] = max(largest[index], len(json.dumps(batch)))
                phone.send(batch)
                time.sleep(max(0, start + (i + 1) * .05 - time.monotonic()))
        threads = [threading.Thread(target=report, args=(i,)) for i in range(4)]
        for thread in threads:
            thread.start()
        for thread in threads:
            thread.join()
        status = self.server.wait_status(lambda s: sum(p["readings"] for p in s["phones"]) == 16000)
        print(f"\nFour phones measuring: {[p['readings'] for p in status['phones']]} readings, "
              f"largest message {max(largest)} of 8192 bytes")
        for phone in status["phones"]:
            self.assertEqual((phone["batches"], phone["lost"], phone["late"], phone["frames"],
                              phone["readings"]), (80, 0, 0, 400, 4000))
        self.assertEqual((status["dropped"], status["readings_dropped"]), (0, 0))
        self.assertLess(max(largest), 8192)

        # One is done; the others go on.
        self.server.say("measure 10")
        while phones[0].message()["measure"]:
            pass
        for phone in phones:
            phone.send(dict(seq=80, offset=0, rtt=1, notes=[[console_ms(), 440, -20]],
                            tones=[[console_ms(), 100, .5]]))
        status = self.server.wait_status(lambda s: sum(p["batches"] for p in s["phones"]) == 324)
        self.assertEqual([p["readings"] for p in status["phones"]], [4000, 4001, 4000, 4001])

    def test_readings_outlast_a_stall(self):
        phones = [self.phone(f"{NET}{i + 1}") for i in range(4)]
        self.server.say("measure 15")
        for phone in phones:
            while phone.message()["measure"] != 1:
                pass
        self.server.say("pause")  # the frame thread stands still for 1.5 s
        time.sleep(.1)
        for i in range(30):
            now = console_ms()
            for phone in phones:
                phone.send(dict(seq=i, offset=0, rtt=1, notes=[[now, 440, -20]],
                                tones=[[now - 50 + k, 100, .5] for k in range(50)]))
            time.sleep(.05)
        self.server.wait_status(lambda s: sum(p["batches"] for p in s["phones"]) == 120)
        self.server.say("resume")
        status = self.server.wait_status(lambda s: sum(p["readings"] for p in s["phones"]) == 6000)
        self.assertEqual(status["readings_dropped"], 0)

    def test_new_orders_arrive_at_once(self):
        first, second = self.phone(), self.phone()
        self.assertEqual((second.welcome["singer"], second.welcome["phone"]), (2, 2))

        def after(command, phone):
            """What the phone hears next that is different, and how long it took (ms)."""
            before = {k: phone.last[k] for k in ("singer", "waiting", "measure", "save")}
            start = console_ms()
            self.server.say(command)
            while True:
                message = phone.message()
                now = {k: message[k] for k in before}
                if now != before:
                    phone.last = message
                    # The regular message comes once a second; waiting for it would show.
                    return now, in_time(start, 500, f"'{command}'")
        first.last, second.last = first.welcome, second.welcome
        slowest = 0
        for command, phone, expected in (
                ("assign 0 2", first, dict(singer=2, waiting=0)),
                ("assign 1 1", second, dict(singer=1, waiting=0)),
                ("assign 1 -1", second, dict(singer=2, waiting=1)),
                ("assign 1 3", second, dict(singer=3, waiting=0)),
                ("measure 2", second, dict(measure=1)),
                ("save 1 291", second, dict(save=291)),
                ("save 1 -2", second, dict(save=-2))):
            got, took = after(command, phone)
            self.assertEqual({k: got[k] for k in expected}, expected, command)
            slowest = max(slowest, took)
        print(f"\nSlowest order: {slowest:.0f} ms")

    def test_offset_and_drift(self):
        """A phone whose clock started elsewhere and runs 200 ppm fast, measuring as the page does.
        The PS5 read its clock some time between question and answer, so its time is at most half
        the round trip off, and the drift since then. How long a round trip takes is the PC's."""
        def to_phone(console):
            return (console - 123456.789) * 1.0002

        conn = self.https()
        phone = self.phone()
        sent = []
        for batch in range(100):
            if batch % 50 == 0:
                best = None
                for _ in range(7):
                    before = to_phone(console_ms())
                    clock = float(self.ask("GET", "/clock", connection=conn)[1])
                    after = to_phone(console_ms())
                    if not best or after - before < best[0]:
                        best = after - before, clock - (before + after) / 2, after
            now = console_ms()
            off = best[0] / 2 + (to_phone(now) - best[2] + best[0]) * .0002
            sent.append((now, off))
            phone.batch([to_phone(now)], offset=best[1], rtt=best[0])
            time.sleep(.05)
        self.server.wait_for(lambda: len(self.server.notes) == 100)
        errors = [abs(note[1] - now) for note, (now, _) in zip(self.server.notes, sent)]
        for error, (_, off) in zip(errors, sent):
            self.assertLess(error, off + .01)
        print(f"\nClocks off by up to {max(errors):.2f} ms, allowed {max(off for _, off in sent):.2f}")
        self.server.wait_status(lambda s: s["phones"][0]["syncs"] == 2)

    def test_numbering(self):
        phone = self.phone()
        now = console_ms()
        for i, seq in enumerate((0, 3, 3, 1)):
            phone.batch([now + 10 * i], seq=seq)
        status = self.server.wait_status(lambda s: s["phones"][0]["late"] == 2)
        self.assertEqual(status["phones"][0]["lost"], 2)
        self.assertEqual(status["phones"][0]["batches"], 2)
        phone.batch(seq=5, times=[console_ms() - 3600e3])
        while (message := phone.message()) != {"error": "clock"}:
            self.assertIn("singer", message)

    def test_times_never_run_backwards(self):
        """A phone whose audio clock was put right sends some times again. They are dropped, as
        the scoring can't use them, and counted; the rest goes on."""
        phone = self.phone()
        now = round(console_ms()) - 100
        phone.batch([now, now + 10, now + 20])
        phone.batch([now + 5, now + 15, now + 20, now + 25, now + 35])
        status = self.server.wait_status(lambda s: s["phones"][0]["batches"] == 2)["phones"][0]
        self.server.wait_for(lambda: len(self.server.notes) == 5)
        self.assertEqual([round(n[1] - now) for n in self.server.notes], [0, 10, 20, 25, 35])
        self.assertEqual((status["frames"], status["backwards"], status["lost"], status["late"]),
                         (5, 3, 0, 0))

    def test_ring_overflow_is_counted(self):
        phone = self.phone()
        self.server.say("pause")
        time.sleep(.1)
        now = console_ms()
        for i in range(100):
            phone.batch([now - 12000 + i * 120 + k * 10 for k in range(12)])
            time.sleep(.01)
        status = self.server.wait_status(lambda s: s["phones"][0]["frames"] == 1200)
        self.assertEqual(status["dropped"], 1200 - 1024)
        self.server.say("resume")
        self.server.wait_for(lambda: len(self.server.notes) == 1024)

    def test_coming_back(self):
        first = self.phone(identity="00000000000000aa")
        self.assertEqual(self.phone(NET + "2").singer, 2)
        first.batch()
        again = self.phone(identity="00000000000000aa", seq=1)  # before the old one is gone
        self.assertEqual(again.singer, 1)
        self.assertEqual(first.closed(), 4002)
        again.batch(seq=1)
        again.close()
        self.server.wait_status(lambda s: not s["phones"][0]["connected"])
        reloaded = self.phone(identity="00000000000000aa", seq=0)
        self.assertEqual(reloaded.singer, 1)
        reloaded.batch()
        status = self.server.wait_status(lambda s: s["phones"][0]["batches"] == 3)
        self.assertEqual(status["phones"][0]["joins"], 3)
        self.assertEqual((status["phones"][0]["lost"], status["phones"][0]["late"]), (0, 0))

    def test_codes(self):
        wrong = "A" * 8 if self.server.code != "A" * 8 else "B" * 8
        for _ in range(5):
            phone = self.phone(code=wrong)
            self.assertEqual(phone.welcome, {"error": "code"})
            self.assertEqual(phone.closed(), 4001)
        self.assertEqual(self.phone().welcome, {"error": "wait"})  # now even the right one waits
        self.assertEqual(self.phone(NET + "2").singer, 1)  # but not for somebody else
        status = self.server.wait_status(lambda s: s["wrong_codes"] >= 5)
        self.assertEqual((status["wrong_codes"], status["full"]), (5, 0))

    def test_post_instead(self):
        conn = self.https()
        who = {"code": self.server.code, "id": "00000000000000bb"}

        def send(path, **fields):
            status, data, _ = self.ask("POST", path, json.dumps({**who, **fields}).encode(),
                                       connection=conn)
            return status, json.loads(data)

        def batch(seq, **more):
            return send("/post", seq=seq, offset=0, rtt=2,
                        **{"notes": [[round(console_ms(), 2), 330, -20]], **more})
        self.assertEqual(batch(0), (410, {"error": "join"}))
        self.assertEqual(send("/join", seq=0), (200, dict(singer=1, batches=0, lost=0, measure=0, save=-1, phone=1,
                                                           waiting=0)))
        for seq, count, lost in ((0,1,0), (3,2,2), (3,2,2)):
            self.assertEqual(batch(seq), (200, dict(singer=1, batches=count, lost=lost, measure=0, save=-1, phone=1,
                                                           waiting=0)))
        self.assertEqual(batch(4, notes=[[1, 330, -20]]), (409, {"error": "clock"}))
        status = self.server.wait_status(lambda s: s["phones"][0]["wrong_time"])["phones"][0]
        self.assertEqual((status["by_post"], status["lost"], status["late"], status["wrong_time"]),
                         (1, 2, 1, 1))
        self.assertEqual(batch(5, code="A" * 8), (403, {"error": "code"}))
        self.server.wait_status(lambda s: not s["phones"][0]["connected"])  # silence
        self.assertEqual(batch(5)[0], 410)


class Trouble(ServerCase):
    def alive(self, address=NET + "200"):
        """A well-behaved phone gets its page and its notes through within 3 seconds."""
        start = console_ms()
        phone = self.phone(address)
        self.assertIsNotNone(phone.singer, phone.welcome)
        before = len(self.server.notes)
        phone.batch()
        self.server.wait_for(lambda: len(self.server.notes) > before)
        # TCP, TLS, the WebSocket and joining go there and back, then the note goes there.
        in_time(start, 3000, "a good phone", wakings=10)
        phone.close()

    def test_random_bytes(self):
        rng = random.Random(38)
        for i in range(12):  # instead of TLS
            raw = self.connect(f"{NET}{i + 10}")
            raw.settimeout(5)
            raw.sendall(rng.randbytes(rng.randrange(1, 3000)))
            raw.shutdown(socket.SHUT_WR)
            try:
                while raw.recv(4096):
                    pass
            except OSError:
                pass
        for i in range(12):  # inside TLS
            self.raw(rng.randbytes(rng.randrange(9000, 30000)), f"{NET}{i + 30}")
        for i in range(12):  # a good handshake, then no TLS any more
            tls = self.tls(f"{NET}{i + 50}")
            raw = socket.socket(fileno=os.dup(tls.fileno()))
            self.addCleanup(raw.close)
            raw.sendall(b"\x17\x03\x03" + rng.randbytes(500))
            raw.settimeout(5)
            try:
                while raw.recv(4096):
                    pass
            except OSError:
                pass
        for i in range(12):  # as a WebSocket, before and after joining
            phone = self.phone(f"{NET}{i + 70}", "00000000000000dd", join=i % 2 == 0)
            phone.tls.sendall(rng.randbytes(2000))
            self.assertIn(phone.closed(), (0, 1002, 1008))
        self.alive()
        self.server.wait_status(lambda s: s["open"] <= 2)

    def test_broken_websocket_messages(self):
        good = dict(seq=0, offset=0, rtt=1, notes=[[1, 440, -12]])
        for bad in (b"{}", b"", b"\xff" * 10, b" " * 8192, json.dumps({**good, "code": "A" * 8}).encode(),
                    json.dumps({**good, "notes": [[1, 440, -12]] * 13}).encode()):
            phone = self.phone(identity="00000000000000ee")
            phone.frame(bad)
            self.assertEqual(phone.closed(), 1008)
        phone = self.phone(join=False)  # notes without showing the code
        phone.send(good)
        self.assertEqual(phone.closed(), 1008)
        for raw in (b"\x81\xfe\xff\xff", b"\x81\xff" + b"\0" * 8, b"\x01\x81abcd", b"\x81\x01a"):
            phone = self.phone(NET + "2", "00000000000000ee")
            phone.tls.sendall(raw)
            self.assertEqual(phone.closed(), 1002)
        phone = self.phone(NET + "3")
        phone.frame(b"hello", 0x89)
        while (answer := phone.read())[0] != 0x8a:
            pass
        self.assertEqual(answer[1], b"hello")
        phone.frame(struct.pack("!H", 1000), 0x88)
        self.assertEqual(phone.closed(), 1000)

    def test_too_many_messages(self):
        """120 at once and then 40 a second. All are sent in one go, so that they come faster than
        that on any PC."""
        phone = self.phone()
        start = now = console_ms()
        frames = []
        phone.tls, tls = SimpleNamespace(sendall=frames.append), phone.tls
        for i in range(2000):
            phone.batch([now + i * .01])
        phone.tls = tls
        try:
            tls.sendall(b"".join(frames))
        except OSError:
            pass
        self.assertIn(phone.closed(), (0, 1008))
        seconds = (console_ms() - start) / 1000
        status = self.server.wait_status(lambda s: s["bad_messages"])
        # Joining was one of the 120.
        took = status["phones"][0]["batches"]
        self.assertTrue(119 <= took <= 121 + 40 * seconds, f"{took} messages in {seconds:.2f} s")
        self.alive()

    def test_slow_and_silent(self):
        held = []
        for i in range(8):  # says nothing at all
            held.append(self.connect(NET + "10"))
        for i in range(8):  # says nothing after the handshake, or half a request
            tls = self.tls(NET + "11")
            if i % 2:
                tls.sendall(b"GET / HT")
            held.append(tls)
        self.alive()
        # One letter a second doesn't buy more time either.
        slow = self.tls(NET + "12")
        start = console_ms()
        try:
            for letter in f"GET / HTTP/1.1\r\nHost: {self.server.host}\r\n\r\n".encode():
                slow.sendall(bytes([letter]))
                time.sleep(1)
                if select.select([slow], [], [], 0)[0] and not slow.recv(1):
                    break
        except OSError:
            pass
        in_time(start, 12000, "the slow request")
        status = self.server.wait_status(lambda s: s["open"] <= 5)
        self.assertGreaterEqual(status["timeouts"], 13)
        self.alive()

    def test_a_phone_that_never_reads(self):
        phone = self.phone(join=False)
        phone.tls.setsockopt(socket.SOL_SOCKET, socket.SO_RCVBUF, 1)
        phone.send(dict(code=self.server.code, id=phone.identity, seq=0))
        for _ in range(100):
            phone.frame(b"x" * 125, 0x89)  # asks for pongs and never takes them
        for _ in range(8):  # wants the page many times, never reads it
            self.tls(NET + "13").sendall(
                f"GET /phone.js HTTP/1.1\r\nHost: {self.server.host}\r\n\r\n".encode() * 40)
        self.alive()

    def test_abandoned(self):
        for i in range(30):
            raw = self.connect(f"{NET}{i + 10}")
            if i % 3 == 1:
                raw.sendall(b"\x16\x03\x01")
            elif i % 3 == 2:
                raw.setsockopt(socket.SOL_SOCKET, socket.SO_LINGER, struct.pack("ii", 1, 0))
            raw.close()
        for i in range(10):
            phone = self.phone(f"{NET}{i + 50}", identity="00000000000000cc")
            phone.tls.setsockopt(socket.SOL_SOCKET, socket.SO_LINGER, struct.pack("ii", 1, 0))
            phone.batch()
            phone.tls.close()
        self.server.wait_status(lambda s: s["open"] == 0)
        self.alive()

    def test_full_house(self):
        """Idle browsers give way; the singers stay."""
        phones = [self.phone(f"{NET}{i + 1}") for i in range(4)]
        idle = []
        for i in range(40):
            tls = self.tls(f"{NET}{i // 8 + 20}")
            idle.append(tls)
            time.sleep(.02)
        self.assertEqual(self.ask("GET", "/")[0], 200)
        status = self.server.status()
        self.assertEqual([p["connected"] for p in status["phones"]], [1] * 4)
        self.assertLessEqual(status["open"], 24)
        for phone in phones:
            phone.batch()
        self.server.wait_for(lambda: len(self.server.notes) == 4)
        greedy = [self.connect(NET + "30") for _ in range(20)]
        self.server.wait_status(lambda s: s["refused_full"] > 0)
        del greedy

    def test_connection_flood(self):
        """One address may connect 30 times at once and then ten times a second. The flood goes on
        for a second and until it is well above that, however long this PC takes, and every
        connection is counted.
        Each is waited for, as a full queue would hold back the next ones for a second."""
        start = console_ms()

        def allowed():
            return 31 + 10 * (console_ms() - start) / 1000
        sent = 0
        while sent < allowed() + 40 or console_ms() < start + 1000:
            self.assertLess(console_ms() - start, HANG * 1000, f"only {sent} connections were made")
            for _ in range(10):
                with self.connect(NET + "10") as raw:
                    raw.shutdown(socket.SHUT_WR)
                    try:
                        while raw.recv(4096):
                            pass
                    except TimeoutError:
                        raise
                    except ConnectionError:
                        pass
                sent += 1
        most = allowed()
        status = self.server.wait_status(lambda s: s["accepted"] + s["refused_rate"] >= sent)
        self.assertEqual(status["accepted"] + status["refused_rate"], sent)
        self.assertTrue(30 <= status["accepted"] <= most,
                        f"{status['accepted']} of {sent} let in, allowed {most:.1f}")
        self.alive()


class Network(ServerCase):
    def test_same_port_after_restart(self):
        phone = self.phone()
        phone.batch()
        old = self.server.link
        self.server.say("stop")
        self.assertEqual(phone.closed(), 0)
        self.server.say("start")
        self.server.wait_for(lambda: len(self.server.links) == 2)
        self.assertEqual(self.server.host, old.split("/")[2])
        self.assertTrue(self.server.link != old)
        self.server.say("stop")
        self.server.wait_for(lambda: sum("stopped: " in line for line in self.server.log) == 2)
        loads = [float(line.split("load ")[1].split(" ")[0]) for line in self.server.log if " load " in line]
        self.assertLess(max(loads), 100)
        self.server.say("start")
        self.server.wait_for(lambda: len(self.server.links) == 3)
        self.assertEqual(self.phone().singer, 2)  # somebody new; number 1 may still come back
        other = Server()  # and as another process
        self.phone_on(other)
        port = other.port
        other.quit()
        again = Server(port)
        self.addCleanup(again.quit)
        self.assertEqual(again.port, port)
        self.phone_on(again)

    def test_the_ports_of_the_game(self):
        """The list the game uses: the first free port, kept while the address stays. All of them
        are held here, so nobody else on this PC can take or free one at the wrong moment."""
        held = {}
        for port in (8443, 9443, 10443, 18443, 28443, 38443):
            holder = socket.socket()
            self.addCleanup(holder.close)
            try:
                holder.bind((HOME, port))
            except OSError:
                continue  # somebody has it on all addresses; just as good
            holder.listen()
            held[port] = holder
        free = [port for port in sorted(held) if port > 8443]
        self.assertGreaterEqual(len(free), 2, f"other programs have nearly all ports. {busy()}")
        held[free[1]].close()
        server = Server(None)
        self.addCleanup(server.quit)
        self.assertEqual(server.port, free[1])
        self.phone_on(server)
        held[free[0]].close()  # an earlier one gets free: the phones know the other
        server.say("address none 0")
        server.wait_status(lambda s: s["state"] == 2)
        server.say(f"address {HOME} 8")
        server.wait_status(lambda s: s["state"] == 1)
        self.assertEqual((server.port, len(server.links)), (free[1], 1))
        server.say("stop")
        server.say("start")
        server.wait_for(lambda: len(server.links) == 2)
        self.assertEqual(server.port, free[0])

    def phone_on(self, server):
        phone = Phone(server)
        self.addCleanup(phone.close)
        self.assertEqual(phone.singer, 1)

    def test_other_subnet(self):
        a, b, c, _ = map(int, HOME.split("."))
        stranger = f"{a}.{b}.{c ^ 1}.1"
        self.tls(stranger).close()  # no stranger yet
        self.server.say(f"address {HOME} 24")
        refused = False
        while not refused:  # it looks at its address every other second
            time.sleep(.1)
            before = self.server.status()["refused_subnet"]
            try:
                self.tls(stranger).close()
            except TimeoutError:
                raise
            except (OSError, EOFError):
                refused = True
        self.server.wait_status(lambda s: s["refused_subnet"] == before + 1)
        self.assertEqual(self.phone(NET + "7").singer, 1)

    def test_network_goes_and_comes(self):
        certificate = ssl.get_server_certificate(self.server.target)
        phone = self.phone()
        self.server.say("address none 0")
        self.server.wait_status(lambda s: s["state"] == 2)
        with self.assertRaises(OSError):
            self.connect()
        self.server.say(f"address {HOME} 8")
        self.server.wait_status(lambda s: s["state"] == 1)
        # Same address: the certificate the phone accepted and the link still hold.
        self.assertEqual(certificate, ssl.get_server_certificate(self.server.target))
        self.assertEqual(len(self.server.links), 1)
        phone.batch()
        self.server.wait_for(lambda: len(self.server.notes) == 1)
        # Another address: another certificate and link.
        self.server.say(f"address {NET}5 8")
        self.server.wait_for(lambda: len(self.server.links) == 2)
        self.assertTrue(NET + "5" in self.server.link)
        self.assertNotEqual(certificate, ssl.get_server_certificate((NET + "5", self.server.port)))

    def test_standing_still(self):
        phone = self.phone()
        self.server.say("stall 4000")  # as when the PS button stops the title
        status = self.server.wait_status(lambda s: s["listens"] == 2)
        self.assertEqual(status["stalls"], 1)
        phone.batch()
        self.server.wait_for(lambda: len(self.server.notes) == 1)


if __name__ == "__main__":
    main()
