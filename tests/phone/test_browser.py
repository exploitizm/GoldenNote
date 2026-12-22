# GoldenNote - Phone Host: the page in a real Chromium against the real server program.
# Copyright (C) 2026 GoldenNote contributors
# SPDX-License-Identifier: GPL-3.0-or-later
"""Needs `pip install playwright` and `playwright install chromium-headless-shell`. The browser,
its audio engine, TLS and the server are real; the microphone is Chromium's fake one playing a
tone made here. Not an iPhone: that is what the console test is for. With SCREENSHOTS=<folder>
it leaves pictures of the page there."""

import math
import os
import struct
import tempfile
import time
import unittest
import wave
from pathlib import Path

from playwright.sync_api import sync_playwright

from page_tape import AFTER, BEFORE, Tape, true_offset
from test_server import Server
from this_pc import HANG, HOME, console_ms, in_time, main, watch

HZ = 311.13  # D sharp 4


def tone(path, hz=HZ):
    with wave.open(str(path), "wb") as out:
        out.setparams((1, 2, 48000, 0, "NONE", ""))
        # A whole number of periods in the file, so that it repeats without a click.
        count = round(48000 * round(hz) / hz)
        out.writeframes(b"".join(struct.pack("<h", int(9000 * math.sin(2 * math.pi * hz * i / 48000)))
                                 for i in range(count)))


