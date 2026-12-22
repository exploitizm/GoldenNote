#!/usr/bin/env bash
# GoldenNote - Build the host pitch-wav tool (YIN detector over a WAV file, CPU benchmark).
# Copyright (C) 2026 GoldenNote contributors
# SPDX-License-Identifier: GPL-3.0-or-later
#
# Output: build/tools/pitch-wav. Optimised (-O2), no sanitizers, so `pitch-wav --bench`
# gives the CPU numbers quoted in src/karaoke/pitch.cpp.

set -euo pipefail
root=$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")/.." && pwd)
if [[ -n ${CXX:-} ]]; then
    cxx=$(command -v "$CXX")
else
    cxx=$(command -v clang++-18 || command -v clang++)
fi
out="$root/build/tools"
mkdir -p "$out"
"$cxx" -std=c++20 -O2 -Wall -Wextra -Wpedantic -Werror -I"$root/src" \
    "$root/tools/pitch-wav/main.cpp" "$root/src/karaoke/pitch.cpp" "$root/src/audio/wav.cpp" \
    -o "$out/pitch-wav"
echo "built $out/pitch-wav"
