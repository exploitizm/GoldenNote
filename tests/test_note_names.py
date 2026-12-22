# GoldenNote - Verify TV and phone note names agree for all twelve notes and in between.
# Copyright (C) 2026 GoldenNote contributors
# SPDX-License-Identifier: GPL-3.0-or-later

import glob
import math
import os
import shutil
import subprocess
import tempfile
import unittest
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent


def find_node():
    for candidate in (os.environ.get("NODE"), shutil.which("node")):
        if candidate and os.path.isfile(candidate):
            return candidate
    for pattern in (
        os.path.expanduser("~/.local/opt/node-*/bin/node"),
        "/tmp/*/lib/python*/site-packages/playwright/driver/node",
    ):
        matches = sorted(glob.glob(pattern))
        if matches:
            return matches[-1]
    return None


class NoteNamesParityTest(unittest.TestCase):
    def test_tv_and_phone_agree_on_all_twelve_notes_and_in_between(self):
        node = find_node()
        if not node:
            self.skipTest("node not found (set NODE=)")
        cxx = os.environ.get("HOST_CXX", "clang++")
        if not shutil.which(cxx):
            self.skipTest(f"{cxx} not found")

        # Build test frequencies: all 12 pitch classes across octaves C2..B6,
        # plus fractional offsets (-0.49, -0.01, +0.01, +0.49, +0.50, +0.51) and invalid values.
        freqs = []
        for octave in (2, 3, 4, 5, 6):
            for pc in range(12):
                midi = (octave + 1) * 12 + pc
                for offset in (0.0, -0.49, -0.01, 0.01, 0.49, 0.50, 0.51):
                    freqs.append(440.0 * (2.0 ** ((midi + offset - 69.0) / 12.0)))
        freqs.extend([0.0, -440.0])

        js_script = (
            "const {noteName} = require(process.argv[1]);\n"
            "const freqs = process.argv.slice(2).map(Number);\n"
            "for (const hz of freqs) console.log(noteName(hz));\n"
        )
        js_out = subprocess.check_output(
            [node, "-e", js_script, str(ROOT / "assets/phone/timing.js")]
            + [repr(f) for f in freqs],
            text=True,
        ).splitlines()

        cpp_driver = r"""
#include "karaoke/note_name.hpp"
#include <cstdlib>
#include <iostream>
int main(int argc, char **argv)
{
    for (int i = 1; i < argc; ++i)
    {
        const double hz = std::strtod(argv[i], nullptr);
        const auto name = karaoke::hz_note_name(hz, true);
        std::cout << (name.empty() ? "\xE2\x80\x93" : name) << '\n';
    }
    return 0;
}
"""
        with tempfile.TemporaryDirectory() as tmp:
            driver_cpp = Path(tmp) / "driver.cpp"
            driver_bin = Path(tmp) / "driver"
            driver_cpp.write_text(cpp_driver, encoding="utf-8")
            subprocess.check_call(
                [
                    cxx,
                    "-std=c++20",
                    "-O2",
                    f"-I{ROOT / 'src'}",
                    str(driver_cpp),
                    str(ROOT / "src/karaoke/note_name.cpp"),
                    "-o",
                    str(driver_bin),
                ]
            )
            cpp_out = subprocess.check_output(
                [str(driver_bin)] + [repr(f) for f in freqs],
                text=True,
            ).splitlines()

        self.assertEqual(len(js_out), len(freqs))
        self.assertEqual(len(cpp_out), len(freqs))
        for hz, phone_name, tv_name in zip(freqs, js_out, cpp_out):
            self.assertEqual(
                tv_name,
                phone_name,
                f"mismatch at {hz:.6f} Hz: tv={tv_name!r}, phone={phone_name!r}",
            )


if __name__ == "__main__":
    unittest.main()
