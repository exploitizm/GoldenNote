#!/usr/bin/env bash
# GoldenNote - Write the build-time online server override header for protocol.cpp.
# Copyright (C) 2026 GoldenNote contributors
# SPDX-License-Identifier: GPL-3.0-or-later
#
# Usage: bash tools/online-server-header.sh <output-header>
# When GOLDENNOTE_ONLINE_SERVER is unset, writes a comment so protocol.cpp uses
# src/online/server_address.hpp. When set (including empty ""), validates it and
# defines GOLDENNOTE_ONLINE_SERVER to that string. Only rewrites the file when
# its content changes, preserving incremental builds.
set -euo pipefail

out=${1:?usage: online-server-header.sh <output-header>}
mkdir -p "$(dirname "$out")"

if [[ -n ${PS5KAROKE_ONLINE_SERVER+set} ]]; then
    echo "PS5KAROKE_ONLINE_SERVER was renamed to GOLDENNOTE_ONLINE_SERVER; set GOLDENNOTE_ONLINE_SERVER instead." >&2
    exit 2
fi

if [[ -n ${GOLDENNOTE_ONLINE_SERVER+set} ]]; then
    url=$GOLDENNOTE_ONLINE_SERVER
    if [[ -n $url && ! $url =~ ^wss?://[A-Za-z0-9._:/-]+$ ]]; then
        echo "invalid GOLDENNOTE_ONLINE_SERVER: $url" >&2
        exit 2
    fi
    content="#define GOLDENNOTE_ONLINE_SERVER \"$url\""
else
    content="/* default from src/online/server_address.hpp */"
fi

if [[ ! -f $out ]] || [[ $(cat "$out") != "$content" ]]; then
    printf '%s\n' "$content" > "$out"
fi
