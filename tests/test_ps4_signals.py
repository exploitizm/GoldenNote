#!/usr/bin/env python3
# GoldenNote - The PS4's signals are sent with the numbers they are listened for, and what a
# PS4 starts with.
# Copyright (C) 2026 GoldenNote contributors
# SPDX-License-Identifier: GPL-3.0-or-later

import shutil
import subprocess
import tempfile
import unittest
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
SYSROOT = ROOT / ".deps" / "ps4" / "openorbis"


class TestPs4Signals(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cxx = shutil.which("clang++-18") or shutil.which("clang++")
        if not cxx:
            raise unittest.SkipTest("clang not installed")
        if not (SYSROOT / "include").is_dir():
            raise unittest.SkipTest("OpenOrbis not installed in .deps/ps4/openorbis")
        with tempfile.TemporaryDirectory() as folder:
            wrap, program = Path(folder) / "wrap.o", Path(folder) / "signals"
            # As tools/build-ps4.sh builds it.
            subprocess.run(
                [cxx, "--target=x86_64-pc-freebsd12-elf", "-U__FreeBSD__", "-D__PS4__",
                 "-D__OPENORBIS__", "-D__ORBIS__", "-DPS4", "-D__BSD_VISIBLE", "-D_BSD_SOURCE",
                 "-std=c++20", "-O2", "-fPIC", "-fno-exceptions", "-fno-rtti",
                 "-isysroot", str(SYSROOT), "-isystem", str(SYSROOT / "include" / "c++" / "v1"),
                 "-isystem", str(SYSROOT / "include"), f"-I{ROOT / 'src'}", f"-I{ROOT / 'ps4'}",
                 "-c", str(ROOT / "ps4" / "syscall_wrap_ps4.cpp"), "-o", str(wrap)], check=True)
            subprocess.run(
                [cxx, "-std=c++20", "-D__PS4__", f"-I{ROOT / 'src'}",
                 str(ROOT / "tests" / "ps4_signal_harness.cpp"),
                 str(ROOT / "src" / "core" / "settings.cpp"), str(wrap), "-o", str(program)],
                check=True)
            cls.lines = subprocess.run([str(program)], check=True, capture_output=True,
                                       text=True).stdout.splitlines()

    def test_sent_as_listened_for(self):
        sent = {}
        for line in self.lines[:32]:
            asked, *numbers = map(int, line.split())
            self.assertEqual(len(set(numbers)), 1, line)
            sent[asked] = numbers[0]
        self.assertEqual(sent[10], 30)  # SIGUSR1, which went out as SIGBUS
        self.assertEqual(sent[12], 31)  # SIGUSR2
        self.assertEqual(sent[7], 10)   # SIGBUS
        for same in (0, 6, 9, 11, 13, 15):  # the question, ABRT, KILL, SEGV, PIPE, TERM
            self.assertEqual(sent[same], same)

    def test_what_a_ps4_starts_with(self):
        self.assertEqual(self.lines[32:], [
            "fresh 200 -80",
            "never calibrated 200 -80",
            "calibrated 280 203",
            "set by the user 0",
        ])


if __name__ == "__main__":
    unittest.main()
