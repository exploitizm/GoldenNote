#!/usr/bin/env bash
# GoldenNote - Build inside the Freedesktop SDK and export a single-file bundle.
# Copyright (C) 2026 GoldenNote contributors
# SPDX-License-Identifier: GPL-3.0-or-later
set -euo pipefail
cd "$(dirname "$0")/.."
python3 tools/licences.py check
version=$(python3 tools/desktop-version.py)
id=io.github.exploitizm.GoldenNote
branch=26.08
arch=$(flatpak --default-arch)
mkdir -p build/flatpak-sdk dist
work=$(mktemp -d "$PWD/build/flatpak.XXXXXXXX")
trap 'rm -rf -- "$work"' EXIT
app=$work/app
flatpak build-init "$app" "$id" org.freedesktop.Sdk org.freedesktop.Platform "$branch"

# Keep the host toolchain, build cache and private files out of the SDK.
mkdir -p "$work/source/tools"
cp -a src pc host assets sce_sys licences LICENSE THIRD_PARTY_NOTICES.md "$work/source/"
cp -a tools/{build-pc,ninja-build,online-server-header,build-stamp-header,stage-linux}.sh "$work/source/tools/"
opts=(--bind-mount="/run/build/goldennote=$work/source" --bind-mount="/run/build/goldennote/build=$PWD/build/flatpak-sdk"
    --build-dir=/run/build/goldennote
    --env=USE_CCACHE=0 --env=HOST_CC=gcc --env=HOST_CXX=g++ --env=BUILD_JOBS="${BUILD_JOBS:-$(nproc)}")
if [[ -v GOLDENNOTE_ONLINE_SERVER ]]; then
    opts+=(--env="GOLDENNOTE_ONLINE_SERVER=$GOLDENNOTE_ONLINE_SERVER")
fi
flatpak build "${opts[@]}" "$app" bash tools/build-pc.sh
flatpak build "${opts[@]}" "$app" bash tools/stage-linux.sh /app "$id"
mkdir -p "$app/files/share/metainfo"
sed -e "s/@ID@/$id/g" -e "s/@VERSION@/$version/g" -e "s/@DATE@/$(date -u +%F)/g" \
    pc/linux/flatpak.metainfo.xml.in > "$app/files/share/metainfo/$id.metainfo.xml"
flatpak build-finish --command=goldennote --share=ipc --share=network \
    --socket=wayland --socket=fallback-x11 --socket=pulseaudio --device=dri --device=input \
    --filesystem='~/GoldenNote/songs:create' "$app"
flatpak build-export "$work/repo" "$app" stable
file=GoldenNote-$version-$arch.flatpak
flatpak build-bundle --runtime-repo=https://dl.flathub.org/repo/flathub.flatpakrepo \
    "$work/repo" "$work/$file" "$id" stable
mv "$work/$file" dist/
sha256sum "dist/$file"
