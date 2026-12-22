# GoldenNote - Tests for default room server address, build overrides, and test isolation (T-063).
# Copyright (C) 2026 GoldenNote contributors
# SPDX-License-Identifier: GPL-3.0-or-later

import os
from pathlib import Path
import subprocess
import tempfile
import unittest


ROOT = Path(__file__).resolve().parents[1]
DEFAULT_URL = "wss://ps5karoke-rooms.ps5karoke.workers.dev"


class OnlineAddressTests(unittest.TestCase):
    def test_header_script_default_custom_empty_and_invalid(self):
        script = ROOT / "tools/online-server-header.sh"
        with tempfile.TemporaryDirectory() as tmp:
            out = Path(tmp) / "online_server.hpp"

            # Unset -> default comment
            env = {k: v for k, v in os.environ.items()
                   if k not in ("GOLDENNOTE_ONLINE_SERVER", "PS5KAROKE_ONLINE_SERVER")}
            subprocess.run(["bash", str(script), str(out)], env=env, check=True)
            self.assertIn("default from src/online/server_address.hpp", out.read_text())

            # Custom wss:// URL
            env["GOLDENNOTE_ONLINE_SERVER"] = "wss://rooms.custom.example/v1"
            subprocess.run(["bash", str(script), str(out)], env=env, check=True)
            self.assertEqual(out.read_text().strip(),
                             '#define GOLDENNOTE_ONLINE_SERVER "wss://rooms.custom.example/v1"')

            # Explicit empty string -> disables online play
            env["GOLDENNOTE_ONLINE_SERVER"] = ""
            subprocess.run(["bash", str(script), str(out)], env=env, check=True)
            self.assertEqual(out.read_text().strip(), '#define GOLDENNOTE_ONLINE_SERVER ""')

            # Invalid / shell-injection value -> refused with exit 2
            for bad in ('wss://ok.example";system("x', "ftp://bad.example", "not-a-url"):
                env["GOLDENNOTE_ONLINE_SERVER"] = bad
                r = subprocess.run(["bash", str(script), str(out)], env=env,
                                   stdout=subprocess.PIPE, stderr=subprocess.PIPE, text=True)
                self.assertNotEqual(r.returncode, 0, f"should reject {bad!r}")

            # Legacy PS5KAROKE_ONLINE_SERVER -> refused and names GOLDENNOTE_ONLINE_SERVER
            legacy_env = {k: v for k, v in env.items() if k != "GOLDENNOTE_ONLINE_SERVER"}
            legacy_env["PS5KAROKE_ONLINE_SERVER"] = "wss://rooms.custom.example/v1"
            r = subprocess.run(["bash", str(script), str(out)], env=legacy_env,
                               stdout=subprocess.PIPE, stderr=subprocess.PIPE, text=True)
            self.assertNotEqual(r.returncode, 0)
            self.assertIn("GOLDENNOTE_ONLINE_SERVER", r.stderr)

    def test_default_header_matches_expected_url(self):
        hdr = (ROOT / "src/online/server_address.hpp").read_text(encoding="utf-8")
        self.assertIn(f'"{DEFAULT_URL}"', hdr)
        self.assertNotIn("#if defined(__PS4__)", hdr)
        ps4_build = (ROOT / "tools/build-ps4.sh").read_text(encoding="utf-8")
        self.assertIn("online-server-header.sh", ps4_build)

    def test_snapshots_and_smoke_never_use_default_server(self):
        # Offline snapshot harness clears online_server before any screen runs.
        snap_main = (ROOT / "host/snapshot_main.cpp").read_text(encoding="utf-8")
        self.assertIn('app->set_online_server("")', snap_main)

        # Online snapshots explicitly set "" (Not available yet) or rooms.example.invalid,
        # never the real workers.dev address.
        online_snaps = (ROOT / "host/online_snapshots.hpp").read_text(encoding="utf-8")
        self.assertIn('app->set_online_server("")', online_snaps)
        self.assertNotIn(DEFAULT_URL, online_snaps)

        # PC_TEST smoke branch clears online_server.
        pc_main = (ROOT / "pc/main.cpp").read_text(encoding="utf-8")
        self.assertIn('game.set_online_server("")', pc_main)

        # Online integration test drivers always pass their own local server.
        online_run = (ROOT / "tests/online/run_pc_online.py").read_text(encoding="utf-8")
        self.assertIn("--online-server", online_run)
        self.assertNotIn(DEFAULT_URL, online_run)


if __name__ == "__main__":
    unittest.main()
