#!/usr/bin/env python3
# GoldenNote - Compares what the finished PS4 program imports with ps4/imports.inc.
# Copyright (C) 2026 GoldenNote contributors
# SPDX-License-Identifier: GPL-3.0-or-later
"""On the PS4, calling a function of a module that isn't loaded ends the program at once. So the
build stops when the program takes a function from a module that imports.inc does not know, when
the list has one the program no longer takes, or when a clock call goes past ps4/clock_ps4.cpp.

    ps4-imports.py wraps LIST              the linker's --wrap options
    ps4-imports.py check LIST STUBS ELF    the finished program against the list
"""

from pathlib import Path
import re
import shutil
import subprocess
import sys

# In every process before its first instruction; their functions need no loading.
ALWAYS_LOADED = {"libkernel", "libSceLibcInternal", "libSceSysmodule"}
CLOCKS = ("clock_gettime", "clock_getres", "clock_nanosleep", "pthread_condattr_setclock")
SYSCALL_WRAPS = (
    "sigaction",
    "sigaltstack",
    "pthread_sigmask",
    "raise",
    "kill",
    "pthread_kill",
    "sendto",
    "recvfrom",
    "sendmsg",
    "recvmsg",
    "setsockopt",
    "getsockopt",
    "syscall",
)
# OpenOrbis libc.a ENOSYS stubs audited in docs/PS4.md and known harmless in our ELF.
# Any newly linked+called ENOSYS stub fails `ps4-imports.py check`.
ALLOWED_ENOSYS_STUBS = {
    "fstatat64",          # lstat64 <- FFmpeg file_read_dir (unused)
    "prctl",              # FFmpeg frame_worker_thread PR_SET_NAME (ignored)
    "sched_getaffinity",  # FFmpeg av_cpu_count (we set codec->thread_count explicitly)
    "sysinfo",            # sysconf <- hardware_concurrency / dav1d (AV1 off on PS4)
    "uname",              # gethostname <- Curl_gethostname (unused for HTTPS)
}
ENTRY = re.compile(r"^PS4_(GUARDED|CHECKED)\((\w+), (\w+)\)$", re.MULTILINE)


def read_list(text):
    """{module: {function: "GUARDED" or "CHECKED"}}"""
    out = {}
    for kind, module, function in ENTRY.findall(text):
        out.setdefault(module, {})[function] = kind
    return out


def wraps(listed):
    names = list(CLOCKS) + list(SYSCALL_WRAPS)
    for functions in listed.values():
        names += [name for name, kind in functions.items() if kind == "GUARDED"]
    return [f"--wrap={name}" for name in sorted(names)]


def differences(listed, needed, undefined, exports, defined):
    """What is wrong, as lines. needed: modules; exports: {module: functions}."""
    wrong = []
    left = set(undefined)
    for module in needed:
        taken = left & exports[module]
        left -= taken
        if module in ALWAYS_LOADED:
            continue
        known = set(listed.get(module, {}))
        wrong += [f"{module}: {name} is imported but not in the list" for name in taken - known]
        wrong += [f"{module}: {name} is in the list but not imported" for name in known - taken]
    wrong += [f"{module} is in the list but not linked" for module in set(listed) - set(needed)]
    wrong += [f"{name} is in no module" for name in left]
    if "__wrap_clock_gettime" not in defined:
        wrong.append("clock_gettime goes to the kernel with the wrong numbers (ps4/clock_ps4.cpp)")
    if not {"__wrap_sigaction", "__wrap_raise", "__wrap_sendto"} <= set(defined):
        wrong.append("signal/socket calls go to the kernel with Linux flags (ps4/syscall_wrap_ps4.cpp)")
    if "__wrap_syscall" not in defined:
        wrong.append("syscall(SYS_gettid) goes to OpenOrbis' ENOSYS stub (ps4/syscall_wrap_ps4.cpp)")
    return sorted(wrong)


def find_called_enosys_stubs(elf):
    """Returns {symbol: sorted_callers} for short ENOSYS stubs in ELF that have >= 1 caller."""
    dis = subprocess.run([tool("llvm-objdump"), "-d", str(elf)], check=True,
                         capture_output=True, text=True).stdout
    hdr_re = re.compile(r"^[0-9a-f]+\s+<([^>]+)>:$")
    call_re = re.compile(r"\b(?:callq?|jmpq?)\s+(?:0x)?[0-9a-f]+\s+<([^>+]+)>")
    func_insns = {}
    callers = {}
    cur = None
    for line in dis.splitlines():
        m = hdr_re.match(line)
        if m:
            cur = m.group(1)
            func_insns[cur] = []
            continue
        if cur is not None and "\t" in line:
            func_insns[cur].append(line)
            cm = call_re.search(line)
            if cm:
                callers.setdefault(cm.group(1), set()).add(cur)

    found = {}
    for fn, insns in func_insns.items():
        if len(insns) > 40 or fn not in callers:
            continue
        text = "\n".join(insns)
        if "$0x4e" in text and ("__errno_location" in text or "__error" in text):
            found[fn] = sorted(callers[fn])
    return found


def tool(name):
    found = shutil.which(f"{name}-18") or shutil.which(name)
    if not found:
        raise SystemExit(f"{name} is required")
    return found


def symbols(path, *options):
    text = subprocess.run([tool("llvm-nm"), "--just-symbol-name", *options, str(path)],
                          check=True, capture_output=True, text=True).stdout
    return set(text.split())


def needed_modules(elf):
    text = subprocess.run([tool("llvm-readelf"), "--needed-libs", str(elf)], check=True,
                          capture_output=True, text=True).stdout
    return re.findall(r"^\s+(\w+)\.so$", text, re.MULTILINE)


def main(arguments):
    if len(arguments) == 2 and arguments[0] == "wraps":
        print("\n".join(wraps(read_list(Path(arguments[1]).read_text(encoding="utf-8")))))
        return 0
    if len(arguments) != 4 or arguments[0] != "check":
        print(__doc__, file=sys.stderr)
        return 2
    listed = read_list(Path(arguments[1]).read_text(encoding="utf-8"))
    stubs, elf = Path(arguments[2]), Path(arguments[3])
    needed = needed_modules(elf)
    exports = {name: symbols(stubs / f"{name}.so", "--dynamic", "--defined-only")
               for name in needed}
    undefined = symbols(elf, "--dynamic", "--undefined-only")
    wrong = differences(listed, needed, undefined, exports, symbols(elf, "--defined-only"))
    for stub, stub_callers in sorted(find_called_enosys_stubs(elf).items()):
        if stub not in ALLOWED_ENOSYS_STUBS:
            wrong.append(f"unapproved OpenOrbis ENOSYS stub called: {stub} (from {', '.join(stub_callers[:5])})")
    for line in wrong:
        print(f"ps4 imports: {line}", file=sys.stderr)
    if wrong:
        return 1
    print(f"ps4 imports: {len(undefined)} functions of {len(needed)} modules, all accounted for")
    return 0


if __name__ == "__main__":
    sys.exit(main(sys.argv[1:]))
