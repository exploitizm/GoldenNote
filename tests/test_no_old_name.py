# GoldenNote - Allow-list check ensuring the legacy PS5Karoke/PS4Karoke name does not creep back.
# Copyright (C) 2026 GoldenNote contributors
# SPDX-License-Identifier: GPL-3.0-or-later

from pathlib import Path
import re
import subprocess
import unittest


ROOT = Path(__file__).resolve().parents[1]
PATTERN = re.compile(r"ps[45][ _-]?karoke", re.IGNORECASE)

# Explicit allow-list of files where the legacy name is intentionally retained (D-041):
#  - Planning notes and spikes in private/ (not public), and the architecture doc
#  - Test chart fixtures (authored before D-041)
#  - Console title/content IDs (sce_sys/param.json, tools/build-ps4.sh)
#  - Saved-file headers (high_scores.cpp, song_library.cpp, and their unit tests)
#  - Non-destructive legacy folder fallbacks (core/folders.*, ps4/boot_ps4.*, ps4/graphics_plan.cpp,
#    docs/PC.md, docs/PS4.md, and their tests)
#  - Live room server URL / worker name / GET / compatibility (server_address.hpp, server/*,
#    docs/ONLINE.md, and their tests)
#  - Old build-variable guards (Makefile, tools/online-server-header.sh, tests/test_online_address.py)
ALLOWED_PREFIXES = (
    "private/",
    "tests/fixtures/charts/",
)

ALLOWED_FILES = {
    # Historical documents
    "docs/ARCHITECTURE.md",
    # Current docs noting legacy fallback folders or the live room server URL
    "docs/ONLINE.md",
    "docs/PC.md",
    "docs/PS4.md",
    # Console content IDs (must not change so consoles keep saves and recognise updates)
    "sce_sys/param.json",
    "tools/build-ps4.sh",
    # Saved-file headers ("PS5Karoke scores 1 scoring 1", "PS5Karoke played 1")
    "src/app/high_scores.cpp",
    "src/app/song_library.cpp",
    # Legacy folder fallback logic
    "src/core/folders.hpp",
    "src/core/folders.cpp",
    "ps4/boot_ps4.hpp",
    "ps4/boot_ps4.cpp",
    "ps4/graphics_plan.cpp",
    # Live room server URL, worker name, and GET / response
    "src/online/server_address.hpp",
    "server/PROTOCOL.md",
    "server/README.md",
    "server/package.json",
    "server/package-lock.json",
    "server/src/index.ts",
    "server/wrangler.jsonc",
    # Legacy build-variable guards
    "Makefile",
    "tools/online-server-header.sh",
    # Tests covering the preserved compatibility items above (and this check itself)
    "tests/test_no_old_name.py",
    "tests/test_online_address.py",
    "tests/test_ps4_start.py",
    "tests/unit/folders_test.cpp",
    "tests/unit/high_scores_test.cpp",
    "tests/unit/online_test.cpp",
    "tests/unit/ps4_plan_test.cpp",
    "tests/unit/song_library_test.cpp",
}


class NoOldNameTest(unittest.TestCase):
    def test_old_name_only_in_allow_list(self):
        # --untracked: a new file counts before it is added, too; ignored ones stay out.
        out = subprocess.run(
            ["git", "grep", "--untracked", "-niE", r"ps[45][ _-]?karoke"],
            cwd=ROOT,
            stdout=subprocess.PIPE,
            stderr=subprocess.PIPE,
            text=True,
            check=False,
        )
        self.assertIn(out.returncode, (0, 1), out.stderr)
        unexpected = []
        for line in out.stdout.splitlines():
            path, _, _ = line.split(":", 2)
            if path in ALLOWED_FILES or path.startswith(ALLOWED_PREFIXES):
                continue
            unexpected.append(line)
        self.assertEqual(
            unexpected,
            [],
            "Unexpected occurrences of PS5Karoke/PS4Karoke outside allow-list:\n"
            + "\n".join(unexpected),
        )


if __name__ == "__main__":
    unittest.main()
