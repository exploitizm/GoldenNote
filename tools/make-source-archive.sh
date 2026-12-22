#!/usr/bin/env bash
# GoldenNote - Packs the game's own source code, to lie beside a release.
# Copyright (C) 2026 GoldenNote contributors
# SPDX-License-Identifier: GPL-3.0-or-later
#
#   tools/make-source-archive.sh [OUTPUT.tar.gz]
#
# Takes the checked-out commit, never the files lying around: no .git, no builds, nothing
# ignored. The same commit always gives the same archive. Left out are private/ (how the
# project is run, and the hardware experiments) and website/: the game is not built from
# them. SOURCES.txt in it lists the upstream archives that belong to it.

set -euo pipefail
root=$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")/.." && pwd)
cd "$root"
[[ $# -le 1 ]] || { echo "usage: tools/make-source-archive.sh [OUTPUT.tar.gz]" >&2; exit 2; }
[[ -z $(git status --porcelain) ]] || {
    echo "commit first: the archive is made from a commit, and there are changes" >&2
    exit 2
}
version=$(python3 -c 'import json; print(json.load(open("sce_sys/param.json"))["contentVersion"])')
name=GoldenNote-$version-source
output=${1:-dist/$name-$(git rev-parse --short=10 HEAD).tar.gz}

work=$(mktemp -d)
trap 'rm -rf -- "$work"' EXIT
git ls-tree -r -z --name-only HEAD >"$work/all"
private='^(private|website)/'
mapfile -d '' -t files < <(grep -zvE "$private" "$work/all")

# One's own folder and mail address have no business in something that is given away.
words=("$HOME/")
mail=$(git config user.email || true)
[[ -z $mail ]] || words+=("$mail")
for word in "${words[@]}"; do
    if found=$(git grep -lF -e "$word" HEAD -- "${files[@]}"); then
        echo "these files name your home folder or mail address; nothing was written:" >&2
        printf '  %s\n' "${found//HEAD:/}" >&2
        exit 1
    fi
done

{
    echo "GoldenNote $version, commit $(git rev-parse HEAD)"
    echo
    echo "The upstream archives the PS5 package is built from: SHA-256 (- where the commit named"
    echo "in licences/components.json decides) and address."
    echo
    python3 tools/licences.py sources
} >"$work/SOURCES.txt"
mkdir -p -- "$(dirname -- "$output")"
git archive --format=tar --prefix="$name/" --add-file="$work/SOURCES.txt" HEAD -- "${files[@]}" |
    gzip -n -9 >"$output.part"
mv -- "$output.part" "$output"
printf '%s: %s files, %s\n' "$output" "$((${#files[@]} + 1))" "$(du -h -- "$output" | cut -f1)"
sha256sum -- "$output"
