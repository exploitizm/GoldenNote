# GoldenNote - Integration tests for FfmpegPlayer + CurlAvio TLS verification (T-062).
# Copyright (C) 2026 GoldenNote contributors
# SPDX-License-Identifier: GPL-3.0-or-later

import http.server
import os
from pathlib import Path
import shutil
import socket
import ssl
import subprocess
import tempfile
import threading
import time
import unittest


ROOT = Path(__file__).resolve().parents[1]


def _run(cmd, **kwargs):
    return subprocess.run(cmd, check=True, stdout=subprocess.PIPE, stderr=subprocess.PIPE,
                          text=True, **kwargs)


def _generate_certs(folder: Path):
    # Root CA
    _run([
        "openssl", "req", "-x509", "-newkey", "ec", "-pkeyopt", "ec_paramgen_curve:P-256",
        "-nodes", "-days", "30",
        "-keyout", str(folder / "ca.key"), "-out", str(folder / "ca.pem"),
        "-subj", "/CN=GoldenNoteTestRootCA",
    ])
    # 1. Self-signed for localhost / 127.0.0.1
    _run([
        "openssl", "req", "-x509", "-newkey", "ec", "-pkeyopt", "ec_paramgen_curve:P-256",
        "-nodes", "-days", "30",
        "-keyout", str(folder / "self.key"), "-out", str(folder / "self.pem"),
        "-subj", "/CN=localhost",
        "-addext", "subjectAltName=DNS:localhost,IP:127.0.0.1",
    ])

    def sign(name, cn, san, expired=False):
        csr = folder / f"{name}.csr"
        key = folder / f"{name}.key"
        pem = folder / f"{name}.pem"
        ext = folder / f"{name}.ext"
        ext.write_text(f"subjectAltName={san}\nbasicConstraints=CA:FALSE\n", encoding="utf-8")
        _run([
            "openssl", "req", "-new", "-newkey", "ec", "-pkeyopt", "ec_paramgen_curve:P-256",
            "-nodes", "-keyout", str(key), "-out", str(csr), "-subj", f"/CN={cn}",
        ])
        if expired:
            db = folder / "index.txt"
            if not db.exists():
                db.write_text("", encoding="utf-8")
            ser = folder / "serial"
            if not ser.exists():
                ser.write_text("1000\n", encoding="utf-8")
            cfg = folder / "ca.cnf"
            cfg.write_text(
                "[ca]\ndefault_ca=CA_default\n"
                "[CA_default]\n"
                f"dir={folder}\n"
                f"database={db}\n"
                f"new_certs_dir={folder}\n"
                f"certificate={folder / 'ca.pem'}\n"
                f"private_key={folder / 'ca.key'}\n"
                f"serial={ser}\n"
                "default_md=sha256\n"
                "policy=policy_any\n"
                "[policy_any]\ncommonName=supplied\n",
                encoding="utf-8",
            )
            _run([
                "openssl", "ca", "-batch", "-config", str(cfg),
                "-startdate", "20200101000000Z", "-enddate", "20200102000000Z",
                "-in", str(csr), "-out", str(pem), "-extfile", str(ext),
            ])
        else:
            _run([
                "openssl", "x509", "-req", "-in", str(csr),
                "-CA", str(folder / "ca.pem"), "-CAkey", str(folder / "ca.key"),
                "-CAcreateserial", "-out", str(pem), "-days", "30",
                "-extfile", str(ext),
            ])

    # 2. Valid CA, wrong hostname
    sign("wrong", "other.example", "DNS:other.example")
    # 3. Valid CA, expired, right hostname
    sign("expired", "localhost", "DNS:localhost,IP:127.0.0.1", expired=True)
    # 4. Valid CA, right hostname
    sign("right", "localhost", "DNS:localhost,IP:127.0.0.1,IP:::1")


def _generate_mp4(path: Path):
    _run([
        "ffmpeg", "-v", "error", "-y", "-f", "lavfi",
        "-i", "testsrc2=size=320x180:rate=24,noise=alls=14:allf=t",
        "-t", "6", "-g", "24", "-c:v", "libx264", "-preset", "ultrafast",
        "-crf", "22", "-pix_fmt", "yuv420p",
        "-movflags", "+frag_keyframe+empty_moov+default_base_moof+global_sidx",
        str(path),
    ])
    return path.read_bytes()


