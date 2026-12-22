#!/usr/bin/env bash
# GoldenNote - Dedicated test-only build for GOLDENNOTE_UPDATE_FEED unit tests.
# Copyright (C) 2026 GoldenNote contributors
# SPDX-License-Identifier: GPL-3.0-or-later
set -euo pipefail

ROOT="$(cd "$(dirname "$0")/.." && pwd)"
cd "$ROOT"

OUT="build/tests/update_feed"
GTEST=".deps/test/googletest/googletest-1.17.0/googletest"
FEED_URL='https://test.invalid/releases/latest'

mkdir -p "$OUT"
clang -O1 -g -fsanitize=address,undefined -Isrc \
    -DGOLDENNOTE_UPDATE_FEED="\"$FEED_URL\"" \
    -c src/update/update_check.c -o "$OUT/update_check.o"
clang -O1 -g -fsanitize=address,undefined -Isrc \
    -DGOLDENNOTE_UPDATE_FEED="\"$FEED_URL\"" \
    -c src/update/self_update.c -o "$OUT/self_update.o"
clang -O1 -g -fsanitize=address,undefined -Isrc \
    -c src/update/self_update_sha256.c -o "$OUT/sha256.o"
clang++ -std=c++20 -O1 -g -pthread -fsanitize=address,undefined \
    -Isrc -I"$GTEST/include" -I"$GTEST" \
    -DGOLDENNOTE_UPDATE_FEED="\"$FEED_URL\"" \
    tests/unit/update_test.cpp \
    src/yt/update.cpp src/yt/log.cpp src/core/version.cpp src/core/save_file.cpp \
    host/self_update_platform_stub.cpp \
    "$OUT/update_check.o" "$OUT/self_update.o" "$OUT/sha256.o" \
    "$GTEST/src/gtest-all.cc" "$GTEST/src/gtest_main.cc" \
    -o "$OUT/update_feed_test"

ASAN_OPTIONS=detect_leaks=1 UBSAN_OPTIONS=halt_on_error=1:print_stacktrace=1 \
    "$OUT/update_feed_test"
