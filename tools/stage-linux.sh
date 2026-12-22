#!/usr/bin/env bash
# GoldenNote - Stage the desktop game under a package's usr or app prefix.
# Copyright (C) 2026 GoldenNote contributors
# SPDX-License-Identifier: GPL-3.0-or-later
set -euo pipefail
prefix=${1:?missing package prefix}
id=${2:-goldennote}
lib=$prefix/lib/goldennote
doc=$prefix/share/doc/goldennote
mkdir -p "$prefix"/{bin,share/goldennote} "$lib" "$doc"
install -m755 build/pc/GoldenNote "$lib/GoldenNote"
strip --strip-unneeded "$lib/GoldenNote"
ln -s ../lib/goldennote/GoldenNote "$prefix/bin/goldennote"
cp -r assets "$prefix/share/goldennote/"
ln -s ../../share/goldennote/assets "$lib/assets"
desktop=$prefix/share/applications/$id.desktop
install -Dm644 pc/linux/goldennote.desktop "$desktop"
sed -i "s/^Icon=goldennote$/Icon=$id/" "$desktop"
install -Dm644 assets/branding/icon.png "$prefix/share/icons/hicolor/512x512/apps/$id.png"
cp -r licences THIRD_PARTY_NOTICES.md "$doc/"
cp LICENSE "$doc/copyright"
find "$prefix/share" -type f -exec chmod 644 {} +
find "$prefix" -type d -exec chmod 755 {} +
