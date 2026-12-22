#!/usr/bin/env bash
# ps5-native-app-boilerplate - Host test dependency bootstrapper.
# Copyright (C) 2026 BlackBearReloaded
# SPDX-License-Identifier: GPL-3.0-or-later
#
# Fetches a verified GoogleTest source release into the ignored dependency cache.

set -euo pipefail

root=$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")/.." && pwd)
version="1.17.0"
directory="$root/.deps/test/googletest"
source="$directory/googletest-$version"
archive="$directory/googletest-$version.tar.gz"
stamp="$directory/.source-sha256"
url="https://github.com/google/googletest/archive/refs/tags/v$version.tar.gz"
hash="65fab701d9829d38cb77c14acdc431d2108bfdbf8979e40eb8ae567edf10b27c"

for command in wget sha256sum tar flock; do
    command -v "$command" >/dev/null || {
        echo "missing required command: $command" >&2
        exit 2
    }
done

# Worktrees can share .deps: only one process at a time fills it, and one that had to
# wait finds the finished result when it looks again below.
lock_cache() {
    # Not every mkdir -p copes with another process making the same folders just then.
    for _ in 1 2 3; do mkdir -p "$directory" 2>/dev/null && break; done
    exec {cache_lock}>"$directory/.lock"
    flock --nonblock "$cache_lock" && return
    echo "==> [test-deps] Waiting for another process to finish setting up GoogleTest" >&2
    flock "$cache_lock"
}

source_ready() {
    [[ -f $source/googletest/include/gtest/gtest.h && -f $stamp && $(<"$stamp") == "$hash" ]]
}
# The extracted source is what builds use: with it in place the archive isn't needed.
if source_ready; then
    printf '%s\n' "$source"
    exit 0
fi
lock_cache
if [[ -f $archive ]] &&
    ! printf '%s  %s\n' "$hash" "$archive" | sha256sum --check --strict >/dev/null 2>&1; then
    rm -f -- "$archive"
fi
if [[ ! -f $archive ]]; then
    temporary="$archive.download"
    rm -f -- "$temporary"
    wget -q "$url" -O "$temporary"
    printf '%s  %s\n' "$hash" "$temporary" | sha256sum --check --strict >/dev/null
    mv "$temporary" "$archive"
fi

if ! source_ready; then
    echo "==> [test-deps] Extracting GoogleTest $version" >&2
    rm -f -- "$stamp"
    rm -rf -- "$source"
    tar -xzf "$archive" -C "$directory"
    printf '%s\n' "$hash" >"$stamp"
fi

[[ -f $source/googletest/src/gtest-all.cc &&
    -f $source/googletest/src/gtest_main.cc ]] || {
    echo "the pinned GoogleTest source tree is incomplete" >&2
    exit 2
}
printf '%s\n' "$source"
