# GoldenNote - Offline SDL shell integration test.
# Copyright (C) 2026 GoldenNote contributors
# SPDX-License-Identifier: GPL-3.0-or-later
import os
from pathlib import Path
import shutil
import subprocess
import tempfile
import unittest


ROOT = Path(__file__).resolve().parents[1]


class PcGame(unittest.TestCase):
    def test_offline_performance(self):
        modules = ("sdl3 libavformat libavcodec libavfilter libavutil libswresample "
                   "libswscale dav1d libcurl openssl gl")
        if not shutil.which("pkg-config") or subprocess.call(
                ["pkg-config", "--exists", *modules.split()]):
            self.skipTest("Optional PC development packages missing")
        env = dict(os.environ, PC_TEST="1", PC_ASAN="0", SDL_VIDEO_DRIVER="offscreen",
                   SDL_AUDIO_DRIVER="dummy", LIBGL_ALWAYS_SOFTWARE="1")
        subprocess.run(["bash", "tools/build-pc.sh"], cwd=ROOT, env=env, check=True)
        subprocess.run([ROOT / "build/pc/smoke", "--controls-test"], cwd=ROOT, env=env,
                       check=True, timeout=10)
        with tempfile.TemporaryDirectory() as folder:
            songs = Path(folder, "songs")
            data = Path(folder, "data")
            songs.mkdir()
            (songs / "fixture.txt").write_text(
                "#TITLE:Lantern\n#ARTIST:Test\n#VIDEO:v=XXfakeID000\n"
                "#BPM:120\n#GAP:0\n: 0 8 0 Glow\nE\n", encoding="utf-8")
            # Mirror the installed layout and launch outside the game's directory.
            program = Path(folder, "lib/goldennote")
            program.mkdir(parents=True)
            shutil.copy2(ROOT / "build/pc/smoke", program / "GoldenNote")
            (program / "assets").symlink_to(ROOT / "assets")
            launcher = Path(folder, "goldennote")
            launcher.symlink_to(program / "GoldenNote")
            subprocess.run([launcher, "--songs", "songs", "--data", "data"],
                           cwd=folder, env=env, check=True, timeout=45)
            self.assertTrue((data / "played.txt").exists())
            self.assertEqual(len((data / "favourites-default.txt").read_text().splitlines()), 2)
            # Version 16 ends with community, automatic updates and countdowns. The smoke
            # driver turns off automatic updates one frame before closing the window.
            self.assertEqual((data / "settings.bin").read_bytes()[-3:], bytes([1, 0, 1]))
            log = (data / "yt.log").read_text()
            self.assertIn("PC closing", log)
            # Which kind of microphone each singer had, and the delay scoring used.
            self.assertRegex(log, r"sing singer=1 source=controller delay_ms=280 score=")
