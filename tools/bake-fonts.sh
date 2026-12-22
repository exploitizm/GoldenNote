#!/usr/bin/env bash
# ps5-homebrew-ui - Rebuild the baked SDF fonts in assets/fonts.
# Copyright (C) 2026 BlackBearReloaded
# SPDX-License-Identifier: GPL-3.0-or-later
#
# Each line of the table is: source TTF, output name, pixel size, SDF range,
# atlas width, glyph set, and optionally a reference TTF whose letter size a
# fallback face is scaled to. This app shows song titles it did not write, so
# every face is baked with the `european` set: printable ASCII plus accented
# Latin, Greek and Cyrillic (song titles are not ASCII).
# Google Sans Flex has no Greek or Cyrillic, so each weight gets a Noto Sans
# fallback face with only those letters (`greek-cyrillic`), scaled to the
# matching Google Sans weight; the app adds it with gfx::Font::add_fallback.
# To add a typeface, drop its TTF and licence into third_party/fonts, add a
# line here, run `make fonts`, and load the new .huifont where the others are
# loaded (src/main.cpp and host/snapshot_main.cpp).

set -euo pipefail
root=$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")/.." && pwd)
cxx=$(command -v "${HOST_CXX:-clang++}")
mkdir -p "$root/build/host" "$root/assets/fonts"
"$cxx" -std=c++20 -O2 -w "$root/tools/font-baker/bake_font.cpp" -o "$root/build/host/bake_font"
while read -r source output size range atlas glyphs reference; do
    [[ -n $source ]] || continue
    "$root/build/host/bake_font" "$root/third_party/fonts/$source" \
        "$root/assets/fonts/$output.huifont" "$size" "$range" "$atlas" "$glyphs" \
        ${reference:+"$root/third_party/fonts/$reference"}
done <<'FONTS'
GoogleSansFlex-Regular.ttf google-sans-regular 56 8 2048 european
GoogleSansFlex-Medium.ttf google-sans-medium 56 8 2048 european
GoogleSansFlex-Bold.ttf google-sans-bold 56 8 2048 european
DejaVuSansMono.ttf dejavu-sans-mono 52 8 2048 european
NotoSans-Regular.ttf noto-sans-regular 56 8 1024 greek-cyrillic GoogleSansFlex-Regular.ttf
NotoSans-Medium.ttf noto-sans-medium 56 8 1024 greek-cyrillic GoogleSansFlex-Medium.ttf
NotoSans-Bold.ttf noto-sans-bold 56 8 1024 greek-cyrillic GoogleSansFlex-Bold.ttf
FONTS
cp "$root"/third_party/fonts/*-LICENSE.txt "$root/assets/fonts/"
