#!/usr/bin/env bash
# GoldenNote - Fetches the pinned Node.js for the room server into server/.tools.
# Copyright (C) 2026 GoldenNote contributors
# SPDX-License-Identifier: GPL-3.0-or-later
#
# Nothing is installed system-wide. The checksums are nodejs.org's SHASUMS256.txt for this version.

set -euo pipefail

version=24.24.0
case "$(uname -s)-$(uname -m)" in
    Linux-x86_64)
        arch=linux-x64
        sha256=e18f625c59096773a08eabc889e41a9b44a265478ca3ad36441b66f8216dde17
        ;;
    Linux-aarch64)
        arch=linux-arm64
        sha256=1d72b6c0f94bed300f455af7a57c373b1b899cf6768c51176b336a200db5de31
        ;;
    *)
        echo "no pinned Node.js for $(uname -s) $(uname -m)" >&2
        exit 2
        ;;
esac

server=$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")/.." && pwd)
target="$server/.tools/node-v$version"
if [[ -x $target/bin/node ]]; then
    ln -sfn "node-v$version" "$server/.tools/node"
    exit 0
fi

mkdir -p "$server/.tools"
work=$(mktemp -d "$server/.tools/fetch.XXXXXX")
trap 'rm -rf -- "$work"' EXIT
echo "Fetching Node.js $version ($arch)"
curl --fail --silent --show-error --location --proto '=https' \
    --output "$work/node.tar.xz" \
    "https://nodejs.org/dist/v$version/node-v$version-$arch.tar.xz"
echo "$sha256  $work/node.tar.xz" | sha256sum --check --quiet
mkdir "$work/node"
tar -xJf "$work/node.tar.xz" -C "$work/node" --strip-components=1
mv -- "$work/node" "$target"
ln -sfn "node-v$version" "$server/.tools/node"
