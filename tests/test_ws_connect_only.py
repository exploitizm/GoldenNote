#!/usr/bin/env python3
# GoldenNote - Integration tests for src/online/ws_connect_only.cpp:
# refusals, wrong Sec-WebSocket-Accept, ALPN HTTP/1.1, framing, abort, and strict TLS checks.
# Copyright (C) 2026 GoldenNote contributors
# SPDX-License-Identifier: GPL-3.0-or-later

import base64
import hashlib
import os
import shutil
import socket
import ssl
import struct
import subprocess
import tempfile
import threading
import time
import unittest
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
WS_GUID = b"258EAFA5-E914-47DA-95CA-C5AB0DC85B11"


def ws_accept(key: str) -> str:
    digest = hashlib.sha1(key.encode("ascii") + WS_GUID).digest()
    return base64.b64encode(digest).decode("ascii")


def make_server_frame(opcode: int, payload: bytes, fin: bool = True, rsv: int = 0, masked: bool = False) -> bytes:
    b0 = (0x80 if fin else 0) | (rsv & 0x70) | (opcode & 0x0F)
    mask_bit = 0x80 if masked else 0
    n = len(payload)
    if n < 126:
        hdr = bytes([b0, mask_bit | n])
    elif n <= 65535:
        hdr = struct.pack("!BBH", b0, mask_bit | 126, n)
    else:
        hdr = struct.pack("!BBQ", b0, mask_bit | 127, n)
    if masked:
        mask = b"\x11\x22\x33\x44"
        hdr += mask
        payload = bytes(b ^ mask[i & 3] for i, b in enumerate(payload))
    return hdr + payload


def read_client_frame(conn: socket.socket) -> tuple[int, bytes]:
    def recv_exact(n: int) -> bytes:
        buf = bytearray()
        while len(buf) < n:
            chunk = conn.recv(n - len(buf))
            if not chunk:
                raise EOFError("closed")
            buf.extend(chunk)
        return bytes(buf)

    b0, b1 = recv_exact(2)
    if (b1 & 0x80) == 0:
        raise ValueError("client frame must be masked")
    length = b1 & 0x7F
    if length == 126:
        length = struct.unpack("!H", recv_exact(2))[0]
    elif length == 127:
        length = struct.unpack("!Q", recv_exact(8))[0]
    mask = recv_exact(4)
    raw = recv_exact(length)
    payload = bytes(b ^ mask[i & 3] for i, b in enumerate(raw))
    return b0 & 0x0F, payload


def read_http_head(conn: socket.socket) -> bytes:
    buf = bytearray()
    while b"\r\n\r\n" not in buf and len(buf) < 16384:
        chunk = conn.recv(4096)
        if not chunk:
            break
        buf.extend(chunk)
    return bytes(buf)


def parse_headers(raw_head: bytes) -> dict[str, str]:
    text = raw_head.split(b"\r\n\r\n", 1)[0].decode("latin1")
    out = {}
    for line in text.split("\r\n")[1:]:
        if ":" in line:
            k, v = line.split(":", 1)
            out[k.strip().lower()] = v.strip()
    return out


class OneShotServer:
    def __init__(self, handler, ssl_ctx: ssl.SSLContext | None = None):
        self.handler = handler
        self.ssl_ctx = ssl_ctx
        self.sock = socket.socket(socket.AF_INET, socket.SOCK_STREAM)
        self.sock.setsockopt(socket.SOL_SOCKET, socket.SO_REUSEADDR, 1)
        self.sock.bind(("127.0.0.1", 0))
        self.sock.listen(4)
        self.sock.settimeout(5.0)
        self.port = self.sock.getsockname()[1]
        self.error = None
        self.recorded = {}
        self.thread = threading.Thread(target=self._run, daemon=True)
        self.thread.start()

    def _run(self):
        try:
            conn, _ = self.sock.accept()
            conn.settimeout(5.0)
            try:
                if self.ssl_ctx is not None:
                    conn = self.ssl_ctx.wrap_socket(conn, server_side=True)
                self.handler(conn, self.recorded)
            finally:
                try:
                    conn.close()
                except OSError:
                    pass
        except Exception as exc:
            self.error = exc
        finally:
            try:
                self.sock.close()
            except OSError:
                pass

    def join(self):
        self.thread.join(timeout=5.0)


def openssl(*args):
    subprocess.run(
        ["openssl", *args],
        check=True,
        stdout=subprocess.DEVNULL,
        stderr=subprocess.DEVNULL,
    )


