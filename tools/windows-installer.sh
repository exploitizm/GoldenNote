#!/usr/bin/env bash
# GoldenNote - Compile the Windows installer from the portable release folder.
# Copyright (C) 2026 GoldenNote contributors
# SPDX-License-Identifier: GPL-3.0-or-later
set -euo pipefail
cd "$(dirname "$0")/.."
python3 tools/licences.py check
version=$(python3 tools/desktop-version.py)
local_windows=$(cd /mnt/c && /mnt/c/Windows/System32/cmd.exe /c 'echo %LOCALAPPDATA%' | tr -d '\r')
local_dir=$(wslpath -u "$local_windows")
compiler=${ISCC:-"$local_dir/Programs/Inno Setup 6/ISCC.exe"}
if [[ ! -x $compiler && -z ${ISCC:-} ]]; then
    compiler='/mnt/c/Program Files (x86)/Inno Setup 6/ISCC.exe'
fi
[[ -x $compiler ]] || { echo 'Install Inno Setup 6 or set ISCC to its ISCC.exe WSL path.' >&2; exit 2; }
work=$(mktemp -d "$local_dir/Temp/GoldenNote-setup.XXXXXXXX")
trap 'rm -rf -- "$work"' EXIT
cp -r dist/windows/GoldenNote pc/windows/GoldenNote.{iss,ico} "$work/"
(cd "$work" && "$compiler" /Qp "/DGameVersion=$version" GoldenNote.iss)
file="GoldenNote-$version-Setup-x64.exe"
cp "$work/$file" "dist/windows/$file"
sha256sum "dist/windows/$file"
