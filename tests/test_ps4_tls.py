#!/usr/bin/env python3
# GoldenNote - Integration test proving ps4/http_ps4.cpp refuses self-signed HTTPS on PC.
# Copyright (C) 2026 GoldenNote contributors
# SPDX-License-Identifier: GPL-3.0-or-later

import http.server
import os
import shutil
import socket
import ssl
import subprocess
import tempfile
import threading
import unittest
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]


class _OkHandler(http.server.BaseHTTPRequestHandler):
    def do_GET(self):
        self.send_response(200)
        self.send_header("Content-Type", "text/plain")
        self.send_header("Content-Length", "2")
        self.end_headers()
        self.wfile.write(b"ok")

    def log_message(self, format, *args):
        pass


class TestPs4TlsVerification(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.work = Path(tempfile.mkdtemp(prefix="ps4_tls_test_"))
        cls.harness = cls.work / "ps4_tls_harness"
        cxx = os.environ.get("HOST_CXX", "clang++")
        subprocess.run(
            [
                cxx,
                "-std=c++20",
                "-O1",
                "-g",
                "-Wall",
                "-Wextra",
                "-Werror",
                "-I",
                str(ROOT / "src"),
                "-I",
                str(ROOT / "ps4"),
                str(ROOT / "tests" / "ps4_tls_harness.cpp"),
                str(ROOT / "ps4" / "http_ps4.cpp"),
                "-lcurl",
                "-o",
                str(cls.harness),
            ],
            check=True,
        )

        # Generate a self-signed certificate for both loopback addresses.
        cls.cert_pem = cls.work / "selfsigned.pem"
        cls.key_pem = cls.work / "selfsigned.key"
        subprocess.run(
            [
                "openssl",
                "req",
                "-x509",
                "-newkey",
                "rsa:2048",
                "-keyout",
                str(cls.key_pem),
                "-out",
                str(cls.cert_pem),
                "-days",
                "1",
                "-nodes",
                "-subj",
                "/CN=127.0.0.1",
                "-addext",
                "subjectAltName=IP:127.0.0.1,IP:::1",
            ],
            check=True,
            stdout=subprocess.DEVNULL,
            stderr=subprocess.DEVNULL,
        )

        ctx = ssl.SSLContext(ssl.PROTOCOL_TLS_SERVER)
        ctx.load_cert_chain(certfile=str(cls.cert_pem), keyfile=str(cls.key_pem))
        cls.server = http.server.HTTPServer(("127.0.0.1", 0), _OkHandler)
        cls.server.socket = ctx.wrap_socket(cls.server.socket, server_side=True)
        cls.port = cls.server.server_address[1]
        cls.thread = threading.Thread(target=cls.server.serve_forever, daemon=True)
        cls.thread.start()

    @classmethod
    def tearDownClass(cls):
        cls.server.shutdown()
        cls.server.server_close()
        shutil.rmtree(cls.work, ignore_errors=True)

    def _run(self, ca_path: str, url=None) -> dict:
        out = subprocess.check_output(
            [str(self.harness), ca_path, url or f"https://127.0.0.1:{self.port}/"],
            env=dict(os.environ, NO_PROXY="*", no_proxy="*"),
            text=True,
            timeout=10,
        )
        result = {}
        for line in out.splitlines():
            k, _, v = line.partition("=")
            result[k] = v
        return result

    def test_missing_ca_bundle_refuses_connection(self):
        res = self._run("")
        self.assertEqual(res["status"], "0")
        self.assertEqual(res["error"], "tls: certificate list missing")

    def test_self_signed_certificate_refused_against_mozilla_bundle(self):
        bundle = ROOT / "ps4" / "cacert.pem"
        self.assertTrue(bundle.is_file(), "ps4/cacert.pem must exist")
        res = self._run(str(bundle))
        self.assertEqual(res["status"], "0")
        self.assertEqual(res["error"], "tls")

    def test_trusted_certificate_succeeds(self):
        res = self._run(str(self.cert_pem))
        self.assertEqual(res["status"], "200")
        self.assertEqual(res["error"], "")
        self.assertEqual(res["body"], "ok")
        self.assertEqual(res["family"], "IPv4")

    def test_ipv6_lookup_transport(self):
        class Server(http.server.HTTPServer):
            address_family = socket.AF_INET6

        try:
            server = Server(("::1", 0), _OkHandler)
        except OSError as error:
            self.skipTest(f"IPv6 loopback unavailable: {error}")
        self.addCleanup(server.server_close)
        ctx = ssl.SSLContext(ssl.PROTOCOL_TLS_SERVER)
        ctx.load_cert_chain(certfile=str(self.cert_pem), keyfile=str(self.key_pem))
        server.socket = ctx.wrap_socket(server.socket, server_side=True)
        threading.Thread(target=server.serve_forever, daemon=True).start()
        self.addCleanup(server.shutdown)
        res = self._run(str(self.cert_pem), f"https://[::1]:{server.server_port}/")
        self.assertEqual(res["status"], "200")
        self.assertEqual(res["family"], "IPv6")
        self.assertEqual(res["body"], "ok")


if __name__ == "__main__":
    unittest.main()
