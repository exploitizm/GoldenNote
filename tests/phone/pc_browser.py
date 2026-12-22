# GoldenNote - Two tabs of a real Chromium sing in the PC build.
# Copyright (C) 2026 GoldenNote contributors
# SPDX-License-Identifier: GPL-3.0-or-later
"""Real: the browser with its audio engine, pitch detection and TLS, the page, the server and
the scoring. Not real: the microphone (Chromium plays a 440 Hz tone into it), the song (one
note, no video) and the network (loopback). The scores are compared with what the notes are
worth that the pages sent. With SCREENSHOTS=<folder> it leaves a picture."""

import os
import tempfile
from pathlib import Path

from playwright.sync_api import sync_playwright

from page_tape import AFTER, BEFORE, Tape
from pc_game import Game, Sung
from test_browser import tone
from this_pc import HANG, busy, tell_when_it_fails

tell_when_it_fails()
SONG = [(500, 4500, 69)]  # as in pc_sing.hpp
DELAY = 280

with tempfile.TemporaryDirectory() as folder, sync_playwright() as playwright:
    wav = Path(folder) / "tone.wav"
    tone(wav, 440)
    browser = playwright.chromium.launch(args=[
        "--use-fake-device-for-media-stream", "--use-fake-ui-for-media-stream",
        f"--use-file-for-fake-audio-capture={wav}"])
    game = Game("build/pc/smoke")
    context = browser.new_context(ignore_https_errors=True, permissions=["microphone"],
                                  viewport={"width": 320, "height": 640})
    context.set_default_timeout(HANG * 1000)
    context.add_init_script(BEFORE)
    problems, pages = [], []
    for number in (1, 2):
        page = context.new_page()
        page.on("pageerror", lambda error: problems.append(str(error)))
        page.goto(game.links[0])
        page.evaluate(AFTER)
        page.click("#start")
        page.wait_for_function("() => document.querySelector('#note').textContent === 'A'")
        assert page.inner_text("#singer") == f"Singer {number}"
        assert page.evaluate("() => document.documentElement.scrollWidth <= 320")
        pages.append(page)
    if pictures := os.environ.get("SCREENSHOTS"):
        page.screenshot(path=f"{pictures}/tab.png")
    start = game.number() / 1000
    scores = [game.number() for _ in range(2)]
    worth = []
    for page, score in zip(pages, scores):
        sung = Sung()
        tape = Tape(page)
        tape.check_page()
        for batch in tape.batches:
            sung.add([(time + batch["offset"], hz) for time, hz, _ in batch["notes"]],
                     batch["left"] + batch["offset"])
        worth.append(round(sung.check(score, SONG, start, DELAY)))
    print("Chromium scores", *scores, "worth", *worth)
    # Below that the browser had hardly any sound to send, and nothing was tested.
    assert min(worth) > 3000 and not problems, (worth, problems, busy())
    game.process.kill()
    browser.close()
