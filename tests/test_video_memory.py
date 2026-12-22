# GoldenNote - Run the player against generated local pictures only.
# Copyright (C) 2026 GoldenNote contributors
# SPDX-License-Identifier: GPL-3.0-or-later
import os
from pathlib import Path
import shutil
import subprocess
import tempfile
import unittest


class VideoMemory(unittest.TestCase):
    def test_decoder_failures(self):
        root = Path(__file__).resolve().parents[1]
        modules = "libavformat libavcodec libavfilter libavutil libswresample libswscale dav1d libcurl openssl"
        if not all(map(shutil.which, ("pkg-config", "ffmpeg"))) or subprocess.call(
                ["pkg-config", "--exists", *modules.split()]):
            self.skipTest("Optional PC development packages missing")
        binary = subprocess.check_output(["bash", "tests/preview/build.sh"], cwd=root,
                                         env=dict(os.environ, MEMORY_TEST="1"), text=True)
        with tempfile.TemporaryDirectory() as folder:
            for name, size, frames in (("small", "640x360", 60), ("tiny", "320x180", 60)):
                subprocess.run(["ffmpeg", "-v", "error", "-f", "lavfi", "-i", f"color=s={size}",
                                "-frames:v", str(frames), "-c:v", "libx264", "-preset", "ultrafast",
                                "-threads", "2", name + ".mp4"], cwd=folder, check=True)
            subprocess.run(["ffmpeg", "-v", "error", "-f", "lavfi", "-i", "color=s=3840x2160:r=4",
                            "-frames:v", "5", "-c:v", "libvpx-vp9", "-deadline", "realtime",
                            "-cpu-used", "8", "-threads", "2", "large.webm"], cwd=folder, check=True)
            subprocess.run([root / binary.strip()], cwd=folder, check=True, timeout=20)
