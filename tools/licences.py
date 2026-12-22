#!/usr/bin/env python3
# GoldenNote - Keeps the notices, the licence texts and what is really in the packages in step.
# Copyright (C) 2026 GoldenNote contributors
# SPDX-License-Identifier: GPL-3.0-or-later
"""licences/components.json lists every component; everything else follows from it. Its
"refused" names members of a library that must not be linked, and why.

    licences.py write                     the component list in THIRD_PARTY_NOTICES.md
    licences.py check                     without a build (make lint)
    licences.py stage ps5 FOLDER          puts LICENSE, the notices and the texts into a package
    licences.py built FOLDER MAP...       the PS5 title's folder against the linker's maps (make)
    licences.py linked MAP...             which archives and members the linker took
    licences.py sources                   checksum and address of the upstream sources
"""

from fnmatch import fnmatchcase
import json
import os
from pathlib import Path
import re
import shutil
import sys

ROOT = Path(__file__).resolve().parents[1]
MANIFEST = "licences/components.json"
NOTICES = "THIRD_PARTY_NOTICES.md"
BEGIN, END = ("<!-- components: written by tools/licences.py write, do not edit -->",
              "<!-- end of components -->")
PACKAGES = {"ps5": "PS5", "ps4": "PS4", "windows": "Windows"}
# "   0   0   2c 16   /path/libm.a(e_sqrt.S.o):(.text)" in the map of ld.lld.
MAP_LINE = re.compile(r"\s*[0-9a-f]+\s+[0-9a-f]+\s+[0-9a-f]+\s+\d+\s{9}(?!<internal>)(\S.*?):\(")
ARCHIVE = re.compile(r"(.*\.a)\((.*)\)")


def load(root=ROOT):
    return json.loads((root / MANIFEST).read_text(encoding="utf-8"))


def matches(name, patterns):
    return any(fnmatchcase(name, pattern) for pattern in patterns)


def in_package(manifest, package):
    return [part for part in manifest["components"] if package in part["in"]]


def text_source(manifest, name):
    """Where the repository has a text that a package holds under this name."""
    return manifest["repository_texts"].get(name, name)


def table(manifest):
    lines = [BEGIN, ""]
    for part in manifest["components"]:
        where = " and ".join(PACKAGES[name] for name in part["in"]) or "in no package"
        lines += [f"### {part['name']}", "",
                  f"- Version: {part['version']}. In: {where}. {part['use']}",
                  f"- Copyright {'; '.join(part['copyright'])}",
                  f"- Licence: {part['licence']}"
                  + (f". Text: {', '.join(f'`{text}`' for text in part['texts'])}" if part["texts"] else "")]
        for source in part["source"]:
            lines.append(f"- Source: {source['url']}"
                         + (f", SHA-256 `{source['sha256']}`" if "sha256" in source else ""))
        if part.get("archives"):
            lines.append(f"- Linked from {', '.join(f'`{name}`' for name in part['archives'])}")
        lines.append("")
    return "\n".join(lines + [END])


def split_notices(text):
    before, begin, rest = text.partition(BEGIN)
    middle, end, after = rest.partition(END)
    if not begin or not end:
        sys.exit(f"{NOTICES} has lost its component markers")
    return before, begin + middle + end, after


def write(root=ROOT):
    path = root / NOTICES
    before, _, after = split_notices(path.read_text(encoding="utf-8"))
    path.write_text(before + table(load(root)) + after, encoding="utf-8")


def check(root=ROOT):
    """What can be told without a build."""
    manifest = load(root)
    parts = manifest["components"]
    errors = []
    if split_notices((root / NOTICES).read_text(encoding="utf-8"))[1] != table(manifest):
        errors.append(f"{NOTICES} is out of date: run python3 tools/licences.py write")

    texts = {text for part in parts for text in part["texts"]}
    for part in parts:
        if part["in"] and not part["texts"]:
            errors.append(f"{part['name']}: no licence text")
        for file, pin in part.get("pins", {}).items():
            if pin not in (root / file).read_text(encoding="utf-8"):
                errors.append(f"{part['name']}: {file} fetches another version than {MANIFEST} says")
    for text in sorted(texts):
        if not (root / text_source(manifest, text)).is_file():
            errors.append(f"licence text missing: {text_source(manifest, text)}")
    for path in sorted((root / "licences").glob("*.txt")):
        if f"licences/{path.name}" not in texts:
            errors.append(f"licences/{path.name} belongs to no component")

    folders = {folder for part in parts for folder in part.get("folders", [])}
    present = {path.relative_to(root).as_posix() for parent in ("third_party", "src/third_party")
               for path in (root / parent).iterdir() if path.is_dir()}
    errors += [f"{name} has no entry in {MANIFEST}" for name in sorted(present - folders)]
    errors += [f"{name} has an entry in {MANIFEST} but is gone" for name in sorted(folders - present)]

    assets = [path.relative_to(root).as_posix() for path in sorted((root / "assets").rglob("*"))
              if path.is_file()]
    return errors + check_files(manifest, assets, parts)