class _TlsHttpServer(http.server.ThreadingHTTPServer):
    daemon_threads = True

    def __init__(self, addr, handler, ssl_ctx):
        super().__init__(addr, handler)
        self.tls_lock = threading.Lock()
        self.tls = ssl_ctx

    def set_ssl_context(self, ssl_ctx):
        with self.tls_lock:
            self.tls = ssl_ctx

    def finish_request(self, request, client):
        with self.tls_lock:
            ctx = self.tls
        try:
            with ctx.wrap_socket(request, server_side=True) as secure:
                super().finish_request(secure, client)
        except OSError:
            pass

    def handle_error(self, request, client):
        pass


class _TlsHttpServerV6(_TlsHttpServer):
    address_family = socket.AF_INET6


class _VideoHandler(http.server.BaseHTTPRequestHandler):
    payload = b""
    redirect_to = None
    cut_after = None
    switch_ctx = None
    requests = 0
    lock = threading.Lock()

    def log_message(self, *args):
        pass

    def do_GET(self):
        if self.path.startswith("/denied?"):
            with self.lock:
                self.__class__.requests += 1
            self.send_error(403)
            return
        if self.redirect_to is not None:
            self.send_response(302)
            self.send_header("Location", self.redirect_to)
            self.send_header("Content-Length", "0")
            self.send_header("Connection", "close")
            self.end_headers()
            self.close_connection = True
            return

        data = self.payload
        first, last = 0, len(data) - 1
        ranged = self.headers.get("Range", "")
        if ranged.startswith("bytes="):
            low, _, high = ranged[6:].partition("-")
            first = int(low)
            last = min(last, int(high)) if high else last

        with self.lock:
            self.__class__.requests += 1
            req_num = self.__class__.requests

        self.send_response(206 if ranged else 200)
        self.send_header("Accept-Ranges", "bytes")
        self.send_header("Content-Type", "video/mp4")
        self.send_header("Content-Length", str(last + 1 - first))
        if ranged:
            self.send_header("Content-Range", f"bytes {first}-{last}/{len(data)}")
        self.send_header("Connection", "close")
        self.end_headers()
        self.close_connection = True

        end = last + 1
        if self.cut_after is not None and req_num == 1:
            end = min(end, first + self.cut_after)
            if self.switch_ctx is not None:
                self.server.set_ssl_context(self.switch_ctx)
        try:
            self.wfile.write(data[first:end])
            self.wfile.flush()
        except OSError:
            pass


def _make_ssl_ctx(folder: Path, name: str):
    ctx = ssl.SSLContext(ssl.PROTOCOL_TLS_SERVER)
    ctx.load_cert_chain(str(folder / f"{name}.pem"), str(folder / f"{name}.key"))
    return ctx


