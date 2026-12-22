#!/usr/bin/env bash
# GoldenNote - The Windows program, built from WSL with the MSYS2 that Windows has (docs/PC.md).
# Copyright (C) 2026 GoldenNote contributors
# SPDX-License-Identifier: GPL-3.0-or-later
#
#   tools/build-windows.sh          dist/windows/GoldenNote, ready to be copied
#   tools/build-windows.sh tests    the unit tests as a Windows program, and runs them
#   tools/build-windows.sh smoke    the game that plays by itself (tests/pc_smoke.hpp)
#
# Windows' compiler is slow on \\wsl.localhost, so it works on a copy in Windows' own folder for
# temporary files. The folder's name is printed; it can be deleted at any time.
#   MSYS2=/mnt/c/msys64       where MSYS2 is
#   WINDOWS_BUILD_DIR=...     another build folder (a /mnt/... path without spaces)
set -euo pipefail
cd "$(dirname "$0")/.."
root=$PWD
target=${1:-package}
case $target in package | tests | smoke) ;; *) echo "unknown target: $target" >&2; exit 2 ;; esac
msys=${MSYS2:-/mnt/c/msys64}
packages=(gcc ninja pkgconf sdl3 ffmpeg dav1d curl openssl)
if [[ ! -x $msys/usr/bin/bash.exe ]]; then
    echo "MSYS2 is missing in $msys (https://www.msys2.org). Then, in its own window:" >&2
    echo "  pacman -S ${packages[*]/#/mingw-w64-x86_64-}" >&2
    exit 2
fi
command -v rsync >/dev/null || { echo 'Install rsync first' >&2; exit 2; }
work=${WINDOWS_BUILD_DIR:-}
if [[ -z $work ]]; then
    temp=$(cd /mnt/c && /mnt/c/Windows/System32/cmd.exe /c 'echo %TEMP%' 2>/dev/null | tr -d '\r')
    work=$(wslpath -u "$temp")/GoldenNote-build-$(cksum <<<"$root" | cut -d' ' -f1)
fi
mkdir -p "$work"
printf '==> [windows] %s in %s\n' "$target" "$work"

# Runs a command of MSYS2's mingw64 in the build folder.
in_msys() {
    (cd "$work" && MSYSTEM=MINGW64 CHERE_INVOKING=1 WSLENV=MSYSTEM:CHERE_INVOKING \
        "$msys/usr/bin/bash.exe" -lc 'export PATH=/mingw64/bin:$PATH; "$@"' _ "$@") | tr -d '\r'
}

folders=(src pc host tests assets sce_sys)
[[ $target == tests ]] && folders+=(ps4)
rsync -a --delete --delete-excluded --exclude=__pycache__ "${folders[@]}" "$work/copy/"

modules=(sdl3 libavformat libavcodec libavfilter libavutil libswresample libswscale dav1d libcurl openssl)
if ! in_msys pkg-config --print-errors --exists "${modules[@]}"; then
    echo "Install them in MSYS2's own window: pacman -S ${packages[*]/#/mingw-w64-x86_64-}" >&2
    exit 2
fi
cflags=$(in_msys pkg-config --cflags "${modules[@]}")
libs=$(in_msys pkg-config --libs "${modules[@]}")

content_version=$(python3 -c 'import json; print(json.load(open("sce_sys/param.json"))["contentVersion"])')
version=$(python3 -c 'import json
print(",".join(str(int(n)) for n in json.load(open("sce_sys/param.json"))["contentVersion"].split(".")) + ",0")')
bash tools/online-server-header.sh "$work/copy/online_server.hpp"
bash tools/build-stamp-header.sh "$work/copy/build_stamp.hpp"
common='-O2 -g -pthread -Ipc/windows/include -Isrc -Ihost -Ipc -DWINVER=0x0A00 -D_WIN32_WINNT=0x0A00 -D__USE_MINGW_ANSI_STDIO=1 -DNTDDI_VERSION=0x0A00000C'
includes=$common' '$cflags
# GCC takes format(printf) for the old Windows printf here, though the calls reach one that knows
# %zu and %lld; `make pc` checks the same formats. And it invents array bounds in std::sort.
warnings='-Wall -Wextra -Wno-format -Wno-array-bounds'
defines=''
sources=(pc/windows/*.cpp)
find_sources() { find "$@" -type f \( -name '*.cpp' -o -name '*.c' \) -print0 | sort -z; }
case $target in
package | smoke)
    name=GoldenNote
    link='-mwindows'
    sources+=(pc/*.cpp src/platform/ps5/player_ffmpeg.cpp src/platform/ps5/curl_avio.cpp
        host/{platform_host,http_host,ws_host,update_http_stub,self_update_platform_stub}.cpp)
    while IFS= read -r -d '' file; do
        case $file in src/platform/* | src/runtime/* | */main.cpp) ;; *) sources+=("$file") ;; esac
    done < <(find_sources src)
    if [[ $target == smoke ]]; then
        name=smoke link='-mconsole' defines='-DPC_TEST -include tests/windows/posix.hpp'
    fi
    ;;