def check_files(manifest, names, parts):
    patterns = [(part, pattern) for part in parts for pattern in part.get("assets", [])]
    errors = [f"{name} has no entry in {MANIFEST}" for name in names
              if not matches(name, manifest["own"]["files"] + [pattern for _, pattern in patterns])]
    return errors + [f"{part['name']}: nothing matches {pattern} any more"
                     for part, pattern in patterns if not any(fnmatchcase(name, pattern) for name in names)]


def linked(maps):
    """{archive or object file: {members}} of everything the linker put into the programs."""
    found = {}
    for path in maps:
        inputs = 0
        with open(path, encoding="utf-8", errors="replace") as lines:
            for line in lines:
                if not (entry := MAP_LINE.match(line)):
                    continue
                inputs += 1
                archive = ARCHIVE.fullmatch(entry[1])
                file, member = archive.groups() if archive else (entry[1], "")
                found.setdefault(os.path.abspath(file), set()).add(member)
        if not inputs:
            sys.exit(f"{path} is no map of ld.lld")
    return found


def stage(package, folder, root=ROOT):
    """Puts the texts into a package's folder. Returns the files, relative to it."""
    manifest = load(root)
    names = {"LICENSE", NOTICES} | {text for part in in_package(manifest, package)
                                    for text in part["texts"]}
    for name in sorted(names):
        source, target = root / text_source(manifest, name), folder / name
        if name.startswith("assets/"):  # there already, beside what it is about
            if not target.is_file():
                sys.exit(f"{target} is missing")
            continue
        target.parent.mkdir(parents=True, exist_ok=True)
        if not target.is_file() or target.read_bytes() != source.read_bytes():
            shutil.copyfile(source, target)
    return names


def built(folder, maps, root=ROOT, package="ps5"):
    """A console title's folder and the linker's maps against the list."""
    manifest = load(root)
    parts = in_package(manifest, package)
    errors = []

    inputs = linked(maps)
    used = set()
    archives = {name: part for part in parts for name in part.get("archives", [])}
    objects = [(pattern, part) for part in parts for pattern in part.get("objects", [])]
    for file, members in sorted(inputs.items()):
        name = Path(file).name
        if name.endswith(".a"):
            if name in archives:
                used.add(name)
                refused = archives[name].get("refused", {}).get(name, {})
                errors += [f"the linker took {member} from {file}: refused, {refused[member]}"
                           for member in sorted(members & refused.keys())]
            else:
                errors.append(f"the linker took {', '.join(sorted(members)[:3])} from {file}: "
                              f"no entry in {MANIFEST}")
            continue
        known = [pattern for pattern, _ in objects if fnmatchcase(file, pattern)]
        used.update(known)
        if not known and ("/third_party/" in file or not matches(file, manifest["own"]["objects"])):
            errors.append(f"the linker took {file}: no entry in {MANIFEST}")
    errors += [f"{part['name']}: {name} is no longer linked"
               for name, part in list(archives.items()) + objects
               if name not in used and package not in part.get("optional_objects_in", [])]

    texts = {"LICENSE", NOTICES} | {text for part in parts for text in part["texts"]}
    names = {path.relative_to(folder).as_posix() for path in folder.rglob("*") if path.is_file()}
    errors += [f"not in the package: {name}" for name in sorted(texts - names)]
    for name in sorted(texts & names):
        if (folder / name).read_bytes() != (root / text_source(manifest, name)).read_bytes():
            errors.append(f"differs from the repository's: {name}")
    return errors + check_files(manifest, sorted(names - texts), [
        {**part, "assets": [pattern for pattern in part.get("assets", []) + part.get("package_files", [])
                            if pattern not in texts]}
        for part in parts])


def main():
    command, *arguments = sys.argv[1:] or [""]
    if command == "write" and not arguments:
        write()
    elif command == "check" and not arguments:
        report(check())
    elif command == "stage" and len(arguments) == 2 and arguments[0] in PACKAGES:
        stage(arguments[0], Path(arguments[1]))
    elif command == "built" and len(arguments) >= 2:
        pkg = "ps5"
        if arguments[0] == "--package" and len(arguments) >= 4 and arguments[1] in PACKAGES:
            pkg = arguments[1]
            arguments = arguments[2:]
        report(built(Path(arguments[0]), arguments[1:], package=pkg))
    elif command == "linked" and arguments:
        for file, members in sorted(linked(arguments).items()):
            if members != {""}:
                print(f"{Path(file).name}: {len(members)}: {' '.join(sorted(members))}")
    elif command == "sources" and not arguments:
        for part in load()["components"]:
            for source in part["source"]:
                print(source.get("sha256", "-"), source["url"])
    else:
        sys.exit(__doc__)


def report(errors):
    for error in errors:
        print(f"licences: {error}", file=sys.stderr)
    if errors:
        sys.exit(1)
    print("Licences: the list, the texts and the files agree.")


if __name__ == "__main__":
    main()
