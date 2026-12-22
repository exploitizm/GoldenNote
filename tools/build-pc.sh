#!/usr/bin/env bash
# GoldenNote - Linux and WSL developer build.
# Copyright (C) 2026 GoldenNote contributors
# SPDX-License-Identifier: GPL-3.0-or-later
set -euo pipefail
cd "$(dirname "$0")/.."
source tools/ninja-build.sh
modules=(sdl3 libavformat libavcodec libavfilter libavutil libswresample libswscale dav1d libcurl openssl gl)
if ! pkg-config --print-errors --exists "${modules[@]}"; then
    echo 'Install the PC dependencies with:' >&2
    echo 'sudo apt install libsdl3-dev libavformat-dev libavcodec-dev libavfilter-dev libavutil-dev libswresample-dev libswscale-dev libdav1d-dev libcurl4-openssl-dev libssl-dev libgl-dev pkg-config' >&2
    exit 2
fi
read -ra includes <<<"$(pkg-config --cflags "${modules[@]}")"
read -ra libs <<<"$(pkg-config --libs "${modules[@]}")"
cc=$(command -v "${HOST_CC:-clang}")
cxx=$(command -v "${HOST_CXX:-clang++}")
build=build/pc
flags=(-O2 -pthread)
if [[ ${PC_ASAN:-0} == 1 ]]; then
    build=build/pc-asan
    flags=(-O1 -g -pthread -fsanitize=address -fno-omit-frame-pointer)
fi
target="$build/GoldenNote"
if [[ ${PC_TEST:-0} == 1 ]]; then
    target="$build/smoke"
fi
ninja_begin "$target.ninja"
sources=(pc/*.cpp src/platform/ps5/player_ffmpeg.cpp src/platform/ps5/curl_avio.cpp host/{platform_host,http_host,ws_host,update_http_stub,self_update_platform_stub}.cpp)
while IFS= read -r -d '' file; do
    sources+=("$file")
done < <(find src -type f \( -name '*.cpp' -o -name '*.c' \) ! -path 'src/platform/*' \
    ! -path 'src/runtime/*' ! -name main.cpp -print0 | sort -z)
online_server_header="$build/online_server.hpp"
bash tools/online-server-header.sh "$online_server_header"
build_stamp_header="$build/build_stamp.hpp"
bash tools/build-stamp-header.sh "$build_stamp_header"
content_version=$(python3 -c 'import json; print(json.load(open("sce_sys/param.json"))["contentVersion"])')

objects=()
for file in "${sources[@]}"; do
    object="$build/obj/$file.o"
    if [[ $file == *.c ]]; then
        kind=CC compiler=$cc
        options=(-std=c11 -w)
    else
        kind=CXX compiler=$cxx
        options=(-std=c++20 -Wall -Wextra -DGL_GLEXT_PROTOTYPES=1)
    fi
    if [[ $file == src/platform/ps5/player_ffmpeg.cpp ]]; then
        options+=(-include pc/filters.hpp)
    fi
    ninja_inputs=("$file" "$compiler")
    cache=("${compiler_cache[@]}")
    if [[ $file == src/online/protocol.cpp ]]; then
        options+=(-include "$online_server_header")
        ninja_inputs+=("$online_server_header")
    fi
    if [[ $file == src/yt/build_stamp.cpp ]]; then
        options+=(-include "$build_stamp_header")
        ninja_inputs+=("$build_stamp_header")
        cache=()
    fi
    if [[ $file == pc/main.cpp ]]; then
        options+=("-DGOLDENNOTE_CONTENT_VERSION=\"$content_version\"")
        if [[ ${PC_TEST:-0} == 1 ]]; then
            object="$build/obj/pc/smoke.o"
            options+=(-DPC_TEST)
        fi
    fi
    ninja_edge "$kind" "$object" "${cache[@]}" "$compiler" "${flags[@]}" "${options[@]}" \
        -Isrc -Ihost "${includes[@]}" -MD -MF "$object.d" -c "$file" -o "$object"
    objects+=("$object")
done
ninja_inputs=("${objects[@]}")
ninja_edge LINK "$target" "$cxx" "${flags[@]}" "${objects[@]}" "${libs[@]}" -o "$target"
ninja_run
