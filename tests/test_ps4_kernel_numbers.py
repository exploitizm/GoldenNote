#!/usr/bin/env python3
# GoldenNote - Keeps the OpenOrbis vs FreeBSD 9 kernel constant table in docs/PS4.md true.
# Copyright (C) 2026 GoldenNote contributors
# SPDX-License-Identifier: GPL-3.0-or-later

import re
import shutil
import subprocess
import unittest
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
OO_INC = ROOT / ".deps" / "ps4" / "openorbis" / "include"

# Ground-truth OpenOrbis header values audited against FreeBSD 9 / PS4 libkernel.
# Format: (header, name, expected_oo_value, freebsd9_value)
AUDITED = [
    # Signals & flags
    ("signal.h", "SIGBUS", 7, 10),
    ("signal.h", "SIGSEGV", 11, 11),
    ("signal.h", "SIGPIPE", 13, 13),
    ("signal.h", "SIGUSR1", 10, 30),
    ("signal.h", "SIGUSR2", 12, 31),
    ("signal.h", "SIGCHLD", 17, 20),
    ("signal.h", "SA_NOCLDSTOP", 0x1, 0x8),
    ("signal.h", "SA_NOCLDWAIT", 0x2, 0x20),
    ("signal.h", "SA_SIGINFO", 0x4, 0x40),
    ("signal.h", "SA_ONSTACK", 0x08000000, 0x1),
    ("signal.h", "SA_RESTART", 0x10000000, 0x2),
    ("signal.h", "SA_NODEFER", 0x40000000, 0x10),
    ("signal.h", "SA_RESETHAND", 0x80000000, 0x4),
    ("signal.h", "SIG_BLOCK", 0, 1),
    ("signal.h", "SIG_UNBLOCK", 1, 2),
    ("signal.h", "SIG_SETMASK", 2, 3),
    ("signal.h", "SS_ONSTACK", 1, 1),
    ("signal.h", "SS_DISABLE", 2, 4),
    # Errno (all match FreeBSD 9)
    ("errno.h", "EINTR", 4, 4),
    ("errno.h", "ENOMEM", 12, 12),
    ("errno.h", "EINVAL", 22, 22),
    ("errno.h", "EPIPE", 32, 32),
    ("errno.h", "EAGAIN", 35, 35),
    ("errno.h", "EWOULDBLOCK", 35, 35),
    ("errno.h", "EINPROGRESS", 36, 36),
    ("errno.h", "ECONNRESET", 54, 54),
    ("errno.h", "ETIMEDOUT", 60, 60),
    ("errno.h", "ECONNREFUSED", 61, 61),
    # fcntl / open
    ("fcntl.h", "O_NONBLOCK", 4, 4),
    ("fcntl.h", "O_APPEND", 8, 8),
    ("fcntl.h", "O_CREAT", 0x200, 0x200),
    ("fcntl.h", "O_TRUNC", 0x400, 0x400),
    ("fcntl.h", "O_CLOEXEC", 0x100000, 0x100000),
    ("fcntl.h", "F_GETFL", 3, 3),
    ("fcntl.h", "F_SETFL", 4, 4),
    ("fcntl.h", "F_DUPFD_CLOEXEC", 1030, 17),
    # Sockets & MSG_* flags
    ("sys/socket.h", "SOL_SOCKET", 0xFFFF, 0xFFFF),
    ("sys/socket.h", "SO_REUSEADDR", 0x4, 0x4),
    ("sys/socket.h", "SO_KEEPALIVE", 0x8, 0x8),
    ("sys/socket.h", "SO_ERROR", 0x1007, 0x1007),
    ("sys/socket.h", "SOCK_NONBLOCK", 0x800, 0x20000000),
    ("sys/socket.h", "SOCK_CLOEXEC", 0x80000, 0x10000000),
    ("sys/socket.h", "MSG_OOB", 0x1, 0x1),
    ("sys/socket.h", "MSG_PEEK", 0x2, 0x2),
    ("sys/socket.h", "MSG_CTRUNC", 0x8, 0x20),
    ("sys/socket.h", "MSG_TRUNC", 0x20, 0x10),
    ("sys/socket.h", "MSG_DONTWAIT", 0x40, 0x80),
    ("sys/socket.h", "MSG_EOR", 0x80, 0x8),
    ("sys/socket.h", "MSG_WAITALL", 0x100, 0x40),
    ("sys/socket.h", "MSG_NOSIGNAL", 0x4000, 0x20000),
    # TCP / IP options
    ("netinet/tcp.h", "TCP_NODELAY", 1, 1),
    ("netinet/tcp.h", "TCP_KEEPIDLE", 4, 0x100),
    ("netinet/tcp.h", "TCP_KEEPINTVL", 5, 0x200),
    ("netinet/tcp.h", "TCP_KEEPCNT", 6, 0x400),
    ("netinet/in.h", "IP_TTL", 2, 4),
    ("netinet/in.h", "IPV6_V6ONLY", 26, 27),
    # poll / mmap / pthread / clocks
    ("poll.h", "POLLIN", 1, 1),
    ("poll.h", "POLLOUT", 4, 4),
    ("poll.h", "POLLERR", 8, 8),
    ("poll.h", "POLLHUP", 0x10, 0x10),
    ("poll.h", "POLLNVAL", 0x20, 0x20),
    ("poll.h", "POLLWRNORM", 0x100, 0x4),
    ("sys/mman.h", "PROT_READ", 1, 1),
    ("sys/mman.h", "PROT_WRITE", 2, 2),
    ("sys/mman.h", "MAP_PRIVATE", 2, 2),
    ("sys/mman.h", "MAP_FIXED", 0x10, 0x10),
    ("sys/mman.h", "MAP_ANON", 0x1000, 0x1000),
    ("pthread.h", "PTHREAD_CREATE_JOINABLE", 0, 0),
    ("pthread.h", "PTHREAD_CREATE_DETACHED", 1, 1),
    ("pthread.h", "PTHREAD_MUTEX_ERRORCHECK", 1, 1),
    ("pthread.h", "PTHREAD_MUTEX_RECURSIVE", 2, 2),
    ("pthread.h", "PTHREAD_MUTEX_NORMAL", 3, 3),
    ("pthread.h", "PTHREAD_SCOPE_SYSTEM", 0, 2),
    ("time.h", "CLOCK_REALTIME", 0, 0),
    ("time.h", "CLOCK_MONOTONIC", 1, 4),
    ("time.h", "CLOCK_PROCESS_CPUTIME_ID", 2, 15),
    ("time.h", "CLOCK_THREAD_CPUTIME_ID", 3, 14),
]


