#!/usr/bin/env python3
# GoldenNote - Puts the Windows program, the libraries it needs and the licences in one folder.
# Copyright (C) 2026 GoldenNote contributors
# SPDX-License-Identifier: GPL-3.0-or-later
"""Called by tools/build-windows.sh. Which libraries are needed is read from the programs' own
import tables, again and again until nothing new turns up."""

import argparse
import filecmp
import licences
from pathlib import Path
import shutil
import struct
import subprocess
import sys

ROOT = Path(__file__).resolve().parents[1]

# Parts of every Windows 11. A name that is neither here nor in MSYS2 stops the build: it would
# be missing on somebody's PC.
WINDOWS = {
    "advapi32", "avicap32", "avrt", "bcrypt", "bcryptprimitives", "cfgmgr32", "combase", "comctl32",
    "comdlg32", "crypt32", "d3d11", "d3d12", "d3d9", "d3dcompiler_47", "d2d1", "dnsapi", "dwmapi",
    "dwrite", "dxgi", "dxva2", "gdi32", "gdi32full", "gdiplus", "hid", "imm32", "iphlpapi",
    "kernel32", "mf", "mfplat", "mfreadwrite", "mfuuid", "msimg32", "msvcrt", "ncrypt", "normaliz",
    "ntdll", "ole32", "oleaut32", "opengl32", "powrprof", "propsys", "psapi", "rpcrt4", "secur32",
    "setupapi", "shcore", "shell32", "shlwapi", "ucrtbase", "user32", "userenv", "usp10", "uxtheme",
    "version", "wininet", "winmm", "winspool.drv", "wldap32", "ws2_32", "wsock32", "wtsapi32",
}


# What g++ links into every program (seen in the linker's map): the MinGW-w64 runtime and GCC's
# helpers. Everything else comes as a .dll.
STATIC = ("libmingw32.a", "libmingwex.a", "libmsvcrt.a", "libgcc_s.a")


def imports(path):
    """The names in a PE file's import table and in the one for loading later."""
    data = path.read_bytes()
    header = struct.unpack_from("<I", data, 0x3C)[0]
    if data[:2] != b"MZ" or data[header:header + 4] != b"PE\0\0":
        sys.exit(f"{path} is not a Windows program")
    sections, optional_size = struct.unpack_from("<H12xH", data, header + 6)
    optional = header + 24
    if struct.unpack_from("<H", data, optional)[0] != 0x20B:
        sys.exit(f"{path} is not a 64-bit program")
    table = [struct.unpack_from("<8x4I", data, optional + optional_size + 40 * i)
             for i in range(sections)]

    def offset(address):
        for virtual_size, virtual, raw_size, raw in table:
            if virtual <= address < virtual + max(virtual_size, raw_size):
                return address - virtual + raw
        sys.exit(f"{path}: broken import table")

    names = set()
    for directory, entry_size, name_at in ((1, 20, 12), (13, 32, 4)):
        address = struct.unpack_from("<I", data, optional + 112 + 8 * directory)[0]
        if address == 0:
            continue
        at = offset(address)
        while name := struct.unpack_from("<I", data, at + name_at)[0]:
            start = offset(name)
            names.add(data[start:data.index(b"\0", start)].decode("ascii"))
            at += entry_size
    return names


def in_windows(name):
    name = name.lower().removesuffix(".dll")
    return name in WINDOWS or name.startswith(("api-ms-win-", "ext-ms-win-"))


def needed_libraries(program, folder):
    """{file name: path} of all the libraries from MSYS2, and the names Windows has."""
    available = {path.name.lower(): path for path in folder.glob("*.dll")}
    found, system, queue = {}, set(), [program]
    while queue:
        for name in sorted(imports(queue.pop())):
            if in_windows(name):
                system.add(name.lower())
            elif (path := available.get(name.lower())) is None:
                sys.exit(f"{name} is neither in {folder} nor known as a part of Windows 11")
            elif path.name not in found:
                found[path.name] = path
                queue.append(path)
    return found, system


class Msys:
    def __init__(self, root):
        self.root = root

    def run(self, *command):
        done = subprocess.run([self.root / "usr/bin/bash.exe", "-lc", '"$@"', "_", *command],
                              cwd="/mnt/c", stdout=subprocess.PIPE, check=True)
        return done.stdout.decode("utf-8").replace("\r", "")

    def owners(self, names):
        """{library: (package, version, licence, home page)}"""
        lines = self.run("pacman", "-Qo", *(f"/mingw64/{'lib' if name.endswith('.a') else 'bin'}/{name}"
                                            for name in names)).splitlines()
        owner = {}
        for line in lines:
            path, rest = line.split(" is owned by ")
            owner[path.rsplit("/", 1)[1]] = rest.split()[0]
        facts, fields = {}, {}
        info = self.run("env", "LC_ALL=C", "pacman", "-Qi", *sorted(set(owner.values())))
        for line in info.splitlines() + [""]:
            if not line:
                if fields:
                    facts[fields["Name"]] = (fields["Name"], fields["Version"],
                                             fields["Licenses"].replace("spdx:", ""), fields["URL"])
                fields = {}
            elif " : " in line and not line.startswith(" "):
                key, value = line.split(" : ", 1)
                fields[key.strip()] = value.strip()
        return {name: facts[package] for name, package in owner.items()}


