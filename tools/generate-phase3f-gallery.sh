#!/usr/bin/env bash
# GoldenNote - Render host fixtures and pair the live SDL and Chromium recordings.
# Copyright (C) 2026 GoldenNote contributors
# SPDX-License-Identifier: GPL-3.0-or-later
set -euo pipefail
cd "$(dirname "$0")/.."
out=build/phase3f
mkdir -p "$out/clips"
if [[ ${1:-} == --record ]]; then
    for sid in recovery_8p_2m harmony_4p_4m; do
        frames=$(mktemp -d "$PWD/$out/$sid-XXXXXX")
        GN_TEST_FRAMES="$frames" python3 tools/run-desktop-selfplay.py --binary build/pc/smoke \
            --platform linux --only "$sid" --out "$out/$sid.json"
        ffmpeg -v error -threads 1 -y -framerate 5 -pattern_type glob -i "$frames/*.bmp" \
            -pix_fmt yuv420p -threads 2 -movflags +faststart "$out/clips/$sid.mp4"
    done
fi
for size in '720 1280 720' '1080 1920 1080' '1440 2560 1440' '4k 3840 2160' 'ultrawide 3440 1440'; do
    read -r name width height <<< "$size"
    mkdir -p "$out/$name"
    bash tools/host-snapshots.sh "$out/$name" phase3d1 "$width" "$height"
done
for screen in microphones party games championships; do
    bash tools/host-snapshots.sh "$out/1080" "$screen" 1920 1080
done
cd "$out/paired"
python3 - <<'PY'
from pathlib import Path
import json
assert json.loads(Path("result.json").read_text())["passed"]
start = int(Path("video-start-ms.txt").read_text())
frames = sorted(int(p.stem) for p in Path("frames").glob("*.bmp"))
frames = frames[min(range(len(frames)), key=lambda i: abs(frames[i]-start)):]
if len(frames) < 2 or abs(frames[0]-start) > 1500:
    raise RuntimeError("Missing matching SDL frames for the connected run")
with open("host.txt", "w") as f:
    for a, b in zip(frames, frames[1:]):
        print(f"file 'frames/{a}.bmp'\nduration {(b-a)/1000:.3f}", file=f)
    print(f"file 'frames/{frames[-1]}.bmp'", file=f)
PY
ffmpeg -loglevel error -y -f concat -safe 0 -i host.txt -i spectator.webm \
    -filter_complex '[0:v]fps=15,scale=1280:720,setsar=1[host];[1:v]fps=15,scale=334:720,setsar=1[phone];[host][phone]hstack=inputs=2:shortest=1[v]' \
    -map '[v]' -c:v libx264 -threads 3 -pix_fmt yuv420p -movflags +faststart ../clips/connected.mp4
cd ..
python3 - <<'PY'
from pathlib import Path
from html import escape

with open("gallery.html", "w") as f:
    f.write("""<!doctype html><html lang=en><meta charset=utf-8>
<meta name=viewport content="width=device-width,initial-scale=1">
<title>GoldenNote · Party play</title>
<style>
body{background:#0b0818;color:#f3efff;font:17px system-ui;margin:auto;padding:4vw;max-width:1440px}
h1,h2{color:#ffd76d}section{display:grid;grid-template-columns:repeat(auto-fit,minmax(min(100%,360px),1fr));gap:1rem}
img,video{width:100%}a{color:#7de6f8}figure{margin:0}figcaption{padding:.5rem 0 1.5rem}
</style><h1>GoldenNote · Party play</h1>
<h2>Connected Cup</h2><p>SDL test application and one of two Chromium spectators.
Synthetic microphones, accelerated play and approximate wall-clock alignment.</p>
<video controls preload=metadata src="clips/connected.mp4"></video>""")
    for sid, label in [('recovery_8p_2m', 'Cold restart and recovery'),
                       ('harmony_4p_4m', 'Perfect Harmony campaign')]:
        clip = Path(f'clips/{sid}.mp4')
        if clip.is_file():
            f.write(f'<h2>{label}</h2><p>Accelerated SDL self-play sampled at five frames per second.</p>')
            f.write(f'<video controls preload=metadata src="{clip}"></video>')
    for folder, title in [('paired','Live spectator'), ('720','HD'), ('1080','Full HD'),
                          ('1440','QHD'), ('4k','4K'), ('ultrawide','Ultrawide')]:
        if folder == '720':
            f.write('<h2>Desktop fixtures</h2><p>Staged UI states rendered by the host snapshot tool.</p>')
        f.write(f'<h3>{title}</h3><section>')
        paths = sorted(Path(folder).glob('*.png'))
        if folder == 'paired':
            paths = [Path(folder) / f'{name}.png' for name in ('locked','ballot','settled','narrow','landscape')]
        for p in paths:
            if not p.is_file():
                raise FileNotFoundError(p)
            label = escape(p.stem.replace('-', ' ').replace('_', ' '))
            f.write(f'<figure><a href="{p}"><img loading=lazy alt="{label}" src="{p}"></a><figcaption>{label}</figcaption></figure>')
        f.write('</section>')
    f.write('</html>')
PY
