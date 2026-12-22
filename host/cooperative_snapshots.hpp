// GoldenNote - End-to-end Phase 3C cooperative games verification, screenshots and clips.
// Copyright (C) 2026 GoldenNote contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// Drives the real App through Party Games Hub (All / Competitive / Cooperative), Save the Show,
// Perfect Harmony, Relay Karaoke (8 participants with Combo Rush, verifying participant 5+ HUD),
// and Cooperative Chaos Mode with simulated microphones and video.

#pragma once

#include "app/app.hpp"
#include "app/screens.hpp"
#include "crowd_snapshots.hpp"
#include "game_snapshots.hpp"

#include <cstdio>
#include <cstdlib>
#include <string>
#include <vector>

namespace hui::host
{

inline bool run_phase3c_snapshots(app::App &app, gfx::TextureHost &textures, auto capture,
                                  const std::string &clips_dir = {})
{
    using namespace app;
    using namespace app::game;
    using namespace app::mods;

    bool ok = true;
    const auto expect = [&](bool cond, const char *what)
    {
        if (!cond)
            std::fprintf(stderr, "Phase3C E2E FAILED: %s\n", what);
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
    const auto snap = [&](const std::string &name) { capture(app, "phase3c-" + name); };
    const auto clip_frame = [&](const std::string &clip, int idx)
    {
        if (clips_dir.empty())
            return;
        char buf[64];
        std::snprintf(buf, sizeof(buf), "%04d", idx);
        capture(app, "../clips/" + clip + "/frame_" + buf);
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

    c.modifiers.clear();
    c.party.state = {};
    c.party.state.begin();
    const char *names[] = {"Alex", "Jamie", "Sam", "Riley", "Morgan", "Casey", "Jordan", "Taylor"};
    std::vector<Id> ids;
    for (int i = 0; i < 8; ++i)
        ids.push_back(c.party.state.create(names[i], true));
    c.settings.difficulty = ::karaoke::Difficulty::Normal;
    c.settings.reduced_motion = false;
    setup_phones(2);

    const auto lib = app.song_library().library();
    expect(lib && !lib->songs().empty(), "song library loaded for phase3c");
    if (!lib || lib->songs().empty())
        return false;

    std::string solo_id = lib->songs().front().id;
    std::string duet_id = solo_id;
    for (const auto &si : lib->songs())
    {
        if (si.duet)
        {
            duet_id = si.id;
            break;
        }
    }

    // 1. Party Games Hub: All Games (8), Competitive (5), Cooperative (3).
    c.party.games.page = Page::hub;
    app.show(kGamesScreen);
    crowd.wait(8);
    expect(on(kGamesScreen), "entered Party Games Hub");
    snap("hub-all");

    // Navigate up to category tabs -> select Competitive (tab 1) -> Cooperative (tab 2).
    tick(Direction::up); // lands on category pills
    tick(Direction::right);
    confirm();
    crowd.wait(4);
    snap("hub-competitive");

    tick(Direction::right);
    confirm();
    crowd.wait(4);
    snap("hub-cooperative");

    // 2. Save the Show — full E2E flow: setup -> intro -> gameplay -> comeback -> standing ovation
    // -> results.
    c.party.state.modifiers.clear();
    c.party.games.draft.mode = Mode::save_show;
    c.party.games.draft.ids = {ids[0], ids[1]};
    c.party.games.draft.team = {0, 1};
    c.party.games.draft.rule().format = 1; // Mini Concert (3 songs)
    c.party.games.draft.rule().level = 1;  // Normal
    c.party.games.draft.rule().lives = 1;  // 1 Encore
    c.party.games.page = Page::setup;
    app.show(kGamesScreen);
    crowd.wait(6);
    snap("save-show-setup");

    expect(c.party.games.begin(c.party.state, 2, 3001ULL), "begin Save the Show");
    auto read_fn = [&](const std::string &id, std::string &bytes)
    { return c.songs->read_chart(id, bytes); };
    expect(c.party.games.choose(c.party.state, *lib, solo_id, read_fn).empty(),
           "choose song for Save the Show");
    c.party.state.game.deal({0, 1});
    c.party.games.page = Page::intro;
    app.show(kGamesScreen);
    crowd.wait(6);
    snap("save-show-intro");

    expect(c.party.games.perform(c.party.state), "perform Save the Show");
    c.song_id = solo_id;
    app.show(kKaraokeScreen);
    video.state = Playback::ready;
    crowd.follow(chart_bytes(solo_id),
                 {Part{true, 0, ::karaoke::Difficulty::Normal},
                  Part{true, 0, ::karaoke::Difficulty::Normal}},
                 [](int, double t) -> std::optional<double>
                 {
                     // Miss early to trigger critical/comeback, then sing accurately to standing
                     // ovation!
                     if (t >= 3.0 && t <= 16.0)
                         return std::nullopt;
                     return 0.0;
                 });
    bool took_normal = false, took_critical = false, took_high = false;
    int save_clip = 0;
    for (int f = 0; f < 6500 && on(kKaraokeScreen); ++f)
    {
        tick();
        if (const auto *cs = c.party.games.coop_session.get(); cs && cs->active())
        {
            if (f % 40 == 0 && save_clip < 45)
                clip_frame("save_the_show", save_clip++);
            if (!took_normal && f == 240)
            {
                snap("save-show-normal");
                took_normal = true;
            }
            if (!took_critical && cs->crowd_energy() < 32.0f)
            {
                snap("save-show-critical");
                took_critical = true;
            }
            if (!took_high && cs->crowd_energy() >= 82.0f)
            {
                snap("save-show-high");
                took_high = true;
            }
        }
    }
    expect(on(kGamesScreen), "Save the Show reached results");
    crowd.wait(10);
    snap("save-show-results");
    expect(c.party.state.coop.active && !c.party.state.coop.show_failed,
           "Save the Show survived song");

    // 3. Perfect Harmony — 2-player duet / synchronized singing -> harmony HUD -> results.
    c.party.state.game.cancel();
    c.party.games.draft.mode = Mode::harmony;
    c.party.games.draft.ids = {ids[0], ids[1]};
    c.party.games.draft.team = {0, 1};
    c.party.games.draft.rule().format = 1; // Duet Harmony
    c.party.games.draft.rule().level = 1;  // Normal
    c.party.games.draft.rule().songs = 1;
    expect(c.party.games.begin(c.party.state, 2, 3002ULL), "begin Perfect Harmony");
    expect(c.party.games.choose(c.party.state, *lib, duet_id, read_fn).empty(),
           "choose duet for Perfect Harmony");
    c.party.state.game.deal({0, 1});
    expect(c.party.games.perform(c.party.state), "perform Perfect Harmony");
    c.song_id = duet_id;
    app.show(kKaraokeScreen);
    video.state = Playback::ready;
    crowd.follow(chart_bytes(duet_id),
                 {Part{true, 0, ::karaoke::Difficulty::Normal},
                  Part{true, duet_id != solo_id ? 1u : 0u, ::karaoke::Difficulty::Normal}},
                 [](int, double) -> std::optional<double> { return 0.0; });
    bool took_harm = false;
    int harm_clip = 0;
    for (int f = 0; f < 6500 && on(kKaraokeScreen); ++f)
    {
        tick();
        if (f % 40 == 0 && harm_clip < 45)
            clip_frame("perfect_harmony", harm_clip++);
        if (!took_harm && f == 900)
        {
            snap("harmony-playing");
            took_harm = true;
        }
    }
    expect(on(kGamesScreen), "Perfect Harmony reached results");
    crowd.wait(10);
    snap("harmony-results");
    expect(c.party.state.coop.harmony_score >= 7000, "Perfect Harmony high score achieved");

    // 4. Relay Karaoke — 8 participants on 1 shared mic + Combo Rush -> verify participant 5+ HUD!
    setup_phones(1);
    c.party.state.game.cancel();
    c.party.state.modifiers.clear();
    c.party.state.modifiers.set(ModifierId::combo_rush, true);
    c.party.games.draft.mode = Mode::relay;
    c.party.games.draft.ids = ids; // all 8 participants!
    c.party.games.draft.team = {0, 1, 0, 1, 0, 1, 0, 1};
    c.party.games.draft.rule().format = 1; // Rapid Relay (more handovers!)
    c.party.games.draft.rule().own_mics = 0;
    c.party.games.draft.rule().lives = 1; // Team Recovery
    c.party.games.draft.rule().songs = 1;
    expect(c.party.games.begin(c.party.state, 1, 3003ULL), "begin 8-player Relay Karaoke");
    expect(c.party.games.choose(c.party.state, *lib, solo_id, read_fn).empty(),
           "choose song for Relay Karaoke");
    c.party.state.game.deal({0});
    expect(c.party.games.perform(c.party.state), "perform Relay Karaoke");
    c.song_id = solo_id;
    app.show(kKaraokeScreen);
    video.state = Playback::ready;
    crowd.follow(chart_bytes(solo_id), {Part{true, 0, ::karaoke::Difficulty::Normal}, Part{false}},
                 [](int, double) -> std::optional<double> { return 0.0; });
    bool took_relay_p1 = false, took_relay_p5 = false;
    int relay_clip = 0;
    for (int f = 0; f < 6500 && on(kKaraokeScreen); ++f)
    {
        tick();
        if (f % 40 == 0 && relay_clip < 45)
            clip_frame("relay_karaoke", relay_clip++);
        if (c.party.games.referee)
        {
            const int sec = c.party.games.referee->section_at(c.party.games.position);
            if (!took_relay_p1 && sec == 0 && f > 200)
            {
                snap("relay-playing-p1");
                took_relay_p1 = true;
            }
            if (!took_relay_p5 && sec >= 0 &&
                std::size_t(sec) < c.party.games.referee->sections().size() &&
                c.party.games.referee->sections()[std::size_t(sec)].cast >= 4)
            {
                snap("relay-playing-p5-plus");
                took_relay_p5 = true;
            }
        }
    }
    expect(on(kGamesScreen), "Relay Karaoke reached results");
    crowd.wait(10);
    snap("relay-results");

    // 5. Cooperative Chaos Mode (Save the Show + Chaos Mode).
    setup_phones(2);
    c.party.state.game.cancel();
    c.party.state.modifiers.clear();
    c.party.state.modifiers.set(ModifierId::chaos, true);
    c.party.games.draft.mode = Mode::save_show;
    c.party.games.draft.ids = {ids[0], ids[1]};
    c.party.games.draft.team = {0, 1};
    c.party.games.draft.rule().format = 0;
    c.party.games.draft.rule().level = 1;
    expect(c.party.games.begin(c.party.state, 2, 3004ULL), "begin Cooperative Chaos");
    expect(c.party.games.choose(c.party.state, *lib, solo_id, read_fn).empty(),
           "choose song for Cooperative Chaos");
    c.party.state.game.deal({0, 1});
    expect(c.party.games.perform(c.party.state), "perform Cooperative Chaos");
    c.song_id = solo_id;
    app.show(kKaraokeScreen);
    video.state = Playback::ready;
    crowd.follow(chart_bytes(solo_id),
                 {Part{true, 0, ::karaoke::Difficulty::Normal},
                  Part{true, 0, ::karaoke::Difficulty::Normal}},
                 [](int, double) -> std::optional<double> { return 0.0; });
    bool took_chaos = false;
    int chaos_clip = 0;
    for (int f = 0; f < 6500 && on(kKaraokeScreen); ++f)
    {
        tick();
        if (f % 40 == 0 && chaos_clip < 45)
            clip_frame("coop_chaos", chaos_clip++);
        if (!took_chaos && f == 950)
        {
            snap("coop-chaos-playing");
            took_chaos = true;
        }
    }
    expect(on(kGamesScreen), "Cooperative Chaos reached results");
    crowd.wait(10);
    snap("coop-chaos-results");

    return ok;
}

} // namespace hui::host
