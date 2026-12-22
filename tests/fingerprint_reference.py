# GoldenNote - The chart fingerprint once more, written from its description.
# Copyright (C) 2026 GoldenNote contributors
# SPDX-License-Identifier: GPL-3.0-or-later
"""Second implementation of the format in src/karaoke/fingerprint.hpp, version 1.

    python3 tests/fingerprint_reference.py chart.txt...

Shares no code with the game, so that agreement means the description is complete.
"""

import hashlib
import math
from pathlib import Path
import re
import struct
import sys

BLANK = " \t\v\f"
NUMBER = re.compile(r"[+-]?(\d+\.?\d*|\.\d+)([eE][+-]?\d+)?\Z", re.ASCII)
NOTE = re.compile(r"(\S)([ \t\v\f]*)(-?\d+)[ \t\v\f]+(-?\d+)[ \t\v\f]+(-?\d+)(?:[ \t\v\f]|\Z)",
                  re.ASCII)
PHRASE_END = re.compile(r"-[ \t\v\f]*(-?\d+)(?:[ \t\v\f]*(-?\d+))?", re.ASCII)
VOICE = re.compile(r"P[ \t\v\f]*([1-9])[ \t\v\f]*\Z", re.ASCII)
VIDEO = re.compile(r"(?:^|(?<=[,?&; \t]))v=([A-Za-z0-9_-]{11})(?![A-Za-z0-9_-])", re.ASCII)
TYPES = {":": 0, "*": 1, "R": 2, "G": 3}


def decimal(text):
    text = text.strip(BLANK).replace(",", ".", 1)
    return float(text) if NUMBER.match(text) else None


def grid(value, scale):
    steps = math.floor(value * scale + 0.5 + 1 / 1024)
    return max(-9 * 10**15, min(9 * 10**15, steps))


def read_chart(data):
    """Headers as numbers, and {voice: [phrase, ...]}; a phrase is a list of notes."""
    data = data.removeprefix(b"\xef\xbb\xbf")
    # Every byte that matters is ASCII, so the encoding makes no difference here.
    lines = re.split(r"\r\n|\r|\n", data.decode("latin-1"))
    head = {}
    video = ""
    relative = False
    voices = {}
    closed = {}
    offset = {}
    marker = 1
    for line in lines:
        line = line.strip(BLANK)
        if not line:
            continue
        if line == "E":
            break
        if line[0] == "#":
            key, _, value = line[1:].partition(":")
            key, value = key.strip(BLANK).upper(), value.strip(BLANK)
            if not value:
                continue
            if key in ("BPM", "GAP", "VIDEOGAP", "START", "END"):
                number = decimal(value)
                if number is not None and (key != "BPM" or number > 0):
                    head[key] = number
            elif key == "VIDEO":
                match = VIDEO.search(value)
                video = match.group(1) if match else ""
            elif key == "RELATIVE":
                relative = value.lower() == "yes"
            continue
        if line[0] == "P":
            match = VOICE.match(line)
            if match:
                marker = int(match.group(1))
            continue
        targets = (1, 2) if marker == 3 else (marker,)  # P3 is "both"
        if line[0] == "-":
            match = PHRASE_END.match(line)
            if match:
                if relative:
                    offset[marker] = offset.get(marker, 0) + int(match.group(2) or match.group(1))
                for voice in targets:
                    closed[voice] = True
            continue
        match = NOTE.match(line)
        if not match or (line[0] not in ":*FRG" and not match.group(2)):
            continue
        kind = match.group(1)
        start, length, pitch = (int(match.group(i)) for i in (3, 4, 5))
        if length < 0:
            continue
        if relative:
            start += offset.get(marker, 0)
        for voice in targets:
            phrases = voices.setdefault(voice, [])
            if not phrases or closed.get(voice):
                phrases.append([])
            closed[voice] = False
            phrases[-1].append((kind, start, length, pitch))
    for phrases in voices.values():
        phrases.sort(key=lambda phrase: min(note[1] for note in phrase))
    return head, video, voices


def fingerprint_bytes(data):
    head, video, voices = read_chart(data)
    videogap = grid(head.get("VIDEOGAP", 0), 1000)
    start = max(0, grid(head["START"], 1000) + videogap) if "START" in head else 0
    out = b"PKFP" + struct.pack("<I", 1) + video.encode("ascii").ljust(11, b"\0")
    out += struct.pack("<qqqqBq", grid(head.get("BPM", 0), 10000), grid(head.get("GAP", 0), 1),
                       videogap, start, "END" in head, grid(head.get("END", 0), 1))
    out += struct.pack("<I", len(voices))
    for _, phrases in sorted(voices.items()):
        scored = [[note for note in phrase if note[0] in TYPES and note[2] > 0]
                  for phrase in phrases]
        scored = [phrase for phrase in scored if phrase]
        out += struct.pack("<I", len(scored))
        for phrase in scored:
            out += struct.pack("<I", len(phrase))
            for kind, beat, length, pitch in phrase:
                out += struct.pack("<BiiB", TYPES[kind], beat, length,
                                   255 if kind in "RG" else pitch % 12)
    return out


def fingerprint(data):
    return hashlib.sha256(fingerprint_bytes(data)).hexdigest()[:32]


if __name__ == "__main__":
    for name in sys.argv[1:]:
        print(f"{fingerprint(Path(name).read_bytes())}  {name}")
