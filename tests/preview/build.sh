#!/usr/bin/env bash
# GoldenNote - Build the preview stress run (docs: tests/preview/stress.cpp).
# Copyright (C) 2026 GoldenNote contributors
# SPDX-License-Identifier: GPL-3.0-or-later
#
# build.sh [none|address|thread] [commit]   The commit's src/ is built instead of
# the working tree's, to compare with an older version. Prints the binary's path.
# TOUR=1 builds the console's own tour (src/platform/ps5/preview_stress.hpp) in
# place of the one in stress.cpp; it reads its switches from build/preview/switches.
# STACK_METER=1 logs how much of its stack each thread used.
set -euo pipefail
cd "$(dirname "$0")/../.."
source tools/ninja-build.sh
sanitizer=${1:-none}
base=${2:-}
build=build/preview/$sanitizer${base:+-$base}
src=src
# MEMORY_TEST swaps in canned player answers and a failing Videodec2 double.
if [[ ${MEMORY_TEST:-0} == 1 ]]; then build+=-memory; fi
defines=()
extra=()
[[ ${STACK_METER:-0} == 0 ]] || { build+=-stack; defines+=(-DSTACK_METER=1); }
if [[ ${TOUR:-0} == 1 ]]; then
    build+=-tour
    defines+=(-DPREVIEW_STRESS=1 '-DPREVIEW_STRESS_FILE="build/preview/switches"'
        -DPREVIEW_STRESS_PAUSE=1)
    extra=(src/platform/ps5/preview_stress.cpp src/app/{song_library,song_browser_model}.cpp
        src/ui/{widgets,glyphs}.cpp src/ui/components/toast.cpp
        src/gfx/{draw_list,font,triangulate}.cpp src/karaoke/*.cpp
        src/update/self_update_sha256.c)
fi
if [[ -n $base ]]; then
    src=$build/tree/src
    rm -rf "$build/tree"
    mkdir -p "$build/tree"
    git archive "$base" src | tar -x -C "$build/tree"
    grep -q prepare_video "$src/yt/service.hpp" || defines+=(-DNO_PREPARE)
fi
modules=(libavformat libavcodec libavfilter libavutil libswresample libswscale dav1d libcurl openssl)
read -ra includes <<<"$(pkg-config --cflags "${modules[@]}")"
read -ra libs <<<"$(pkg-config --libs "${modules[@]}")"
cxx=$(command -v "${HOST_CXX:-clang++}")
cc=$(command -v "${HOST_CC:-clang}")
flags=(-O1 -g -pthread -fno-omit-frame-pointer -ffunction-sections -fdata-sections)
[[ $sanitizer == none ]] || flags+=("-fsanitize=$sanitizer")
# The calls whose ownership stress.cpp checks.
wraps=(av_read_frame avformat_seek_file avformat_close_input avcodec_send_packet
    avcodec_receive_frame avcodec_flush_buffers)
if [[ ${MEMORY_TEST:-0} == 1 ]]; then wraps=(avcodec_send_packet avcodec_receive_frame); fi
link=(-Wl,--gc-sections)
for name in "${wraps[@]}"; do link+=("-Wl,--wrap=$name"); done

ninja_begin "$build/build.ninja" >&2
sources=(tests/preview/stress.cpp pc/videodec.cpp host/platform_host.cpp
    "$src"/yt/{auth,codec,decipher,http,image,innertube,log,service,types}.cpp
    "$src"/ui/theme.cpp "$src"/ui/components/component.cpp "$src"/core/save_file.cpp
    "$src"/app/{thumbs,song_preview,song_video}.cpp
    "$src"/platform/ps5/player_ffmpeg.cpp "$src"/third_party/yyjson/yyjson.c "${extra[@]}")
# app/context.hpp names its find_address() since T-039; older commits lack the file.
[[ ! -f $src/net/address.cpp ]] || sources+=("$src/net/address.cpp")
if [[ -f $src/platform/ps5/curl_avio.cpp ]]; then
    sources+=("$src/platform/ps5/curl_avio.cpp")
    defines+=(-DHAS_CURL_AVIO=1)
fi
objects=()
if [[ ${MEMORY_TEST:-0} == 1 ]]; then
    sources=(tests/preview/memory.cpp tests/unit/http_stub.cpp host/platform_host.cpp
        "$src"/yt/{auth,codec,decipher,http,innertube,log,service,types}.cpp "$src"/core/save_file.cpp
        "$src"/platform/ps5/player_ffmpeg.cpp "$src"/third_party/yyjson/yyjson.c)
    [[ ! -f $src/platform/ps5/curl_avio.cpp ]] || sources+=("$src/platform/ps5/curl_avio.cpp")
fi
for file in "${sources[@]}"; do
    object="$build/obj/${file//\//_}.o"
    if [[ $file == *.c ]]; then
        kind=CC compiler=$cc options=(-std=c11 -w)
    else
        kind=CXX compiler=$cxx options=(-std=c++20 -Wall -Wextra "${defines[@]}")
    fi
    [[ $file != */player_ffmpeg.cpp ]] || options+=(-include pc/filters.hpp)
    ninja_inputs=("$file" "$compiler")
    ninja_edge "$kind" "$object" "${compiler_cache[@]}" "$compiler" "${flags[@]}" "${options[@]}" \
        "-I$src" -Ihost "${includes[@]}" -MD -MF "$object.d" -c "$file" -o "$object"
    objects+=("$object")
done
ninja_inputs=("${objects[@]}")
ninja_edge LINK "$build/stress" "$cxx" "${flags[@]}" "${objects[@]}" "${link[@]}" "${libs[@]}" \
    -o "$build/stress"
ninja_run >&2
echo "$build/stress"
