#!/usr/bin/env bash
# GoldenNote - Draw and encode the launcher artwork on Linux.
# Copyright (C) 2026 GoldenNote contributors
# SPDX-License-Identifier: GPL-3.0-or-later
set -euo pipefail
cd "$(dirname -- "${BASH_SOURCE[0]}")/.."
out=build/artwork
mkdir -p "$out"
"${HOST_CC:-clang}" -O3 -c third_party/bc7enc/bc7enc.c -o "$out/bc7enc.o"
"${HOST_CXX:-clang++}" -std=c++20 -O3 -pthread -Ithird_party tools/artwork/artwork.cpp \
    "$out/bc7enc.o" -o "$out/draw"
"$out/draw"
bash tools/validate-assets.sh
