#!/usr/bin/env bash
# GoldenNote - Generate Phase 3E visual gallery (5 desktop resolutions + phone views + clips)
# without replacing build/phase3d1/ or earlier galleries.
# Copyright (C) 2026 GoldenNote contributors
# SPDX-License-Identifier: GPL-3.0-or-later
set -euo pipefail

ROOT="$(cd "$(dirname "$0")/.." && pwd)"
cd "$ROOT"

OUT="build/phase3e"
mkdir -p "$OUT/720" "$OUT/1080" "$OUT/1440" "$OUT/4k" "$OUT/ultrawide" "$OUT/phone" "$OUT/clips"

# Generate actual app captures at all 5 resolutions (party + championship + karaoke screens)
bash tools/host-snapshots.sh "$OUT/1080" phase3d1 1920 1080
bash tools/host-snapshots.sh "$OUT/720" phase3d1 1280 720
bash tools/host-snapshots.sh "$OUT/1440" phase3d1 2560 1440
bash tools/host-snapshots.sh "$OUT/4k" phase3d1 3840 2160
bash tools/host-snapshots.sh "$OUT/ultrawide" phase3d1 3440 1440

# Ensure phone screenshots & real Chromium progression clip exist
if [ ! -f "$OUT/clips/phone_live_progression.mp4" ]; then
    /tmp/gn-tools-venv/bin/python tools/record-phone-progression.py
fi

# Generate build/phase3e/gallery.html clearly distinguishing real recordings from UI state fixtures
python3 - <<'PY'
import glob, json, os

out = "build/phase3e"
res_dirs = [
    ("1080", "1920 × 1080 (Full HD) — UI State Captures"),
    ("720", "1280 × 720 (HD) — UI State Captures"),
    ("1440", "2560 × 1440 (QHD) — UI State Captures"),
    ("4k", "3840 × 2160 (4K UHD) — UI State Captures"),
    ("ultrawide", "3440 × 1440 (Ultrawide 21:9) — UI State Captures"),
]
phone_imgs = sorted(glob.glob(os.path.join(out, "phone", "*.png")))
clips = sorted(glob.glob(os.path.join(out, "clips", "*.mp4")))

html = [
    "<!doctype html><html lang='en'><head><meta charset='utf-8'>",
    "<title>GoldenNote Phase 3E Verification Gallery</title>",
    "<style>body{background:#0b0818;color:#f3efff;font-family:system-ui,sans-serif;margin:24px;}",
    "h1,h2{color:#ffd700;} .note{background:#1c1538;border-left:4px solid #ffd700;padding:12px 16px;margin:16px 0;}",
    ".grid{display:grid;grid-template-columns:repeat(auto-fill,minmax(360px,1fr));gap:16px;}",
    ".card{background:#16122c;border:1px solid #352c5a;border-radius:10px;padding:12px;}",
    ".card img,.card video{width:100%;border-radius:6px;display:block;}",
    ".cap{margin-top:8px;font-size:13px;color:#c9c2e8;}</style></head><body>",
    "<h1>GoldenNote Phase 3E — Audience Participation & Stabilisation Gallery</h1>",
    "<div class='note'><b>Provenance:</b> <code>phone_live_progression.mp4</code> and <code>phone/*.png</code> are recorded from a real Chromium browser connected to a live <code>party_host</code> server. Desktop self-play results are executed via real SDL3 input events in <code>tests/pc_selfplay.hpp</code> (see <code>desktop_matrix_linux.json</code> and <code>desktop_matrix_windows.json</code>). Multi-resolution <code>720..ultrawide</code> PNGs are illustrative UI state captures rendered by <code>host-snapshots</code>.</div>",
]

if clips:
    html.append("<h2>Recorded Clips (Real Browser / Input-Driven)</h2><div class='grid'>")
    for c in clips:
        rel = os.path.relpath(c, out).replace("\\", "/")
        html.append(f"<div class='card'><video controls muted loop src='{rel}'></video><div class='cap'>{os.path.basename(c)}</div></div>")
    html.append("</div>")

if phone_imgs:
    html.append(f"<h2>Phone Companion — Narrow & Landscape Views ({len(phone_imgs)} screenshots)</h2><div class='grid'>")
    for img in phone_imgs:
        rel = os.path.relpath(img, out).replace("\\", "/")
        html.append(f"<div class='card'><a href='{rel}'><img src='{rel}' loading='lazy'></a><div class='cap'>{os.path.basename(img)}</div></div>")
    html.append("</div>")

for d, label in res_dirs:
    imgs = sorted(glob.glob(os.path.join(out, d, "*.png")))
    html.append(f"<h2>{label} ({len(imgs)} screenshots)</h2><div class='grid'>")
    for img in imgs:
        rel = os.path.relpath(img, out).replace("\\", "/")
        html.append(f"<div class='card'><a href='{rel}'><img src='{rel}' loading='lazy'></a><div class='cap'>{os.path.basename(img)}</div></div>")
    html.append("</div>")

html.append("</body></html>")
with open(os.path.join(out, "gallery.html"), "w", encoding="utf-8") as f:
    f.write("\n".join(html))
print(f"Wrote {out}/gallery.html ({len(clips)} clips, {len(phone_imgs)} phone shots)")
PY
