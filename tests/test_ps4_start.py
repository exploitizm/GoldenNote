#!/usr/bin/env python3
# GoldenNote - The PS4 start-up code on a make-believe console: what breaks must not crash it.
# Copyright (C) 2026 GoldenNote contributors
# SPDX-License-Identifier: GPL-3.0-or-later

import os
import shutil
import subprocess
import tempfile
import unittest
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
PIGLET, COMPILER = "libScePigletv2VSH.sprx", "libSceShaccVSH.sprx"
MINE, THEIRS, CONSOLES = ("data/PS4Karoke/modules", "data/self/system/common/lib",
                          "WORD/common/lib")


class TestPs4Start(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.build = Path(tempfile.mkdtemp(prefix="ps4_start_"))
        cls.harness = cls.build / "harness"
        sources = ["tests/ps4_start_harness.cpp", "ps4/boot_ps4.cpp", "ps4/modules_ps4.cpp",
                   "ps4/display_piglet.cpp", "ps4/graphics_plan.cpp",
                   "src/platform/ps5/system.cpp", "src/yt/build_stamp.cpp", "src/yt/log.cpp",
                   "src/core/folders.cpp", "src/core/save_file.cpp", "src/karaoke/file_system.cpp"]
        wraps = [f"-Wl,--wrap={name}" for name in ("open", "stat", "mkdir", "unlink", "rename", "opendir")]
        subprocess.run([os.environ.get("HOST_CXX", "clang++"), "-std=c++20", "-O1", "-g", "-Wall",
                        "-Wextra", "-Werror", "-fsanitize=undefined", "-fno-sanitize-recover=all",
                        "-pthread", f"-I{ROOT}/src", f"-I{ROOT}/ps4", f"-I{ROOT}/tests",
                        *(str(ROOT / name) for name in sources),
                        *wraps, "-o", str(cls.harness)], check=True)

    @classmethod
    def tearDownClass(cls):
        shutil.rmtree(cls.build, ignore_errors=True)

    def start(self, pairs=((MINE, (PIGLET, COMPILER)),), damaged=(), overrides=None, **broken):
        root = Path(tempfile.mkdtemp(dir=self.build))
        font = root / "app0/assets/fonts/google-sans-regular.huifont"
        font.parent.mkdir(parents=True)
        font.write_bytes(b"x" * 12345)
        (root / "data").mkdir()
        (root / "WORD/common/lib").mkdir(parents=True)
        (root / "WORD/common/lib/libSceMbus.sprx").write_bytes(b"module")
        for folder, files in pairs:
            (root / folder).mkdir(parents=True, exist_ok=True)
            for name in files:
                content = b"" if f"{folder}/{name}" in damaged else b"module"
                (root / folder / name).write_bytes(content)
        if overrides:
            (root / "data/PS4Karoke").mkdir(exist_ok=True)
            (root / "data/PS4Karoke/graphics.txt").write_text(overrides)
        environment = dict(os.environ, FAKE_ROOT=str(root),
                           **{f"FAKE_{name.upper()}": value for name, value in broken.items()})
        result = subprocess.run([str(self.harness)], env=environment, timeout=30,
                                capture_output=True, text=True, check=False)
        log_path = root / "data/PS4Karoke.log"
        if not log_path.exists():
            log_path = root / "data/GoldenNote.log"
        log = log_path.read_text(errors="replace")
        self.assertNotIn("CRASH", log)
        return result.returncode, log

    def test_everything_works(self):
        code, log = self.start()
        self.assertEqual(code, 0, log)
        self.assertIn("PICTURE: configuration 1, modules /data/PS4Karoke/modules", log)
        self.assertIn("ok: clock check", log)
        self.assertIn("ok: file size check: stat against lseek", log)
        self.assertIn("ok: folder check", log)
        self.assertIn("ok: timed wait check", log)
        self.assertNotIn("FAILED", log)

    def test_the_next_configuration_is_tried(self):
        code, log = self.start(configs="3")
        self.assertEqual(code, 0, log)
        self.assertEqual(log.count("FAILED: eglGetDisplay"), 3)
        self.assertIn("PICTURE: configuration 4,", log)

    def test_no_configuration_leaves_with_a_message(self):
        code, log = self.start(configs="99")
        self.assertEqual(code, 0, log)
        self.assertEqual(log.count("FAILED: eglGetDisplay"), 9)
        self.assertIn("NOTIFICATION: GoldenNote can't start: no configuration of Piglet works", log)
        self.assertIn("leaving", log)

    def test_every_egl_failure_leaves_with_a_message(self):
        for name in ("eglInitialize", "eglBindAPI", "eglChooseConfig", "eglCreateWindowSurface",
                     "eglCreateContext", "eglMakeCurrent", "eglSwapBuffers"):
            with self.subTest(name):
                code, log = self.start(fails=name)
                self.assertEqual(code, 0, log)
                self.assertIn("NOTIFICATION:", log)
                self.assertNotIn("PICTURE", log)

    def test_the_modules_come_from_one_folder(self):
        both = (PIGLET, COMPILER)
        _, log = self.start(pairs=((CONSOLES, (PIGLET,)), (MINE, both)))
        self.assertIn("PICTURE: configuration", log)
        self.assertIn("modules /data/PS4Karoke/modules", log)
        _, log = self.start(pairs=((CONSOLES, both), (MINE, (COMPILER,)), (THEIRS, both)))
        self.assertIn("modules /data/self/system/common/lib", log)

    def test_a_damaged_pair_is_passed_over(self):
        both = (PIGLET, COMPILER)
        for name in both:
            with self.subTest(name):
                code, log = self.start(pairs=((MINE, both), (THEIRS, both)),
                                       damaged=(f"{MINE}/{name}",))
                self.assertEqual(code, 0, log)
                self.assertIn("0x8002000d (refused: no permission, or the file is damaged)", log)
                self.assertIn("modules /data/self/system/common/lib", log)

    def test_no_modules(self):
        code, log = self.start(pairs=())
        self.assertEqual(code, 0, log)
        self.assertIn("NOTIFICATION: GoldenNote can't start: the two graphics modules are missing",
                      log)

    def test_a_missing_system_module_is_not_called(self):
        code, log = self.start(lacks="libScePad")
        self.assertEqual(code, 0, log)
        self.assertIn("libScePad (controller): MISSING", log)
        self.assertIn("refused: scePadInit is not there", log)
        self.assertIn("PICTURE", log)

    def test_a_missing_function_is_not_called(self):
        _, log = self.start(lacks="scePadInit")
        self.assertIn("module libScePad: 5 of 6 functions found", log)
        self.assertIn("refused: scePadInit is not there", log)
        code, log = self.start(lacks="glClear")
        self.assertEqual(code, 0, log)
        self.assertIn("Piglet has no glClear", log)
        self.assertIn("NOTIFICATION:", log)

    def test_a_console_that_answers_no_questions(self):
        code, log = self.start(dlsym="no")
        self.assertEqual(code, 0, log)
        self.assertIn("taken as there", log)
        self.assertIn("pad: 7", log)
        self.assertIn("PICTURE", log)

    def test_leaving_without_the_system_service(self):
        code, log = self.start(pairs=(), lacks="libSceSystemService")
        self.assertEqual(code, 50, log)  # parked: the user closes it
        self.assertIn("refused: sceSystemServiceLoadExec is not there", log)

    def test_the_text_file_chooses(self):
        _, log = self.start(overrides="config=6\nswap=1\n")
        self.assertIn("PICTURE: configuration 6,", log)
        self.assertIn("ok: eglSwapInterval 1", log)


if __name__ == "__main__":
    unittest.main()
