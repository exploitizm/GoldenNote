#!/usr/bin/env bash
# GoldenNote - PlayStation 4 (OpenOrbis + Piglet GLES2) build and PKG packager.
# Copyright (C) 2026 GoldenNote contributors
# SPDX-License-Identifier: GPL-3.0-or-later

set -euo pipefail

root=$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")/.." && pwd)
cd "$root"
source tools/ninja-build.sh

ps4_dir="$root/.deps/ps4"
sysroot="$ps4_dir/openorbis"
extra="$ps4_dir/extra"
bin_dir="$sysroot/bin/linux"
export OO_PS4_TOOLCHAIN="$sysroot"

if [[ ! -d $sysroot/include || ! -f $extra/lib/libdav1d.a || ! -f $extra/lib/libssl.a ]]; then
    bash tools/setup-ps4-deps.sh
fi

cc=$(command -v clang-18 || command -v clang)
cxx=$(command -v clang++-18 || command -v clang++)
lld=$(command -v ld.lld-18 || command -v ld.lld)

diag="${PS4_DIAG:-0}"
if [[ $diag == 1 ]]; then
    build="build/ps4-diag"
    stage="dist/GoldenNote-PS4-diag"
    pkg_base="GoldenNote-PS4-diag"
    title_id="${PS4_TITLE_ID:-KROK00002}"
    app_title="${PS4_APP_NAME:-GoldenNote Diag}"
else
    build="build/ps4"
    stage="dist/GoldenNote-PS4"
    pkg_base="GoldenNote-PS4"
    title_id="${PS4_TITLE_ID:-KROK00001}"
    app_title="${PS4_APP_NAME:-GoldenNote}"
fi
# Content ID keeps the original PS4KAROKE label so the console recognises updates
# to existing installations and keeps saved data attached (D-041).
content_id="${PS4_CONTENT_ID:-IV0000-${title_id}_00-PS4KAROKE0000001}"
app_version="${PS4_VERSION:-01.00}"

# Sony's Piglet modules are NEVER bundled by default. If PS4_PIGLET_DIR is explicitly
# supplied for the user's own console, output a clearly marked personal-only PKG name.
personal_piglet=0
if [[ -n ${PS4_PIGLET_DIR:-} ]]; then
    if [[ ! -d ${PS4_PIGLET_DIR} ]]; then
        echo "PS4_PIGLET_DIR does not exist: $PS4_PIGLET_DIR" >&2
        exit 1
    fi
    personal_piglet=1
    pkg_out="dist/${pkg_base}-PERSONAL-DO-NOT-SHARE.pkg"
else
    pkg_out="dist/${pkg_base}.pkg"
fi

# Authinfo granting Piglet VSH module loading permissions on jailbroken PS4.
authinfo="000000000000000000000000001C004000FF000000000080000000000000000000000000000000000000008000400040000000000000008000000000000000080040FFFF000000F000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000"

mkdir -p "$build"

# boot_ps4.cpp before everything that has a constructor: it opens the log.
sources=(
    ps4/allocator.cpp
    ps4/boot_ps4.cpp
    ps4/clock_ps4.cpp
    ps4/syscall_wrap_ps4.cpp
    ps4/main.cpp
    ps4/display_piglet.cpp
    ps4/gles2_renderer.cpp
    ps4/graphics_plan.cpp
    ps4/modules_ps4.cpp
    ps4/pad.cpp
    ps4/http_ps4.cpp
    ps4/ws_ps4.cpp
    src/platform/ps5/audio_out.cpp
    src/platform/ps5/mic_in.cpp
    src/platform/ps5/system.cpp
    src/platform/ps5/player_ffmpeg.cpp
    src/platform/ps5/curl_avio.cpp
    pc/videodec.cpp
    host/update_http_stub.cpp
    host/self_update_platform_stub.cpp
)
if [[ $diag == 1 ]]; then
    sources+=(ps4/diag_ps4.cpp)
fi

while IFS= read -r -d '' file; do
    case "$file" in
        src/gfx/renderer.cpp|src/gfx/gl_batch.cpp|src/gfx/gl_program.cpp|src/gfx/backdrop.cpp|src/gfx/canvas.cpp)
            continue
            ;;
    esac
    sources+=("$file")
done < <(find src -type f \( -name '*.cpp' -o -name '*.c' \) \
    ! -path 'src/platform/*' ! -path 'src/runtime/*' ! -name main.cpp -print0 | sort -z)

common_flags=(
    --target=x86_64-pc-freebsd12-elf
    -D__PS4__ -D__OPENORBIS__ -D__ORBIS__ -DPS4
    -D__BSD_VISIBLE -D_BSD_SOURCE
    -O2 -fPIC -funwind-tables
    -isysroot "$sysroot"
    -isystem "$sysroot/include"
    -I"$extra/include"
    -I"$sysroot/usr/include"
    -Isrc -Ips4
)

