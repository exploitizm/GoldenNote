#!/usr/bin/env python3
# GoldenNote - Real input-driven desktop application self-play matrix runner (Linux & Windows).
# Copyright (C) 2026 GoldenNote contributors
# SPDX-License-Identifier: GPL-3.0-or-later
import argparse
import json
import os
import shutil
import subprocess
import sys
import tempfile
from pathlib import Path

MATRIX = [
    ("Sequential Cup", "seq_cup_2p_1m", 2, 1),
    ("Simultaneous Cup", "sim_cup_4p_2m", 4, 2),
    ("Best-of-three Cup", "bo3_cup_4p_2m", 4, 2),
    ("Best-of-five Cup with a tiebreak", "bo5_cup_tie_2p_1m", 2, 1),
    ("Multi-act League", "multi_act_league_8p_2m", 8, 2),
    ("Large League", "large_league_16p_4m", 16, 4),
    ("Party Decathlon", "decathlon_8p_2m", 8, 2),
    ("Chaos Championship", "chaos_4p_2m", 4, 2),
    ("World Tour", "world_tour_4p_1m", 4, 1),
    ("Perfect Harmony campaign challenge", "harmony_4p_4m", 4, 4),
    ("Custom Championship", "custom_6p_2m", 6, 2),
    ("Twenty-round custom event", "twenty_round_4p_2m", 4, 2),
    ("Championship rematch", "rematch_4p_2m", 4, 2),
    ("Championship recovery", "recovery_8p_2m", 8, 2),
    ("Championship followed by standalone karaoke", "standalone_after_4p_2m", 4, 2),
    ("Phase 3E Audience Evening", "audience_evening", 4, 2),
]


def make_fixture_songs(root: Path):
    root.mkdir(parents=True, exist_ok=True)
    for i in range(1, 7):
        duet = i in (2, 4, 6)
        folder = root / f"fixture_song_{i:02d}"
        folder.mkdir(parents=True, exist_ok=True)
        lines = [
            f"#TITLE:Fixture Song {i}",
            f"#ARTIST:GoldenNote Fixture {i}",
            "#LANGUAGE:English",
            "#YEAR:2026",
            "#BPM:240",
            "#GAP:0",
            f"#VIDEO:v=GNfix0000{i:02d}",
        ]
        if duet:
            lines.append("#DUETSINGERP1:Part A")
            lines.append("#DUETSINGERP2:Part B")
            lines.append("P1")
        beat = 0
        for p in range(10):
            for n in range(4):
                tag = "*" if (n == 3 and p % 2 == 0) else ":"
                lines.append(f"{tag} {beat} 4 0 la")
                beat += 6
            if p < 9:
                lines.append(f"- {beat}")
                beat += 2
        if duet:
            lines.append("P2")
            beat = 0
            for p in range(10):
                for n in range(4):
                    tag = "*" if (n == 3 and p % 2 == 0) else ":"
                    lines.append(f"{tag} {beat} 4 0 lo")
                    beat += 6
                if p < 9:
                    lines.append(f"- {beat}")
                    beat += 2
        lines.append("E")
        (folder / "song.txt").write_text("\n".join(lines) + "\n", encoding="utf-8")


