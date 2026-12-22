#!/usr/bin/env bash
# GoldenNote - Deploy GoldenNote-PS4.pkg to a jailbroken PS4 over GoldHEN FTP (and optional RPI).
# Copyright (C) 2026 GoldenNote contributors
# SPDX-License-Identifier: GPL-3.0-or-later

set -euo pipefail

root=$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")/.." && pwd)
cd "$root"

host="${PS4_HOST:-${1:-}}"
ftp_port="${PS4_FTP_PORT:-2121}"
ftp_user="${PS4_FTP_USER:-anonymous}"
ftp_pass="${PS4_FTP_PASSWORD:-}"
pkg="dist/GoldenNote-PS4.pkg"

if [[ -z $host ]]; then
    echo "usage: PS4_HOST=<ps4-ip> bash tools/deploy-ps4.sh" >&2
    exit 2
fi

if [[ ! -f $pkg ]]; then
    bash tools/build-ps4.sh
fi

echo "==> [deploy-ps4] Uploading $pkg to ftp://$host:$ftp_port/data/pkg/GoldenNote-PS4.pkg"
curl --fail --show-error --progress-bar \
    --ftp-create-dirs \
    -u "$ftp_user:$ftp_pass" \
    -T "$pkg" \
    "ftp://$host:$ftp_port/data/pkg/GoldenNote-PS4.pkg"

echo "==> [deploy-ps4] Uploaded! Install via GoldHEN -> Debug Settings -> Package Installer (or /data/pkg/GoldenNote-PS4.pkg)"
