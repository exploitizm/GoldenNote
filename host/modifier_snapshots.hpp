// GoldenNote - End-to-end Phase 3B modifier verification and visual snapshot suite.
// Copyright (C) 2026 GoldenNote contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// Drives the real App through Song Setup, Challenges, Karaoke, Results and Party Games
// with simulated microphones and video, verifying navigation, lyric masking, Mystery Song,
// competitive scoring, standard record protection, and challenge persistence.

#pragma once
#include "app/app.hpp"
#include "app/screens.hpp"
#include "crowd_snapshots.hpp"
#include "game_snapshots.hpp"
#include "results_snapshots.hpp"

#include <cstdio>
#include <cstdlib>
#include <string>

namespace hui::host
{

inline bool run_phase3b_snapshots(app::App &app, gfx::TextureHost &textures, auto capture,
                                  const std::string &clips_dir = {})
{
    using namespace app;
    using namespace app::mods;
    bool ok = true;
    const auto expect = [&](bool cond, const char *what)
    {
        if (!cond)
            std::fprintf(stderr, "Phase3B E2E FAILED: %s\n", what);
        ok &= cond;
    };

    Crowd crowd(app, textures);
    crowd.picture("dark");
    auto &c = crowd.context();
    auto &video = crowd.video;

    const auto on = [&](std::size_t scr) { return app.current_screen() == scr; };
    const auto tick = [&](Direction nav = Direction::none, std::uint32_t btn = 0)
    { crowd.tick(nav, btn); };
    const auto confirm = [&] { crowd.press(Action::confirm); };
    const auto back = [&] { crowd.press(Action::back); };
    const auto snap = [&](const std::string &name) { capture(app, "phase3b-" + name); };
    const auto clip_frame = [&](const std::string &clip, int frame_idx)
    {
        if (clips_dir.empty())
            return;
        char buf[64];
        std::snprintf(buf, sizeof(buf), "%04d", frame_idx);
        capture(app, "../phase3b/clips/" + clip + "/frame_" + buf);
    };
    const auto chart_bytes = [&](const std::string &id)
    {
        std::string bytes;
        if (c.songs)
            c.songs->read_chart(id, bytes);
        return bytes;
    };
    const auto setup_phones = [&](int count)
    {
        for (int i = 0; i < 4; ++i)
        {
            if (i < count)
            {
                if (!crowd.status.phones[i].used)
                    crowd.join(i);
                crowd.connect(i, true);
            }
            else if (crowd.status.phones[i].used)
            {
                crowd.connect(i, false);
            }
        }
        crowd.wait(2);
    };
    const auto good_singer = [](int, double) -> std::optional<double> { return 0.0; };

    // Prepare in-memory HighScores so standard record protection is verifiable.
    ::karaoke::MemoryFileSystem memfs;
    c.high_scores.load(memfs, "/phase3b_test");
    c.modifiers.clear();
    c.party.state.modifiers.clear();
    c.challenge_presets = {};
    c.settings.difficulty = ::karaoke::Difficulty::Normal;
    c.settings.reduced_motion = true;

    const auto lib = app.song_library().library();
    expect(lib && !lib->songs().empty(), "song library loaded");
    if (!lib || lib->songs().empty())
        return false;
    c.song_id = lib->songs().front().id;
    c.parts = {Part{true, 0, ::karaoke::Difficulty::Normal}, Part{false}};
    setup_phones(1);

    // 1. Navigate to Song Setup and record a baseline standard personal best.
    app.show(kSongSetupScreen);
    crowd.wait(10);
    expect(on(kSongSetupScreen), "entered song setup");

    crowd.follow(chart_bytes(c.song_id), c.parts, good_singer);
    confirm();
    expect(on(kKaraokeScreen), "started baseline karaoke");
    video.state = Playback::ready;
    for (int i = 0; i < 6500 && on(kKaraokeScreen); ++i)
        tick();
    expect(on(kResultsScreen), "baseline reached results");
    expect(!c.results.challenge_mode, "baseline is not challenge mode");
    const auto *baseline_pb = c.high_scores.find(c.song_id, c.parts[0]);
    expect(baseline_pb != nullptr && baseline_pb->score > 0, "baseline standard PB recorded");
    const int baseline_score = baseline_pb ? baseline_pb->score : 0;

    // 2. Return to Song Setup -> open Challenges via L1 (Action::page_prev).
    app.show(kSongSetupScreen);
    crowd.wait(6);
    const std::string saved_song_id = c.song_id;
    crowd.press(Action::page_prev);
    crowd.wait(6);
    expect(on(kChallengesScreen), "L1 from Song Setup opened Challenges");
    snap("challenges-grid");

    // 3. Test Challenges UI: enable Blind Karaoke (card 0), move right to card 1 (no trap!),
    //    move down to card 4, left to Combo Rush (card 3), enable it, open Options, switch Presets.
    confirm();              // Toggle Blind Karaoke ON (card 0)
    tick(Direction::right); // Must move to card 1 (Disappearing Notes)
    tick(Direction::down);  // Card 4 (Mystery)
    tick(Direction::left);  // Card 3 (Combo Rush)
    confirm();              // Toggle Combo Rush ON
    crowd.wait(4);
    snap("challenges-configured");

    // Jump to Options strip (Action::west), adjust option, return to grid.
    crowd.press(Action::west);
    confirm();
    crowd.press(Action::west);

    // Switch to Presets tab via R1 (Action::page_next).
    crowd.press(Action::page_next);
    crowd.wait(4);
    snap("challenges-presets");

    // Test Cancel (Back) leaves c.modifiers untouched.
    back();
    crowd.wait(4);
    expect(on(kSongSetupScreen), "Cancel returned to Song Setup");
    expect(!c.modifiers.any(), "Cancel did not apply draft modifiers");
    expect(c.song_id == saved_song_id, "Song Setup preserved song selection after Cancel");

    // 4. Re-open Challenges, enable Blind Karaoke (Normal) + Combo Rush, Save Preset, and Apply.
    crowd.press(Action::page_prev);
    expect(on(kChallengesScreen), "re-opened Challenges");
    confirm();              // Blind ON
    tick(Direction::down);  // Combo Rush (card 3)
    confirm();              // Combo Rush ON
    tick(Direction::down);  // card 6
    tick(Direction::down);  // options strip
    tick(Direction::down);  // bottom bar (bar_focus == 2: Apply)
    tick(Direction::right); // bar_focus == 3: Save preset
    confirm();              // Save custom preset
    expect(!c.challenge_presets.custom_presets.empty(), "custom preset saved");
    tick(Direction::left); // bar_focus == 2: Apply
    confirm();             // Apply challenges
    crowd.wait(6);
    expect(on(kSongSetupScreen), "Apply returned to Song Setup");
    expect(c.modifiers.has(ModifierId::blind) && c.modifiers.has(ModifierId::combo_rush),
           "applied Blind + Combo Rush");
    snap("setup-with-challenges");

    // 5. Begin modified gameplay and capture Blind + Combo Rush + clip frames.
    crowd.follow(chart_bytes(c.song_id), c.parts, good_singer);
    confirm();
    expect(on(kKaraokeScreen), "started modified karaoke");
    video.state = Playback::ready;
    bool captured_blind = false;
    int clip_n = 0;
    for (int i = 0; i < 6500 && on(kKaraokeScreen); ++i)
    {
        tick();
        if (!captured_blind && video.clock_s >= 7.5)
        {
            captured_blind = true;
            snap("gameplay-blind-combo");
        }
        if (video.clock_s >= 5.5 && clip_n < 45 && (i % 4 == 0))
            clip_frame("blind_combo", clip_n++);
    }
    expect(on(kResultsScreen), "modified karaoke reached Results");
    expect(c.results.challenge_mode, "ResultsScreen shows challenge_mode");
    expect(!c.results.singers.empty() && c.results.singers[0].challenge_score > 0,
           "challenge score computed");
    expect(!c.challenge_presets.records.empty(), "challenge record saved to PresetStore");
    const auto *after_pb = c.high_scores.find(c.song_id, c.parts[0]);
    expect(after_pb != nullptr && after_pb->score == baseline_score,
           "standard personal best protected during modified karaoke");
    crowd.wait(20);
    snap("results-challenge");

    // 6. Verify returning to normal karaoke clears modifiers via Clear all -> Apply.
    app.show(kSongSetupScreen);
    crowd.press(Action::page_prev);
    expect(on(kChallengesScreen), "opened Challenges to clear");
    tick(Direction::down);
    tick(Direction::down);
    tick(Direction::down); // options strip
    tick(Direction::down); // bottom bar (bar_focus == 2)
    tick(Direction::left); // bar_focus == 1 (Cancel)
    tick(Direction::left); // bar_focus == 0 (Clear all)
    confirm();
    tick(Direction::right);
    tick(Direction::right); // bar_focus == 2 (Continue classic)
    confirm();
    expect(on(kSongSetupScreen), "returned to Song Setup after Clear all");
    expect(!c.modifiers.any(), "modifiers cleared cleanly");

    // 7. Helper to capture mid-song gameplay snapshots for every modifier & layout.
    auto capture_mod_gameplay = [&](const ModifierConfig &cfg, const std::string &name,
                                    double target_s, int singers = 1, bool duet = false)
    {
        c.modifiers = cfg;
        if (duet)
        {
            for (const auto &s : lib->songs())
                if (s.duet)
                {
                    c.song_id = s.id;
                    break;
                }
            c.parts = {Part{true, 0, ::karaoke::Difficulty::Normal},
                       Part{true, 1, ::karaoke::Difficulty::Normal}};
            setup_phones(2);
        }
        else if (singers == 4)
        {
            c.song_id = lib->songs().front().id;
            for (int k = 0; k < 4; ++k)
                c.parts[std::size_t(k)] = Part{true, 0, ::karaoke::Difficulty::Normal};
            setup_phones(4);
        }
        else
        {
            c.song_id = lib->songs().front().id;
            c.parts = {Part{true, 0, ::karaoke::Difficulty::Normal}, Part{false}};
            setup_phones(1);
        }
        crowd.follow(chart_bytes(c.song_id), c.parts, [](int slot, double) -> std::optional<double>
                     { return slot == 0 ? 0.0 : 0.4; });
        app.show(kKaraokeScreen);
        video.state = Playback::ready;
        video.clock_s = 0.0;
        for (int i = 0; i < 4000 && on(kKaraokeScreen) && video.clock_s < target_s; ++i)
            tick();
        snap(name);
        app.show(kHomeScreen);
    };

    {
        ModifierConfig m;
        m.set(ModifierId::blind, true);
        m.blind.difficulty = int(Diff::expert);
        capture_mod_gameplay(m, "gameplay-blind-expert", 8.0);
    }
    {
        ModifierConfig m;
        m.set(ModifierId::blind, true);
        m.blind.difficulty = int(Diff::normal);
        capture_mod_gameplay(m, "gameplay-blind-duet", 8.0, 2, true);
    }
    {
        ModifierConfig m;
        m.set(ModifierId::disappearing, true);
        m.disappearing.difficulty = int(Diff::expert);
        m.disappearing.show_live_trail = false;
        capture_mod_gameplay(m, "gameplay-disappearing-hidden", 8.0);
    }
    {
        ModifierConfig m;
        m.set(ModifierId::sudden_death, true);
        m.sudden_death.lives = 3;
        capture_mod_gameplay(m, "gameplay-sudden-death", 8.5);
    }
    {
        ModifierConfig m;
        m.set(ModifierId::golden_fever, true);
        m.golden_fever.periods = 3;
        m.golden_fever.duration_s = 14;
        capture_mod_gameplay(m, "gameplay-golden-fever", 11.0);
    }
    {
        ModifierConfig m;
        m.set(ModifierId::memory_lane, true);
        m.memory_lane.difficulty = int(Diff::normal);
        capture_mod_gameplay(m, "gameplay-memory-preview", 2.8);
        capture_mod_gameplay(m, "gameplay-memory-hidden", 6.0);
    }
    {
        ModifierConfig m;
        m.set(ModifierId::perfect, true);
        m.perfect.difficulty = int(Diff::hard);
        capture_mod_gameplay(m, "gameplay-perfect", 8.5);
    }
    {
        ModifierConfig m;
        m.set(ModifierId::chaos, true);
        m.chaos.intensity = int(ChaosIntensity::extreme);
        capture_mod_gameplay(m, "gameplay-chaos", 12.0);
    }
    {
        ModifierConfig m;
        m.set(ModifierId::combo_rush, true);
        m.set(ModifierId::sudden_death, true);
        capture_mod_gameplay(m, "gameplay-4player-crowd", 8.5, 4, false);
    }

    // 8. Mystery Song end-to-end flow: hidden setup -> progressive clues -> reveal + clip.
    {
        ModifierConfig m;
        m.set(ModifierId::mystery, true);
        m.mystery.reveal = int(MysteryReveal::classic);
        m.mystery.reveal_s = 4;
        c.modifiers = m;
        c.mystery_revealed = false;
        c.mystery_song_id.clear();
        c.parts = {Part{true, 0, ::karaoke::Difficulty::Normal}, Part{false}};
        setup_phones(1);
        app.show(kSongSetupScreen);
        crowd.wait(6);
        expect(!c.mystery_revealed, "Mystery Song hidden on Song Setup");
        snap("setup-mystery-hidden");

        confirm(); // Start -> enters Karaoke with Mystery reveal overlay
        expect(on(kKaraokeScreen), "Mystery Song entered Karaoke");
        video.state = Playback::ready;
        int mclip = 0;
        for (int i = 0; i < 180; ++i)
        {
            tick();
            if (i == 90)
                snap("gameplay-mystery-clues");
            if (i % 6 == 0 && mclip < 30)
                clip_frame("mystery_reveal", mclip++);
        }
        for (int i = 0; i < 120; ++i)
        {
            tick();
            if (i == 80)
                snap("gameplay-mystery-revealed");
            if (i % 6 == 0 && mclip < 45)
                clip_frame("mystery_reveal", mclip++);
        }
        expect(c.mystery_revealed, "Mystery Song transitioned to revealed");
        app.show(kHomeScreen);
    }

    // 9. Phase 3A Competitive Mode integration: GamesScreen -> Challenges -> Golden Duel ->
    // Results.
    {
        auto &s = c.party.state;
        s.begin();
        const int p1 = s.create("Alex", true);
        const int p2 = s.create("Jamie", true);
        s.modifiers.clear();
        c.modifiers.clear();
        auto &draft = c.party.games.draft;
        draft.mode = game::Mode::duel;
        draft.ids = {p1, p2};
        draft.team = {0, 1};
        draft.rule().best_of = 1;
        setup_phones(2);

        c.party.games.page = game::Page::setup;
        app.show(kGamesScreen);
        crowd.wait(6);
        expect(on(kGamesScreen), "entered GamesScreen setup");

        // Navigate up once (wraps to bottom "Challenges" row in setup) and confirm.
        tick(Direction::up);
        confirm();
        crowd.wait(4);
        expect(on(kChallengesScreen), "GamesScreen opened Challenges");

        // Enable Combo Rush (card 3) and Apply.
        tick(Direction::down);
        confirm(); // Combo Rush ON
        tick(Direction::down);
        tick(Direction::down); // options strip
        tick(Direction::down); // bottom bar (Apply)
        confirm();
        crowd.wait(6);
        expect(on(kGamesScreen), "Challenges returned to GamesScreen");
        expect(s.modifiers.has(ModifierId::combo_rush), "GamesScreen received Combo Rush");
        snap("games-setup-challenges");

        // Start Golden Duel and sing through to results.
        expect(c.party.games.begin(s, 2, 42), "Golden Duel started with modifiers");
        expect(c.party.games
                   .choose(s, *lib, lib->songs().front().id,
                           [&](const std::string &id, std::string &bytes)
                           { return c.songs->read_chart(id, bytes); })
                   .empty(),
               "Golden Duel chose song");
        s.game.deal({0, 1});
        expect(c.party.games.perform(s), "Golden Duel perform");
        c.song_id = s.game.round()->song;
        const auto duel_parts = Parts{Part{true, 0, ::karaoke::Difficulty::Normal},
                                      Part{true, 0, ::karaoke::Difficulty::Normal}};
        crowd.follow(chart_bytes(c.song_id), duel_parts,
                     [](int slot, double) -> std::optional<double>
                     { return slot == 0 ? std::optional(0.0) : std::nullopt; });
        app.show(kKaraokeScreen);
        video.state = Playback::ready;
        video.clock_s = 0.0;
        bool snapped_duel = false;
        int dclip = 0;
        for (int i = 0; i < 6500 && on(kKaraokeScreen); ++i)
        {
            tick();
            if (!snapped_duel && video.clock_s >= 8.0)
            {
                snapped_duel = true;
                snap("games-duel-gameplay");
            }
            if (video.clock_s >= 6.0 && dclip < 45 && (i % 4 == 0))
                clip_frame("chaos_duel", dclip++);
        }
        expect(on(kGamesScreen), "Golden Duel finished and returned to GamesScreen");
        expect(s.game.round() && s.game.round()->winner == p1,
               "Golden Duel awarded correct winner under Combo Rush");
        expect(s.player(p1)->best.empty(), "Golden Duel protected standard player PB");
        expect(s.challenge_records.size() == 2u, "Golden Duel recorded 2 challenge records");
        crowd.wait(40);
        snap("games-duel-results");
    }

    c.modifiers.clear();
    c.party.state.modifiers.clear();
    return ok;
}

} // namespace hui::host
