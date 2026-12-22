#!/usr/bin/env bash
# GoldenNote - Package the validated native app as a PS5 debug package.
# Copyright (C) 2026 GoldenNote contributors
# SPDX-License-Identifier: GPL-3.0-or-later
set -euo pipefail
cd "$(dirname "$0")/.."
base=build/ps5-fpkg
cli=$base/cli/alembic
if [[ ! -x $cli || ! -f $base/LibProsperoPKG.cs || ! -f $base/LibOrbisPkg.cs ]]; then
    echo 'Run make ps5-fpkg-deps first.' >&2
    exit 1
fi
title=$(python3 -c 'import json; print(json.load(open("sce_sys/param.json"))["titleId"])')
app=dist/$title
work=$(mktemp -d dist/.ps5-fpkg.XXXXXXXX)
trap 'rm -rf -- "$work"' EXIT
pkg=$work/GoldenNote-PS5.pkg
# eboot and libc are already signed. The updater must stay a raw ELF.
"$cli" convert "$app" "$pkg" --no-fake-sign --keys "$base/moduli" \
    --ps4-keys "$base/LibOrbisPkg.cs" --keystone-keys "$base/LibProsperoPKG.cs"
# fpkg-info can return success even when a digest mismatches.
"$cli" fpkg-info "$pkg" | tee "$work/info"
for check in '^FIH digest: +ok$' '^entry digests: +ok$' '^outer PFS: .*ICV ok$'; do
    grep -Eq "$check" "$work/info" || { echo "Package check failed: $check" >&2; exit 1; }
done

"$cli" convert "$pkg" "$work/app" --to folder --no-fake-sign
python3 - "$app" "$work/app" <<'PY'
import filecmp
from pathlib import Path
import sys

source, restored = map(Path, sys.argv[1:])
generated = {Path("sce_sys") / name for name in (
    "icon0.dds", "keystone", "license.dat", "license.info", "pfs-version.dat",
    "playgo-chunk.dat", "playgo-ficm.dat", "playgo-hash-table.dat",
)}

def files(root):
    return {p.relative_to(root) for p in root.rglob("*") if p.is_file()}

original = files(source)
unexpected = (original | generated) ^ files(restored)
if unexpected:
    raise SystemExit(f"Unexpected or missing package files: {sorted(map(str, unexpected))}")
for path in sorted(original):
    if not filecmp.cmp(source / path, restored / path, shallow=False):
        raise SystemExit(f"Package altered {path}")
print(f"Verified {len(original)} original files byte for byte.")
PY
mv "$pkg" dist/
sha256sum dist/GoldenNote-PS5.pkg