def run_one(binary: str, songs_dir: Path, data_dir: Path, scenario: str, mics: int,
            report_path: Path, extra_args=None, env=None, timeout=120):
    cmd = [
        binary,
        "--songs", str(songs_dir),
        "--data", str(data_dir),
        "--selfplay", scenario,
        "--selfplay-mics", str(mics),
        "--selfplay-report", str(report_path),
    ]
    if extra_args:
        cmd.extend(extra_args)
    try:
        proc = subprocess.run(cmd, env=env, capture_output=True, text=True, timeout=timeout)
        if report_path.exists():
            data = json.loads(report_path.read_text(encoding="utf-8"))
        else:
            data = {
                "scenario": scenario,
                "mics": mics,
                "passed": False,
                "error": f"no report (exit={proc.returncode}): {(proc.stdout + proc.stderr)[-300:]}",
            }
        data["exit_code"] = proc.returncode
        interrupted = "--selfplay-stop-mid" in (extra_args or [])
        expected = "StandaloneResults" if scenario == "standalone_after_4p_2m" else "PartyDashboard"
        if interrupted:
            expected = "SavedMidRound"
        if data.get("passed") and (
            proc.returncode != 0 or data.get("scenario") != scenario or
            data.get("mics") != mics or data.get("final_screen") != expected or
            not data.get("songs_played") or (not interrupted and not data.get("winner"))
        ):
            data.update(passed=False, error=f"Incomplete run or unexpected exit, expected {expected}")

        if not data.get("passed"):
            data["trace"] = (proc.stdout + proc.stderr)[-3000:]
        return data
    except subprocess.TimeoutExpired as exc:
        trace = ((exc.stdout or b"") + (exc.stderr or b""))[-3000:].decode(errors="replace")
        return {"scenario": scenario, "mics": mics, "passed": False, "error": "timeout", "trace": trace}


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--binary", required=True)
    ap.add_argument("--platform", default="linux")
    ap.add_argument("--out", required=True)
    ap.add_argument("--only", default="")
    args = ap.parse_args()

    work = Path(tempfile.mkdtemp(prefix="gn-selfplay-"))
    songs_dir = work / "songs"
    make_fixture_songs(songs_dir)

    env = os.environ.copy()
    if args.platform == "linux":
        env.setdefault("SDL_AUDIODRIVER", "dummy")

    results = []
    try:
        for label, sid, singers, mics in MATRIX:
            if args.only and sid != args.only:
                continue
            data_dir = work / f"data_{sid}"
            data_dir.mkdir(parents=True, exist_ok=True)
            rep = work / f"rep_{sid}.json"
            if sid == "recovery_8p_2m":
                rep1 = work / f"rep_{sid}_p1.json"
                r1 = run_one(args.binary, songs_dir, data_dir, sid, mics, rep1,
                             ["--selfplay-stop-mid", "1"], env=env)
                if not r1.get("passed"):
                    r1["label"] = label
                    r1["singers"] = singers
                    results.append(r1)
                    print(f"[FAIL] {label} (phase 1): {r1.get('error')}")
                    continue
                r2 = run_one(args.binary, songs_dir, data_dir, sid, mics, rep,
                             ["--selfplay-resume", "1"], env=env)
                r2["label"] = label
                r2["singers"] = singers
                r2["phase1_acts"] = r1.get("acts_observed", 0)
                results.append(r2)
                tag = "PASS" if r2.get("passed") else "FAIL"
                print(f"[{tag}] {label} ({singers}p/{mics}m): screen={r2.get('final_screen')} winner={r2.get('winner')} songs={r2.get('songs_played')} err={r2.get('error','')}")
            else:
                r = run_one(args.binary, songs_dir, data_dir, sid, mics, rep, env=env)
                r["label"] = label
                r["singers"] = singers
                results.append(r)
                tag = "PASS" if r.get("passed") else "FAIL"
                print(f"[{tag}] {label} ({singers}p/{mics}m): screen={r.get('final_screen')} winner={r.get('winner')} songs={r.get('songs_played')} err={r.get('error','')}")
    finally:
        out_path = Path(args.out)
        out_path.parent.mkdir(parents=True, exist_ok=True)
        out_path.write_text(json.dumps({"platform": args.platform, "results": results}, indent=2),
                            encoding="utf-8")
        shutil.rmtree(work, ignore_errors=True)

    passed = sum(1 for r in results if r.get("passed"))
    print(f"\nSummary ({args.platform}): {passed}/{len(results)} passed -> {args.out}")
    return 0 if passed == len(results) == (1 if args.only else len(MATRIX)) else 1


if __name__ == "__main__":
    sys.exit(main())
