#!/usr/bin/env bash
# GoldenNote - Build a binary RPM using the distribution's own toolchain.
# Copyright (C) 2026 GoldenNote contributors
# SPDX-License-Identifier: GPL-3.0-or-later
set -euo pipefail
cd "$(dirname "$0")/.."
python3 tools/licences.py check
version=$(python3 tools/desktop-version.py)
mkdir -p dist
work=$(mktemp -d "$PWD/dist/.rpm.XXXXXXXX")
trap 'rm -rf -- "$work"' EXIT
bash tools/stage-linux.sh "$work/stage/usr"
rpmbuild -bb --define "_topdir $work" --define "game_version $version" pc/linux/goldennote.spec
packages=("$work"/RPMS/*/goldennote-"$version"-*.rpm)
rpm -K "${packages[@]}"
rpm -qp --requires "${packages[@]}"
mv "${packages[@]}" dist/
sha256sum "dist/$(basename "${packages[0]}")"
