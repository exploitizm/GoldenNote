// GoldenNote - Phase 3D Championship visual verification snapshots and demonstration clips.
// Copyright (C) 2026 GoldenNote contributors
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

#include "app/app.hpp"
#include "app/championship_bracket.hpp"
#include "app/championship_campaign.hpp"
#include "app/championship_host.hpp"
#include "app/screens.hpp"
#include "crowd_snapshots.hpp"
#include "game_snapshots.hpp"

#include <cstdio>
#include <string>
#include <vector>

namespace hui::host
{

inline bool run_phase3d_snapshots(app::App &app, gfx::TextureHost &textures, auto capture,
                                  const std::string &clips_dir = {})
{
    using namespace app;
    using namespace app::champ;

    bool ok = true;
    const auto expect = [&](bool cond, const char *what)
    {
        if (!cond)
            std::fprintf(stderr, "Phase3D E2E FAILED: %s\n", what);
        ok &= cond;
    };

    Crowd crowd(app, textures);
    crowd.picture("dark");
    auto &c = crowd.context();
    auto &video = crowd.video;

    const auto snap = [&](const std::string &name) { capture(app, "phase3d-" + name); };
    const auto clip_frame = [&](const std::string &clip, int idx)
    {
        if (clips_dir.empty())
            return;
        char buf[64];
        std::snprintf(buf, sizeof(buf), "%04d", idx);
        capture(app, "../clips/" + clip + "/frame_" + buf);
    };

    // Connect 2 simulated microphones.
    for (int i = 0; i < 2; ++i)
    {
        if (!crowd.status.phones[i].used)
            crowd.join(i);
        crowd.connect(i, true);
    }
    crowd.wait(2);

    // 1. Empty / unavailable state (only 1 singer in party -> competitive formats show clear
    // explanation).
    c.modifiers.clear();
    c.party.state = {};
    c.party.state.begin();
    c.party.state.create("Solo Singer", true);
    c.party.championships.page = Page::hub;
    app.show(kChampionshipScreen);
    crowd.wait(4);
    expect(app.current_screen() == kChampionshipScreen, "entered Championship Hub");
    snap("hub-unavailable");

    // 2. Populate 16 participants including long names!
    c.party.state = {};
    c.party.state.begin();
    const char *names16[16] = {
        "Alexandria-Vance", "Jamie",  "Samira", "Riley",   "Morgan", "Casey",
        "Jordan",           "Taylor", "Quinn",  "Avery",   "Skyler", "Rowan",
        "Dakota",           "Reese",  "Finley", "Emerson",
    };
    std::vector<Id> ids16;
    for (int i = 0; i < 16; ++i)
        ids16.push_back(c.party.state.create(names16[i], true));
    std::vector<Id> ids8(ids16.begin(), ids16.begin() + 8);

    // Championship Hub (available)
    c.party.championships.page = Page::hub;
    app.show(kChampionshipScreen);
    crowd.wait(4);
    snap("hub");

    // Registration (16-player layout with long name)
    c.party.championships.draft.ids = ids16;
    c.party.championships.draft.teams.assign(16, 0);
    c.party.championships.page = Page::registration;
    app.show(kChampionshipScreen);
    crowd.wait(3);
    snap("registration-16p");

    // 3. Eight-player GoldenNote Cup bracket + clip
    {
        Config cfg;
        cfg.format = Format::cup;
        cfg.name = "GoldenNote Cup";
        cfg.cup_format = CupMatchFormat::best_of_3;
        cfg.third_place_playoff = true;
        c.party.championships.draft.config = cfg;
        c.party.championships.draft.ids = ids8;
        expect(c.party.championships.begin(c.party.state, 2, 101), "begin 8p cup");
        // Complete first two quarterfinals for rich bracket state.
        int key = 1;
        for (int k = 0; k < 2; ++k)
        {
            const auto *m = c.party.state.championship.active_match();
            if (m)
            {
                c.party.state.championship.apply_result(
                    key++, "s1", "Neon Anthem", "Synthwave", 180,
                    {{m->player_a, 9100, 0, 0, true, 2, 0, 0, false},
                     {m->player_b, 8200, 0, 0, true, 1, 0, 0, false}});
                c.party.state.championship.apply_result(
                    key++, "s2", "Starlight", "Nova", 180,
                    {{m->player_a, 8900, 0, 0, true, 2, 0, 0, false},
                     {m->player_b, 8400, 0, 0, true, 1, 0, 0, false}});
                c.party.state.championship.advance_stage();
                c.party.state.championship.advance_stage();
            }
        }
        c.party.championships.page = Page::bracket;
        app.show(kChampionshipScreen);
        crowd.wait(4);
        snap("cup-bracket-8p");

        // Capture goldennote_cup clip frames (bracket -> match intro -> tiebreak)
        for (int f = 0; f < 18; ++f)
        {
            crowd.wait(1);
            clip_frame("goldennote_cup", f);
        }
        c.party.championships.page = Page::round_intro;
        app.show(kChampionshipScreen);
        crowd.wait(2);
        snap("match-intro");
        for (int f = 18; f < 32; ++f)
        {
            crowd.wait(1);
            clip_frame("goldennote_cup", f);
        }
        c.party.championships.page = Page::tiebreak;
        app.show(kChampionshipScreen);
        crowd.wait(2);
        snap("tiebreak");
        for (int f = 32; f < 46; ++f)
        {
            crowd.wait(1);
            clip_frame("goldennote_cup", f);
        }
    }

    // 4. Sixteen-player GoldenNote Cup bracket
    {
        Config cfg;
        cfg.format = Format::cup;
        cfg.name = "16-Player Cup";
        cfg.cup_format = CupMatchFormat::single;
        c.party.championships.draft.config = cfg;
        c.party.championships.draft.ids = ids16;
        expect(c.party.championships.begin(c.party.state, 2, 202), "begin 16p cup");
        c.party.championships.page = Page::bracket;
        app.show(kChampionshipScreen);
        crowd.wait(3);
        snap("cup-bracket-16p");
    }

    // 5. Superstar League standings (with rank changes) + clip
    {
        Config cfg;
        cfg.format = Format::league;
        cfg.name = "Superstar League";
        cfg.league_variant = LeagueVariant::challenge;
        cfg.round_count = 5;
        cfg.double_finale = true;
        cfg.finale_weight_pct = 200;
        c.party.championships.draft.config = cfg;
        c.party.championships.draft.ids = ids8;
        expect(c.party.championships.begin(c.party.state, 2, 303), "begin league");

        // Round 1 & Round 2 with rank movement
        std::vector<RoundPerformance> r1, r2;
        for (int i = 0; i < 8; ++i)
        {
            r1.push_back({ids8[std::size_t(i)], 9000 - i * 400, 0, 0, true, 2, 0, 0, false});
            r2.push_back({ids8[std::size_t(i)], 6200 + i * 420, 0, 0, true, 1, 0, 0, false});
        }
        c.party.state.championship.apply_result(1, "s1", "Midnight Pulse", "Echo", 180, r1);
        c.party.state.championship.advance_stage();
        c.party.state.championship.advance_stage();
        c.party.state.championship.apply_result(2, "s2", "Electric Horizon", "Vibe", 180, r2);

        c.party.championships.page = Page::round_results;
        app.show(kChampionshipScreen);
        crowd.wait(3);
        snap("round-results");
        for (int f = 0; f < 16; ++f)
        {
            crowd.wait(1);
            clip_frame("superstar_league", f);
        }

        c.party.championships.page = Page::standings;
        app.show(kChampionshipScreen);
        crowd.wait(3);
        snap("league-standings");
        for (int f = 16; f < 40; ++f)
        {
            crowd.wait(1);
            clip_frame("superstar_league", f);
        }
    }

    // 6. Party Decathlon schedule + Grand Final + Podium + Summary + clips
    {
        Config cfg;
        cfg.format = Format::decathlon;
        cfg.name = "Party Decathlon";
        cfg.decathlon_preset = DecathlonPreset::party_mix;
        cfg.double_finale = true;
        cfg.finale_weight_pct = 150;
        c.party.championships.draft.config = cfg;
        c.party.championships.draft.ids = ids8;
        expect(c.party.championships.begin(c.party.state, 2, 404), "begin decathlon");

        c.party.championships.page = Page::preview;
        app.show(kChampionshipScreen);
        crowd.wait(3);
        snap("decathlon-schedule");
        for (int f = 0; f < 20; ++f)
        {
            crowd.wait(1);
            clip_frame("party_decathlon", f);
        }

        // In-song championship HUD (and with modifier HUD combined!)
        const auto lib = app.song_library().library();
        if (lib && !lib->songs().empty())
        {
            const std::string sid = lib->songs().front().id;
            c.party.state.modifiers.set(mods::ModifierId::combo_rush, true);
            c.party.championships.launch_active_round(c.party.state, c.party.games, 2);
            auto reader = [&](const std::string &id, std::string &bytes)
            { return c.songs && c.songs->read_chart(id, bytes); };
            c.party.games.choose(c.party.state, *lib, sid, reader);
            c.party.state.game.deal({0, 1});
            c.party.games.perform(c.party.state);
            c.song_id = sid;
            c.parts = c.party.games.parts(c.party.state.game);
            app.show(kKaraokeScreen);
            video.state = Playback::ready;
            crowd.wait(24);
            snap("in-song-championship-hud");
            for (int f = 20; f < 42; ++f)
            {
                crowd.wait(2);
                clip_frame("party_decathlon", f);
            }
            c.party.games.stop(c.party.state, "snap");
            c.party.state.modifiers.clear();
        }

        // Grand Finale intro -> Complete -> Podium -> Summary
        c.party.championships.page = Page::finale_intro;
        app.show(kChampionshipScreen);
        crowd.wait(3);
        snap("grand-final");
        for (int f = 0; f < 16; ++f)
        {
            crowd.wait(1);
            clip_frame("championship_final", f);
        }

        int key = 10;
        while (!c.party.state.championship.finished())
        {
            std::vector<RoundPerformance> ps;
            for (int i = 0; i < 8; ++i)
                ps.push_back({ids8[std::size_t(i)], 9400 - i * 350, 0, 0, true, 3, 5, 2, true});
            c.party.state.championship.apply_result(key++, "fin", "Golden Anthem", "Stars", 210,
                                                    ps);
            if (c.party.state.championship.stage == Stage::round_results)
                c.party.state.championship.advance_stage();
            if (c.party.state.championship.stage == Stage::standings)
                c.party.state.championship.advance_stage();
        }
        c.party.championships.page = Page::podium;
        app.show(kChampionshipScreen);
        crowd.wait(3);
        snap("podium");
        for (int f = 16; f < 34; ++f)
        {
            crowd.wait(1);
            clip_frame("championship_final", f);
        }

        c.party.championships.page = Page::summary;
        app.show(kChampionshipScreen);
        crowd.wait(3);
        snap("event-summary");
        for (int f = 34; f < 48; ++f)
        {
            crowd.wait(1);
            clip_frame("championship_final", f);
        }
    }

    // 7. World Tour map + Venue Intro + clip
    {
        Config cfg;
        cfg.format = Format::world_tour;
        cfg.name = "World Tour";
        cfg.difficulty = 1;
        c.party.championships.draft.config = cfg;
        c.party.championships.draft.ids = ids8;
        expect(c.party.championships.begin(c.party.state, 2, 505), "begin world tour");
        // Complete Venue 0 so Venue 1 (Neon Lounge) is unlocked too!
        c.party.state.championship.apply_result(1, "w1", "Acoustic Dawn", "Open", 180,
                                                {{ids8[0], 8800, 0, 0, true, 2, 0, 0, false}},
                                                coop::Rating::gold, 8600, true, true);
        c.party.state.championship.apply_result(2, "w2", "Coffeehouse Encore", "Open", 180,
                                                {{ids8[0], 9100, 0, 0, true, 2, 0, 0, false}},
                                                coop::Rating::platinum, 9100, true, true);

        c.party.championships.page = Page::tour_map;
        app.show(kChampionshipScreen);
        crowd.wait(3);
        snap("world-tour-map");
        for (int f = 0; f < 22; ++f)
        {
            crowd.wait(1);
            clip_frame("world_tour", f);
        }

        c.party.championships.page = Page::venue_intro;
        app.show(kChampionshipScreen);
        crowd.wait(3);
        snap("venue-intro");
        for (int f = 22; f < 44; ++f)
        {
            crowd.wait(1);
            clip_frame("world_tour", f);
        }
    }

    // 8. Custom Championship Editor, Saved Presets, and Recovery screen
    {
        Config custom_cfg;
        custom_cfg.format = Format::custom;
        custom_cfg.name = "Saturday Showdown";
        for (int i = 0; i < 5; ++i)
        {
            PlannedRound pr;
            pr.index = i;
            pr.type = RoundType(i % kRoundTypes);
            pr.is_finale = (i == 4);
            pr.weight_pct = pr.is_finale ? 150 : 100;
            pr.label = round_type_name(pr.type);
            custom_cfg.custom_rounds.push_back(pr);
        }
        c.party.championships.draft.config = custom_cfg;
        c.party.championships.presets.presets.clear();
        c.party.championships.presets.create_preset("Saturday Showdown", custom_cfg);
        c.party.championships.presets.create_preset("Family Marathon", custom_cfg);

        c.party.championships.page = Page::custom_editor;
        app.show(kChampionshipScreen);
        crowd.wait(3);
        snap("custom-editor");

        c.party.championships.page = Page::saved_presets;
        app.show(kChampionshipScreen);
        crowd.wait(3);
        snap("saved-presets");

        c.party.state.championship.interrupt("Application closed during Round 2");
        c.party.championships.page = Page::recovery;
        app.show(kChampionshipScreen);
        crowd.wait(3);
        snap("recovery");
    }

    return ok;
}

} // namespace hui::host
