# GoldenNote - Local HTTPS video host and launcher for the preview stress run.
# Copyright (C) 2026 GoldenNote contributors
# SPDX-License-Identifier: GPL-3.0-or-later
"""server.py <stress binary> <previews> [seed] - exit code of the binary."""

import http.server
import json
import os
from pathlib import Path
import random
import ssl
import subprocess
import sys
import tempfile
import threading
import time

# Like the network to a video host: a round trip before the first byte and between
# pieces. PREVIEW_LATENCY_MS=0 gives plain loopback.
LATENCY = float(os.environ.get("PREVIEW_LATENCY_MS", "15")) / 1000
CUT_EVERY = int(os.environ.get("PREVIEW_CUT_EVERY", "23"))


class Media(http.server.BaseHTTPRequestHandler):
    files = {}
    requests = {}
    cuts = 0
    lock = threading.Lock()

    def log_message(self, *args):
        pass

    def do_GET(self):
        name = self.path.split("?")[0].strip("/").split("/")[0]
        data = Media.files.get(name)
        if data is None:
            self.send_error(404)
            return
        first, last = 0, len(data) - 1
        ranged = self.headers.get("Range", "")
        if ranged.startswith("bytes="):
            low, _, high = ranged[6:].partition("-")
            first = int(low)
            last = min(last, int(high)) if high else last
        with Media.lock:
            number = Media.requests[name] = Media.requests.get(name, 0) + 1
            cut = name in ("video", "audio") and number % CUT_EVERY == 0
            Media.cuts += cut
        time.sleep(LATENCY * random.uniform(.5, 1.5))
        self.send_response(206 if ranged else 200)
        self.send_header("Accept-Ranges", "bytes")
        self.send_header("Content-Type", "video/mp4" if name != "cover" else "image/png")
        self.send_header("Content-Length", str(last + 1 - first))
        if ranged:
            self.send_header("Content-Range", f"bytes {first}-{last}/{len(data)}")
        self.send_header("Connection", "close")
        self.end_headers()
        self.close_connection = True
        end = min(last + 1, first + 48 * 1024) if cut else last + 1
        try:
            # TCP's slow start: ten packets, a round trip, twice as many, ... So a
            # read soon after a seek waits for the network, as it does outside.
            at, window = first, 14 * 1024
            while at < end:
                self.wfile.write(data[at:min(end, at + window)])
                at += window
                window = min(window * 2, 1 << 20)
                time.sleep(LATENCY)
        except OSError:
            pass  # the player closed it


class Server(http.server.ThreadingHTTPServer):
    daemon_threads = True

    def finish_request(self, request, client):
        # The handshake belongs to the connection's thread, not the accept loop.
        try:
            with self.tls.wrap_socket(request, server_side=True) as secure:
                super().finish_request(secure, client)
        except OSError:
            pass

    def handle_error(self, request, client):
        pass


def make(*args):
    subprocess.run(args, check=True)


def media(folder):
    quiet = ("ffmpeg", "-v", "error", "-y", "-f", "lavfi", "-i")
    # Fragmented with an index in front, like YouTube's separate streams.
    parts = ("-movflags", "+frag_keyframe+empty_moov+default_base_moof+global_sidx")
    make(*quiet, "testsrc2=size=640x360:rate=24000/1001,noise=alls=12:allf=t", "-t", "60", "-g",
         "48", "-c:v", "libx264", "-preset", "veryfast", "-crf", "30", "-pix_fmt", "yuv420p",
         *parts, folder / "v.mp4")
    make(*quiet, "sine=frequency=440:sample_rate=44100:duration=60", "-ac", "2", "-c:a", "aac",
         *parts, folder / "a.m4a")
    make(*quiet, "testsrc2=size=480x360", "-frames:v", "1", folder / "c.png")
    return {"video": (folder / "v.mp4").read_bytes(), "audio": (folder / "a.m4a").read_bytes(),
            "cover": (folder / "c.png").read_bytes()}


def main():
    binary = Path(sys.argv[1]).resolve()
    count, seed = sys.argv[2], sys.argv[3] if len(sys.argv) > 3 else "40"
    random.seed(int(seed))
    with tempfile.TemporaryDirectory() as name:
        folder = Path(name)
        make("openssl", "req", "-x509", "-newkey", "ec", "-pkeyopt", "ec_paramgen_curve:P-256",
             "-nodes", "-days", "2", "-keyout", folder / "key", "-out", folder / "cert", "-subj",
             "/CN=localhost", "-addext", "subjectAltName=IP:127.0.0.1")
        Media.files = media(folder)
        server = Server(("127.0.0.1", 0), Media)
        server.tls = ssl.SSLContext(ssl.PROTOCOL_TLS_SERVER)
        server.tls.load_cert_chain(folder / "cert", folder / "key")
        threading.Thread(target=server.serve_forever, daemon=True).start()
        base = f"https://127.0.0.1:{server.server_port}"
        links = f"?expire={int(time.time()) + 6 * 3600}"
        answer = {"playabilityStatus": {"status": "OK"},
                  "streamingData": {"expiresInSeconds": "21540", "adaptiveFormats": [
                      {"itag": 134, "url": base + "/video" + links, "width": 640, "height": 360,
                       "fps": 24, "bitrate": 400000,
                       "mimeType": 'video/mp4; codecs="avc1.4d401e"'},
                      {"itag": 140, "url": base + "/audio" + links, "bitrate": 128000,
                       "audioSampleRate": "44100",
                       "mimeType": 'audio/mp4; codecs="mp4a.40.2"'}]}}
        (folder / "answer.json").write_text(json.dumps(answer))
        log = Path(os.environ.get("PREVIEW_LOG", folder / "yt.log")).resolve()
        log.unlink(missing_ok=True)
        env = dict(os.environ, NO_PROXY="*", no_proxy="*")
        rules = Path(__file__).resolve().with_name("tsan.supp")
        env.setdefault("TSAN_OPTIONS", f"suppressions={rules}:exitcode=66")
        limit = float(os.environ.get("PREVIEW_TIMEOUT_S", "1500"))
        result = subprocess.run([binary, base, folder / "answer.json", folder / "cert", log,
                                 count, seed], env=env, timeout=limit)
        print("server: requests", Media.requests, "cut short", Media.cuts)
        if result.returncode and log.exists():
            print("".join(log.read_text(errors="replace").splitlines(True)[-40:]))
        return result.returncode


if __name__ == "__main__":
    code = main()
    sys.exit(code if 0 <= code < 256 else 128 - code)