class BrowserCase(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.folder = tempfile.TemporaryDirectory()
        wav = Path(cls.folder.name) / "tone.wav"
        tone(wav)
        cls.playwright = sync_playwright().start()
        cls.browser = cls.playwright.chromium.launch(args=[
            "--use-fake-device-for-media-stream", "--use-fake-ui-for-media-stream",
            f"--use-file-for-fake-audio-capture={wav}"])

    @classmethod
    def tearDownClass(cls):
        cls.browser.close()
        cls.playwright.stop()
        cls.folder.cleanup()

    def setUp(self):
        self.server = Server()
        self.addCleanup(self.server.quit)

    def open(self, link=None, accept=True, script=None):
        context = self.browser.new_context(ignore_https_errors=accept,
                                           viewport={"width": 390, "height": 664},
                                           permissions=["microphone"])
        self.addCleanup(context.close)
        context.set_default_timeout(HANG * 1000)
        page = context.new_page()
        page.problems = []
        page.on("pageerror", lambda error: page.problems.append(str(error)))
        page.on("console", lambda line: line.type == "error" and page.problems.append(line.text))
        if script:
            page.add_init_script(script)
        page.goto(link or self.server.link)
        return page

    def wait(self, page, text):
        page.wait_for_function("t => document.getElementById('status').textContent.includes(t)",
                               arg=text)

    def shot(self, page, name):
        if folder := os.environ.get("SCREENSHOTS"):
            page.screenshot(path=f"{folder}/{name}.png")

    def sing(self, page):
        self.wait(page, "Tap the button")
        page.click("#start")
        self.wait(page, "Sing!")

    def check_notes(self, since=0, at_least=40):
        """So many right notes come, and most of those with a pitch are right."""
        def voiced():
            return [n[2] for n in self.server.notes[since:] if n[0] == 0 and n[2]]
        self.server.wait_for(lambda: sum(abs(hz - HZ) < 1.5 for hz in voiced()) >= at_least)
        hz = sorted(voiced())
        self.assertAlmostEqual(hz[len(hz) // 2], HZ, delta=1.5)

    def test_warning_comes_first(self):
        with self.assertRaisesRegex(Exception, "ERR_CERT_AUTHORITY_INVALID"):
            self.open(accept=False)
        self.server.wait_status(lambda s: s["warnings"] >= 1)

    def test_singing(self):
        """Everything the page heard arrives once, in order and with the right times."""
        page = self.open(script=BEFORE)
        page.evaluate(AFTER)
        self.wait(page, "Tap the button")
        self.shot(page, "connected")
        start = console_ms()
        self.sing(page)
        self.assertEqual(page.inner_text("#singer"), "Singer 1")
        page.wait_for_function("() => document.getElementById('note').textContent === 'D♯'")
        self.shot(page, "singing")
        self.server.wait_status(lambda s: s["phones"][0]["syncs"] >= 2)  # every ten seconds
        self.check_notes(at_least=300)
        offset, unsure = true_offset(page)
        tape = Tape(page)
        gave_up = tape.check_page()
        notes, backwards = tape.arriving()
        phone = self.server.wait_status(
            lambda s: s["phones"][0]["batches"] == len(tape.batches))["phones"][0]
        self.server.wait_for(lambda: len(self.server.notes) >= len(notes))
        print("\nChromium:", phone, "\nthe page gave up", gave_up, "of", len(tape.heard),
              "notes, the busy PC let", backwards, "run backwards")
        self.assertEqual((phone["lost"], phone["late"], phone["wrong_time"], phone["by_post"]),
                         (0, 0, 0, 0))
        self.assertEqual((phone["frames"], phone["backwards"], len(self.server.notes)),
                         (len(notes), backwards, len(notes)))
        for got, sent in zip(self.server.notes, notes):
            self.assertAlmostEqual(got[1], sent[0], delta=.01)
            self.assertAlmostEqual(got[2], sent[1], delta=.02)
            self.assertAlmostEqual(got[3], sent[2], delta=.11)
        # The PS5's clock: wrong by at most half the round trip of the best of seven questions.
        for batch in tape.batches:
            self.assertLess(abs(batch["offset"] - offset), batch["rtt"] / 2 + unsure + .5)
        # Batches leave every 50 ms, and are soon there.
        gaps = sorted(b["left"] - a["left"] for a, b in zip(tape.batches, tape.batches[1:]))
        self.assertLess(gaps[len(gaps) // 2], 75)
        left = tape.ages()[len(tape.ages()) * 95 // 100]
        self.assertLess(phone["delay95"], left + 30 + 4 * watch.worst(start),
                        f"95 % had left after {left:.0f} ms")
        self.assertEqual(page.problems, [])

    def test_two_phones_and_reload(self):
        first, second = self.open(), self.open()
        self.sing(first)
        self.sing(second)
        self.assertEqual({first.inner_text("#singer"), second.inner_text("#singer")},
                         {"Singer 1", "Singer 2"})
        number = first.inner_text("#singer")
        first.reload()
        self.sing(first)
        self.assertEqual(first.inner_text("#singer"), number)
        self.shot(second, "second")

    def test_new_singers_show_at_once(self):
        first, second = self.open(), self.open()
        self.sing(first)
        self.sing(second)
        for page in (first, second):
            # Every time the light goes on, and in which colour. It is over after 1.6 s, which a
            # test on a busy PC can miss.
            page.evaluate("""() => {
                window.lights = [];
                document.addEventListener("animationstart", ({target}) => lights.push(
                    [document.getElementById("singer").textContent,
                     getComputedStyle(target).backgroundColor]));
            }""")

        def expect(page, singer, color, since):
            number = page.lights = getattr(page, "lights", 0) + 1
            page.wait_for_function("([n]) => lights.length >= n", arg=[number], polling=10)
            took = in_time(since, 700, singer, wakings=10)
            self.assertEqual(page.evaluate("() => lights").pop(), [singer, color])
            self.assertEqual(page.inner_text("#singer"), singer)
            return took
        blue, red, green, gold = ("rgb(61, 139, 255)", "rgb(255, 61, 90)", "rgb(61, 220, 132)",
                                  "rgb(255, 208, 10)")
        start = console_ms()
        self.server.say("assign 0 2\nassign 1 1")
        took = [expect(first, "Singer 2", red, start), expect(second, "Singer 1", blue, start)]
        self.shot(second, "lights-up")
        print(f"\nTwo tabs swapped after {took[0]:.0f} and {took[1]:.0f} ms")
        self.assertEqual([p.inner_text("#phone") for p in (first, second)],
                         ["This is Phone 1", "This is Phone 2"])
        start = console_ms()
        self.server.say("assign 1 -1")
        expect(second, "Not singing", gold, start)
        self.wait(second, "under Microphones")
        time.sleep(2)
        self.shot(second, "not-singing")
        self.server.say("assign 1 3")
        expect(second, "Singer 3", green, console_ms())
        self.wait(second, "Sing!")
        # Nothing new for the first one meanwhile, so it stayed dark.
        self.assertEqual(first.evaluate("() => lights"), [["Singer 2", red]])
        # A delay is kept by the phone, until it is told to forget it.
        self.server.say("save 0 291")
        first.wait_for_function("() => localStorage.micDelay === '291'")
        self.server.say("save 0 -2")
        first.wait_for_function("() => localStorage.micDelay === undefined")
        self.assertEqual(first.problems + second.problems, [])

    def test_server_away_for_a_while(self):
        page = self.open()
        self.sing(page)
        self.server.say("address none 0")  # nothing can connect, but this connection lives on
        self.check_notes()
        self.server.say("stall 7000")  # and now nobody answers
        self.wait(page, "Looking for the PS5")
        self.shot(page, "looking")
        self.server.say(f"address {HOME} 8")
        self.wait(page, "Sing!")
        self.check_notes(since=len(self.server.notes))

    def test_after_a_restart_the_code_is_old(self):
        page = self.open()
        self.sing(page)
        self.server.say("stop")
        self.wait(page, "Looking for the PS5")
        self.server.say("start")
        self.wait(page, "Scan the code on the TV again")
        self.shot(page, "old-code")

    def test_without_websocket(self):
        page = self.open(script="window.WebSocket = class { constructor() { throw Error('no'); } }")
        self.sing(page)
        self.check_notes(at_least=160)
        phone = self.server.status()["phones"][0]
        self.assertEqual((phone["by_post"], phone["lost"]), (1, 0))

    def test_locked_and_unlocked(self):
        page = self.open(script="""
            let hidden = false;
            Object.defineProperty(document, "hidden", {get: () => hidden});
            window.setHidden = value => {
                hidden = value;
                document.dispatchEvent(new Event("visibilitychange"));
            };""")
        self.sing(page)
        page.evaluate("setHidden(true)")
        # What a phone does in the meantime: the microphone ends and the connection dies.
        page.evaluate("stream.getTracks().forEach(t => t.stop()); context.suspend(); socket.close()")
        time.sleep(7)
        since = len(self.server.notes)
        page.evaluate("setHidden(false)")
        self.wait(page, "Sing!")
        self.check_notes(since=since)
        self.assertEqual(page.inner_text("#singer"), "Singer 1")

    def test_wrong_links(self):
        for link in (self.server.origin + "/", self.server.link[:-8] + "AAAAAAAA"):
            page = self.open(link)
            self.wait(page, "Scan the code on the TV again")
            self.assertFalse(page.is_visible("#start"))

    def test_link_typed_in_small_letters(self):
        page = self.open(self.server.link.lower())
        self.wait(page, "Tap the button")

    def test_no_microphone(self):
        page = self.open(script="""navigator.mediaDevices.getUserMedia =
            () => Promise.reject(new DOMException("", "NotAllowedError"));""")
        self.wait(page, "Tap the button")
        page.click("#start")
        self.wait(page, "not allowed")
        time.sleep(1.2)
        self.assertIn("not allowed", page.inner_text("#status"))
        self.assertTrue(page.is_visible("#start"))


if __name__ == "__main__":
    main()
