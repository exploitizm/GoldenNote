#!/usr/bin/env python3
# GoldenNote - All tests of online rooms side by side (make test-online).
# Copyright (C) 2026 GoldenNote contributors
# SPDX-License-Identifier: GPL-3.0-or-later
"""python3 tests/online/run_online.py [scenario]...  They mostly wait, so together they take little
longer than the longest one."""

import sys

import run_pc_online
import run_stage_a
from lab import run

if __name__ == "__main__":
    run_stage_a.build()
    scenarios = run_stage_a.SCENARIOS + run_pc_online.SCENARIOS
    # The longest first, or the last one would run alone at the end.
    LONG = ("extended", "limits-return", "pair-bad-line", "pair-slow-line", "pair")
    scenarios.sort(key=lambda s: LONG.index(s[0]) if s[0] in LONG else len(LONG))
    sys.exit(run(scenarios, sys.argv[1:]))
