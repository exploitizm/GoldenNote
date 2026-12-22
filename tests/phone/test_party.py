# GoldenNote - Local party companion, including pitch capture while browsing.
# Copyright (C) 2026 GoldenNote contributors
# SPDX-License-Identifier: GPL-3.0-or-later
import concurrent.futures
import http.client
import json
import unittest

import test_browser
import test_server

test_server.PROGRAM = test_server.ROOT / "build/tests/party_host"


class Companion(test_browser.BrowserCase):
    def test_party(self):
        page = self.open(self.server.link + "#party")
        page.set_default_timeout(8000)
        page.get_by_text("Join party").wait_for()
        for w, h in [(320, 568), (390, 844)]:
            page.set_viewport_size({"width": w, "height": h})
            self.shot(page, f"join-{w}")
        page.get_by_label("Your name").fill("Jamie")
        page.get_by_text("Join party").click()
        page.get_by_text("Now playing").wait_for()
        self.assertEqual(len(self.server.notes), 0)
        self.assertFalse(any(phone["used"] for phone in self.server.status()["phones"]))
        self.shot(page, "now")
        page.get_by_text("Browse", exact=True).click()
        page.get_by_label("Title or artist").fill("cafe")
        page.wait_for_timeout(500)
        page.get_by_text("45 matches").wait_for()
        self.shot(page, "browse")
        for w, h in [(844, 390), (320, 568), (390, 844)]:
            page.set_viewport_size({"width": w, "height": h})
            self.assertTrue(page.evaluate("document.documentElement.scrollWidth<=innerWidth"))
            self.shot(page, f"browse-{w}")
        page.get_by_text("Next page").click()
        page.get_by_text("Previous").wait_for()
        self.server.say("approval")
        page.locator(".card summary").first.click()
        page.get_by_text("Request song").first.click()
        page.locator(".card small").filter(has_text="Awaiting approval").wait_for()
        self.server.say("approve")
        page.locator(".card small").filter(has_text="Up next").wait_for()
        self.shot(page, "queue")
        page.reload()
        page.get_by_text("Now playing").wait_for()
        page.get_by_text("Scores", exact=True).click()
        page.get_by_text("#1", exact=False).first.wait_for()
        self.shot(page, "scores")
        page.get_by_text("Mic", exact=True).click()
        self.sing(page)
        page.wait_for_timeout(1800)
        self.shot(page, "mic")
        page.get_by_text("Browse", exact=True).click()
        page.get_by_text("45 matches").wait_for()
        self.check_notes(len(self.server.notes))
        self.server.say("end")
        page.get_by_text("Party finished").wait_for()
        self.assertFalse(page.problems)

    def test_games(self):
        page = self.open(self.server.link + "#party")
        page.set_default_timeout(8000)
        page.set_viewport_size({"width": 390, "height": 844})
        # Chromium here has no motor: count the calls instead.
        page.evaluate("window.buzzed = 0; navigator.vibrate = () => ++window.buzzed")
        page.get_by_label("Your name").fill("Jamie")
        page.get_by_text("Join party").click()
        page.get_by_text("Now playing").wait_for()
        self.assertEqual(page.locator(".game").count(), 0)
        self.server.say("people")

        def fits(name):
            for w, h in [(320, 568), (390, 844), (844, 390)]:
                page.set_viewport_size({"width": w, "height": h})
                self.assertTrue(page.evaluate("document.documentElement.scrollWidth<=innerWidth"))
                self.shot(page, f"{name}-{w}")
            page.set_viewport_size({"width": 390, "height": 844})

        # Whoever sings next is told in words, whatever tab is open.
        self.server.say("game pass")
        page.get_by_text("Pass the Mic").first.wait_for()
        self.server.say("song")
        page.locator(".game").get_by_text("Paper Lanterns", exact=False).wait_for()
        self.server.say("sing")
        self.server.say("at 0.5")
        page.get_by_text("Your turn. Sing!", exact=False).wait_for()
        self.assertGreaterEqual(page.evaluate("window.buzzed"), 1)
        fits("game-pass-sing")
        # Singing with this phone goes on while the game's news come in.
        page.get_by_text("Mic", exact=True).click()
        self.sing(page)
        before = len(self.server.notes)
        for at in (6, 14, 22, 30, 36):
            self.server.say(f"at {at}")
            page.wait_for_timeout(700)
        page.locator(".turn").wait_for(state="hidden")  # somebody else has the microphone
        self.check_notes(before)
        self.assertGreater(len(self.server.notes) - before, 200)
        page.get_by_text("Now", exact=True).click()
        self.server.say("stopsong")

        self.server.say("game battle")
        page.get_by_text("Electric Blue").wait_for()
        self.assertEqual(page.locator(".teams .card").count(), 2)
        page.get_by_text("Your team").wait_for()
        fits("game-battle")

        self.server.say("game king")
        self.server.say("song")
        page.get_by_text("You're up next. Get ready!").first.wait_for()
        self.server.say("settle")
        page.get_by_text("in a row", exact=False).wait_for()
        fits("game-king")

        self.server.say("game last")
        self.server.say("song")
        self.server.say("settle")
        page.get_by_text("Great performance", exact=False).or_(
            page.get_by_text("Still in the running!")).wait_for()
        fits("game-last")
        # The same singer after a reload, and an open card stays open through updates.
        page.reload()
        page.get_by_text("Last Singer Standing").wait_for()
        page.locator("summary").get_by_text("Rules").click()
        self.server.say("advance")
        page.get_by_text("Round 2", exact=False).wait_for()
        self.assertTrue(page.evaluate("document.querySelector('details').open"))
        page.get_by_text("Profile", exact=True).click()
        page.get_by_text("Vibrate before my turn", exact=False).click()
        page.get_by_text("my turn:  off", exact=False).wait_for()
        # Cooperative gameplay -> completed results (A2): objectives & awards persist after teardown
        page.get_by_text("Now", exact=True).click()
        self.server.say("game save_show")
        self.server.say("song")
        self.server.say("sing")
        page.get_by_text("Save the Show").first.wait_for()
        page.get_by_text("Keep the Show Alive", exact=False).wait_for()
        self.server.say("coop_complete")
        page.get_by_text("Team Rating: Gold", exact=False).wait_for()
        page.get_by_text("Keep the Show Alive", exact=False).wait_for()
        page.get_by_text("Crowd Champions", exact=False).wait_for()
        page.get_by_text("Your accuracy: 88%", exact=False).wait_for()
        fits("game-coop-results")
        # Reloading the phone page still preserves completed cooperative results!
        page.reload()
        page.get_by_text("Team Rating: Gold", exact=False).wait_for()
        page.get_by_text("Crowd Champions", exact=False).wait_for()
        # Phase 3D Championship dashboard -> completed championship results on phone
        self.server.say("champ_start")
        page.get_by_text("Friday Decathlon").wait_for()
        page.get_by_text("Your rank:", exact=False).wait_for()
        fits("champ-live")
        self.server.say("champ_finish")
        page.get_by_text("Champion:", exact=False).wait_for()
        page.locator(".championship").get_by_text("Awards:", exact=False).wait_for()
        fits("champ-finished")
        # With the party the game is over too.
        self.server.say("end")
        page.get_by_text("Party finished").wait_for()
        self.assertFalse(page.problems)

    def test_sixteen(self):
        origin = self.server.link.split("/?")[0]

        def call(n, op="join", **data):
            conn = http.client.HTTPSConnection(
                origin[8:],
                source_address=(test_server.NET + str(10 + n), 0),
                context=test_server.context(),
            )
            try:
                body = {
                    "v": 1,
                    "op": op,
                    "token": f"{n:032x}",
                    "session": 1,
                    "name": f"Guest {n}",
                    **data,
                }
                conn.request(
                    "POST",
                    "/party?c=" + self.server.code,
                    json.dumps(body),
                    {"Origin": origin, "Content-Type": "application/json"},
                )
                return json.loads(conn.getresponse().read())
            finally:
                conn.close()

        with concurrent.futures.ThreadPoolExecutor(16) as pool:
            players = list(pool.map(call, range(16)))
            self.assertEqual(len({p["me"] for p in players}), 16)
        self.assertEqual(call(0)["me"], players[0]["me"])
        song = call(0, "search")["songs"][1][0]
        self.server.say("approval")
        entry = call(0, "request", seq=1, song=song)["queue"][0]
        call(1, "withdraw", seq=1, id=entry["id"])
        self.assertEqual(call(0, "poll")["queue"][0]["id"], entry["id"])
        self.assertEqual(len(call(0, "request", seq=1, song=song)["queue"]), 1)
        self.assertIn("error", call(0, "request", seq=2, session=99, song=song))
        self.assertIn("error", call(0, "poll", v=2))
        call(1, "approve", seq=2, id=entry["id"])
        self.assertTrue(call(0, "poll")["queue"][0]["pending"])
        self.server.say("approve")
        self.server.status()
        for seq in (3, 4):
            self.assertEqual(call(1, "vote", seq=seq, id=entry["id"])["queue"][0]["votes"], 1)
        self.assertEqual(call(1, "poll")["queue"][0]["votes"], 1)
        self.server.say("perform")
        self.server.status()
        songs = call(0, "search")["songs"]

        def request(n):
            return call(n, "request", seq=6, song=songs[n + 2][0])

        with concurrent.futures.ThreadPoolExecutor(16) as pool:
            responses = list(pool.map(request, range(16)))
        for response in responses:
            self.assertEqual(response["now"]["id"], entry["id"])
            self.assertEqual(len(response["queue"]), 1)
            self.assertTrue(response["queue"][0]["mine"])
            self.assertTrue(response["queue"][0]["pending"])
        self.server.say("approve")
        self.server.status()
        state = call(0, "poll")
        self.assertEqual(state["now"]["id"], entry["id"])
        self.assertEqual(len({item["id"] for item in state["queue"]}), 16)
        self.server.say("end")
        self.server.status()
        self.assertIn("error", call(0, "request", seq=7, song=song))

    def test_audience_phase3e(self):
        # Independent browser contexts: one singer + one spectator (no mic permission dialog)
        singer = self.open(self.server.link + "#party")
        singer.set_default_timeout(8000)
        singer.set_viewport_size({"width": 390, "height": 844})
        singer.get_by_label("Your name").fill("Alice")
        singer.get_by_text("Join party").click()
        singer.get_by_text("Now playing").wait_for()

        spec = self.open(self.server.link + "#party")
        spec.set_default_timeout(8000)
        spec.set_viewport_size({"width": 390, "height": 844})
        spec.get_by_label("Your name").fill("SpecSam")
        spec.get_by_label("Join as").select_option("3")  # Spectator
        spec.get_by_text("Join party").click()
        spec.get_by_text("Now playing").wait_for()
        # Spectator must NOT trigger microphone capture
        self.assertFalse(any(phone["used"] for phone in self.server.status()["phones"]))

        self.server.say("people")
        self.server.say("aud_on")
        spec.locator(".aud-bar").wait_for()
        self.shot(spec, "aud-reactions")

        # Live reactions -> Audience Buzz appears
        spec.locator(".aud-react").first.click()
        spec.get_by_text("Audience Buzz", exact=False).wait_for()

        # Favourite singer poll: Alice cannot self-vote, SpecSam can vote & change before close
        self.server.say("aud_poll_fav")
        spec.get_by_text("Favourite singer tonight?").wait_for()
        singer.get_by_text("Favourite singer tonight?").wait_for()
        # Privacy: Alice's own option is disabled as "(not eligible)"
        singer.get_by_text("(not eligible)", exact=False).wait_for()
        spec.locator(".aud-opt").first.click()
        spec.locator(".aud-opt.aud-picked").wait_for()
        self.shot(spec, "aud-poll")
        # Refresh preserves spectator identity & ballot in same server session
        spec.reload()
        spec.locator(".aud-opt.aud-picked").wait_for()
        self.server.say("aud_poll_settle")
        spec.get_by_text("SETTLED", exact=False).wait_for()

        # Prediction game: pick before lock, lock prevents edits, settle updates leaderboard
        self.server.say("aud_pred")
        spec.get_by_text("Who wins this duel?").wait_for()
        spec.locator(".aud-poll").last.locator(".aud-opt").first.click()
        spec.locator(".aud-poll").last.locator(".aud-opt.aud-picked").wait_for()
        self.server.say("aud_pred_lock")
        spec.get_by_text("Prediction  ·  LOCKED").wait_for()
        self.server.say("aud_pred_settle")
        spec.get_by_text("Spectator Prediction Leaderboard").wait_for()
        self.shot(spec, "aud-prediction")

        # Role switch on Profile tab without mic prompt
        spec.get_by_text("Profile", exact=True).click()
        spec.get_by_text("Switch to Singer").click()
        spec.get_by_text("Singer mode", exact=False).first.wait_for()
        spec.get_by_text("Switch to Spectator").click()
        spec.get_by_text("Spectator mode", exact=False).first.wait_for()

        # Quiet mode hides energy bar
        spec.get_by_text("Now", exact=True).click()
        self.server.say("aud_quiet")
        spec.get_by_text("Quiet mode", exact=False).wait_for()
        self.assertFalse(singer.problems)
        self.assertFalse(spec.problems)


if __name__ == "__main__":
    unittest.main(defaultTest=["Companion.test_party", "Companion.test_sixteen",
                                   "Companion.test_games",
                                   "Companion.test_audience_phase3e"], verbosity=2)