class PlayerTlsTests(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        override = os.environ.get("PLAYER_TLS_HARNESS")
        is_exe = bool(override and override.lower().endswith(".exe"))
        tmp_parent = ("/mnt/c/Windows/Temp"
                      if is_exe and os.name != "nt" and Path("/mnt/c/Windows/Temp").is_dir()
                      else None)
        cls.tmp = tempfile.TemporaryDirectory(dir=tmp_parent)
        cls.folder = Path(cls.tmp.name)
        cls.is_windows_exe = is_exe
        if override:
            cls.harness = Path(override)
        else:
            modules = ("libavformat libavcodec libavfilter libavutil libswresample libswscale "
                       "dav1d libcurl openssl")
            if not all(map(shutil.which, ("pkg-config", "ffmpeg", "openssl"))) or subprocess.call(
                    ["pkg-config", "--exists", *modules.split()]):
                cls.tmp.cleanup()
                raise unittest.SkipTest("Optional PC development packages missing")
            cls.harness = cls._build_harness(cls.folder)

        _generate_certs(cls.folder)
        cls.video_bytes = _generate_mp4(cls.folder / "sample.mp4")

    @classmethod
    def tearDownClass(cls):
        cls.tmp.cleanup()

    @classmethod
    def _build_harness(cls, folder: Path) -> Path:
        modules = ["libavformat", "libavcodec", "libavfilter", "libavutil",
                   "libswresample", "libswscale", "dav1d", "libcurl", "openssl"]
        cflags = _run(["pkg-config", "--cflags", *modules]).stdout.split()
        libs = _run(["pkg-config", "--libs", *modules]).stdout.split()
        cxx = shutil.which(os.environ.get("HOST_CXX", "clang++")) or "c++"
        san = os.environ.get("PLAYER_TLS_SANITIZER", "")
        extra_flags = [f"-fsanitize={san}", "-fno-omit-frame-pointer"] if san else []

        player_obj = folder / "player_ffmpeg.o"
        _run([
            cxx, "-std=c++20", "-O1", "-g", "-pthread", *extra_flags,
            "-Isrc", "-Ihost", *cflags, "-include", "pc/filters.hpp",
            "-c", "src/platform/ps5/player_ffmpeg.cpp", "-o", str(player_obj),
        ], cwd=ROOT)

        binary = folder / "player_tls_harness"
        _run([
            cxx, "-std=c++20", "-O1", "-g", "-pthread", *extra_flags,
            "-Isrc", "-Ihost", *cflags,
            "tests/player_tls_harness.cpp",
            "src/platform/ps5/curl_avio.cpp",
            "pc/videodec.cpp",
            "host/platform_host.cpp",
            "src/yt/build_stamp.cpp",
            "src/yt/log.cpp",
            "src/yt/codec.cpp",
            "src/yt/types.cpp",
            str(player_obj),
            *libs, "-o", str(binary),
        ], cwd=ROOT)
        return binary

    def _arg_path(self, path: Path) -> str:
        if self.is_windows_exe and os.name != "nt":
            return _run(["wslpath", "-m", str(path)]).stdout.strip()
        return str(path)

    def _run_harness(self, ca_arg: str, url: str, mode: str = "open", log_path: Path = None):
        env = dict(os.environ, NO_PROXY="*", no_proxy="*")
        if ca_arg != "MISSING" and self.is_windows_exe:
            ca_arg = self._arg_path(Path(ca_arg))
        cmd = [str(self.harness), ca_arg, url, mode]
        if log_path is not None:
            cmd.append(self._arg_path(log_path))
        return subprocess.run(cmd, stdout=subprocess.PIPE, stderr=subprocess.PIPE,
                              text=True, env=env, timeout=30)

    def _start_server(self, cert_name: str, redirect_to=None, cut_after=None, switch_to=None, ipv6=False):
        class H(_VideoHandler):
            pass
        H.payload = self.video_bytes
        H.redirect_to = redirect_to
        H.cut_after = cut_after
        H.switch_ctx = _make_ssl_ctx(self.folder, switch_to) if switch_to else None
        H.requests = 0
        server = _TlsHttpServerV6 if ipv6 else _TlsHttpServer
        host = "::1" if ipv6 else "127.0.0.1"
        srv = server((host, 0), H, _make_ssl_ctx(self.folder, cert_name))
        threading.Thread(target=srv.serve_forever, daemon=True).start()
        self.addCleanup(srv.server_close)
        self.addCleanup(srv.shutdown)
        return srv, H

    def test_media_refusal_preserves_status_without_reconnecting(self):
        srv, handler = self._start_server("right")
        log_file = self.folder / "refusal.log"
        url = f"https://localhost:{srv.server_port}/denied?token=PRIVATE_SAMPLE"
        result = self._run_harness(str(self.folder / "ca.pem"), url, "open", log_file)
        self.assertEqual(result.returncode, 1, result.stdout + result.stderr)
        self.assertIn("http: status 403", result.stdout)
        self.assertEqual(handler.requests, 1)
        self.assertIn("media connection ip=IPv4 http=403", log_file.read_text())
        self.assertNotIn("PRIVATE_SAMPLE", log_file.read_text())

    def test_missing_ca_refused(self):
        srv, _ = self._start_server("right")
        r = self._run_harness("MISSING", f"https://localhost:{srv.server_port}/v.mp4")
        self.assertNotEqual(r.returncode, 0, r.stdout + r.stderr)
        self.assertIn("tls: certificate list missing", r.stdout)

    def test_self_signed_refused(self):
        srv, _ = self._start_server("self")
        r = self._run_harness(str(self.folder / "ca.pem"),
                              f"https://localhost:{srv.server_port}/v.mp4")
        self.assertNotEqual(r.returncode, 0, r.stdout + r.stderr)
        self.assertIn("tls:", r.stdout)

    def test_wrong_hostname_refused(self):
        srv, _ = self._start_server("wrong")
        r = self._run_harness(str(self.folder / "ca.pem"),
                              f"https://localhost:{srv.server_port}/v.mp4")
        self.assertNotEqual(r.returncode, 0, r.stdout + r.stderr)
        self.assertIn("tls:", r.stdout)

    def test_expired_cert_refused(self):
        srv, _ = self._start_server("expired")
        r = self._run_harness(str(self.folder / "ca.pem"),
                              f"https://localhost:{srv.server_port}/v.mp4")
        self.assertNotEqual(r.returncode, 0, r.stdout + r.stderr)
        self.assertIn("tls:", r.stdout)

    def test_valid_cert_succeeds_and_logs_without_tokens(self):
        srv, _ = self._start_server("right")
        log_file = self.folder / "valid.log"
        url = f"https://localhost:{srv.server_port}/videoplayback?token=SUPERSECRET123&sig=XYZ"
        r = self._run_harness(str(self.folder / "ca.pem"), url, "open", log_file)
        self.assertEqual(r.returncode, 0, r.stdout + r.stderr)
        self.assertIn("OK frames=", r.stdout)
        log_text = log_file.read_text(encoding="utf-8", errors="replace")
        self.assertRegex(log_text, r"media connection ip=IPv4 http=2[0-9]{2}")
        self.assertIn(f"ffmpeg: tls verified host=localhost:{srv.server_port}", log_text)
        self.assertNotIn("SUPERSECRET123", log_text)
        self.assertNotIn("videoplayback", log_text)

    def test_ipv6_media_open(self):
        if self.is_windows_exe and os.name != "nt":
            self.skipTest("Windows and WSL may have separate IPv6 loopback interfaces")
        try:
            with socket.socket(socket.AF_INET6, socket.SOCK_STREAM) as probe:
                probe.bind(("::1", 0))
        except OSError as error:
            self.skipTest(f"IPv6 loopback unavailable: {error}")
        srv, _ = self._start_server("right", ipv6=True)
        log_file = self.folder / "ipv6.log"
        url = f"https://[::1]:{srv.server_port}/v.mp4"
        result = self._run_harness(str(self.folder / "ca.pem"), url, "open", log_file)
        self.assertEqual(result.returncode, 0, result.stdout + result.stderr)
        self.assertIn("OK frames=", result.stdout)
        self.assertRegex(log_file.read_text(), r"media connection ip=IPv6 http=2[0-9]{2}")

    def test_redirect_to_wrong_cert_refused(self):
        bad_srv, _ = self._start_server("wrong")
        good_srv, _ = self._start_server(
            "right", redirect_to=f"https://localhost:{bad_srv.server_port}/v.mp4")
        r = self._run_harness(str(self.folder / "ca.pem"),
                              f"https://localhost:{good_srv.server_port}/start")
        self.assertNotEqual(r.returncode, 0, r.stdout + r.stderr)
        self.assertIn("tls:", r.stdout)

    def test_https_to_http_redirect_refused(self):
        class PlainH(_VideoHandler):
            pass
        PlainH.payload = self.video_bytes
        PlainH.redirect_to = None
        PlainH.cut_after = None
        PlainH.switch_ctx = None
        PlainH.requests = 0
        plain_srv = http.server.ThreadingHTTPServer(("127.0.0.1", 0), PlainH)
        plain_srv.daemon_threads = True
        threading.Thread(target=plain_srv.serve_forever, daemon=True).start()
        self.addCleanup(plain_srv.server_close)
        self.addCleanup(plain_srv.shutdown)

        good_srv, _ = self._start_server(
            "right", redirect_to=f"http://127.0.0.1:{plain_srv.server_port}/v.mp4")
        r = self._run_harness(str(self.folder / "ca.pem"),
                              f"https://localhost:{good_srv.server_port}/start")
        self.assertNotEqual(r.returncode, 0, r.stdout + r.stderr)
        self.assertEqual(PlainH.requests, 0, "player followed HTTPS -> HTTP downgrade redirect")

    def test_reconnect_with_wrong_cert_refused(self):
        # Serve first 64 KiB cleanly on the valid cert, then cut the connection and switch to
        # the wrong-hostname cert so the automatic Range reconnect must fail TLS verification.
        self.assertGreater(len(self.video_bytes), 128 * 1024, "sample MP4 too small to test cut")
        srv, handler = self._start_server("right", cut_after=64 * 1024, switch_to="wrong")
        log_file = self.folder / "reconnect.log"
        r = self._run_harness(str(self.folder / "ca.pem"),
                              f"https://localhost:{srv.server_port}/v.mp4", "play_all", log_file)
        self.assertNotEqual(r.returncode, 0, r.stdout + r.stderr)
        self.assertIn("tls:", r.stdout)
        log_text = log_file.read_text(encoding="utf-8", errors="replace")
        self.assertIn("ffmpeg: tls failed", log_text)
        self.assertGreaterEqual(handler.requests, 1)


if __name__ == "__main__":
    unittest.main()
