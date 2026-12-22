# GoldenNote - Host-side PS5 resolver tests.
# Copyright (C) 2026 GoldenNote contributors
# SPDX-License-Identifier: GPL-3.0-or-later

from pathlib import Path
import subprocess
import tempfile
import unittest


class Ps5ResolverTests(unittest.TestCase):
    def test_dual_stack(self):
        root = Path(__file__).resolve().parents[1]
        with tempfile.TemporaryDirectory() as directory:
            exe = Path(directory) / "resolver"
            # Keep the console replacements separate from the sanitizer's libc calls.
            names = ("getaddrinfo", "freeaddrinfo", "getnameinfo", "gai_strerror", "gethostbyname")
            subprocess.run([
                "cc", "-DGOLDENNOTE_RESOLVER_HOST_TEST", "-std=gnu11", "-Wall", "-Wextra", "-Werror",
                "-fsanitize=address,undefined", "-fno-sanitize-recover=all", "-no-pie",
                *(f"-D{name}=console_{name}" for name in names),
                "src/platform/ps5/console_resolver.c", "tests/ps5_resolver_harness.c",
                "-o", exe,
            ], cwd=root, check=True)
            subprocess.run([exe], check=True)


if __name__ == "__main__":
    unittest.main()