ninja_begin "$build/ps4.ninja"
online_server_header="$build/online_server.hpp"
bash tools/online-server-header.sh "$online_server_header"
build_stamp_header="$build/build_stamp.hpp"
bash tools/build-stamp-header.sh "$build_stamp_header"
content_version=$(python3 -c 'import json; print(json.load(open("sce_sys/param.json"))["contentVersion"])')

objects=()
for file in "${sources[@]}"; do
    object="$build/obj/$file.o"
    if [[ $file == *.c ]]; then
        kind=CC
        compiler=$cc
        flags=("${common_flags[@]}" -std=c11 -w)
    else
        kind=CXX
        compiler=$cxx
        flags=(
            --target=x86_64-pc-freebsd12-elf -U__FreeBSD__
            -D__PS4__ -D__OPENORBIS__ -D__ORBIS__ -DPS4
            -D__BSD_VISIBLE -D_BSD_SOURCE
            -std=c++20 -O2 -fPIC -funwind-tables -fno-exceptions -fno-rtti
            -Wall -Wextra -Wno-unused-parameter
            -isysroot "$sysroot"
            -isystem "$sysroot/include/c++/v1"
            -isystem "$sysroot/include"
            -I"$extra/include"
            -I"$sysroot/usr/include"
            -Isrc -Ips4
        )
        if [[ $diag == 1 ]]; then
            flags+=(-DPS4_DIAG=1)
        fi
        if [[ $file == src/platform/ps5/player_ffmpeg.cpp ]]; then
            flags+=(-include ps4/filters.hpp)
        fi
    fi
    ninja_inputs=("$file" "$compiler")
    cache=("${compiler_cache[@]}")
    if [[ $file == src/online/protocol.cpp ]]; then
        flags+=(-include "$online_server_header")
        ninja_inputs+=("$online_server_header")
    fi
    if [[ $file == ps4/main.cpp || $file == ps4/diag_ps4.cpp ]]; then
        flags+=("-DGOLDENNOTE_CONTENT_VERSION=\"$content_version\"")
    fi
    if [[ $file == src/yt/build_stamp.cpp ]]; then
        flags+=(-include "$build_stamp_header")
        ninja_inputs+=("$build_stamp_header")
        cache=()
    fi
    ninja_edge "$kind" "$object" "${cache[@]}" "$compiler" "${flags[@]}" \
        -MD -MF "$object.d" -c "$file" -o "$object"
    objects+=("$object")
done

# Calls that go through our own versions: the clocks and everything a missing module could lack.
wraps=$(python3 tools/ps4-imports.py wraps ps4/imports.inc)
mapfile -t wraps <<<"$wraps"

elf="$build/GoldenNote-PS4.elf"
map="$build/GoldenNote-PS4.map"
link_args=(
    -m elf_x86_64 -pie
    --no-rosegment -z relro
    -z max-page-size=0x4000 -z common-page-size=0x4000
    --script "$root/ps4/link.x"
    --eh-frame-hdr
    --gc-sections
    --Map "$map"
    "${wraps[@]}"
    -L"$sysroot/lib"
    -L"$extra/lib"
    -L"$sysroot/usr/lib"
    "$sysroot/lib/crt1.o"
    "${objects[@]}"
    --start-group
    "$extra/lib/libavfilter.a"
    "$extra/lib/libavformat.a"
    "$extra/lib/libavcodec.a"
    "$extra/lib/libswscale.a"
    "$extra/lib/libswresample.a"
    "$extra/lib/libavutil.a"
    "$extra/lib/libdav1d.a"
    "$sysroot/usr/lib/libcurl.a"
    "$sysroot/usr/lib/libmbedtls.a"
    "$sysroot/usr/lib/libmbedx509.a"
    "$sysroot/usr/lib/libmbedcrypto.a"
    "$extra/lib/libssl.a"
    "$extra/lib/libcrypto.a"
    "$sysroot/usr/lib/libz.a"
    "$sysroot/usr/lib/libbz2.a"
    --end-group
    -lc++ -lc -lclang_rt.builtins-x86_64 -lkernel -lSceLibcInternal
    -lSceSysmodule -lSceSystemService -lSceUserService
    -lScePad -lSceAudioOut -lSceAudioIn -lSceNet
    -lScePigletv2VSH
)

ninja_inputs=("${objects[@]}")
ninja_edge LINK "$elf" "$lld" "${link_args[@]}" -o "$elf"
ninja_run
python3 tools/ps4-imports.py check ps4/imports.inc "$sysroot/lib" "$elf"

