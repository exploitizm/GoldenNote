#!/usr/bin/env bash
# GoldenNote - Build a Debian binary package against this distribution's libraries.
# Copyright (C) 2026 GoldenNote contributors
# SPDX-License-Identifier: GPL-3.0-or-later
set -euo pipefail
cd "$(dirname "$0")/.."
python3 tools/licences.py check
arch=$(dpkg --print-architecture)
version=$(python3 tools/desktop-version.py)
mkdir -p dist
work=$(mktemp -d dist/.deb.XXXXXXXX)
trap 'rm -rf -- "$work"' EXIT
pkg=$work/package
mkdir -p "$pkg/DEBIAN" "$work/debian"
bash tools/stage-linux.sh "$pkg/usr"

# dpkg-shlibdeps uses the installed packages' symbols to compute minimum versions.
touch "$work/debian/control"
deps=$(cd "$work" && dpkg-shlibdeps -O package/usr/lib/goldennote/GoldenNote)
[[ $deps == shlibs:Depends=?* ]]
cat > "$pkg/DEBIAN/control" <<CONTROL
Package: goldennote
Version: $version
Architecture: $arch
Section: games
Priority: optional
Maintainer: GoldenNote contributors
Installed-Size: $(du -sk "$pkg/usr" | cut -f1)
Depends: ${deps#shlibs:Depends=}, ca-certificates
Description: Karaoke game with live pitch scoring
 Sing along to UltraStar charts using microphones or phones.
CONTROL
file=goldennote_${version}_${arch}.deb
dpkg-deb --root-owner-group --build "$pkg" "$work/$file"
dpkg-deb --info "$work/$file"
mv "$work/$file" dist/
sha256sum "dist/$file"
