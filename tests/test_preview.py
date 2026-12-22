# GoldenNote - A short preview stress run against a local HTTPS video host (T-040).
# Copyright (C) 2026 GoldenNote contributors
# SPDX-License-Identifier: GPL-3.0-or-later
#
# With the decode thread started before the read-ahead thread, as it was, this
# fails with "two threads in one context" or a crash. The long runs and the
# sanitizers: see tests/preview/stress.cpp.
import os
from pathlib import Path
import shutil
import subprocess
import sys
import unittest


ROOT = Path(__file__).resolve().parents[1]


class PreviewStress(unittest.TestCase):
    def test_one_thread_per_connection(self):
        modules = ("libavformat libavcodec libavfilter libavutil libswresample libswscale "
                   "dav1d libcurl openssl")
        if not all(map(shutil.which, ("pkg-config", "ffmpeg", "openssl"))) or subprocess.call(
                ["pkg-config", "--exists", *modules.split()]):
            self.skipTest("Optional PC development packages missing")
        built = subprocess.run(["bash", "tests/preview/build.sh", "none"], cwd=ROOT, check=True,
                               stdout=subprocess.PIPE, text=True)
        env = dict(os.environ, PREVIEW_TIMEOUT_S="240")
        run = subprocess.run([sys.executable, "tests/preview/server.py", built.stdout.strip(),
                              "40"], cwd=ROOT, env=env, stdout=subprocess.PIPE,
                             stderr=subprocess.STDOUT, text=True, errors="replace", timeout=300)
        self.assertEqual(run.returncode, 0, run.stdout[-4000:])
        self.assertIn(" 0 overlaps, 0 failures", run.stdout)