echo "==> [ps4] Creating eboot.bin (FSELF)"
rm -rf "$stage"
mkdir -p "$stage/sce_sys/about" "$stage/sce_module" "$stage/assets/certs"
"$bin_dir/create-fself" -in="$elf" -out="$build/GoldenNote-PS4.oelf" \
    --eboot "$stage/eboot.bin" --paid 0x3800000000000035 --authinfo "$authinfo"

echo "==> [ps4] Staging sce_sys, sce_module, assets, certificates, and licences into $stage"
cp "$sysroot/samples/piglet/sce_sys/about/right.sprx" "$stage/sce_sys/about/right.sprx"
cp "$sysroot/samples/piglet/sce_module/libc.prx" "$stage/sce_module/libc.prx"
cp "$sysroot/samples/piglet/sce_module/libSceFios2.prx" "$stage/sce_module/libSceFios2.prx"

if [[ -f sce_sys/icon0.png ]]; then
    cp sce_sys/icon0.png "$stage/sce_sys/icon0.png"
else
    cp "$sysroot/samples/piglet/sce_sys/icon0.png" "$stage/sce_sys/icon0.png"
fi

if [[ -d assets ]]; then
    cp -a assets/. "$stage/assets/"
fi
cp ps4/cacert.pem "$stage/assets/certs/cacert.pem"

python3 tools/licences.py stage ps4 "$stage"

export DOTNET_SYSTEM_GLOBALIZATION_INVARIANT=1
sfo="$stage/sce_sys/param.sfo"
# Category, system version and no /download0 as in OpenOrbis' Piglet sample: with them Piglet is
# known to start. Everything the game writes is in /data/GoldenNote (or legacy /data/PS4Karoke).
"$bin_dir/PkgTool.Core" sfo_new "$sfo"
"$bin_dir/PkgTool.Core" sfo_setentry "$sfo" APP_TYPE --type Integer --maxsize 4 --value 1
"$bin_dir/PkgTool.Core" sfo_setentry "$sfo" APP_VER --type Utf8 --maxsize 8 --value "$app_version"
"$bin_dir/PkgTool.Core" sfo_setentry "$sfo" ATTRIBUTE --type Integer --maxsize 4 --value 0
"$bin_dir/PkgTool.Core" sfo_setentry "$sfo" CATEGORY --type Utf8 --maxsize 4 --value "gde"
"$bin_dir/PkgTool.Core" sfo_setentry "$sfo" CONTENT_ID --type Utf8 --maxsize 48 --value "$content_id"
"$bin_dir/PkgTool.Core" sfo_setentry "$sfo" DOWNLOAD_DATA_SIZE --type Integer --maxsize 4 --value 0
"$bin_dir/PkgTool.Core" sfo_setentry "$sfo" FORMAT --type Utf8 --maxsize 4 --value "obs"
"$bin_dir/PkgTool.Core" sfo_setentry "$sfo" SYSTEM_VER --type Integer --maxsize 4 --value 1020
"$bin_dir/PkgTool.Core" sfo_setentry "$sfo" TITLE --type Utf8 --maxsize 128 --value "$app_title"
"$bin_dir/PkgTool.Core" sfo_setentry "$sfo" TITLE_ID --type Utf8 --maxsize 12 --value "$title_id"
"$bin_dir/PkgTool.Core" sfo_setentry "$sfo" VERSION --type Utf8 --maxsize 8 --value "$app_version"

# Verify licences and linked archives BEFORE optionally adding personal-only Sony modules.
if [[ $diag == 0 ]]; then
    python3 tools/licences.py built --package ps4 "$stage" "$map"
fi

if [[ $personal_piglet == 1 ]]; then
    echo "WARNING: Bundling Sony Piglet modules from PS4_PIGLET_DIR into personal-only PKG: $pkg_out" >&2
    echo "         NEVER share or distribute this PKG." >&2
    for sprx in libScePigletv2VSH.sprx libSceShaccVSH.sprx; do
        if [[ -f "$PS4_PIGLET_DIR/$sprx" ]]; then
            cp "$PS4_PIGLET_DIR/$sprx" "$stage/sce_module/$sprx"
        fi
    done
fi

echo "==> [ps4] Building PKG $pkg_out"
(
    cd "$stage"
    files=()
    while IFS= read -r -d '' f; do
        files+=("${f#./}")
    done < <(find . -type f -print0 | sort -z)
    "$bin_dir/create-gp4" -out "pkg.gp4" --content-id="$content_id" --files "${files[*]}"
    "$bin_dir/PkgTool.Core" pkg_build "pkg.gp4" "$root/dist"
    rm -f "pkg.gp4"
)
mv -f "dist/${content_id}.pkg" "$pkg_out"
echo "==> [ps4] Ready:"
echo "    App folder:      $stage"
echo "    Installable PKG: $pkg_out"
