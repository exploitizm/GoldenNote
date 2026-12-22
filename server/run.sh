#!/usr/bin/env bash
# GoldenNote - One command for everything about the room server; see README.md.
# Copyright (C) 2026 GoldenNote contributors
# SPDX-License-Identifier: GPL-3.0-or-later

set -euo pipefail

cd -- "$(dirname -- "${BASH_SOURCE[0]}")"
command=${1:-help}
shift || true

usage() {
    cat <<'TEXT'
bash server/run.sh <command>
  setup            fetch Node.js and the packages into server/ (the others do it when needed)
  start            run the server on this PC, http://127.0.0.1:8787 (LAN=1: for the home network)
  guest [code]     an imitated console that joins the room (or makes one) and sings
  check            everything: types, format, lint, licences, all tests, bundle
  test             the rules without network, then the real local runtime (about a minute)
  format           put the code into shape
  measure [s]      what a song costs, sung in real time (about five minutes)
  login, deploy    put it online; only for the owner of the Cloudflare account
TEXT
}
if [[ $command == help || $command == --help ]]; then
    usage
    exit 0
fi

bash tools/fetch-node.sh
PATH="$PWD/.tools/node/bin:$PWD/node_modules/.bin:$PATH"
export PATH
# Nothing is kept outside this folder and nobody is told about our work.
export npm_config_cache="$PWD/.tools/npm-cache" npm_config_update_notifier=false
export XDG_CONFIG_HOME="$PWD/.tools/config"
export WRANGLER_SEND_METRICS=false WRANGLER_SEND_ERROR_REPORTS=false WRANGLER_HIDE_BANNER=true
export WRANGLER_LOG_PATH="$PWD/.wrangler/logs" CLOUDFLARE_CF_FETCH_ENABLED=false

if [[ ! -f node_modules/.package-lock.json || package-lock.json -nt node_modules/.package-lock.json ]]; then
    # No install scripts: none of the packages needs them.
    npm ci --ignore-scripts --no-audit --no-fund
    touch node_modules/.package-lock.json
fi

bundle() {
    wrangler deploy --dry-run --outdir build/bundle
}

case "$command" in
    setup) echo "Ready." ;;
    start)
        if [[ ${LAN:-0} == 1 ]]; then
            set -- --ip 0.0.0.0 "$@"
        fi
        exec wrangler dev --local "$@"
        ;;
    guest) exec node tools/guest.ts "${SERVER:-http://127.0.0.1:8787}" "$@" ;;
    test)
        node --test tests/rules/*.test.ts
        node --test tests/runtime/*.test.ts
        ;;
    check)
        echo "==> types"
        for project in types/*.json; do tsc -p "$project"; done
        echo "==> format and lint"
        biome check --error-on-warnings .
        echo "==> licences"
        node tools/licences.ts
        echo "==> tests"
        node --test tests/rules/*.test.ts
        node --test tests/runtime/*.test.ts
        echo "==> bundle"
        bundle
        echo "All checks passed."
        ;;
    format) biome check --write . ;;
    measure) node tools/measure.ts "$@" ;;
    licences) node tools/licences.ts --list ;;
    login) wrangler login ;;
    deploy) wrangler deploy ;;
    *)
        usage >&2
        exit 2
        ;;
esac
