#!/usr/bin/env bash
# GoldenNote - Build the optional Linux PS5 package writer.
# Copyright (C) 2026 GoldenNote contributors
# SPDX-License-Identifier: GPL-3.0-or-later
set -euo pipefail
cd "$(dirname "$0")/.."
revision=63978d4f5d863e4f625061c8f416737b59fbc91b
base=build/ps5-fpkg
mkdir -p "$base/moduli"
cd "$base"
if [[ ! -d source/.git ]]; then
    git init -q source
fi
if ! git -C source cat-file -e "$revision^{commit}" 2>/dev/null; then
    git -C source fetch --depth=1 https://github.com/fthdgn-gh/Alembic.git "$revision"
fi
git -C source checkout -q --detach "$revision"
cmake -S source -B cli -DCMAKE_BUILD_TYPE=Release -DALEMBIC_BUILD_ENGINE=OFF
cmake --build cli --target alembic --parallel "${JOBS:-4}"

# Match Alembic's own homebrew build. The folder build has neither a
# package keystone nor a debug licence. Keep these inputs outside dist.
fetch_table() {
    local name=$1 sha=$2 url=$3
    curl -fsSL --retry 2 "$url" -o "$name.tmp"
    printf '%s  %s\n' "$sha" "$name.tmp" | sha256sum --check -
    mv "$name.tmp" "$name"
}
url=https://raw.githubusercontent.com/pearlxcore/ProsperoPkgTool/f2c91cd7a5d8440b7b9ae5e0b1154334093bf613/ProsperoPkgTool/Keys
fetch_table moduli/passcode.bin 81e8283d582f522d8da34565ecd6ab39a38b3d3c0cacef078df97d2b285ec24e "$url/passcode.bin"
fetch_table moduli/mount_image.bin 4510462812321cea26b4c0155e363955b16e31b89252b92510accad02eca5cd0 "$url/mount_image.bin"
fetch_table LibProsperoPKG.cs b22c0e64bf2269371c0e867145bd0103ca46b36102717c61789b95680991db10 \
    https://raw.githubusercontent.com/SvenGDK/LibProsperoPKG/748eabf1b7d17819528cabf367d8e27109d8fce3/src/LibProsperoPkg/Util/Keys.cs
fetch_table LibOrbisPkg.cs 48b44dd03e653a5c0991b0a2975477802ea2639c4e6ea3270b2ff20a1856f8a7 \
    https://raw.githubusercontent.com/maxton/LibOrbisPkg/643477263b2644e0803e0f58b8726ea4e3f3b7d4/LibOrbisPkg/Util/Keys.cs
