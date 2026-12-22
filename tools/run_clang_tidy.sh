#!/usr/bin/env bash
# ps5-native-app-boilerplate - Clang static-analysis driver.
# Copyright (C) 2026 BlackBearReloaded
# SPDX-License-Identifier: GPL-3.0-or-later
#
# Runs the analyzer profile shared with the CPython PS5 project.

set -euo pipefail

root=$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")/.." && pwd)
tidy=${CLANG_TIDY:-}
if [[ -z $tidy ]]; then
    tidy=$(command -v clang-tidy-18 || command -v clang-tidy || true)
fi
[[ -n $tidy ]] || { echo "clang-tidy is required" >&2; exit 2; }

jobs=${TIDY_JOBS:-$(nproc)}

# Analyses each file in its own process, $jobs at a time. Arguments: the name
# of an array of sources, then the compiler flags.
run_tidy() {
    local -n sources=$1
    shift
    printf '%s\0' "${sources[@]}" |
        xargs -0 -P "$jobs" -I{} "$tidy" {} --quiet --warnings-as-errors='*' -- "$@"
}

bash "$root/tools/setup-native-dependencies.sh" >/dev/null
sdk="$root/.deps/native/ps5-payload-sdk"
zlib="$root/.deps/native/zlib/root/usr/include"

mapfile -d '' host_sources < <(find "$root/tooling/native" -maxdepth 1 \
    -type f -name '*.cpp' ! -name 'app_crt.cpp' ! -name 'app_cpp_runtime.cpp' -print0)
run_tidy host_sources -std=c++20 -I"$zlib"

gtest=$(bash "$root/tools/setup-test-dependencies.sh")
mapfile -d '' test_sources < <(find "$root/tests" -type f -name '*.cpp' -print0)
if (( ${#test_sources[@]} )); then
    run_tidy test_sources -std=c++20 "-DHUI_SOURCE_DIR=\"$root\"" -I"$root/src" -I"$root/tests" \
        -isystem "$gtest/googletest/include"
fi

# The application headers include the ps5-opengl SDK's EGL/GL headers.
bash "$root/tools/prepare-opengl.sh" >/dev/null
opengl="$root/.deps/ps5-opengl/current/include"

# The console sources include PacBrew headers (curl, ffmpeg, openssl): resolve
# the selected modules the same way the build does.
pacbrew_flags=()
if [[ -n ${PACBREW_PACKAGES:-} ]]; then
    read -r -a pacbrew_packages <<< "$PACBREW_PACKAGES"
    if (( ${#pacbrew_packages[@]} > 0 )); then
        pacbrew_resolution=$(bash "$root/tools/setup-pacbrew-dependencies.sh" \
            --resolve "${pacbrew_packages[@]}")
        mapfile -t pacbrew_flags < <(python3 -c \
            'import json,sys; print("\n".join(json.loads(sys.argv[1])["cflags"]))' \
            "$pacbrew_resolution")
    fi
fi

# Vendored upstream code under src/third_party is excluded from the analyzer profile.
# The AGC renderer (src/platform/ps5/agc) builds with the vendored runtime's flags and
# include paths (tools/build.sh), so it is analysed with them further down.
agc="$root/src/platform/ps5/agc"
mapfile -d '' app_c_sources < <(find "$root/src" \( -path "$root/src/third_party" -o \
    -path "$agc" \) -prune -o -type f -name '*.c' -print0)
if (( ${#app_c_sources[@]} )); then
    run_tidy app_c_sources -std=c11 -I"$root/src" -isystem "$sdk/target/include" \
        "${pacbrew_flags[@]}"
fi

mapfile -d '' app_cpp_sources < <(find "$root/src" \( -path "$root/src/third_party" -o \
    -path "$agc" \) -prune -o -type f \( -name '*.cc' -o -name '*.cpp' \) -print0)
app_cpp_sources+=("$root/tooling/native/app_crt.cpp" "$root/tooling/native/app_cpp_runtime.cpp")
if (( ${#app_cpp_sources[@]} )); then
    run_tidy app_cpp_sources -std=c++20 -fno-exceptions -fno-rtti --target=x86_64-sie-ps5 \
        -DGL_GLEXT_PROTOTYPES=1 -I"$root/src" \
        -isystem "$opengl" -isystem "$root/.deps/dav1d/include" \
        -isystem "$sdk/target/include/c++/v1" -isystem "$sdk/target/include" \
        "${pacbrew_flags[@]}"
fi

# The AGC renderer, with the flags tools/build.sh gives it. The vendored runtime itself
# (third_party/evo_agc) is upstream code and stays out of the analyzer, like src/third_party.
evo="$root/third_party/evo_agc"
agc_includes=(-I"$agc" -isystem "$evo/include" -isystem "$evo/include/sce" -isystem "$evo/shaders"
    -isystem "$evo/ui_kit" -I"$root/src")
mapfile -d '' agc_c_sources < <(find "$agc" -type f -name '*.c' -print0)
if (( ${#agc_c_sources[@]} )); then
    run_tidy agc_c_sources -std=gnu11 --target=x86_64-sie-ps5 -DEVO_TARGET_PS5=1 \
        -DEVO_AGC_HAVE_VIDEO_PIPES=1 "${agc_includes[@]}" -isystem "$sdk/target/include"
fi
mapfile -d '' agc_cpp_sources < <(find "$agc" -type f -name '*.cpp' -print0)
if (( ${#agc_cpp_sources[@]} )); then
    run_tidy agc_cpp_sources -std=c++20 -fno-exceptions -fno-rtti --target=x86_64-sie-ps5 \
        -DEVO_TARGET_PS5=1 "${agc_includes[@]}" \
        -isystem "$sdk/target/include/c++/v1" -isystem "$sdk/target/include"
fi

# PC headers are optional on console-only machines.
if pkg-config --exists sdl3 gl 2>/dev/null; then
    mapfile -d '' pc_sources < <(find "$root/pc" -name '*.cpp' -print0)
    read -ra pc_flags <<<"$(pkg-config --cflags sdl3 gl)"
    run_tidy pc_sources -std=c++20 -DGL_GLEXT_PROTOTYPES=1 -I"$root/src" -I"$root/host" "${pc_flags[@]}"
fi