def copy(source, target, wanted):
    """Copies what changed, so that a second run leaves the folder alone."""
    wanted.add(target)
    if target.exists() and filecmp.cmp(source, target, shallow=False):
        return
    target.parent.mkdir(parents=True, exist_ok=True)
    shutil.copyfile(source, target)


def write(text, target, wanted):
    wanted.add(target)
    data = b"\xef\xbb\xbf" + text.replace("\n", "\r\n").encode("utf-8")  # for any editor
    if not target.exists() or target.read_bytes() != data:
        target.parent.mkdir(parents=True, exist_ok=True)
        target.write_bytes(data)


def licence_texts(package, msys):
    """MSYS2's own texts; for the packages it has none for, the ones pc/windows/licences keeps."""
    short = package.removeprefix("mingw-w64-x86_64-")
    folder = msys.root / "mingw64/share/licenses" / {"openjpeg2": "openjpeg"}.get(short, short)
    files = sorted(path for path in folder.rglob("*") if path.is_file()) if folder.is_dir() else []
    if not files:
        folder = ROOT / "pc/windows/licences"
        files = [path for path in [folder / f"{short}.txt"] if path.is_file()]
    return short, folder, files


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--msys", type=Path, required=True)
    parser.add_argument("--build", type=Path, required=True)
    parser.add_argument("--output", type=Path, required=True)
    options = parser.parse_args()
    msys = Msys(options.msys)
    program = options.build / "GoldenNote.exe"
    output = options.output / "GoldenNote"
    symbols = options.output / "symbols"
    wanted = set()

    # The symbols stay here: the crash record's numbers mean nothing without them.
    stripped, debug = options.build / "stripped.exe", options.build / "GoldenNote.debug"
    if not stripped.exists() or stripped.stat().st_mtime < program.stat().st_mtime:
        for command in (["--only-keep-debug", program, debug], ["--strip-all", program, stripped]):
            msys.run("/mingw64/bin/objcopy", command[0], *(
                subprocess.check_output(["wslpath", "-m", path], text=True).strip()
                for path in command[1:]))
    copy(stripped, output / "GoldenNote.exe", wanted)
    copy(debug, symbols / "GoldenNote.debug", set())

    libraries, system = needed_libraries(program, options.msys / "mingw64/bin")
    for name, path in libraries.items():
        copy(path, output / name, wanted)
    for path in sorted((ROOT / "assets").rglob("*")):
        if path.is_file():
            copy(path, output / "assets" / path.relative_to(ROOT / "assets"), wanted)

    owners = msys.owners(sorted([*libraries, *STATIC], key=str.lower))
    texts = output / "licences"
    # {the words of a text: where it is}, so that none is in the folder twice.
    present = {}

    def add(source, target):
        words = source.read_bytes().removeprefix(b"\xef\xbb\xbf").replace(b"http:", b"https:")
        words = b" ".join(words.split())
        if words not in present:
            copy(source, target, wanted)
            present[words] = target.relative_to(output).as_posix()
        return present[words]

    manifest = licences.load()
    for name in sorted(licences.stage("windows", output)):
        wanted.add(output / name)
        add(ROOT / licences.text_source(manifest, name), output / name)
    for path in sorted((ROOT / "pc/windows/licences/common").iterdir()):
        add(path, texts / path.name)
    places = {}
    for package, *_ in sorted(set(owners.values())):
        short, folder, files = licence_texts(package, msys)
        if not files:
            sys.exit(f"no licence text for {short}: add it as pc/windows/licences/{short}.txt")
        places[package] = sorted({add(path, texts / short / path.relative_to(folder))
                                  for path in files})
    rows = [f"{name}{' (built into GoldenNote.exe)' if name in STATIC else ''}\n"
            f"    {package} {version}\n    {licence}\n    {url}\n"
            f"    Text: {', '.join(places[package])}\n"
            for name, (package, version, licence, url) in sorted(owners.items(),
                                                                 key=lambda item: item[0].lower())]
    write("The libraries in this folder, unchanged from MSYS2 (https://www.msys2.org), with the\n"
          "package, its version, its licence, its home page and the place of its licence text. The\n"
          "long texts that many share, such as GPL-2, are beside this file; GPL-3 is LICENSE, one\n"
          "folder up. MSYS2 has the source code of every package under\n"
          "https://repo.msys2.org/mingw/sources/ (<package>-<version>.src.tar.zst).\n"
          "FFmpeg is built with its GPL parts. That fits the game's own licence, the GNU General\n"
          "Public License, version 3 or later (LICENSE). What else is built into GoldenNote.exe is in\n"
          "THIRD_PARTY_NOTICES.md.\n\n" + "\n".join(rows),
          texts / "LIBRARIES.txt", wanted)
    write((ROOT / "pc/windows/README.txt").read_text(encoding="utf-8"), output / "README.txt",
          wanted)

    for path in sorted(output.rglob("*"), reverse=True):
        if path.is_file() and path not in wanted:
            path.unlink()
        elif path.is_dir() and not any(path.iterdir()):
            path.rmdir()
    size = sum(path.stat().st_size for path in output.rglob("*") if path.is_file())
    print(f"{output}: {len(libraries)} libraries, {size / 1e6:.0f} MB")
    print("From Windows itself:", " ".join(sorted(system)))


if __name__ == "__main__":
    main()
