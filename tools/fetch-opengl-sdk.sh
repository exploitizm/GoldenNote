#!/usr/bin/env bash
# ps5-homebrew-ui - Pinned ps5-opengl SDK download.
# Copyright (C) 2026 BlackBearReloaded
# SPDX-License-Identifier: GPL-3.0-or-later
#
# Downloads and verifies the pinned ps5-opengl release into .deps/ps5-opengl
# and prints the SDK prefix (the directory holding manifest.sha256).

set -euo pipefail

root=$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")/.." && pwd)
version=1.0.0
archive_sha256=f93643c04c843d56143b00951df1f8042ea7706ae9f19e4e9abf158e1ead77c5
manifest_sha256=f4b91f672be037fbac3f82494f1225deaf4c227a03f37ac3ffa56abb213b943f
# The project's own address, gone since late 2026, and a copy of the same file. The checksum
# decides, not the address.
urls=(
    "https://github.com/blackbearreloaded/ps5-opengl/releases/download/v$version/ps5-opengl-sdk-$version.tar.gz"
    "https://github.com/JVK3R/ps5-opengl/releases/download/v$version/ps5-opengl-sdk-$version.tar.gz"
)

cache="$root/.deps/ps5-opengl"
archive="$cache/ps5-opengl-sdk-$version.tar.gz"
extracted="$cache/ps5-opengl-sdk-$version"
prefix="$extracted/sdk"

# Worktrees can share .deps: only one process at a time fills it, and one that had to
# wait finds the finished result when it looks again below.
lock_cache() {
    # Not every mkdir -p copes with another process making the same folders just then.
    for _ in 1 2 3; do mkdir -p "$cache" 2>/dev/null && break; done
    exec {cache_lock}>"$cache/.lock"
    flock --nonblock "$cache_lock" && return
    echo "==> [opengl] Waiting for another process to finish setting up the ps5-opengl SDK" >&2
    flock "$cache_lock"
}

[[ -f $prefix/manifest.sha256 ]] || lock_cache
if [[ ! -f $prefix/manifest.sha256 ]]; then
    if [[ ! -f $archive ]] || ! sha256sum --check --status <<<"$archive_sha256  $archive"; then
        printf '==> [opengl] Downloading ps5-opengl SDK %s\n' "$version" >&2
        rm -f -- "$archive"
        for url in "${urls[@]}"; do
            if curl -fL --retry 3 -o "$archive.part" "$url" &&
                sha256sum --check --status <<<"$archive_sha256  $archive.part"; then
                mv -- "$archive.part" "$archive"
                break
            fi
            rm -f -- "$archive.part"
        done
    fi
    [[ -f $archive ]] || {
        echo "could not fetch ps5-opengl SDK $version with the pinned SHA-256" >&2
        exit 2
    }
    unpacked="$cache/.extract"
    rm -rf -- "$unpacked" "$extracted"
    mkdir "$unpacked"
    # Only the compiled SDK and the license texts are needed to build.
    tar -xzf "$archive" -C "$unpacked" "ps5-opengl-sdk-$version/sdk" \
        "ps5-opengl-sdk-$version/LICENSE" "ps5-opengl-sdk-$version/LICENSES" \
        "ps5-opengl-sdk-$version/THIRD_PARTY_NOTICES.md"
    # In place only once complete: other builds look for the manifest without the lock.
    mv -T -- "$unpacked/ps5-opengl-sdk-$version" "$extracted"
    rm -rf -- "$unpacked"
    rm -f -- "$archive"
fi

(cd "$prefix" && sha256sum --check --strict --quiet manifest.sha256) || {
    echo "ps5-opengl SDK manifest verification failed: $prefix" >&2
    exit 2
}
actual=$(sha256sum "$prefix/manifest.sha256" | cut -d' ' -f1)
[[ $actual == "$manifest_sha256" ]] || {
    echo "unexpected ps5-opengl SDK manifest: $actual" >&2
    exit 2
}
printf '%s\n' "$prefix"
