#!/usr/bin/env python3
# GoldenNote - Drive real Chromium spectators against the SDL test application.
# Copyright (C) 2026 GoldenNote contributors
# SPDX-License-Identifier: GPL-3.0-or-later
import argparse
import json
import os
from pathlib import Path
import runpy
import subprocess
import tempfile
import time

from playwright.sync_api import sync_playwright


def exercise(browser, link, out, seen):
    phones = []
    errors = []
    for name in ("Maple", "Juniper"):
        ctx = browser.new_context(ignore_https_errors=True,
                                  viewport={"width": 390, "height": 844},
                                  record_video_dir=str(out) if name == "Maple" else None,
                                  record_video_size={"width": 390, "height": 844})
        if name == "Maple":
            (out / "video-start-ms.txt").write_text(str(time.time_ns() // 1_000_000))
        # A Watch session must not try to acquire microphone permission, even on reload.
        ctx.add_init_script("""if (navigator.mediaDevices) {
            const media = navigator.mediaDevices;
            const acquire = media.getUserMedia.bind(media);
            media.getUserMedia = (...args) => {
                sessionStorage.setItem("spectatorMicRequest", "yes");
                return acquire(...args);
            };
        }""")
        page = ctx.new_page()
        page.on("pageerror", lambda exc: errors.append(str(exc)))
        page.set_default_timeout(20000)
        page.goto(link + "#party")
        page.get_by_label("Your name").fill(name)
        page.get_by_label("Join as").select_option("3")
        page.get_by_text("Join party").click()
        page.locator(".aud-bar").wait_for()
        phones.append(page)

    first = phones[0]
    for i, phone in enumerate(phones):
        phone.get_by_text("Prediction  ·  OPEN").wait_for()
        phone.locator(".aud-poll").last.locator(".aud-opt").nth(i).click()
        phone.locator(".aud-picked").first.wait_for()
    first.get_by_text("Prediction  ·  LOCKED").wait_for()
    assert first.locator(".aud-poll").last.locator(".aud-opt").first.is_disabled()
    first.locator(".aud-picked").first.scroll_into_view_if_needed()
    first.screenshot(path=out / "locked.png")
    second = phones[1]
    second.set_viewport_size({"width": 844, "height": 390})
    second.locator(".aud-picked").first.scroll_into_view_if_needed()
    second.screenshot(path=out / "landscape.png")
    second.set_viewport_size({"width": 320, "height": 640})
    first.locator(".aud-react").first.click()
    for phone in phones:
        poll = phone.locator(".aud-poll").filter(has_text="Vote for the Next Song!")
        poll.locator(".aud-opt").first.click()
        poll.locator(".aud-picked").wait_for()
    second.screenshot(path=out / "narrow.png")
    first.get_by_text("Spectator Prediction Leaderboard").wait_for()
    first.reload()
    vote = first.locator(".aud-poll").filter(has_text="Vote for the Next Song!")
    vote.locator(".aud-picked").wait_for()
    vote.scroll_into_view_if_needed()
    first.screenshot(path=out / "ballot.png")
    vote.locator(".aud-picked").filter(has_text="★").wait_for(timeout=50000)
    assert "2 votes" in vote.locator("small").inner_text()
    vote.scroll_into_view_if_needed()
    first.screenshot(path=out / "settled.png")
    for phone in phones:
        assert not phone.evaluate("sessionStorage.getItem('spectatorMicRequest')")
        assert phone.evaluate("document.documentElement.scrollWidth <= innerWidth")
    seen.touch()
    assert not errors, errors
    first.context.close()
    first.video.save_as(out / "spectator.webm")
    for phone in phones[1:]:
        phone.context.close()


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("--binary", default="build/pc/smoke")
    parser.add_argument("--out", type=Path, default=Path("build/phase3f/connected"))
    args = parser.parse_args()
    out = args.out.resolve()
    out.mkdir(parents=True, exist_ok=True)
    with tempfile.TemporaryDirectory() as temp, sync_playwright() as pw:
        root = Path(temp)
        runpy.run_path(str(Path(__file__).with_name("run-desktop-selfplay.py")))["make_fixture_songs"](root / "songs")
        (root / "data").mkdir()
        report = root / "result.json"
        link = root / "result.json.link"
        cmd = [args.binary, "--songs", str(root / "songs"), "--data", str(root / "data"),
               "--selfplay", "connected_cup", "--selfplay-mics", "2", "--selfplay-report", str(report)]
        with (out / "desktop.log").open("w") as log:
            process = subprocess.Popen(cmd, stdout=log, stderr=subprocess.STDOUT,
                                       env=dict(os.environ, SDL_AUDIODRIVER="dummy"))
            try:
                deadline = time.monotonic() + 25
                while not link.exists() or not link.stat().st_size:
                    if process.poll() is not None or time.monotonic() > deadline:
                        raise RuntimeError("No desktop companion link. See desktop.log")
                    time.sleep(.1)
                browser = pw.chromium.launch()
                exercise(browser, link.read_text(), out, root / "result.json.seen")
                browser.close()
                if process.wait(timeout=120) != 0:
                    raise RuntimeError("Desktop verification failed. See desktop.log")
                result = json.loads(report.read_text())
                assert result["passed"] and result["winner"] and result["final_screen"] == "PartyDashboard"
                (out / "result.json").write_text(json.dumps(result, indent=2))
                print(result)
            finally:
                if process.poll() is None:
                    process.terminate()
                    process.wait(timeout=10)


if __name__ == "__main__":
    main()
