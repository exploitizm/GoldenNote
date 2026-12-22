#!/usr/bin/env bash
# GoldenNote - Compile and run ps4/gles2_renderer.cpp against PC Mesa OpenGL ES 2.0.
# Copyright (C) 2026 GoldenNote contributors
# SPDX-License-Identifier: GPL-3.0-or-later

set -euo pipefail
root=$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")/.." && pwd)
source "$root/tools/ninja-build.sh"
cxx=$(command -v "${HOST_CXX:-clang++}")
cc=$(command -v "${HOST_CC:-clang}")
build="$root/build/ps4-gles2-snapshots"
ninja_begin "$build/build.ninja"

sources=(
    "$root/ps4/gles2_snapshots_main.cpp"
    "$root/ps4/gles2_renderer.cpp"
    "$root/ps4/graphics_plan.cpp"
    "$root/host/fake_songs.cpp"
    "$root/host/platform_host.cpp"
    "$root/host/player_stub.cpp"
    "$root/host/http_host.cpp"
    "$root/host/ws_host.cpp"
    "$root/host/update_http_stub.cpp"
    "$root/host/self_update_platform_stub.cpp"
)
while IFS= read -r -d '' source; do
    case "$source" in
        */src/gfx/renderer.cpp|*/src/gfx/gl_batch.cpp|*/src/gfx/gl_program.cpp|*/src/gfx/backdrop.cpp|*/src/gfx/canvas.cpp)
            continue
            ;;
    esac
    sources+=("$source")
done < <(find "$root/src" -type f \( -name '*.cpp' -o -name '*.c' \) \
    ! -path "$root/src/platform/*" ! -path "$root/src/runtime/*" ! -name main.cpp -print0 | sort -z)

objects=()
for source in "${sources[@]}"; do
    relative=${source#"$root/"}
    object="$build/obj/${relative//\//_}.o"
    if [[ $source == *.c ]]; then
        ninja_inputs=("$source" "$cc")
        ninja_edge CC "$object" "${compiler_cache[@]}" "$cc" -std=c11 -O2 -w -I"$root/src" \
            -MD -MF "$object.d" -c "$source" -o "$object"
    else
        ninja_inputs=("$source" "$cxx")
        ninja_edge CXX "$object" "${compiler_cache[@]}" "$cxx" -std=c++20 -O2 -Wall -Wextra \
            -Wno-unused-parameter -I"$root/src" -I"$root/ps4" -I"$root/host" \
            -MD -MF "$object.d" -c "$source" -o "$object"
    fi
    objects+=("$object")
done
ninja_inputs=("${objects[@]}")
ninja_edge LINK "$build/ps4_gles2_snapshots" "$cxx" "${objects[@]}" -lcurl -lssl -lcrypto \
    -lEGL -lGLESv2 -lm -o "$build/ps4_gles2_snapshots"
ninja_run

output=${1:-"$root/build/snapshots-ps4-gles2"}
mkdir -p "$output"
EGL_PLATFORM=surfaceless LIBGL_ALWAYS_SOFTWARE=1 GALLIUM_DRIVER=llvmpipe \
    "$build/ps4_gles2_snapshots" "$root/assets" "$output"
