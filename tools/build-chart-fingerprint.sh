#!/usr/bin/env bash
# GoldenNote - Build the host chart-fingerprint tool (path and fingerprint of every chart).
# Copyright (C) 2026 GoldenNote contributors
# SPDX-License-Identifier: GPL-3.0-or-later
#
# Output: build/tools/chart-fingerprint, or the path given as the first argument.

set -euo pipefail
root=$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")/.." && pwd)
if [[ -n ${CXX:-} ]]; then
    cxx=$(command -v "$CXX")
else
    cxx=$(command -v clang++-18 || command -v clang++)
fi
out=${1:-"$root/build/tools/chart-fingerprint"}
mkdir -p "$(dirname -- "$out")"
# The SHA-256 is C that also compiles as C++; its header gives it C linkage either way.
"$cxx" -std=c++20 -O2 -Wall -Wextra -Wpedantic -Werror -I"$root/src" \
    "$root/tools/chart-fingerprint/main.cpp" "$root/src/karaoke/fingerprint.cpp" \
    "$root/src/karaoke/library.cpp" "$root/src/karaoke/chart.cpp" \
    "$root/src/karaoke/timing.cpp" "$root/src/karaoke/text_fold.cpp" \
    "$root/src/karaoke/file_system.cpp" \
    -x c++ -Wno-deprecated "$root/src/update/self_update_sha256.c" \
    -o "$out"
echo "built $out"
