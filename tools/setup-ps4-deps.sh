#!/usr/bin/env bash
# GoldenNote - Pinned PacBrew PS4 OpenOrbis toolchain and portlibs bootstrapper.
# Copyright (C) 2026 GoldenNote contributors
# SPDX-License-Identifier: GPL-3.0-or-later
#
# Installs the pinned OpenOrbis PS4 toolchain and required portlibs into .deps/ps4/
# without modifying the host system or requiring root/pacman. Every package filename
# and SHA-256 checksum is pinned below; nothing is trusted from a moving server index.

set -euo pipefail

root=$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")/.." && pwd)
ps4_dir="$root/.deps/ps4"
pkg_cache="$ps4_dir/pkgs"
sysroot="$ps4_dir/openorbis"
repo_url="https://pacman.mydedibox.fr/pacbrew/packages"

mkdir -p "$pkg_cache" "$sysroot"

# Pinned PacBrew PS4 OpenOrbis packages (name, filename, sha256).
# Host clang-18 is used instead of ps4-openorbis-clang.
# FFmpeg 7.1.1, OpenSSL 3.3.2, and dav1d 1.5.1 are built from pinned sources below.
pinned_packages=(
    "ps4-openorbis-headers|ps4-openorbis-headers-0.5.2-4-any.pkg.tar.xz|056c7fe8b1874f144d3d67464e96a779ff82a230b3179ba4ec43cd5b392c38d7"
    "ps4-openorbis-musl|ps4-openorbis-musl-1.5-2-any.pkg.tar.xz|9efb4e1c02b2004a79438b106e36bf0d311669cfcfdaa669d46caea462087f3f"
    "ps4-openorbis-libcxx|ps4-openorbis-libcxx-12.0.1-1-any.pkg.tar.xz|26a230e2d53d1ed11732242e7c131d87719d187f5a6f3632c3c4786bf14d3416"
    "ps4-openorbis-create-fself|ps4-openorbis-create-fself-1.2-3-any.pkg.tar.xz|1e4780a0b7a77ca0005ab3f6244fac0c1bd1a3576b72b27e936a3227a5aa1fe6"
    "ps4-openorbis-create-gp4|ps4-openorbis-create-gp4-1.0-5-any.pkg.tar.xz|3e3d478e35444f52088aa69457b247a93bde0dbbda5962783314f9b8629b1b1a"
    "ps4-openorbis-pkgtools|ps4-openorbis-pkgtools-0.2.231-5-any.pkg.tar.xz|49a97e56dbe35a9986461e9001e756029fdb39f427d0acff7d75cf3f721e533d"
    "ps4-openorbis-orbis-lib-gen|ps4-openorbis-orbis-lib-gen-1.3-2-any.pkg.tar.xz|5ea71a7137a1a98eac09e33c4ed36806ecdf1412a4233e1eb0745e497899ec52"
    "ps4-openorbis-vars|ps4-openorbis-vars-1.1-3-any.pkg.tar.xz|ad2353896b1a63e72e52ce52ff490f90682a0e3c24f1a98229881f685ac3fbcf"
    "ps4-openorbis-zlib|ps4-openorbis-zlib-1.3.1-2-any.pkg.tar.xz|2b082d25f34d923e2fd35e0b5f29b19e142e263da4380665bb0e80f0a6378700"
    "ps4-openorbis-bzip2|ps4-openorbis-bzip2-1.0.6-3-any.pkg.tar.xz|de5e4b3441326b47c9e57693d7e86bc837070c6af4581d60ccdbdb6230f3ffcb"
    "ps4-openorbis-mbedtls|ps4-openorbis-mbedtls-2.16.6-3-any.pkg.tar.xz|7fe7ad512c2ccf7b53865433753b9ddcaf6385eed36b8160d93134fa64f0dc58"
    "ps4-openorbis-libcurl|ps4-openorbis-libcurl-7.80.0-3-any.pkg.tar.xz|249c987a8e41e1b7d320cd3129aa1752416dc19e830714d5a38be6c977f5db98"
)

marker="$ps4_dir/.pacbrew-pinned-v1"
if [[ ! -f $marker ]]; then
    echo "==> [ps4-deps] Verifying and extracting ${#pinned_packages[@]} pinned PacBrew PS4 packages"
    for entry in "${pinned_packages[@]}"; do
        IFS='|' read -r name fn sha <<<"$entry"
        dest="$pkg_cache/$fn"
        if [[ ! -f $dest ]] || ! printf '%s  %s\n' "$sha" "$dest" | sha256sum --check --strict >/dev/null 2>&1; then
            echo "    downloading $fn"
            curl -fsSL "$repo_url/$fn" -o "$dest.tmp"
            printf '%s  %s\n' "$sha" "$dest.tmp" | sha256sum --check --strict
            mv "$dest.tmp" "$dest"
        fi
        echo "    extracting  $name"
        tar -xJf "$dest" -C "$sysroot" --strip-components=4 opt/pacbrew/ps4/openorbis
    done
    touch "$marker"
