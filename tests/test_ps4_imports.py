#!/usr/bin/env python3
# GoldenNote - tools/ps4-imports.py finds what a missing PS4 module could break.
# Copyright (C) 2026 GoldenNote contributors
# SPDX-License-Identifier: GPL-3.0-or-later

import importlib.util
import re
import unittest
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
SPEC = importlib.util.spec_from_file_location("ps4_imports", ROOT / "tools" / "ps4-imports.py")
TOOL = importlib.util.module_from_spec(SPEC)
SPEC.loader.exec_module(TOOL)

LIST = "PS4_GUARDED(libScePad, scePadRead)\nPS4_CHECKED(libScePigletv2VSH, glClear)\n"
EXPORTS = {"libkernel": {"read"}, "libScePad": {"scePadRead", "scePadOpen"},
           "libScePigletv2VSH": {"glClear"},
           "libSceCommonDialog": {"sceCommonDialogInitialize"}}
NEEDED = ["libkernel", "libScePad", "libScePigletv2VSH"]
UNDEFINED = {"read", "scePadRead", "glClear"}
DEFINED = {"__wrap_clock_gettime", "__wrap_sigaction", "__wrap_raise", "__wrap_sendto",
           "__wrap_syscall"}


class TestPs4Imports(unittest.TestCase):
    def check(self, needed=tuple(NEEDED), undefined=frozenset(UNDEFINED), defined=DEFINED):
        return TOOL.differences(TOOL.read_list(LIST), list(needed), undefined, EXPORTS, defined)

    def test_a_program_that_fits(self):
        self.assertEqual(self.check(), [])

    def test_the_crash_of_the_first_console_test(self):
        wrong = self.check(needed=[*NEEDED, "libSceCommonDialog"],
                           undefined=UNDEFINED | {"sceCommonDialogInitialize"})
        self.assertEqual(wrong, ["libSceCommonDialog: sceCommonDialogInitialize is imported but "
                                 "not in the list"])

    def test_new_missing_and_unknown_functions(self):
        self.assertIn("libScePad: scePadOpen is imported but not in the list",
                      self.check(undefined=UNDEFINED | {"scePadOpen"}))
        self.assertIn("libScePad: scePadRead is in the list but not imported",
                      self.check(undefined=UNDEFINED - {"scePadRead"}))
        self.assertIn("nowhere is in no module", self.check(undefined=UNDEFINED | {"nowhere"}))
        self.assertIn("libScePad is in the list but not linked",
                      self.check(needed=["libkernel", "libScePigletv2VSH"]))

    def test_the_clock_must_go_through_ours(self):
        self.assertIn("ps4/clock_ps4.cpp", "".join(self.check(defined=set())))
        self.assertIn("ps4/syscall_wrap_ps4.cpp",
                      "".join(self.check(defined={"__wrap_clock_gettime"})))
        # What is sent must have the numbers that is listened for.
        self.assertIn("ps4/syscall_wrap_ps4.cpp",
                      "".join(self.check(defined=DEFINED - {"__wrap_raise"})))
        self.assertIn("SYS_gettid",
                      "".join(self.check(defined={"__wrap_clock_gettime", "__wrap_sigaction",
                                                  "__wrap_raise", "__wrap_sendto"})))

    def test_the_linker_gets_every_guard_and_clock(self):
        text = (ROOT / "ps4" / "imports.inc").read_text(encoding="utf-8")
        listed = TOOL.read_list(text)
        wraps = TOOL.wraps(listed)
        self.assertIn("--wrap=clock_gettime", wraps)
        self.assertIn("--wrap=sigaction", wraps)
        for sender in ("raise", "kill", "pthread_kill"):
            self.assertIn(f"--wrap={sender}", wraps)
        self.assertIn("--wrap=sendto", wraps)
        self.assertIn("--wrap=recvfrom", wraps)
        self.assertIn("--wrap=syscall", wraps)
        self.assertIn("--wrap=scePadRead", wraps)
        self.assertNotIn("--wrap=glClear", wraps)
        entries = re.findall(r"^PS4_(?:GUARDED|CHECKED)\(.*$", text, re.MULTILINE)
        self.assertEqual(len(entries), sum(len(functions) for functions in listed.values()))


if __name__ == "__main__":
    unittest.main()
