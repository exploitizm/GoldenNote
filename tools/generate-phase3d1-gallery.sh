#!/usr/bin/env bash
# GoldenNote - Generate Phase 3D.1 visual gallery (5 resolutions) and progression clips.
# Copyright (C) 2026 GoldenNote contributors
# SPDX-License-Identifier: GPL-3.0-or-later
set -euo pipefail

ROOT="$(cd "$(dirname "$0")/.." && pwd)"
cd "$ROOT"

OUT="build/phase3d1"
mkdir -p "$OUT/720" "$OUT/1080" "$OUT/1440" "$OUT/4k" "$OUT/ultrawide" \
    "$OUT/clips/cup_one_mic_sequential" \
    "$OUT/clips/cup_best_of_three" \
    "$OUT/clips/cup_tiebreak" \
    "$OUT/clips/league_eight_players_two_mics" \
    "$OUT/clips/decathlon_progression" \
    "$OUT/clips/world_tour_progression" \
    "$OUT/clips/custom_championship" \
    "$OUT/clips/championship_recovery" \
    "$OUT/clips/championship_rematch"

# Build & run 1080p WITH clip frames
PHASE3D1_CLIPS_DIR="$OUT/clips" bash tools/host-snapshots.sh "$OUT/1080" phase3d1 1920 1080
# Run remaining 4 resolutions (no duplicate clip frames)
bash tools/host-snapshots.sh "$OUT/720" phase3d1 1280 720
bash tools/host-snapshots.sh "$OUT/1440" phase3d1 2560 1440
bash tools/host-snapshots.sh "$OUT/4k" phase3d1 3840 2160
bash tools/host-snapshots.sh "$OUT/ultrawide" phase3d1 3440 1440

# Encode every clip frame sequence into H.264 MP4
for dir in "$OUT/clips"/*/; do
    [ -d "$dir" ] || continue
    name="$(basename "$dir")"
    if ls "$dir"/frame_*.png >/dev/null 2>&1; then
        ffmpeg -y -framerate 12 -i "$dir/frame_%04d.png" \
            -c:v libx264 -pix_fmt yuv420p -movflags +faststart \
            "$OUT/clips/${name}.mp4" >/dev/null 2>&1
    fi
done

# Generate gallery.html
python3 - <<'PY'
import glob, os
out = "build/phase3d1"
res_dirs = [
    ("1080", "1920 × 1080 (Full HD)"),
    ("720", "1280 × 720 (HD)"),
    ("1440", "2560 × 1440 (QHD)"),
    ("4k", "3840 × 2160 (4K UHD)"),
    ("ultrawide", "3440 × 1440 (Ultrawide 21:9)"),
]
clips = sorted(glob.glob(os.path.join(out, "clips", "*.mp4")))
html = [
    "<!doctype html><html lang='en'><head><meta charset='utf-8'>",
    "<title>GoldenNote Phase 3D.1 Verification Gallery</title>",
    "<style>body{background:#0b0818;color:#f3efff;font-family:system-ui,sans-serif;margin:24px;}",
    "h1,h2{color:#ffd700;} .grid{display:grid;grid-template-columns:repeat(auto-fill,minmax(380px,1fr));gap:16px;}",
    ".card{background:#16122c;border:1px solid #352c5a;border-radius:10px;padding:12px;}",
    ".card img,.card video{width:100%;border-radius:6px;display:block;}",
    ".cap{margin-top:8px;font-size:13px;color:#c9c2e8;}</style></head><body>",
    "<h1>GoldenNote Phase 3D.1 — Championship Stabilisation & End-to-End Verification Gallery</h1>",
]
if clips:
    html.append("<h2>Progression Clips</h2><div class='grid'>")
    for c in clips:
        rel = os.path.relpath(c, out).replace("\\", "/")
        html.append(f"<div class='card'><video controls muted loop src='{rel}'></video><div class='cap'>{os.path.basename(c)}</div></div>")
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
print(f"Wrote {out}/gallery.html ({len(clips)} clips)")
PY