fi

echo "==> [ps4-deps] OpenOrbis PS4 sysroot ready at $sysroot"

extra="$ps4_dir/extra"
mkdir -p "$extra/include" "$extra/lib"

cc=$(command -v clang-18 || command -v clang)
ar=$(command -v llvm-ar-18 || command -v llvm-ar || command -v ar)
ranlib=$(command -v llvm-ranlib-18 || command -v llvm-ranlib || command -v ranlib)

# 1. Cross-compile dav1d 1.5.1 for PS4 (reuses .deps/dav1d-src if present).
dav1d_ver="1.5.1"
dav1d_hash="fa635e2bdb25147b1384007c83e15de44c589582bb3b9a53fc1579cb9d74b695"
if [[ ! -f $extra/lib/libdav1d.a ]]; then
    echo "==> [ps4-deps] Building dav1d $dav1d_ver for PS4"
    src_dir="$root/.deps/dav1d-src"
    mkdir -p "$src_dir"
    archive="$src_dir/dav1d-$dav1d_ver.tar.gz"
    if [[ ! -f $archive ]]; then
        curl -fsSL "https://code.videolan.org/videolan/dav1d/-/archive/$dav1d_ver/dav1d-$dav1d_ver.tar.gz" -o "$archive.tmp"
        printf '%s  %s\n' "$dav1d_hash" "$archive.tmp" | sha256sum --check --strict
        mv "$archive.tmp" "$archive"
    fi
    rm -rf "$ps4_dir/dav1d-src" "$ps4_dir/dav1d-build"
    mkdir -p "$ps4_dir/dav1d-src"
    tar -xzf "$archive" -C "$ps4_dir/dav1d-src" --strip-components=1

    cross_file="$ps4_dir/ps4-meson-cross.ini"
    cat >"$cross_file" <<EOF
[binaries]
c = '$cc'
ar = '$ar'
strip = 'true'

[built-in options]
c_args = ['--target=x86_64-pc-freebsd12-elf', '-D__PS4__', '-D__OPENORBIS__', '-D__ORBIS__', '-DPS4', '-D__BSD_VISIBLE', '-D_BSD_SOURCE', '-O2', '-fPIC', '-isysroot', '$sysroot', '-isystem', '$sysroot/include']
c_link_args = ['--target=x86_64-pc-freebsd12-elf', '-fuse-ld=lld', '-Wl,-melf_x86_64', '-Wl,-pie', '-Wl,--script=$sysroot/link.x', '-L$sysroot/lib', '-lc', '-lkernel', '-lSceLibcInternal', '$sysroot/lib/crt1.o', '-nostdlib']

[host_machine]
system = 'freebsd'
cpu_family = 'x86_64'
cpu = 'x86_64'
endian = 'little'
EOF
    meson setup "$ps4_dir/dav1d-build" "$ps4_dir/dav1d-src" \
        --cross-file="$cross_file" --prefix="$extra" --libdir=lib \
        --default-library=static --buildtype=release \
        -Denable_asm=false -Denable_tools=false -Denable_tests=false \
        -Denable_examples=false -Dlogging=false >/dev/null
    ninja -C "$ps4_dir/dav1d-build" install >/dev/null
    rm -rf "$ps4_dir/dav1d-src" "$ps4_dir/dav1d-build"
fi

# 2. Cross-compile OpenSSL 3.3.2 static libs for PS4 (for src/net/ HTTPS/WSS phone mics and FFmpeg TLS).
ossl_ver="3.3.2"
ossl_hash="2e8a40b01979afe8be0bbfb3de5dc1c6709fedb46d6c89c10da114ab5fc3d281"
if [[ ! -f $extra/lib/libssl.a || ! -f $extra/lib/libcrypto.a ]]; then
    echo "==> [ps4-deps] Building OpenSSL $ossl_ver for PS4"
    ossl_archive="$pkg_cache/openssl-$ossl_ver.tar.gz"
    if [[ ! -f $ossl_archive ]] || ! printf '%s  %s\n' "$ossl_hash" "$ossl_archive" | sha256sum --check --strict >/dev/null 2>&1; then
        curl -fsSL "https://github.com/openssl/openssl/releases/download/openssl-$ossl_ver/openssl-$ossl_ver.tar.gz" -o "$ossl_archive.tmp"
        printf '%s  %s\n' "$ossl_hash" "$ossl_archive.tmp" | sha256sum --check --strict
        mv "$ossl_archive.tmp" "$ossl_archive"
    fi
    rm -rf "$ps4_dir/openssl-build"
    mkdir -p "$ps4_dir/openssl-build"
    tar -xzf "$ossl_archive" -C "$ps4_dir/openssl-build" --strip-components=1
    (
        cd "$ps4_dir/openssl-build"
        export CC="$cc"
        export AR="$ar"
        export RANLIB="$ranlib"
        export CFLAGS="--target=x86_64-pc-freebsd12-elf -U__FreeBSD__ -D__PS4__ -D__OPENORBIS__ -D__ORBIS__ -DPS4 -D__BSD_VISIBLE -D_BSD_SOURCE -O2 -fPIC -isysroot $sysroot -isystem $sysroot/include -Wno-unused-command-line-argument"
        ./Configure linux-generic64 \
            --prefix="$extra" --libdir=lib \
            no-shared no-apps no-docs no-tests no-dso no-engine no-async no-asm no-ui-console no-afalgeng \
            no-sock no-egd -DOPENSSL_NO_SECURE_MEMORY >/dev/null
        make -j"$(nproc 2>/dev/null || echo 4)" build_libs >/dev/null
        make install_dev >/dev/null
    )
    rm -rf "$ps4_dir/openssl-build"
