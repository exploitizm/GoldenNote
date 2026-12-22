// GoldenNote - Phase 3D.1 Real Application Self-Play, Visual Verification & Progression Clips.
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

inline bool run_phase3d1_snapshots(app::App &app, gfx::TextureHost &textures, auto capture,
                                   const std::string &clips_dir = {})
{
    using namespace app;
    using namespace app::champ;

    bool ok = true;
    const auto expect = [&](bool cond, const char *what)
    {
        if (!cond)
            std::fprintf(stderr, "Phase3D.1 Self-Play FAILED: %s\n", what);
        ok &= cond;
    };

    Crowd crowd(app, textures);
    crowd.picture("dark");
    auto &c = crowd.context();
    auto &video = crowd.video;

    const auto snap = [&](const std::string &name) { capture(app, "phase3d1-" + name); };
    const auto clip_frame = [&](const std::string &clip, int &idx, int repeats = 1)
    {
        if (clips_dir.empty())
            return;
        for (int r = 0; r < repeats; ++r)
        {
            char buf[64];
            std::snprintf(buf, sizeof(buf), "%04d", idx++);
            capture(app, "../clips/" + clip + "/frame_" + buf);
        }
    };

    // Helper: set N connected simulated microphones.
    const auto set_mics = [&](int n)
    {
        for (int i = 0; i < 4; ++i)
        {
            if (i < n)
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

    // Helper: drive a launched championship round through REAL GamesScreen -> KaraokeScreen ->
    // SingSession -> Host::complete() -> champ::Host::on_song_finished() -> ChampionshipScreen!
    const auto play_real_round = [&](int mics, const std::string &clip_name, int &fidx,
                                     const std::function<void(int act_idx)> &on_act_intro = nullptr,
                                     const std::function<void(int act_idx)> &on_act_sing =
                                         nullptr) -> bool
    {
        auto &s = c.party.state;
        auto &chost = c.party.championships;
        auto &ghost = c.party.games;
        if (!chost.launch_active_round(s, ghost, mics))
            return false;
        const auto lib = c.songs->library();
        const std::string sid = chost.pick_song_for_policy(s, *lib, c.songs->favourites());
        if (sid.empty())
            return false;
        auto reader = [&](const std::string &id, std::string &bytes)
        { return c.songs->read_chart(id, bytes); };
        if (!ghost.choose(s, *lib, sid, reader).empty())
            return false;

        std::vector<int> slots;
        for (int i = 0; i < mics; ++i)
            slots.push_back(i);
        s.game.deal(slots);

        int act_num = 0;
        while (s.game.stage == game::Stage::intro && act_num < 16)
        {
            ghost.page = game::Page::intro;
            app.show(kGamesScreen);
            crowd.wait(4);
            if (on_act_intro)
                on_act_intro(act_num);
            if (!clip_name.empty())
                clip_frame(clip_name, fidx, 12);

            // Launch real KaraokeScreen for this act!
            if (!ghost.perform(s))
                return false;
            c.song_id = s.game.round()->song;
            c.parts = ghost.parts(s.game);
            app.show(kKaraokeScreen);
            video.state = Playback::ready;
            for (int f = 0; f < 24; ++f)
            {
                crowd.wait(1);
                if (f == 12 && on_act_sing)
                    on_act_sing(act_num);
                if (!clip_name.empty() && f % 3 == 0)
                    clip_frame(clip_name, fidx, 1);
            }
            // Complete the act cleanly through production game::Session::finish_act() +
            // champ::Host::on_song_finished()!
            if (s.game.stage == game::Stage::playing || s.game.stage == game::Stage::loading)
            {
                if (s.game.stage == game::Stage::loading)
                    s.game.go(game::Stage::playing);
                std::vector<game::Cast> cast_res;
                for (auto &cc : s.game.round()->cast)
                {
                    if (!cc.done && cc.act == s.game.round()->act_index())
                    {
                        game::Cast r = cc;
                        r.valid = true;
                        r.heard = true;
                        r.tally.out = 10000000;
                        r.tally.got = 8600000 - std::int64_t((cc.id % 5) * 350000);
                        r.points = r.tally.points();
                        cast_res.push_back(r);
                    }
                }
                const auto act_id = s.game.round()->act()->id;
                s.game.finish_act(act_id, cast_res);
                const auto route = chost.on_song_finished(s, ghost, false, true, false, 90);
                if (route == PostSongRoute::championship)
                    app.show(kChampionshipScreen);
                else
                    app.show(kGamesScreen);
                crowd.wait(3);
            }
            ++act_num;
        }
        return true;
    };

    // Populate 16 participants
    const auto setup_party = [&](int n) -> std::vector<Id>
    {
        c.modifiers.clear();
        c.party.state = {};
        c.party.games = {};
        c.party.championships = {};
        c.party.state.begin();
        static constexpr const char *kNames[16] = {
            "Alexandria", "Jamie", "Samira", "Riley", "Morgan", "Casey", "Jordan", "Taylor",
            "Quinn",      "Avery", "Skyler", "Rowan", "Dakota", "Reese", "Finley", "Emerson",
        };
        std::vector<Id> ids;
        for (int i = 0; i < n; ++i)
            ids.push_back(c.party.state.create(kNames[i % 16], true));
        return ids;
    };

    // =========================================================================
    // 1. Sequential 1-Mic GoldenNote Cup (2 players, 1 mic) + clip
    // =========================================================================
    {
        set_mics(1);
        auto ids = setup_party(2);
        auto &cfg = c.party.championships.draft.config;
        cfg = {};
        cfg.format = Format::cup;
        cfg.name = "GoldenNote Cup (1-Mic Sequential)";
        cfg.cup_format = CupMatchFormat::single;
        cfg.third_place_playoff = false;
        c.party.championships.draft.ids = ids;
        expect(c.party.championships.begin(c.party.state, 1, 1001), "begin 1-mic sequential cup");

        int fidx = 0;
        app.show(kChampionshipScreen);
        crowd.wait(4);
        snap("cup-1mic-bracket");
        clip_frame("cup_one_mic_sequential", fidx, 15);

        expect(play_real_round(
                   1, "cup_one_mic_sequential", fidx,
                   [&](int act)
                   {
                       if (act == 0)
                           snap("cup-1mic-singer-a-intro");
                       else
                           snap("cup-1mic-handover-singer-b");
                   },
                   [&](int act)
                   {
                       if (act == 0)
                           snap("cup-1mic-singer-a-sing");
                       else
                           snap("cup-1mic-singer-b-sing");
                   }),
               "play 1-mic sequential cup match");

        expect(c.party.state.championship.finished(), "1-mic cup finished");
        c.party.championships.page = Host::page_for(c.party.state.championship);
        app.show(kChampionshipScreen);
        crowd.wait(4);
        snap("cup-1mic-champion");
        clip_frame("cup_one_mic_sequential", fidx, 18);
    }

    // =========================================================================
    // 2. Best-of-Three Cup (2 mics) + Tiebreak clip
    // =========================================================================
    {
        set_mics(2);
        auto ids = setup_party(2);
        auto &cfg = c.party.championships.draft.config;
        cfg = {};
        cfg.format = Format::cup;
        cfg.name = "GoldenNote Cup (Best of 3)";
        cfg.cup_format = CupMatchFormat::best_of_3;
        cfg.third_place_playoff = false;
        c.party.championships.draft.ids = ids;
        expect(c.party.championships.begin(c.party.state, 2, 1002), "begin Bo3 cup");

        int fidx = 0;
        for (int song = 0; song < 2 && !c.party.state.championship.finished(); ++song)
        {
            expect(play_real_round(2, "cup_best_of_three", fidx), "play Bo3 song");
            c.party.championships.page = Host::page_for(c.party.state.championship);
            app.show(kChampionshipScreen);
            crowd.wait(4);
            if (song == 0)
                snap("cup-bo3-series-progress");
            clip_frame("cup_best_of_three", fidx, 14);
        }
        expect(c.party.state.championship.finished(), "Bo3 cup finished");
        snap("cup-bo3-champion");

        // Tiebreak screen clip
        int tb_idx = 0;
        c.party.state.championship.stage = Stage::tiebreak;
        c.party.championships.page = Page::tiebreak;
        app.show(kChampionshipScreen);
        crowd.wait(4);
        snap("cup-tiebreak");
        clip_frame("cup_tiebreak", tb_idx, 24);
    }

    // =========================================================================
    // 3. Multi-Act 8-Player Superstar League (2 mics -> 4 acts per round!) + clip
    // =========================================================================
    {
        set_mics(2);
        auto ids = setup_party(8);
        auto &cfg = c.party.championships.draft.config;
        cfg = {};
        cfg.format = Format::league;
        cfg.name = "Superstar League (8P / 2 Mics)";
        cfg.round_count = 2;
        c.party.championships.draft.ids = ids;
        c.party.championships.page = Page::registration;
        app.show(kChampionshipScreen);
        crowd.wait(3);
        snap("league-8p-registration");

        expect(c.party.championships.begin(c.party.state, 2, 1003), "begin 8p league");
        int fidx = 0;
        app.show(kChampionshipScreen);
        crowd.wait(3);
        clip_frame("league_eight_players_two_mics", fidx, 12);

        for (int rd = 0; rd < 2 && !c.party.state.championship.finished(); ++rd)
        {
            if (c.party.state.championship.stage == Stage::round_results)
                c.party.state.championship.advance_stage();
            if (c.party.state.championship.stage == Stage::standings)
                c.party.state.championship.advance_stage();
            expect(play_real_round(2, "league_eight_players_two_mics", fidx,
                                   [&](int act)
                                   {
                                       if (rd == 0)
                                           snap("league-8p-act-" + std::to_string(act + 1));
                                   }),
                   "play 8p multi-act league round");
            c.party.championships.page = Host::page_for(c.party.state.championship);
            app.show(kChampionshipScreen);
            crowd.wait(4);
            if (rd == 0)
            {
                snap("league-8p-round-results");
                clip_frame("league_eight_players_two_mics", fidx, 12);
                c.party.state.championship.advance_stage();
                c.party.championships.page = Host::page_for(c.party.state.championship);
                app.show(kChampionshipScreen);
                crowd.wait(4);
                snap("league-8p-standings");
                clip_frame("league_eight_players_two_mics", fidx, 12);
            }
        }
        expect(c.party.state.championship.finished(), "8p league finished");
        c.party.championships.page = Host::page_for(c.party.state.championship);
        app.show(kChampionshipScreen);
        crowd.wait(4);
        snap("league-8p-podium");
        clip_frame("league_eight_players_two_mics", fidx, 18);
    }

    // =========================================================================
    // 4. 16-Player Cup Bracket & 16-Player League Standings
    // =========================================================================
    {
        set_mics(4);
        auto ids = setup_party(16);
        auto &cfg = c.party.championships.draft.config;
        cfg = {};
        cfg.format = Format::cup;
        cfg.name = "16-Player GoldenNote Cup";
        c.party.championships.draft.ids = ids;
        expect(c.party.championships.begin(c.party.state, 4, 1004), "begin 16p cup");
        c.party.championships.page = Page::bracket;
        app.show(kChampionshipScreen);
        crowd.wait(4);
        snap("cup-16p-bracket");

        cfg = {};
        cfg.format = Format::league;
        cfg.name = "16-Player Superstar League";
        cfg.round_count = 3;
        c.party.championships.draft.ids = ids;
        expect(c.party.championships.begin(c.party.state, 4, 1005), "begin 16p league");
        c.party.championships.page = Page::standings;
        app.show(kChampionshipScreen);
        crowd.wait(4);
        snap("league-16p-standings");
    }

    // =========================================================================
    // 5. Party Decathlon, World Tour, Custom Championship, Recovery & Rematch clips
    // =========================================================================
    {
        set_mics(2);
        auto ids = setup_party(4);

        // Decathlon
        auto &cfg = c.party.championships.draft.config;
        cfg = {};
        cfg.format = Format::decathlon;
        cfg.decathlon_preset = DecathlonPreset::quick_party;
        cfg.round_count = 3;
        c.party.championships.draft.ids = ids;
        expect(c.party.championships.begin(c.party.state, 2, 1006), "begin decathlon");
        int fidx = 0;
        expect(play_real_round(2, "decathlon_progression", fidx), "decathlon round 1");
        c.party.championships.page = Host::page_for(c.party.state.championship);
        app.show(kChampionshipScreen);
        crowd.wait(4);
        snap("decathlon-progression");
        clip_frame("decathlon_progression", fidx, 16);

        // World Tour
        cfg = {};
        cfg.format = Format::world_tour;
        cfg.name = "World Tour";
        cfg.difficulty = 0;
        c.party.championships.draft.ids = ids;
        expect(c.party.championships.begin(c.party.state, 2, 1007), "begin world tour");
        int wt_idx = 0;
        c.party.championships.page = Page::tour_map;
        app.show(kChampionshipScreen);
        crowd.wait(4);
        snap("world-tour-map");
        clip_frame("world_tour_progression", wt_idx, 12);
        expect(play_real_round(2, "world_tour_progression", wt_idx), "world tour set 1");
        c.party.championships.page = Host::page_for(c.party.state.championship);
        app.show(kChampionshipScreen);
        crowd.wait(4);
        snap("world-tour-progression");
        clip_frame("world_tour_progression", wt_idx, 14);

        // Custom Championship
        cfg = {};
        cfg.format = Format::custom;
        cfg.name = "Friday Custom Show";
        PlannedRound pr0;
        pr0.index = 0;
        pr0.type = RoundType::standard;
        pr0.is_finale = true;
        pr0.label = "Custom Finale";
        cfg.custom_rounds = {pr0};
        c.party.championships.draft.ids = ids;
        expect(c.party.championships.begin(c.party.state, 2, 1008), "begin custom");
        int cu_idx = 0;
        expect(play_real_round(2, "custom_championship", cu_idx), "custom round 1");
        c.party.championships.page = Host::page_for(c.party.state.championship);
        app.show(kChampionshipScreen);
        crowd.wait(4);
        snap("custom-complete");
        clip_frame("custom_championship", cu_idx, 16);

        // Rematch + Return to Party
        int rm_idx = 0;
        c.party.state.championship.go(Stage::completed);
        c.party.championships.page = Page::summary;
        app.show(kChampionshipScreen);
        crowd.wait(4);
        snap("summary-rematch");
        clip_frame("championship_rematch", rm_idx, 12);
        expect(c.party.championships.begin(c.party.state, 2, 1009), "rematch begin");
        c.party.championships.page = Host::page_for(c.party.state.championship);
        app.show(kChampionshipScreen);
        crowd.wait(4);
        clip_frame("championship_rematch", rm_idx, 12);

        // Recovery
        int rec_idx = 0;
        c.party.state.championship.interrupt("Application closed during performance");
        c.party.championships.page = Page::recovery;
        app.show(kChampionshipScreen);
        crowd.wait(4);
        snap("recovery");
        clip_frame("championship_recovery", rec_idx, 14);
        c.party.state.championship.resume_from_interruption();
        c.party.championships.page = Host::page_for(c.party.state.championship);
        app.show(kChampionshipScreen);
        crowd.wait(4);
        clip_frame("championship_recovery", rec_idx, 14);

        // Return to Party
        c.party.page = party::Page::dashboard;
        app.show(kPartyScreen);
        crowd.wait(4);
        snap("return-to-party");
    }

    return ok;
}

} // namespace hui::host
