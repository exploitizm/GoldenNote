#!/usr/bin/env python3
# GoldenNote - Record build/phase3e/clips/phone_live_progression.mp4 from a real Chromium browser
# connected to a live party_host server (joining, reactions, poll, prediction, handover, results,
# reconnect & rematch).
# Copyright (C) 2026 GoldenNote contributors
# SPDX-License-Identifier: GPL-3.0-or-later
import os
import shutil
import subprocess
import sys
import tempfile
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT / "tests/phone"))
import test_server  # noqa: E402
from playwright.sync_api import sync_playwright  # noqa: E402


def main():
    out_mp4 = ROOT / "build/phase3e/clips/phone_live_progression.mp4"
    out_mp4.parent.mkdir(parents=True, exist_ok=True)
    shots_dir = ROOT / "build/phase3e/phone"
    shots_dir.mkdir(parents=True, exist_ok=True)

    test_server.PROGRAM = ROOT / "build/tests/party_host"
    if not test_server.PROGRAM.exists():
        print("Build party_host first: make party-host", file=sys.stderr)
        return 1

    video_dir = Path(tempfile.mkdtemp(prefix="gn-phone-rec-"))
    server = test_server.Server()
    try:
        with sync_playwright() as pw:
            browser = pw.chromium.launch(headless=True)
            ctx = browser.new_context(
                ignore_https_errors=True,
                viewport={"width": 430, "height": 880},
                record_video_dir=str(video_dir),
                record_video_size={"width": 430, "height": 880},
            )
            page = ctx.new_page()
            page.set_default_timeout(10000)
            page.goto(server.link + "#party")
            page.get_by_text("Join party").wait_for()
            page.wait_for_timeout(600)
            page.screenshot(path=str(shots_dir / "phone-join-narrow.png"))

            # 1. Join as spectator
            page.get_by_label("Your name").fill("Sam")
            page.get_by_label("Join as").select_option("3")
            page.get_by_text("Join party").click()
            page.get_by_text("Now playing").wait_for()
            server.say("people")
            server.say("aud_on")
            page.locator(".aud-bar").wait_for()
            page.wait_for_timeout(700)

            # 2. Live reactions + Crowd Energy
            for idx in range(3):
                page.locator(".aud-react").nth(idx).click()
                page.wait_for_timeout(450)
            page.screenshot(path=str(shots_dir / "phone-audience-live.png"))

            # 3. Challenge vote + settle
            server.say("aud_poll_challenge")
            page.get_by_text("Vote for the Next Challenge!").wait_for()
            page.locator(".aud-opt").nth(1).click()
            page.locator(".aud-opt.aud-picked").wait_for()
            page.wait_for_timeout(600)
            page.screenshot(path=str(shots_dir / "phone-challenge-vote.png"))
            server.say("aud_poll_settle")
            page.wait_for_timeout(600)

            # 4. Prediction game + lock + live game handover
            server.say("aud_pred")
            page.get_by_text("Who wins this duel?").wait_for()
            page.locator(".aud-poll").last.locator(".aud-opt").first.click()
            page.locator(".aud-poll").last.locator(".aud-opt.aud-picked").wait_for()
            page.wait_for_timeout(500)
            server.say("aud_pred_lock")
            server.say("game duel")
            server.say("song")
            server.say("sing")
            server.say("at 2.0")
            page.wait_for_timeout(900)
            page.screenshot(path=str(shots_dir / "phone-live-handover.png"))

            # 5. Results + prediction settlement + championship standings
            server.say("stopsong")
            server.say("settle")
            server.say("aud_pred_settle")
            server.say("champ_start")
            page.get_by_text("Friday Decathlon").wait_for()
            page.wait_for_timeout(800)
            page.screenshot(path=str(shots_dir / "phone-results-standings.png"))

            # 6. Same-session refresh / reconnect
            page.reload()
            page.get_by_text("Friday Decathlon").wait_for()
            page.wait_for_timeout(700)

            # 7. Landscape check + championship finish
            page.set_viewport_size({"width": 844, "height": 390})
            page.wait_for_timeout(500)
            page.screenshot(path=str(shots_dir / "phone-landscape.png"))
            page.set_viewport_size({"width": 430, "height": 880})
            server.say("champ_finish")
            page.wait_for_timeout(900)

            video_path = page.video.path()
            ctx.close()
            browser.close()

        # Transcode Playwright webm -> H.264 mp4
        subprocess.run(
            [
                "ffmpeg", "-y", "-i", str(video_path),
                "-vf", "pad=ceil(iw/2)*2:ceil(ih/2)*2",
                "-c:v", "libx264", "-pix_fmt", "yuv420p", "-movflags", "+faststart",
                str(out_mp4),
            ],
            check=True,
            capture_output=True,
        )
        print(f"Recorded {out_mp4} ({out_mp4.stat().st_size} bytes)")
        return 0
    finally:
        if hasattr(server, "done"):
            server.done()
        elif hasattr(server, "process"):
            server.process.terminate()
        shutil.rmtree(video_dir, ignore_errors=True)


if __name__ == "__main__":
    sys.exit(main())