class TestWsConnectOnly(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.work = Path(tempfile.mkdtemp(prefix="ws_connect_only_test_"))
        cls.harness = cls.work / "ws_connect_only_harness"
        cxx = os.environ.get("HOST_CXX", "clang++")
        cc = os.environ.get("HOST_CC", "clang")
        yyjson_o = cls.work / "yyjson.o"
        subprocess.run(
            [cc, "-std=c11", "-O1", "-g", "-w", "-c",
             str(ROOT / "src/third_party/yyjson/yyjson.c"), "-o", str(yyjson_o)],
            check=True,
        )
        subprocess.run(
            [
                cxx,
                "-std=c++20",
                "-O1",
                "-g",
                "-pthread",
                "-fsanitize=address,undefined",
                "-fno-sanitize-recover=all",
                "-Wall",
                "-Wextra",
                "-Werror",
                "-I",
                str(ROOT / "src"),
                str(ROOT / "tests/ws_connect_only_harness.cpp"),
                str(ROOT / "src/online/ws_connect_only.cpp"),
                str(ROOT / "src/online/ws_codec.cpp"),
                str(ROOT / "src/online/clock.cpp"),
                str(ROOT / "src/online/protocol.cpp"),
                str(yyjson_o),
                "-lcurl",
                "-o",
                str(cls.harness),
            ],
            check=True,
        )

        # Generate a test CA + valid cert (127.0.0.1), wrong-name cert, and expired cert.
        cls.ca_key = cls.work / "ca.key"
        cls.ca_cert = cls.work / "ca.pem"
        openssl(
            "req", "-x509", "-newkey", "rsa:2048", "-nodes",
            "-keyout", str(cls.ca_key), "-out", str(cls.ca_cert),
            "-days", "10", "-subj", "/CN=GoldenNoteTestCA",
        )

        def issue_cert(name: str, san: str, days: int | None = 5, expired: bool = False):
            key = cls.work / f"{name}.key"
            csr = cls.work / f"{name}.csr"
            cert = cls.work / f"{name}.pem"
            ext = cls.work / f"{name}.ext"
            ext.write_text(f"subjectAltName={san}\n", encoding="utf-8")
            openssl("req", "-newkey", "rsa:2048", "-nodes",
                    "-keyout", str(key), "-out", str(csr), "-subj", f"/CN={name}")
            if not expired:
                openssl("x509", "-req", "-in", str(csr), "-CA", str(cls.ca_cert),
                        "-CAkey", str(cls.ca_key), "-CAcreateserial",
                        "-out", str(cert), "-days", str(days), "-extfile", str(ext))
            else:
                # Use openssl ca to issue a cert with explicit past validity dates.
                ca_dir = cls.work / f"ca_{name}"
                (ca_dir / "newcerts").mkdir(parents=True, exist_ok=True)
                (ca_dir / "index.txt").write_text("", encoding="utf-8")
                (ca_dir / "serial").write_text("1000\n", encoding="utf-8")
                cfg = ca_dir / "ca.cnf"
                cfg.write_text(
                    "[ca]\ndefault_ca = CA_default\n"
                    "[CA_default]\n"
                    f"dir = {ca_dir}\n"
                    f"database = {ca_dir}/index.txt\n"
                    f"new_certs_dir = {ca_dir}/newcerts\n"
                    f"certificate = {cls.ca_cert}\n"
                    f"private_key = {cls.ca_key}\n"
                    f"serial = {ca_dir}/serial\n"
                    "default_md = sha256\n"
                    "policy = policy_any\n"
                    "copy_extensions = copy\n"
                    "[policy_any]\ncommonName = supplied\n",
                    encoding="utf-8",
                )
                openssl("ca", "-batch", "-config", str(cfg),
                        "-startdate", "20200101000000Z", "-enddate", "20200102000000Z",
                        "-in", str(csr), "-out", str(cert), "-extfile", str(ext))
            return cert, key

        cls.valid_cert, cls.valid_key = issue_cert("valid", "IP:127.0.0.1")
        cls.wrong_name_cert, cls.wrong_name_key = issue_cert("wrongname", "DNS:wrong.example.test")
        cls.expired_cert, cls.expired_key = issue_cert("expired", "IP:127.0.0.1", expired=True)

    @classmethod
    def tearDownClass(cls):
        shutil.rmtree(cls.work, ignore_errors=True)

    def _run(self, mode: str, url: str, ca: str = "", require_ca: bool = False, headers=()):
        cmd = [str(self.harness), mode, url, ca, "1" if require_ca else "0", *headers]
        out = subprocess.check_output(cmd, text=True, timeout=15)
        res = {"msgs": []}
        for line in out.splitlines():
            k, _, v = line.partition("=")
            if k == "msg":
                res["msgs"].append(v)
            else:
                res[k] = v
        return res

    def test_refusals_not_found_busy_rate_limit(self):
        cases = [
            (404, "no_room", 0),
            (409, "busy", 0),
            (429, "wait", 42),
            (503, "limit", 3600),
        ]
        for status, room_err, retry in cases:
            def handler(conn, rec, st=status, re=room_err, ra=retry):
                _ = read_http_head(conn)
                hdrs = f"HTTP/1.1 {st} Refused\r\nX-Room-Error: {re}\r\n"
                if ra:
                    hdrs += f"Retry-After: {ra}\r\n"
                hdrs += "Content-Length: 0\r\n\r\n"
                conn.sendall(hdrs.encode("ascii"))

            srv = OneShotServer(handler)
            res = self._run("connect_only", f"ws://127.0.0.1:{srv.port}/v1/join",
                            headers=["X-Room-Key:BCDFG"])
            srv.join()
            self.assertEqual(res["ok"], "0")
            self.assertEqual(res["http_status"], str(status))
            self.assertEqual(res["room_error"], room_err)
            self.assertEqual(res["retry_after"], str(retry))

    def test_wrong_accept_key_rejected(self):
        def handler(conn, rec):
            _ = read_http_head(conn)
            conn.sendall(
                b"HTTP/1.1 101 Switching Protocols\r\n"
                b"Upgrade: websocket\r\n"
                b"Connection: Upgrade\r\n"
                b"Sec-WebSocket-Accept: AAAAAAAAAAAAAAAAAAAAAAAAAAA=\r\n\r\n"
            )

        srv = OneShotServer(handler)
        res = self._run("connect_only", f"ws://127.0.0.1:{srv.port}/v1/create")
        srv.join()
        self.assertEqual(res["ok"], "0")
        self.assertEqual(res["transport_err"], "protocol")

    def test_tls_alpn_http11_piggyback_fragments_ping_close(self):
        ctx = ssl.SSLContext(ssl.PROTOCOL_TLS_SERVER)
        ctx.load_cert_chain(certfile=str(self.valid_cert), keyfile=str(self.valid_key))
        ctx.set_alpn_protocols(["h2", "http/1.1"])

        def handler(conn, rec):
            rec["alpn"] = conn.selected_alpn_protocol()
            raw = read_http_head(conn)
            hdrs = parse_headers(raw)
            rec["headers"] = hdrs
            accept = ws_accept(hdrs["sec-websocket-key"])
            # Send HTTP 101 + piggybacked first text frame in one sendall!
            resp = (
                "HTTP/1.1 101 Switching Protocols\r\n"
                "Upgrade: websocket\r\n"
                "Connection: Upgrade\r\n"
                f"Sec-WebSocket-Accept: {accept}\r\n\r\n"
            ).encode("ascii")
            conn.sendall(resp + make_server_frame(0x1, b"first-piggybacked"))
            op, payload = read_client_frame(conn)
            rec["client_msg"] = (op, payload)
            # Send fragmented text with interleaved ping, then close with 4007 (full).
            conn.sendall(make_server_frame(0x1, b"frag-A-", fin=False))
            conn.sendall(make_server_frame(0x9, b"hb"))
            op_pong, pong_payload = read_client_frame(conn)
            rec["pong"] = (op_pong, pong_payload)
            conn.sendall(make_server_frame(0x0, b"frag-B", fin=True))
            conn.sendall(make_server_frame(0x8, struct.pack("!H", 4007) + b"full"))

        srv = OneShotServer(handler, ssl_ctx=ctx)
        res = self._run(
            "send_and_recv",
            f"wss://127.0.0.1:{srv.port}/v1/join",
            ca=str(self.ca_cert),
            require_ca=True,
            headers=["X-Room-Key:BCDFG", "Origin:https://should-not-be-sent"],
        )
        srv.join()
        self.assertIsNone(srv.error)
        self.assertEqual(srv.recorded.get("alpn"), "http/1.1")
        self.assertNotIn("origin", srv.recorded["headers"])
        self.assertNotIn("sec-websocket-extensions", srv.recorded["headers"])
        self.assertEqual(srv.recorded["headers"].get("x-room-key"), "BCDFG")
        self.assertEqual(srv.recorded["client_msg"], (0x1, b"hello-from-client"))
        self.assertEqual(srv.recorded["pong"], (0xA, b"hb"))
        self.assertEqual(res["ok"], "1")
        self.assertEqual(res["msgs"], ["first-piggybacked", "frag-A-frag-B"])
        self.assertEqual(res["closed"], "4007")

    def test_malformed_masked_server_frame_closes_cleanly(self):
        def handler(conn, rec):
            raw = read_http_head(conn)
            hdrs = parse_headers(raw)
            accept = ws_accept(hdrs["sec-websocket-key"])
            resp = (
                "HTTP/1.1 101 Switching Protocols\r\n"
                "Upgrade: websocket\r\n"
                "Connection: Upgrade\r\n"
                f"Sec-WebSocket-Accept: {accept}\r\n\r\n"
            ).encode("ascii")
            conn.sendall(resp)
            _ = read_client_frame(conn)
            conn.sendall(make_server_frame(0x1, b"bad-masked", masked=True))

        srv = OneShotServer(handler)
        res = self._run("send_and_recv", f"ws://127.0.0.1:{srv.port}/v1/create")
        srv.join()
        self.assertEqual(res["ok"], "1")
        self.assertEqual(res.get("poll_error"), "masked server frame")

    def test_abort_during_handshake_returns_under_one_second(self):
        def handler(conn, rec):
            _ = read_http_head(conn)
            time.sleep(3.0)

        srv = OneShotServer(handler)
        t0 = time.monotonic()
        res = self._run("abort_connect", f"ws://127.0.0.1:{srv.port}/v1/create")
        elapsed = time.monotonic() - t0
        srv.join()
        self.assertEqual(res["ok"], "0")
        self.assertEqual(res["transport_err"], "aborted")
        self.assertLess(elapsed, 1.0)

    def test_tls_refuses_missing_ca_wrong_cert_wrong_name_expired(self):
        def noop_handler(conn, rec):
            try:
                _ = read_http_head(conn)
            except Exception:
                pass

        # 1. Missing CA bundle with require_ca=True
        ctx_valid = ssl.SSLContext(ssl.PROTOCOL_TLS_SERVER)
        ctx_valid.load_cert_chain(certfile=str(self.valid_cert), keyfile=str(self.valid_key))
        srv = OneShotServer(noop_handler, ssl_ctx=ctx_valid)
        res = self._run("connect_only", f"wss://127.0.0.1:{srv.port}/v1/create",
                        ca="", require_ca=True)
        self.assertEqual(res["ok"], "0")
        self.assertEqual(res["transport_err"], "tls")
        srv.sock.close()

        # 2. Wrong CA (untrusted cert against ps4/cacert.pem)
        srv = OneShotServer(noop_handler, ssl_ctx=ctx_valid)
        res = self._run("connect_only", f"wss://127.0.0.1:{srv.port}/v1/create",
                        ca=str(ROOT / "ps4/cacert.pem"), require_ca=True)
        srv.join()
        self.assertEqual(res["ok"], "0")
        self.assertEqual(res["transport_err"], "tls")

        # 3. Wrong hostname (trusted CA, SAN=DNS:wrong.example.test, connecting to 127.0.0.1)
        ctx_wrong_name = ssl.SSLContext(ssl.PROTOCOL_TLS_SERVER)
        ctx_wrong_name.load_cert_chain(certfile=str(self.wrong_name_cert),
                                       keyfile=str(self.wrong_name_key))
        srv = OneShotServer(noop_handler, ssl_ctx=ctx_wrong_name)
        res = self._run("connect_only", f"wss://127.0.0.1:{srv.port}/v1/create",
                        ca=str(self.ca_cert), require_ca=True)
        srv.join()
        self.assertEqual(res["ok"], "0")
        self.assertEqual(res["transport_err"], "tls")

        # 4. Expired certificate (trusted CA, valid 2020-01-01..2020-01-02)
        ctx_expired = ssl.SSLContext(ssl.PROTOCOL_TLS_SERVER)
        ctx_expired.load_cert_chain(certfile=str(self.expired_cert),
                                    keyfile=str(self.expired_key))
        srv = OneShotServer(noop_handler, ssl_ctx=ctx_expired)
        res = self._run("connect_only", f"wss://127.0.0.1:{srv.port}/v1/create",
                        ca=str(self.ca_cert), require_ca=True)
        srv.join()
        self.assertEqual(res["ok"], "0")
        self.assertEqual(res["transport_err"], "tls")


if __name__ == "__main__":
    unittest.main()
