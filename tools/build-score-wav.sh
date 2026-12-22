#!/usr/bin/env bash
# GoldenNote - Build the host score-wav tool (score a WAV against a chart, scorer benchmark).
# Copyright (C) 2026 GoldenNote contributors
# SPDX-License-Identifier: GPL-3.0-or-later
#
# Output: build/tools/score-wav. Optimised (-O2), no sanitizers, so `score-wav --bench`
# gives the scorer's real CPU cost.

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
    "$root/tools/score-wav/main.cpp" "$root/src/karaoke/scoring.cpp" \
    "$root/src/karaoke/pitch.cpp" "$root/src/karaoke/chart.cpp" \
    "$root/src/karaoke/timing.cpp" "$root/src/audio/wav.cpp" \
    -o "$out/score-wav"
echo "built $out/score-wav"
