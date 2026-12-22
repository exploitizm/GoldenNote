#!/usr/bin/env bash
# GoldenNote - Write the current build timestamp header for src/yt/build_stamp.cpp.
# Copyright (C) 2026 GoldenNote contributors
# SPDX-License-Identifier: GPL-3.0-or-later
#
# Usage: bash tools/build-stamp-header.sh <output-header>
# Rewritten on every build so build_stamp() is always true for that build while
# only the tiny build_stamp.cpp translation unit recompiles.
set -euo pipefail

out=${1:?usage: build-stamp-header.sh <output-header>}
mkdir -p "$(dirname "$out")"
stamp=$(date '+%b %e %Y %H:%M:%S')
printf '#define GOLDENNOTE_BUILD_STAMP "%s"\n' "$stamp" > "$out"