def _eval_header_constants(inc_dir: Path, header: str, names: list[str]) -> dict[str, int]:
    clang = shutil.which("clang-18") or shutil.which("clang")
    if not clang:
        raise unittest.SkipTest("clang not installed")
    src = f"#include <sys/types.h>\n#include <{header}>\n"
    for name in names:
        src += f"CONST_{name} = ({name});\n"
    proc = subprocess.run(
        [clang, "-E", "-P", "-nostdinc", "-isystem", str(inc_dir),
         "-D_GNU_SOURCE", "-D_BSD_SOURCE", "-x", "c", "-"],
        input=src, text=True, capture_output=True, check=True,
    )
    out = {}
    for line in proc.stdout.splitlines():
        line = line.strip()
        if not line.startswith("CONST_"):
            continue
        k, v = line.split("=", 1)
        expr = v.rstrip(";").strip()
        expr = re.sub(r"\(\s*(?:unsigned\s+)?(?:long|int|short|char)+\s*\)", "", expr)
        expr = re.sub(r"(0x[0-9a-fA-F]+|\d+)[uUlL]+", r"\1", expr)
        expr = re.sub(r"(?<![0-9a-fA-FxX])0([0-7]+)", r"0o\1", expr)
        out[k[6:].strip()] = int(eval(expr, {"__builtins__": None}, {})) & 0xFFFFFFFF
    return out


class TestPs4KernelNumbers(unittest.TestCase):
    def test_openorbis_headers_match_audited_table(self):
        if not OO_INC.is_dir():
            self.skipTest("OpenOrbis headers not installed in .deps/ps4/openorbis/include")
        by_header: dict[str, list[tuple[str, int]]] = {}
        for hdr, name, oo_val, _fb_val in AUDITED:
            by_header.setdefault(hdr, []).append((name, oo_val))
        for hdr, items in by_header.items():
            actual = _eval_header_constants(OO_INC, hdr, [n for n, _ in items])
            for name, expected in items:
                self.assertEqual(
                    actual.get(name), expected & 0xFFFFFFFF,
                    f"{hdr}: {name} changed in OpenOrbis (got {actual.get(name)}, expected {expected})",
                )

    def test_docs_table_lists_every_mismatch(self):
        doc = (ROOT / "docs" / "PS4.md").read_text(encoding="utf-8")
        for _hdr, name, oo_val, fb_val in AUDITED:
            if oo_val != fb_val:
                self.assertIn(name, doc, f"docs/PS4.md is missing mismatched constant {name}")


if __name__ == "__main__":
    unittest.main()
