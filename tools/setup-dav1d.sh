#!/usr/bin/env bash
# GoldenNote - Builds the pinned dav1d (AV1 decoder) for the console into .deps/dav1d.
# Copyright (C) 2026 GoldenNote contributors
# SPDX-License-Identifier: GPL-3.0-or-later
#
# src/platform/ps5/player_ffmpeg.cpp decodes AV1 in dav1d (docs/HARDWARE_DECODE.md).
# ytps5 built it by hand; this script does the same steps so a clean checkout builds:
# the source archive is checked against a pinned SHA-256, configured with the payload
# SDK's prospero-meson as a static release library, and installed to .deps/dav1d
# (include/ and lib/libdav1d.a, which the Makefile hands to tools/build.sh).

set -euo pipefail

root=$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")/.." && pwd)
version="1.5.1"
hash="fa635e2bdb25147b1384007c83e15de44c589582bb3b9a53fc1579cb9d74b695"
# Two official sources of the same archive; one that answers with something else is
# skipped, not trusted.
urls=(
    "https://code.videolan.org/videolan/dav1d/-/archive/$version/dav1d-$version.tar.gz"
    "https://github.com/videolan/dav1d/archive/refs/tags/$version.tar.gz"
)
# The shared folder's real path: the install records it, and it must not name a worktree.
deps=$(realpath -m -- "$root/.deps")
sources="$deps/dav1d-src"
archive="$sources/dav1d-$version.tar.gz"
prefix="$deps/dav1d"
stamp="$prefix/.source-version"
meson_wrapper="$deps/native/ps5-payload-sdk/bin/prospero-meson"

dav1d_ready() {
    [[ -f $prefix/lib/libdav1d.a && -f $prefix/include/dav1d/dav1d.h &&
        -f $stamp && $(<"$stamp") == "$version" ]]
}
! dav1d_ready || exit 0

for command in wget sha256sum tar meson ninja flock; do
    command -v "$command" >/dev/null || {
        echo "missing required command: $command" >&2
        exit 2
    }
done
[[ -x $meson_wrapper ]] || {
    echo "tools/setup-dav1d.sh: $meson_wrapper missing (run make deps)" >&2
    exit 2
}

# Worktrees can share .deps: only one process at a time fills it, and one that had to
# wait finds the finished result when it looks again below.
lock_cache() {
    # Not every mkdir -p copes with another process making the same folders just then.
    for _ in 1 2 3; do mkdir -p "$sources" 2>/dev/null && break; done
    exec {cache_lock}>"$sources/.lock"
    flock --nonblock "$cache_lock" && return
    echo "==> [deps] Waiting for another process to finish setting up dav1d" >&2
    flock "$cache_lock"
}
lock_cache
! dav1d_ready || exit 0

echo "==> [deps] Building pinned dav1d $version for the console" >&2
if [[ -f $archive ]] &&
    ! printf '%s  %s\n' "$hash" "$archive" | sha256sum --check --strict >/dev/null 2>&1; then
    rm -f -- "$archive"
fi
for url in "${urls[@]}"; do
    [[ ! -f $archive ]] || break
    if wget -q "$url" -O "$archive.download" &&
        printf '%s  %s\n' "$hash" "$archive.download" |
        sha256sum --check --strict >/dev/null 2>&1; then
        mv "$archive.download" "$archive"
    else
        rm -f -- "$archive.download"
    fi
done
[[ -f $archive ]] || {
    echo "could not fetch dav1d $version with the pinned SHA-256" >&2
    exit 2
}

rm -f -- "$stamp"
rm -rf -- "$sources/dav1d-$version" "$sources/build-ps5" "$prefix"
tar -xzf "$archive" -C "$sources"
(
    cd "$sources"
    # No frame threading or tools on the console; the app links the static library.
    "$meson_wrapper" setup build-ps5 "dav1d-$version" --prefix="$prefix" --libdir=lib \
        --default-library=static --buildtype=release -Denable_tools=false \
        -Denable_tests=false -Denable_examples=false -Dlogging=false >/dev/null
    ninja -C build-ps5 install >/dev/null
)
[[ -f $prefix/lib/libdav1d.a && -f $prefix/include/dav1d/dav1d.h ]] || {
    echo "the dav1d build did not install libdav1d.a and its headers" >&2
    exit 2
}
printf '%s\n' "$version" > "$stamp"
