# GoldenNote - The game's chart fingerprint against the Python one, and the folder tool.
# Copyright (C) 2026 GoldenNote contributors
# SPDX-License-Identifier: GPL-3.0-or-later
import os
from pathlib import Path
import random
import re
import shutil
import subprocess
import sys
import tempfile
import unittest

sys.path.insert(0, str(Path(__file__).resolve().parent))
import fingerprint_reference as reference  # noqa: E402

ROOT = Path(__file__).resolve().parents[1]
CHARTS = ROOT / "tests/fixtures/charts"


def random_chart(rng):
    """A chart with made-up notes that uses every corner of the format."""
    comma = rng.random() < 0.5
    relative = rng.random() < 0.3

    def number(low, high):
        text = f"{rng.uniform(low, high):.{rng.choice((0, 1, 3, 4, 5, 12))}f}"
        return text.replace(".", ",") if comma else text

    video = "".join(rng.choices("abcXYZ019-_", k=11))
    lines = ["#TITLE:Café", "#ARTIST:Nobody", f"#VIDEO:v={video}", f"#BPM:{number(40, 900)}"]
    for key, low, high in (("GAP", -500, 60000), ("VIDEOGAP", -20, 20), ("START", -2, 30),
                           ("END", 60000, 300000)):
        if rng.random() < 0.6:
            lines.append(f"#{key}:{number(low, high)}")
    if relative:
        lines.append("#RELATIVE:yes")
    for voice in rng.choice(((None,), (1, 2), (2, 1), (1, 2, 3), (1, 4))):
        if voice:
            lines.append(f"P{voice}")
        beat = rng.randrange(-3, 20)
        for _ in range(rng.randrange(1, 6)):
            for _ in range(rng.randrange(0, 6)):
                kind = rng.choice("::::**FRGX")
                length = rng.choice((0, 1, 2, 3, 7, 300))
                lines.append(f"{kind} {beat} {length} {rng.randrange(-30, 90)} la")
                beat += length + rng.randrange(-1, 4)
            if relative:
                lines.append(f"- {beat} {beat + rng.randrange(0, 3)}")
                beat = rng.randrange(0, 4)
            else:
                lines.append(f"- {beat}")
    end = rng.choice(("\n", "\r\n"))
    return (end.join(lines + ["E"]) + end).encode(rng.choice(("utf-8", "cp1252")))


class Fingerprint(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        if not (shutil.which("clang++-18") or shutil.which("clang++") or os.environ.get("CXX")):
            raise unittest.SkipTest("no host compiler")
        cls.folder = tempfile.TemporaryDirectory()
        cls.addClassCleanup(cls.folder.cleanup)
        cls.tool = Path(cls.folder.name, "chart-fingerprint")
        subprocess.run(["bash", "tools/build-chart-fingerprint.sh", cls.tool], cwd=ROOT,
                       check=True, stdout=subprocess.DEVNULL)

    def run_tool(self, *arguments):
        result = subprocess.run([self.tool, *arguments], check=True, capture_output=True)
        return result.stdout.decode(), result.stderr.decode()

    def test_published_examples(self):
        header = (ROOT / "src/karaoke/fingerprint.hpp").read_text(encoding="utf-8")
        published = re.findall(r"^//   E(\d)  ([0-9a-f]{32})  ", header, re.MULTILINE)
        self.assertEqual([number for number, _ in published], ["1", "2", "3"])
        for number, expected in published:
            chart = (CHARTS / f"fingerprint_e{number}.txt").read_bytes()
            self.assertEqual(reference.fingerprint(chart), expected)

    def test_every_fixture_gives_the_same_bytes(self):
        for chart in sorted(CHARTS.glob("*.txt")):
            with self.subTest(chart.name):
                self.assertEqual(self.run_tool("--bytes", chart)[0].strip(),
                                 reference.fingerprint_bytes(chart.read_bytes()).hex())

    def test_random_charts_agree(self):
        rng = random.Random(42)
        with tempfile.TemporaryDirectory() as folder:
            expected = {}
            for i in range(500):
                path = Path(folder, f"{i:03}.txt")
                path.write_bytes(random_chart(rng))
                expected[str(path)] = reference.fingerprint(path.read_bytes())
            out, _ = self.run_tool(folder)
            printed = {line[34:]: line[:32] for line in out.splitlines()}
            self.assertGreater(len(printed), 450)  # a few have no notes and are skipped
            for path, value in printed.items():
                self.assertEqual(value, expected[path], path)
            self.assertEqual(len(set(printed.values())), len(printed))

    def test_the_tool_on_a_folder(self):
        with tempfile.TemporaryDirectory() as folder:
            song = (CHARTS / "fingerprint_e1.txt").read_bytes()
            for name in ("b.txt", "A folder/renamed.TXT", "note.md"):
                path = Path(folder, name)
                path.parent.mkdir(exist_ok=True)
                path.write_bytes(song)
            Path(folder, "broken.txt").write_text("not a chart\n", encoding="utf-8")
            out, err = self.run_tool(folder)
            value = reference.fingerprint(song)
            self.assertEqual(out, f"{value}  {folder}/A folder/renamed.TXT\n"
                                  f"{value}  {folder}/b.txt\n")
            self.assertIn("broken.txt", err)
            self.assertIn("3 files, 2 songs, 1 fingerprints, 2 songs share one", err)
            missing = subprocess.run([self.tool, f"{folder}/none.txt"], capture_output=True)
            self.assertEqual(missing.returncode, 1)


if __name__ == "__main__":
    unittest.main()