fi

# 3. Cross-compile FFmpeg 7.1.1 (minimal YouTube decoders/demuxers + filters) for PS4.
ff_ver="7.1.1"
ff_hash="733984395e0dbbe5c046abda2dc49a5544e7e0e1e2366bba849222ae9e3a03b1"
if [[ ! -f $extra/lib/libavformat.a || ! -f $extra/lib/libavfilter.a ]]; then
    echo "==> [ps4-deps] Building FFmpeg $ff_ver for PS4"
    ff_archive="$pkg_cache/ffmpeg-$ff_ver.tar.xz"
    if [[ ! -f $ff_archive ]] || ! printf '%s  %s\n' "$ff_hash" "$ff_archive" | sha256sum --check --strict >/dev/null 2>&1; then
        curl -fsSL "https://ffmpeg.org/releases/ffmpeg-$ff_ver.tar.xz" -o "$ff_archive.tmp"
        printf '%s  %s\n' "$ff_hash" "$ff_archive.tmp" | sha256sum --check --strict
        mv "$ff_archive.tmp" "$ff_archive"
    fi
    rm -rf "$ps4_dir/ffmpeg-build"
    mkdir -p "$ps4_dir/ffmpeg-build"
    tar -xJf "$ff_archive" -C "$ps4_dir/ffmpeg-build" --strip-components=1
    (
        cd "$ps4_dir/ffmpeg-build"
        ff_cflags="--target=x86_64-pc-freebsd12-elf -U__FreeBSD__ -D__PS4__ -D__OPENORBIS__ -D__ORBIS__ -DPS4 -D__BSD_VISIBLE -D_BSD_SOURCE -O2 -fPIC -isysroot $sysroot -isystem $sysroot/include -I$extra/include -I$sysroot/usr/include -Wno-unused-command-line-argument"
        ff_ldflags="--target=x86_64-pc-freebsd12-elf -fuse-ld=lld -Wl,-melf_x86_64 -Wl,-pie -Wl,--script=$sysroot/link.x -L$sysroot/lib -L$extra/lib -L$sysroot/usr/lib -lc -lkernel -lSceLibcInternal $sysroot/lib/crt1.o -nostdlib"
        ./configure \
            --prefix="$extra" \
            --enable-cross-compile \
            --target-os=linux \
            --arch=x86_64 \
            --cc="$cc" \
            --ar="$ar" \
            --ranlib="$ranlib" \
            --strip=true \
            --extra-cflags="$ff_cflags" \
            --extra-ldflags="$ff_ldflags" \
            --disable-shared --enable-static \
            --disable-programs --disable-doc --disable-asm --disable-x86asm \
            --disable-everything --disable-autodetect --disable-avdevice --disable-postproc \
            --enable-network --enable-protocol=http,https,tcp,tls,file \
            --enable-openssl --extra-libs="-lssl -lcrypto -lz" \
            --enable-demuxer=mov,matroska,webm_dash_manifest,ogg,mp3,wav,aac \
            --enable-decoder=h264,vp9,vp8,aac,opus,vorbis,mp3,mp3float,pcm_s16le,pcm_f32le \
            --enable-parser=h264,vp9,aac,opus,vorbis,mpegaudio \
            --enable-bsf=h264_mp4toannexb,extract_extradata \
            --enable-filter=abuffer,abuffersink,atempo,aformat,aresample,anull \
            --enable-zlib >/dev/null
        sed -i 's/#define HAVE_SYSCTL 1/#define HAVE_SYSCTL 0/' config.h
        make -j"$(nproc 2>/dev/null || echo 4)" >/dev/null
        make install >/dev/null
    )
    rm -rf "$ps4_dir/ffmpeg-build"
fi

echo "==> [ps4-deps] All PS4 dependencies ready in $ps4_dir"