tests)
    name=unit_tests
    link='-mconsole'
    gtest=$(bash tools/setup-test-dependencies.sh)
    rsync -a --delete "$gtest/googletest/" "$work/copy/googletest/"
    includes+=" -isystem googletest/include -Igoogletest -Itests/windows/include -Itests -DHUI_SOURCE_DIR=\\\"$(wslpath -m "$work/copy")\\\""
    defines='-Wno-dangling-else -include tests/windows/posix.hpp' # EXPECT_... after an if
    sources=(pc/windows/{files,network,crash}.cpp googletest/src/gtest-all.cc googletest/src/gtest_main.cc)
    # crash_record_test.cpp is about signals; tests/windows has the same test for Windows.
    while IFS= read -r -d '' file; do
        case $file in */crash_record_test.cpp) ;; *_test.cpp) sources+=("$file") ;; esac
    done < <(find_sources tests/unit tests/windows)
    while IFS= read -r line; do
        line=${line%%#*} line=${line//[[:space:]]/}
        [[ -z $line ]] || mapfile -O "${#sources[@]}" -t sources < <(compgen -G "$line" | sort)
    done <tests/unit/sources.txt
    ;;
esac

ninja=$work/copy/$name.ninja
out=../$name
{
    printf 'builddir = %s\n' "$out"
    printf 'rule cxx\n command = g++ -std=c++20 %s $flags -MMD -MF $out.d -c $in -o $out\n' "$includes"
    printf ' depfile = $out.d\n deps = gcc\n description = CXX $in\n'
    printf 'rule cc\n command = gcc -std=c11 -w %s -MMD -MF $out.d -c $in -o $out\n' "$includes"
    printf ' depfile = $out.d\n deps = gcc\n description = CC $in\n'
    printf 'rule rc\n command = windres $flags -DGAME_VERSION=%s -Ipc/windows $in $out\n' "$version"
    printf ' description = RC $in\n'
    printf 'rule link\n command = g++ -pthread %s @$out.rsp -o $out\n' "$link"
    printf ' rspfile = $out.rsp\n rspfile_content = $in %s -lws2_32 -liphlpapi -lbcrypt -lwinmm -lole32 -luuid -lshell32 -lpsapi\n' "$libs"
    printf ' description = LINK $out\n'
    objects=()
    for file in "${sources[@]}"; do
        object=$out/obj/$file.o
        objects+=("$object")
        case $file in
        *.c) printf 'build %s: cc %s\n' "$object" "$file"; continue ;;
        *.cc) printf 'build %s: cxx %s\n flags = -w\n' "$object" "$file"; continue ;;
        src/platform/ps5/player_ffmpeg.cpp) extra='-include pc/filters.hpp -Wno-parentheses' ;;
        src/online/protocol.cpp) extra='-include online_server.hpp' ;;
        src/yt/build_stamp.cpp) extra='-include build_stamp.hpp' ;;
        pc/main.cpp) extra="$defines -DGOLDENNOTE_CONTENT_VERSION=\\\"$content_version\\\"" ;;
        tests/*) extra=$defines ;;
        *) extra='' ;;
        esac
        if [[ $file == src/online/protocol.cpp ]]; then
            printf 'build %s: cxx %s | online_server.hpp\n flags = %s %s\n' "$object" "$file" "$warnings" "$extra"
        elif [[ $file == src/yt/build_stamp.cpp ]]; then
            printf 'build %s: cxx %s | build_stamp.hpp\n flags = %s %s\n' "$object" "$file" "$warnings" "$extra"
        else
            printf 'build %s: cxx %s\n flags = %s %s\n' "$object" "$file" "$warnings" "$extra"
        fi
    done
    resource_flags=''
    [[ $target == tests ]] && resource_flags='-DONLY_MANIFEST'
    printf 'build %s/resource.o: rc pc/windows/GoldenNote.rc | pc/windows/GoldenNote.manifest pc/windows/GoldenNote.ico\n flags = %s\n' "$out" "$resource_flags"
    printf 'build %s/%s.exe: link %s %s/resource.o\n' "$out" "$name" "${objects[*]}" "$out"
    printf 'default %s/%s.exe\n' "$out" "$name"
} >"$ninja.next"
if cmp -s "$ninja.next" "$ninja"; then rm "$ninja.next"; else mv "$ninja.next" "$ninja"; fi
in_msys ninja -C copy -f "$name.ninja" -j "${BUILD_JOBS:-$(nproc)}"

case $target in
package)
    python3 tools/package-windows.py --msys "$msys" --build "$work/$name" --output dist/windows
    ;;
smoke)
    rsync -a --delete assets "$work/$name/"
    ;;
tests)
    printf '==> [windows] Running the unit tests as a Windows program\n'
    in_msys env -C "$name" "./$name.exe" --gtest_brief=1 ${GTEST_ARGS:-} # PATH has the libraries
    ;;
esac
