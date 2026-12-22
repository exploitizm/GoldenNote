#!/usr/bin/env bash
# ps5-native-app-boilerplate - FTP development deployment and cleanup.
# Copyright (C) 2026 BlackBearReloaded
# SPDX-License-Identifier: GPL-3.0-or-later
#
# Builds the app folder and publishes it below /data/homebrew, or removes
# only the current title's staged files. Files are uploaded under ignored
# temporary names and promoted individually. Files in the title's folder that
# the build no longer has are listed; DEPLOY_PRUNE=1 deletes exactly those.

set -euo pipefail

root=$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")/.." && pwd)
action=${1:-deploy}
host=${PS5_HOST:-}
port=${FTP_PORT:-2121}
user=${PS5_FTP_USER:-anonymous}
password=${PS5_FTP_PASSWORD:-codex}

[[ $# -le 1 && ($action == deploy || $action == undeploy) ]] || {
    echo "usage: tools/deploy.sh [undeploy]" >&2
    exit 2
}
# The app folder is the only output; a format left in an old .env is refused.
[[ $action == undeploy || ${DEPLOY_FORMAT:-folder} == folder ]] || {
    echo "DEPLOY_FORMAT is gone: the app folder is the only deploy output" >&2
    exit 2
}
[[ $host =~ ^[A-Za-z0-9][A-Za-z0-9.-]*$ ]] || {
    echo "PS5_HOST must be an IPv4 address or hostname" >&2
    exit 2
}
[[ $port =~ ^[0-9]+$ ]] && (( 10#$port >= 1 && 10#$port <= 65535 )) || {
    echo "FTP_PORT must be between 1 and 65535" >&2
    exit 2
}
[[ ${DEPLOY_PRUNE:-0} == [01] ]] || {
    echo "DEPLOY_PRUNE must be 0 or 1" >&2
    exit 2
}
command -v make >/dev/null || { echo "missing required command: make" >&2; exit 2; }
command -v python3 >/dev/null || { echo "missing required command: python3" >&2; exit 2; }

title_id=$(python3 - "$root/sce_sys/param.json" <<'PY'
import json, re, sys
with open(sys.argv[1], encoding="utf-8") as source:
    title_id = json.load(source)["titleId"]
if not re.fullmatch(r"PPSA\d{5}", title_id):
    raise SystemExit("param.json contains an invalid titleId")
print(title_id)
PY
)
base_url="ftp://$host:$port/data/homebrew"

if [[ $action == undeploy ]]; then
    printf '==> [undeploy] Title: %s\n' "$title_id"
    printf '==> [undeploy] Folder: %s/%s/\n' "$base_url" "$title_id"
    printf '==> [undeploy] Images: %s/%s.{ffpkg,ffpfsc}\n' "$base_url" "$title_id"

    if [[ ${DEPLOY_DRY_RUN:-0} == 1 ]]; then
        echo "==> [undeploy] Dry run complete; no network request was sent"
        exit 0
    fi

    python3 - "$host" "$port" "$user" "$password" "$title_id" <<'PY'
from ftplib import FTP, error_perm
from posixpath import join
import sys

host, port, user, password, title_id = sys.argv[1:]
homebrew_root = "/data/homebrew"


def reply_code(error):
    return str(error).split(maxsplit=1)[0]


def list_names(ftp, path):
    previous = ftp.pwd()
    ftp.cwd(path)
    try:
        return [name for name, _ in ftp.mlsd() if name not in {".", ".."}]
    finally:
        ftp.cwd(previous)


def validate_name(name):
    if not name or name in {".", ".."} or "/" in name or "\r" in name or "\n" in name:
        raise RuntimeError(f"unsafe FTP entry name: {name!r}")


def remove_entry(ftp, path):
    try:
        # ftpsrv implements DELE with POSIX remove(), which safely unlinks files,
        # symlinks, and empty directories before recursion is considered.
        ftp.sendcmd(f"DELE {path}")
        print(f"Removed: {path}")
        return True
    except error_perm as error:
        message = str(error)
        if reply_code(error) == "550" and "No such file or directory" in message:
            return False
        if reply_code(error) != "550" or "Directory not empty" not in message:
            raise

    for name in list_names(ftp, path):
        validate_name(name)
        remove_entry(ftp, join(path, name))
    ftp.rmd(path)
    print(f"Removed directory: {path}")
    return True


with FTP() as ftp:
    ftp.connect(host, int(port), timeout=15)
    ftp.login(user, password)
    removed = remove_entry(ftp, join(homebrew_root, title_id))
    # No image is built any more; one left by an older build is still removed.
    for suffix in ("ffpkg", "ffpfsc"):
        removed |= remove_entry(ftp, join(homebrew_root, f"{title_id}.{suffix}"))
        removed |= remove_entry(ftp, join(homebrew_root, f".{title_id}.{suffix}.upload"))
    try:
        ftp.quit()
    except (EOFError, OSError):
        pass

if removed:
    print(f"Undeployment complete: {title_id}")
else:
    print(f"Nothing staged for {title_id}")
PY
    exit 0
fi

echo "==> [deploy] Building the app folder"
make -C "$root" --no-print-directory app

artifact="$root/dist/$title_id"
[[ -d $artifact ]] || {
    echo "missing deployment folder: $artifact" >&2
    exit 2
}
[[ -s $artifact/eboot.bin && -s $artifact/sce_sys/param.json ]] || {
    echo "deployment folder is missing eboot.bin or sce_sys/param.json" >&2
    exit 2
}
mapfile -d '' files < <(
    find "$artifact" -type f \
        ! -path "$artifact/eboot.bin" \
        ! -path "$artifact/sce_sys/param.json" \
        -print0 | sort -z
)
files+=("$artifact/eboot.bin" "$artifact/sce_sys/param.json")
total=${#files[@]}
printf '==> [deploy] Target: %s/%s/\n' "$base_url" "$title_id"

if [[ ${DEPLOY_DRY_RUN:-0} == 1 ]]; then
    echo "==> [deploy] Would publish $total files; eboot.bin and param.json are last"
    [[ ${DEPLOY_PRUNE:-0} != 1 ]] ||
        echo "==> [deploy] Would then delete the files in that folder that this build does not have"
    echo "==> [deploy] Dry run complete; no network request was sent"
    exit 0
fi

python3 - "$host" "$port" "$user" "$password" "$title_id" "$artifact" "${DEPLOY_PRUNE:-0}" <<'PY'
from ftplib import FTP, all_errors, error_perm
from pathlib import Path
from posixpath import dirname, join
import re
import sys

host, port, user, password, title_id, artifact_name, prune_option = sys.argv[1:]
prune = prune_option == "1"
homebrew_root = "/data/homebrew"


def reply_code(error):
    return str(error).split(maxsplit=1)[0]


def ensure_directory(ftp, path):
    current = ""
    for component in path.strip("/").split("/"):
        current += f"/{component}"
        try:
            ftp.mkd(current)
        except error_perm as error:
            if reply_code(error) != "550":
                raise
            previous = ftp.pwd()
            try:
                ftp.cwd(current)
            finally:
                ftp.cwd(previous)


def remove_if_present(ftp, path):
    try:
        # ftpsrv returns 226 for a successful DELE. FTP.sendcmd accepts every
        # valid 2xx completion while ftplib.FTP.delete only permits 200/250.
        ftp.sendcmd(f"DELE {path}")
        return True
    except error_perm as error:
        text = str(error).lower()
        if reply_code(error) == "550" and ("no such" in text or "not found" in text):
            return False
        raise


def upload_atomic(ftp, local, remote):
    directory = dirname(remote)
    temporary = join(directory, f".{remote.rsplit('/', 1)[-1]}.upload")
    ensure_directory(ftp, directory)
    remove_if_present(ftp, temporary)
    with local.open("rb") as source:
        ftp.storbinary(f"STOR {temporary}", source, blocksize=256 * 1024)
    remove_if_present(ftp, remote)
    ftp.rename(temporary, remote)


def show(path):
    return path if path.isprintable() else repr(path)


def raw_listing(ftp, path):
    """The folder's MLSD lines as bytes, or None if there is no such folder."""
    chunks = []
    try:
        ftp.cwd(path)
        ftp.retrbinary("MLSD", chunks.append)
    except error_perm as error:
        if reply_code(error) == "550" and "no such" in str(error).lower():
            return None
        raise
    lines = [line for line in b"".join(chunks).split(b"\r\n") if line]
    return [line for line in lines if line.partition(b" ")[2] not in (b".", b"..")]


def lists_file(ftp, path, name):
    return any(line.partition(b" ")[2] == name for line in raw_listing(ftp, path) or [])


def parse_entry(path, line):
    facts, _, raw_name = line.partition(b" ")
    kind = re.search(rb"(?:^|;)type=([^;]*);", facts, re.IGNORECASE)
    try:
        name = raw_name.decode("utf-8")
    except UnicodeDecodeError:
        name = ""
    if (kind is None or not name or name in {".", ".."} or "/" in name
            or "\r" in name or "\n" in name):
        raise RuntimeError(f"unsafe FTP entry name in {show(path)}/: {line!r}")
    return name, kind.group(1).decode("ascii", "replace").lower()


def folder_kind(ftp, path):
    """Tells a folder from a link to one. Only ask about folders that are not empty.

    ftpsrv's listings follow links, so a link to a folder looks like the folder itself.
    RMD is rmdir(): it never removes a folder that has something in it and never follows
    a link, and its error says which of the two this is.
    """
    try:
        ftp.sendcmd(f"RMD {path}")
        return "gone"
    except error_perm as error:
        text = str(error).lower()
        if "not empty" in text:
            return "folder"
        if "not a directory" in text:
            return "link"
        if "no such" in text:
            return "gone"
        raise RuntimeError(f"cannot tell whether {show(path)} is a folder or a link: {error}")


def find_stale(ftp, remote_root, build_files):
    """Returns what the build doesn't have, what was left out, and what is missing."""
    build_folders = {""}
    for name in build_files:
        while name := dirname(name):
            build_folders.add(name)
    stale, skipped, seen = [], [], set()

    def add_link(relative):
        if relative in build_folders:
            skipped.append(relative)
        else:
            stale.append(relative)

    def visit(folder):
        path = join(remote_root, folder) if folder else remote_root
        lines = raw_listing(ftp, path)
        if not lines:
            return
        kind = folder_kind(ftp, path)
        if kind == "link":
            add_link(folder)
            return
        if kind != "folder":
            return
        for name, entry in sorted(parse_entry(path, line) for line in lines):
            relative = join(folder, name)
            if entry == "dir":
                visit(relative)
            elif entry in {"cdir", "pdir"}:
                continue
            elif "link" in entry:
                add_link(relative)
            elif relative in build_files:
                seen.add(relative)
            else:
                stale.append(relative)

    visit("")
    missing = [
        name for name in sorted(build_files - seen)
        if not any(not folder or name.startswith(f"{folder}/") for folder in skipped)
    ]
    return stale, skipped, missing


def check_stale(ftp, remote_root, build_files):
    """Lists files of earlier builds, deletes them with DEPLOY_PRUNE=1."""
    stale, skipped, missing = find_stale(ftp, remote_root, build_files)
    for folder in skipped:
        path = join(remote_root, folder).rstrip("/")
        print(f"==> [deploy] Not checked, it is a link: {show(path)}")
    if missing:
        # Then the listing isn't what this deploy just wrote: don't delete by it.
        raise RuntimeError(f"the console does not list {len(missing)} uploaded file(s), "
                           f"such as {show(missing[0])}")
    if not stale:
        print("==> [deploy] Nothing left over from earlier builds"
              + (" in the rest" if skipped else ""))
        return
    print(f"==> [deploy] {len(stale)} file(s) on the console are not part of this build:")
    for name in stale:
        print(f"  {show(join(remote_root, name))}")
    if not prune:
        print("==> [deploy] They were kept. Files you put there yourself are listed too; to")
        print("==> [deploy] delete all of them, run: "
              f"make deploy PS5_HOST={host} FTP_PORT={port} DEPLOY_PRUNE=1")
        return
    failed = 0
    for name in stale:
        path = join(remote_root, name)
        try:
            # DELE removes a link itself, never what it points to.
            if remove_if_present(ftp, path):
                print(f"Removed: {show(path)}")
        except error_perm as error:
            failed += 1
            print(f"Could not remove {show(path)}: {error}", file=sys.stderr)
    if failed:
        raise RuntimeError(f"{failed} file(s) could not be removed")


stale_error = None
with FTP() as ftp:
    ftp.connect(host, int(port), timeout=15)
    ftp.login(user, password)
    artifact = Path(artifact_name)
    critical = [artifact / "eboot.bin", artifact / "sce_sys/param.json"]
    files = sorted(
        path for path in artifact.rglob("*")
        if path.is_file() and path not in critical
    ) + critical
    print(f"==> [deploy] Publishing {len(files)} files; eboot.bin and param.json are last")
    remote_root = join(homebrew_root, title_id)
    for index, local in enumerate(files, 1):
        relative = local.relative_to(artifact).as_posix()
        if "\n" in relative or "\r" in relative:
            raise RuntimeError(f"deployment paths cannot contain newlines: {relative!r}")
        print(f"==> [deploy] [{index}/{len(files)}] {relative}")
        upload_atomic(ftp, local, join(remote_root, relative))
    if not lists_file(ftp, remote_root, b"eboot.bin"):
        raise RuntimeError("FTP upload completed but eboot.bin is not listed")
    if not lists_file(ftp, join(remote_root, "sce_sys"), b"param.json"):
        raise RuntimeError("FTP upload completed but param.json is not listed")
    print(f"Deployment complete: ftp://{host}:{port}{remote_root}/")
    # The upload is done and stays valid, whatever this finds.
    build_files = {path.relative_to(artifact).as_posix() for path in files}
    try:
        check_stale(ftp, remote_root, build_files)
    except (RuntimeError, *all_errors) as error:
        stale_error = error
    try:
        ftp.quit()
    except all_errors:
        pass

if stale_error is not None:
    sys.stdout.flush()
    print(f"==> [deploy] Looking for old files failed: {stale_error}", file=sys.stderr)
    if prune:
        raise SystemExit("==> [deploy] DEPLOY_PRUNE=1 did not finish; the new build itself is in place")
PY
