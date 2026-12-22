#!/usr/bin/env python3
# GoldenNote - Fetches the source of the libraries in the packages, to lie beside a release.
# Copyright (C) 2026 GoldenNote contributors
# SPDX-License-Identifier: GPL-3.0-or-later
"""fetch-upstream-sources.py [--windows LIBRARIES.txt] [--out dist/sources]

The game's own source comes from tools/make-source-archive.sh. This fetches the rest of the
Corresponding Source: every archive in licences/components.json that has an address, and with
--windows the source package of every MSYS2 library named in that build's LIBRARIES.txt
(licences/LIBRARIES.txt in the Windows package). MSYS2 deletes old versions, so run it soon
after the build. Files that are already there and right are kept.

Writes OUT/console/, OUT/windows/ and OUT/SHA256SUMS. Stops with an error when a file is
missing or differs from its pinned checksum.
"""

import argparse
import concurrent.futures
import hashlib
import json
import re
import shutil
import sys
import urllib.parse
import urllib.request
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
MSYS2 = "https://repo.msys2.org/mingw/sources/"
PREFIX = "mingw-w64-x86_64-"

# For these the list pins the PacBrew binary package, not the source: the source is here.
PS4_SOURCES = {
    "openorbis-ps4": "https://github.com/OpenOrbis/OpenOrbis-PS4-Toolchain/archive/refs/tags/v0.5.2.tar.gz",
    "musl-ps4": "https://github.com/OpenOrbis/musl/archive/refs/tags/v1.5.tar.gz",
    "llvm-ps4": "https://github.com/llvm/llvm-project/releases/download/llvmorg-12.0.1/llvm-project-12.0.1.src.tar.xz",
    "curl-ps4": "https://curl.se/download/curl-7.80.0.tar.xz",
    "mbedtls-ps4": "https://github.com/Mbed-TLS/mbedtls/archive/refs/tags/mbedtls-2.16.6.tar.gz",
    "zlib-ps4": "https://github.com/madler/zlib/releases/download/v1.3.1/zlib-1.3.1.tar.gz",
    "mozilla-ca-bundle": "https://curl.se/ca/cacert-2026-12-03.pem",
}
# PacBrew's recipes and patches for the PS4 libraries.
PS4_RECIPES = "https://github.com/PacBrew/pacbrew-packages/archive/f7707bf688f4a962e4a23825a509cf6703f54338.tar.gz"

# MSYS2 packages that are split from a source package with another name.
SPLIT = {"gettext-runtime": "gettext", "libgcc": "gcc", "libgomp": "gcc", "libstdc++": "gcc",
         "libwinpthread": "winpthreads", "libx264": "x264"}


def console():
    """(file name, address, SHA-256 or None) of every archive in the component list."""
    manifest = json.loads((ROOT / "licences/components.json").read_text(encoding="utf-8"))
    found = {}
    for part in manifest["components"]:
        for source in part["source"]:
            if "sha256" not in source:
                continue  # its code is in this repository or in another of the archives
            address, digest = source["url"].split()[0], source["sha256"]
            if part["id"] in PS4_SOURCES:
                address, digest = PS4_SOURCES[part["id"]], None
            name = urllib.parse.unquote(address.rsplit("/", 1)[1])
            if re.fullmatch(r"v?[0-9.]+\.tar\.gz|[0-9a-f]{40}\.tar\.gz", name):
                name = f"{address.split('/')[4]}-{name}"
            found[address] = (name, address, digest)
    found[PS4_RECIPES] = (f"pacbrew-packages-{PS4_RECIPES.rsplit('/', 1)[1]}", PS4_RECIPES, None)
    return list(found.values())


def windows(libraries):
    """The same for the MSYS2 packages of a Windows build."""
    names = set()
    for line in libraries.read_text(encoding="utf-8-sig").splitlines():
        match = re.fullmatch(rf"    {PREFIX}(\S+) (\S+)", line)
        if match:
            names.add(f"mingw-w64-{SPLIT.get(match[1], match[1])}-{match[2]}.src.tar.zst")
    if not names:
        sys.exit(f"{libraries}: no MSYS2 packages found")
    return [(name, MSYS2 + urllib.parse.quote(name, safe="~+"), None) for name in sorted(names)]


def sha256(path):
    with path.open("rb") as file:
        return hashlib.file_digest(file, "sha256").hexdigest()


def fetch(folder, name, address, digest):
    path = folder / name
    if not path.is_file() or (digest and sha256(path) != digest):
        part = path.with_name(name + ".part")
        request = urllib.request.Request(address, headers={"User-Agent": "curl/8"})
        with urllib.request.urlopen(request, timeout=60) as reply, part.open("wb") as file:
            shutil.copyfileobj(reply, file, 1 << 20)
            size = reply.headers.get("Content-Length")
        if size and part.stat().st_size != int(size):
            raise OSError(f"{part.stat().st_size} of {size} bytes")
        part.replace(path)
    actual = sha256(path)
    if digest and actual != digest:
        raise OSError(f"SHA-256 is {actual}, the list says {digest}")
    return actual


def main():
    parser = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    parser.add_argument("--windows", type=Path, metavar="LIBRARIES.txt")
    parser.add_argument("--out", type=Path, default=ROOT / "dist/sources")
    options = parser.parse_args()
    wanted = [("console", *item) for item in console()]
    if options.windows:
        wanted += [("windows", *item) for item in windows(options.windows)]
    for group in {item[0] for item in wanted}:
        (options.out / group).mkdir(parents=True, exist_ok=True)

    sums, failed = {}, []
    with concurrent.futures.ThreadPoolExecutor(6) as pool:
        jobs = {pool.submit(fetch, options.out / group, *item): (group, *item)
                for group, *item in wanted}
        for job in concurrent.futures.as_completed(jobs):
            group, name, address, digest = jobs[job]
            try:
                sums[f"{group}/{name}"] = job.result()
            except OSError as error:
                failed.append(f"{address}: {error}")
    for line in sorted(failed):
        print(f"ERROR {line}", file=sys.stderr)
    (options.out / "SHA256SUMS").write_text(
        "".join(f"{digest}  {name}\n" for name, digest in sorted(sums.items())), encoding="utf-8")
    total = sum((options.out / name).stat().st_size for name in sums)
    print(f"{len(sums)} of {len(wanted)} archives, {total / 1e6:.0f} MB, in {options.out}")
    return 1 if failed else 0


if __name__ == "__main__":
    sys.exit(main())
