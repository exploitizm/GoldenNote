// GoldenNote - Phase 3D.1 Production Championship Lifecycle, Recovery & Audit Tests.
// Copyright (C) 2026 GoldenNote contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// Exercises the real production code path: party::State, champ::Host, game::Host, SingSession,
// Referee, KaraokeScorer, ModifierSession, coop::RuntimeSession, Host::on_song_finished(),
// atomic party.dat persistence/recovery, and phone JSON serialization.

#include "app/championship.hpp"
#include "app/championship_bracket.hpp"
#include "app/championship_campaign.hpp"
#include "app/championship_host.hpp"
#include "app/championship_league.hpp"
#include "app/championship_planner.hpp"
#include "app/championship_scoring.hpp"
#include "app/championship_store.hpp"
#include "app/game.hpp"
#include "app/game_host.hpp"
#include "app/party.hpp"
#include "game_sim.hpp"
#include "karaoke/file_system.hpp"

#include <gtest/gtest.h>

#include <algorithm>
#include <map>
#include <set>
#include <string>
#include <vector>

namespace
{
using namespace hui::app;
using namespace hui::app::champ;

struct MemFS final : ::karaoke::FileSystem
{
    std::map<std::string, std::string> files;
    bool fail_next_write = false;

    bool stat(const std::string &, ::karaoke::FileInfo &) override
    {
        return false;
    }
    bool list_directory(const std::string &, std::vector<::karaoke::DirEntry> &) override
    {
        return false;
    }
    bool read_file(const std::string &path, std::size_t, std::string &out) override
    {
        auto it = files.find(path);
        if (it == files.end())
            return false;
        out = it->second;
        return true;
    }
    bool write_file_atomic(const std::string &path, std::string_view data) override
    {
        if (fail_next_write)
        {
            fail_next_write = false;
            return false;
        }
        files[path] = std::string(data);
        return true;
    }
    bool make_directory(const std::string &) override
    {
        return true;
    }
    bool remove_file(const std::string &path) override
    {
        return files.erase(path) > 0;
    }
};

struct ChampEvening
{
    game::Evening env;
    int acts_completed = 0;
    int songs_completed = 0;
    int next_act_routes = 0;

    explicit ChampEvening(int mics = 2, int n_songs = 8, int lines = 8)
    {
        env.mics = mics;
        env.step = 0.05;
        for (int i = 0; i < n_songs; ++i)
        {
            game::Tune t;
            t.lines = lines;
            t.notes = 4;
            t.rest = 2;
            t.length = 3;
            t.golden = 4;
            t.duet = (i % 2 == 1);
            env.song("champ_song_" + std::to_string(i), t);
        }
        env.scan();
    }

    party::State &state()
    {
        return env.state();
    }
    champ::Host &champs()
    {
        return env.host.championships;
    }
    game::Host &games()
    {
        return env.games();
    }
    std::vector<Id> people(int n)
    {
        return env.people(n);
    }

    // Play all acts of the currently launched championship game through SingSession + Referee +
    // Host::on_song_finished(), asserting proper multi-act routing on every act!
    bool play_launched_game(const std::function<game::Voice(Id)> &voices,
                            const std::string &song_id = "")
    {
        auto &s = state();
        if (s.game.stage == game::Stage::song)
        {
            std::string sid = song_id;
            if (sid.empty())
                sid = champs().pick_song_for_policy(s, *env.library, {});
            if (sid.empty())
                return false;
            if (!games().choose(s, *env.library, sid, env.read()).empty())
                return false;
        }
        int watchdog = 64;
        while (s.game.stage == game::Stage::intro && watchdog-- > 0)
        {
            const bool ok = env.sing(voices);
            if (!ok)
                return false;
            ++acts_completed;
            const auto route = champs().on_song_finished(s, games(), false, true, false, 90);
            if (s.game.stage == game::Stage::intro)
            {
                EXPECT_EQ(route, PostSongRoute::games_next_act);
                ++next_act_routes;
            }
            else if (route == PostSongRoute::championship)
            {
                ++songs_completed;
                return true;
            }
            else
            {
                return false;
            }
        }
        return false;
    }

    // Drive an active championship from its current stage all the way to finished() through real
    // production host + game + scorer calls.
    bool play_to_completion(const std::function<game::Voice(Id)> &voices, int max_launches = 128)
    {
        auto &s = state();
        int guard = 0;
        while (!s.championship.finished() && guard++ < max_launches)
        {
            if (s.championship.stage == Stage::round_results)
                if (!s.championship.advance_stage())
                    return false;
            if (s.championship.stage == Stage::standings)
                if (!s.championship.advance_stage())
                    return false;
            if (s.championship.finished())
                break;
            if (!champs().launch_active_round(s, games(), env.mics))
                return false;
            if (!play_launched_game(voices))
                return false;
        }
        return s.championship.finished();
    }
};

// ---- A1: Lifecycle progression & game ownership ----

TEST(ChampionshipLifecycle, BallotCommitsOnlyAfterChartAcceptance)
{
    ChampEvening ce(2);
    auto &host = ce.champs();
    host.draft.ids = ce.people(2);
    host.draft.config.format = Format::cup;
    auto &s = ce.state();
    ASSERT_TRUE(host.begin(s, 2, 81));
    ASSERT_TRUE(host.launch_active_round(s, ce.games(), 2));
    auto &aud = s.audience;
    aud.settings.enabled = true;
    aud.settings.song_choice = true;
    aud.pending_song_id = "champ_song_0";
    aud.pending_song_poll_id = 1;
    const auto &lib = *ce.env.library;
    EXPECT_EQ(host.pick_song_for_policy(s, lib, {}), "champ_song_0");
    EXPECT_FALSE(
        host.choose_for_policy(s, ce.games(), lib, {}, [](const auto &, auto &) { return false; })
            .empty());
    EXPECT_EQ(aud.pending_song_id, "champ_song_0");
    EXPECT_FALSE(aud.pending_song_reserved);
    ASSERT_TRUE(host.choose_for_policy(s, ce.games(), lib, {}, ce.env.read()).empty());
    EXPECT_EQ(s.game.round()->song, "champ_song_0");
    EXPECT_TRUE(aud.pending_song_id.empty());
    EXPECT_EQ(aud.pending_song_poll_id, 0);
}

TEST(ChampionshipDefectRepro, A1_SecondRoundLaunchSucceedsWithoutManualReset)
{
    ChampEvening ce(2);
    auto ids = ce.people(4);

    auto &cfg = ce.champs().draft.config;
    cfg = {};
    cfg.format = Format::cup;
    cfg.name = "A1 Cup";
    cfg.cup_format = CupMatchFormat::single;
    cfg.third_place_playoff = false;
    ce.champs().draft.ids = ids;

    ASSERT_TRUE(ce.champs().begin(ce.state(), 2, 101));
    auto voice = [&](Id id) -> game::Voice
    { return id == ids[0] || id == ids[2] ? game::good() : game::partly(0.5); };

    ASSERT_TRUE(ce.play_to_completion(voice));
    EXPECT_EQ(ce.state().championship.winners.size(), 1u);
    EXPECT_FALSE(ce.state().game.active());
    EXPECT_FALSE(champ::Host::owns_game(ce.state()));
}

TEST(ChampionshipLifecycle, A1_AllFiveFormatsCompleteAndRematchAndStandaloneInterop)
{
    // 1. 5-round Superstar League -> Rematch -> Standalone Party Game -> Another Championship
    {
        ChampEvening ce(2);
        auto ids = ce.people(4);
        auto voice = [&](Id id) -> game::Voice
        {
            const double share = 0.4 + 0.15 * double((id - 1) % 4);
            return game::partly(std::min(1.0, share));
        };

        auto &cfg = ce.champs().draft.config;
        cfg = {};
        cfg.format = Format::league;
        cfg.name = "5-Round League";
        cfg.round_count = 5;
        ce.champs().draft.ids = ids;

        ASSERT_TRUE(ce.champs().begin(ce.state(), 2, 11));
        ASSERT_TRUE(ce.play_to_completion(voice));
        EXPECT_EQ(ce.state().championship.completed_rounds.size(), 5u);
        EXPECT_EQ(ce.state().championship_history.size(), 1u);

        // Rematch in the same party without manually resetting s.game!
        ASSERT_TRUE(ce.champs().begin(ce.state(), 2, 12));
        ASSERT_TRUE(ce.play_to_completion(voice));
        EXPECT_EQ(ce.state().championship_history.size(), 2u);

        // Standalone party game immediately after championship!
        ce.state().championship.go(Stage::completed);
        ASSERT_TRUE(ce.env.begin(game::Mode::duel, {ids[0], ids[1]}, {}, 55));
        EXPECT_FALSE(champ::Host::owns_game(ce.state()));
        ASSERT_TRUE(ce.env.pick("champ_song_0"));
        ASSERT_TRUE(ce.env.round(voice));
        const auto route =
            ce.champs().on_song_finished(ce.state(), ce.games(), false, true, false, 90);
        EXPECT_EQ(route, PostSongRoute::games_results);
        ce.state().game.finish();

        // Standalone game followed by a 10-round Party Decathlon!
        cfg = {};
        cfg.format = Format::decathlon;
        cfg.name = "10-Round Decathlon";
        cfg.decathlon_preset = DecathlonPreset::decathlon;
        cfg.round_count = 10;
        ce.champs().draft.ids = ids;
        ASSERT_TRUE(ce.champs().begin(ce.state(), 2, 13));
        ASSERT_TRUE(ce.play_to_completion(voice));
        EXPECT_EQ(ce.state().championship.completed_rounds.size(), 10u);
    }

    // 2. Complete World Tour (all 5 venues)
    {
        ChampEvening ce(2, 14);
        auto ids = ce.people(2);
        auto &cfg = ce.champs().draft.config;
        cfg = {};
        cfg.format = Format::world_tour;
        cfg.name = "World Tour";
        cfg.difficulty = 0; // Casual so synthetic good() passes every venue cleanly
        ce.champs().draft.ids = ids;

        ASSERT_TRUE(ce.champs().begin(ce.state(), 2, 21));
        ASSERT_TRUE(ce.play_to_completion([](Id) { return game::good(); }, 64));
        EXPECT_TRUE(ce.state().championship.finished());
        for (const auto &v : ce.state().championship.venues)
            EXPECT_TRUE(v.completed);
    }

    // 3. 20-round Custom Championship
    {
        ChampEvening ce(2, 10);
        auto ids = ce.people(3);
        auto &cfg = ce.champs().draft.config;
        cfg = {};
        cfg.format = Format::custom;
        cfg.name = "20-Round Custom";
        cfg.round_count = 20;
        for (int i = 0; i < 20; ++i)
        {
            PlannedRound pr;
            pr.index = i;
            pr.type = (i % 3 == 0)   ? RoundType::standard
                      : (i % 3 == 1) ? RoundType::pass_mic
                                     : RoundType::save_show;
            pr.is_finale = (i == 19);
            pr.label = "Custom " + std::to_string(i + 1);
            cfg.custom_rounds.push_back(pr);
        }
        ce.champs().draft.ids = ids;

        ASSERT_TRUE(ce.champs().begin(ce.state(), 2, 31));
        ASSERT_TRUE(ce.play_to_completion([](Id) { return game::good(); }, 64));
        EXPECT_EQ(ce.state().championship.completed_rounds.size(), 20u);
    }

    // 4. Active standalone game cannot accidentally contribute results to a championship
    {
        ChampEvening ce(2);
        auto ids = ce.people(4);
        auto &cfg = ce.champs().draft.config;
        cfg = {};
        cfg.format = Format::league;
        cfg.round_count = 3;
        ce.champs().draft.ids = ids;
        ASSERT_TRUE(ce.champs().begin(ce.state(), 2, 41));

        // Launch a standalone game (not via champ::Host::launch_active_round)
        ASSERT_TRUE(ce.env.begin(game::Mode::duel, {ids[0], ids[1]}, {}, 999));
        EXPECT_FALSE(champ::Host::owns_game(ce.state()));
        ASSERT_TRUE(ce.env.pick("champ_song_0"));
        ASSERT_TRUE(ce.env.round([](Id) { return game::good(); }));
        // Must NOT ingest into championship!
        EXPECT_FALSE(ce.champs().ingest_game_result(ce.state(), ce.games(), 90));
        EXPECT_EQ(ce.state().championship.completed_rounds.size(), 0u);
        // Must NOT clobber active standalone game!
        EXPECT_FALSE(ce.champs().launch_active_round(ce.state(), ce.games(), 2));
    }
}

// ---- A2: One-microphone sequential GoldenNote Cup ----

TEST(ChampionshipDefectRepro, A2_OneMicGoldenNoteCupCanStartAndComplete)
{
    ChampEvening ce(1);
    auto ids = ce.people(2);

    auto &cfg = ce.champs().draft.config;
    cfg = {};
    cfg.format = Format::cup;
    cfg.name = "A2 1-Mic Cup";
    cfg.cup_format = CupMatchFormat::single;
    cfg.third_place_playoff = false;
    ce.champs().draft.ids = ids;

    ASSERT_TRUE(ce.champs().begin(ce.state(), 1, 202));
    ASSERT_TRUE(ce.champs().launch_active_round(ce.state(), ce.games(), 1));
    EXPECT_EQ(ce.state().game.mode, game::Mode::duel);

    auto voice = [&](Id id) -> game::Voice
    { return id == ids[0] ? game::good() : game::partly(0.5); };

    ASSERT_TRUE(ce.play_launched_game(voice));
    // Sequential 1-mic duel MUST have executed 2 separate acts (1 handover)!
    EXPECT_EQ(ce.acts_completed, 2);
    EXPECT_EQ(ce.next_act_routes, 1);
    EXPECT_TRUE(ce.state().championship.finished());
    ASSERT_EQ(ce.state().championship.winners.size(), 1u);
    EXPECT_EQ(ce.state().championship.winners[0], ids[0]);
}

TEST(ChampionshipLifecycle, A2_SequentialCupSizesFormatsRotationAndMicSwitching)
{
    // 4-player, 8-player, and 16-player 1-mic Cups
    for (int n : {4, 8, 16})
    {
        ChampEvening ce(1, 8, 4);
        auto ids = ce.people(n);
        auto &cfg = ce.champs().draft.config;
        cfg = {};
        cfg.format = Format::cup;
        cfg.name = "1-Mic Cup " + std::to_string(n);
        cfg.cup_format = CupMatchFormat::single;
        cfg.third_place_playoff = true;
        ce.champs().draft.ids = ids;

        ASSERT_TRUE(ce.champs().begin(ce.state(), 1, 300 + std::uint64_t(n)));
        auto voice = [&](Id id) -> game::Voice { return game::partly(0.35 + 0.04 * double(id)); };
        ASSERT_TRUE(ce.play_to_completion(voice, 64)) << "n=" << n;
        EXPECT_EQ(ce.state().championship.winners.size(), 1u);
        // Every match had 2 sequential acts!
        EXPECT_EQ(ce.acts_completed, ce.songs_completed * 2);
    }

    // Fair first-singer rotation across Bo3 and switching 1 mic <-> 2 mics between matches
    {
        ChampEvening ce(1, 8, 4);
        auto ids = ce.people(4);
        auto &cfg = ce.champs().draft.config;
        cfg = {};
        cfg.format = Format::cup;
        cfg.cup_format = CupMatchFormat::best_of_3;
        cfg.third_place_playoff = false;
        ce.champs().draft.ids = ids;

        ASSERT_TRUE(ce.champs().begin(ce.state(), 1, 350));
        const auto *m0 = ce.state().championship.active_match();
        ASSERT_NE(m0, nullptr);
        const Id pa = m0->player_a;
        const Id pb = m0->player_b;

        // Song 1 on 1 mic: pa sings first
        ASSERT_TRUE(ce.champs().launch_active_round(ce.state(), ce.games(), 1));
        EXPECT_EQ(ce.state().game.members[0].id, pa);
        ASSERT_TRUE(ce.play_launched_game([&](Id id)
                                          { return id == pa ? game::good() : game::partly(0.4); }));

        // Song 2 on 1 mic: pb sings first (fair rotation!)
        ASSERT_TRUE(ce.champs().launch_active_round(ce.state(), ce.games(), 1));
        EXPECT_EQ(ce.state().game.members[0].id, pb);
        ASSERT_TRUE(ce.play_launched_game([&](Id id)
                                          { return id == pb ? game::good() : game::partly(0.4); }));

        // Song 3 on 2 mics (switch from 1 -> 2 mics mid-tournament!): simultaneous!
        ce.env.mics = 2;
        const int acts_before = ce.acts_completed;
        ASSERT_TRUE(ce.champs().launch_active_round(ce.state(), ce.games(), 2));
        ASSERT_TRUE(ce.play_launched_game([&](Id id)
                                          { return id == pa ? game::good() : game::partly(0.4); }));
        EXPECT_EQ(ce.acts_completed - acts_before, 1); // Simultaneous 1 act!

        // Switch back 2 -> 1 mic for next match!
        ce.env.mics = 1;
        ASSERT_TRUE(
            ce.play_to_completion([&](Id id) { return game::partly(0.4 + 0.1 * double(id)); }, 32));
        EXPECT_TRUE(ce.state().championship.finished());
    }
}

// ---- A3: Multi-act completion routing & B4: Participant fairness ----

TEST(ChampionshipLifecycle, A3_MultiActRoutingAndParticipantFairness)
{
    // 8-player Classic League with 2 mics -> 4 acts of 2 singers per round!
    {
        ChampEvening ce(2, 6, 4);
        auto ids = ce.people(8);
        auto &cfg = ce.champs().draft.config;
        cfg = {};
        cfg.format = Format::league;
        cfg.league_variant = LeagueVariant::classic;
        cfg.round_count = 2;
        ce.champs().draft.ids = ids;

        ASSERT_TRUE(ce.champs().begin(ce.state(), 2, 501));
        ASSERT_TRUE(ce.champs().launch_active_round(ce.state(), ce.games(), 2));
        ASSERT_TRUE(
            ce.games().choose(ce.state(), *ce.env.library, "champ_song_0", ce.env.read()).empty());
        ce.state().game.deal(ce.env.slots());
        ASSERT_EQ(ce.state().game.round()->acts.size(), 4u);

        auto voice = [&](Id id) -> game::Voice { return game::partly(0.3 + 0.08 * double(id)); };

        // Sing Acts 0, 1, 2 -> each MUST route to games_next_act and NOT settle championship!
        for (int a = 0; a < 3; ++a)
        {
            ASSERT_TRUE(ce.env.sing(voice));
            const auto route =
                ce.champs().on_song_finished(ce.state(), ce.games(), false, true, false, 90);
            EXPECT_EQ(route, PostSongRoute::games_next_act) << "act=" << a;
            EXPECT_EQ(ce.state().championship.completed_rounds.size(), 0u);
        }
        // Sing Act 3 (final act) -> MUST ingest all 8 singers and route to championship!
        ASSERT_TRUE(ce.env.sing(voice));
        const auto route =
            ce.champs().on_song_finished(ce.state(), ce.games(), false, true, false, 90);
        EXPECT_EQ(route, PostSongRoute::championship);
        ASSERT_EQ(ce.state().championship.completed_rounds.size(), 1u);
        EXPECT_EQ(ce.state().championship.completed_rounds[0].performances.size(), 8u);
        for (Id id : ids)
            EXPECT_EQ(ce.state().championship.member(id)->rounds_played, 1);
    }

    // 16-player fairness across Classic League (1 mic & 4 mics) and Custom with Golden Duel heats
    {
        ChampEvening ce(4, 6, 4);
        auto ids = ce.people(16);
        auto &cfg = ce.champs().draft.config;
        cfg = {};
        cfg.format = Format::custom;
        cfg.name = "16-Player Fairness";
        PlannedRound r0;
        r0.index = 0;
        r0.type = RoundType::golden_duel; // 2-player mode -> 8 heats of 2!
        PlannedRound r1;
        r1.index = 1;
        r1.type = RoundType::save_show; // 4-player mode -> 4 heats of 4!
        r1.is_coop_bonus = true;
        cfg.custom_rounds = {r0, r1};
        ce.champs().draft.ids = ids;

        ASSERT_TRUE(ce.champs().begin(ce.state(), 4, 502));
        ASSERT_TRUE(ce.play_to_completion([](Id) { return game::good(); }, 32));
        EXPECT_EQ(ce.state().championship.completed_rounds.size(), 2u);
        // Every single one of the 16 participants MUST have performed in BOTH rounds!
        for (Id id : ids)
        {
            const auto *m = ce.state().championship.member(id);
            ASSERT_NE(m, nullptr);
            EXPECT_EQ(m->rounds_played, 2) << "Participant " << id << " was excluded!";
        }
    }
}

// ---- A4: Monotonic performance IDs, Bo3/Bo5, tiebreaks, idempotency ----

TEST(ChampionshipDefectRepro, A4_BestOfThreeCupSecondSongNotRejectedAsDuplicate)
{
    ChampEvening ce(2, 8, 4);
    auto ids = ce.people(2);

    auto &cfg = ce.champs().draft.config;
    cfg = {};
    cfg.format = Format::cup;
    cfg.name = "A4 Bo3 Cup";
    cfg.cup_format = CupMatchFormat::best_of_3;
    cfg.third_place_playoff = false;
    ce.champs().draft.ids = ids;

    ASSERT_TRUE(ce.champs().begin(ce.state(), 2, 404));
    auto voice = [&](Id id) -> game::Voice
    { return id == ids[0] ? game::good() : game::partly(0.5); };

    // Song 1 of Bo3
    ASSERT_TRUE(ce.champs().launch_active_round(ce.state(), ce.games(), 2));
    ASSERT_TRUE(ce.play_launched_game(voice));
    ASSERT_FALSE(ce.state().championship.finished());
    EXPECT_EQ(ce.state().championship.active_match()->wins_a, 1);

    // Song 2 of Bo3 (must succeed without manual s.game reset and without key collision!)
    ASSERT_TRUE(ce.champs().launch_active_round(ce.state(), ce.games(), 2));
    ASSERT_TRUE(ce.play_launched_game(voice));
    EXPECT_TRUE(ce.state().championship.finished());
    EXPECT_EQ(ce.state().championship.winners[0], ids[0]);
}

TEST(ChampionshipLifecycle, A4_Bo5TiebreaksAndDuplicateRejectionAndTransactionalValidation)
{
    // Bo5 ending 3-2 with a tiebreak draw in the middle!
    ChampEvening ce(2, 10, 4);
    auto ids = ce.people(2);
    auto &cfg = ce.champs().draft.config;
    cfg = {};
    cfg.format = Format::cup;
    cfg.cup_format = CupMatchFormat::best_of_5;
    cfg.tiebreak_rule = TiebreakRule::sing_off;
    cfg.third_place_playoff = false;
    ce.champs().draft.ids = ids;

    ASSERT_TRUE(ce.champs().begin(ce.state(), 2, 405));
    const auto a_wins = [&](Id id) { return id == ids[0] ? game::good() : game::partly(0.4); };
    const auto b_wins = [&](Id id) { return id == ids[1] ? game::good() : game::partly(0.4); };
    const auto draw = [&](Id) { return game::good(); };

    // 1-0, 1-1, draw (tiebreak!), 2-1, 2-2, 3-2
    ASSERT_TRUE(ce.champs().launch_active_round(ce.state(), ce.games(), 2));
    ASSERT_TRUE(ce.play_launched_game(a_wins));
    ASSERT_TRUE(ce.champs().launch_active_round(ce.state(), ce.games(), 2));
    ASSERT_TRUE(ce.play_launched_game(b_wins));
    ASSERT_TRUE(ce.champs().launch_active_round(ce.state(), ce.games(), 2));
    ASSERT_TRUE(ce.play_launched_game(draw));
    EXPECT_EQ(ce.state().championship.stage, Stage::tiebreak);
    ASSERT_TRUE(ce.champs().launch_active_round(ce.state(), ce.games(), 2));
    ASSERT_TRUE(ce.play_launched_game(a_wins));
    ASSERT_TRUE(ce.champs().launch_active_round(ce.state(), ce.games(), 2));
    ASSERT_TRUE(ce.play_launched_game(b_wins));
    ASSERT_TRUE(ce.champs().launch_active_round(ce.state(), ce.games(), 2));
    ASSERT_TRUE(ce.play_launched_game(a_wins));
    EXPECT_TRUE(ce.state().championship.finished());
    EXPECT_EQ(ce.state().championship.winners[0], ids[0]);

    // Duplicate callback after completion must be rejected
    EXPECT_FALSE(ce.champs().ingest_game_result(ce.state(), ce.games(), 90));

    // Transactional validation: invalid apply_result does NOT mutate applied_keys or duration!
    Session s;
    Config lcfg;
    lcfg.format = Format::league;
    lcfg.round_count = 2;
    ASSERT_TRUE(s.begin(lcfg, {1, 2}, {}, 2, 77));
    EXPECT_FALSE(s.apply_result(0, "s1", "T", "A", 120, {})); // key <= 0 rejected
    EXPECT_TRUE(s.applied_keys.empty());
    EXPECT_EQ(s.total_duration_s, 0);
    EXPECT_TRUE(s.played_songs.empty());
}

// ---- Part E: Persistence v6 & Crash Recovery Fault Injection ----

TEST(ChampionshipRecovery, SaveReloadBetweenSequentialDuelSingersPreservesFirstSinger)
{
    MemFS fs;
    ChampEvening ce(1, 6, 4);
    auto ids = ce.people(2);
    auto &cfg = ce.champs().draft.config;
    cfg = {};
    cfg.format = Format::cup;
    cfg.cup_format = CupMatchFormat::single;
    cfg.third_place_playoff = false;
    ce.champs().draft.ids = ids;

    ASSERT_TRUE(ce.champs().begin(ce.state(), 1, 601));
    ASSERT_TRUE(ce.champs().launch_active_round(ce.state(), ce.games(), 1));
    ASSERT_TRUE(
        ce.games().choose(ce.state(), *ce.env.library, "champ_song_0", ce.env.read()).empty());
    ce.state().game.deal({0});

    // Singer A completes Act 0
    ASSERT_TRUE(
        ce.env.sing([&](Id id) { return id == ids[0] ? game::good() : game::partly(0.4); }));
    EXPECT_EQ(ce.champs().on_song_finished(ce.state(), ce.games(), false, true, false, 90),
              PostSongRoute::games_next_act);
    ASSERT_TRUE(ce.state().game.round()->acts[0].done);
    ASSERT_FALSE(ce.state().game.round()->acts[1].done);

    // Save to disk right between Singer A and Singer B!
    ASSERT_TRUE(ce.state().save(fs, "/party.dat"));

    // Simulate process restart: load into fresh party::State!
    party::State reloaded;
    ASSERT_TRUE(reloaded.load(fs, "/party.dat"));
    EXPECT_TRUE(reloaded.championship.active());
    EXPECT_EQ(reloaded.championship.stage, Stage::interrupted);
    ASSERT_TRUE(reloaded.championship.resume_from_interruption());
    // Singer A's completed act MUST still be preserved!
    ASSERT_TRUE(reloaded.game.round()->acts[0].done);
    ASSERT_FALSE(reloaded.game.round()->acts[1].done);
    EXPECT_TRUE(champ::Host::owns_game(reloaded));

    // Finish Singer B on the reloaded state without repeating Singer A!
    ce.state() = std::move(reloaded);
    ASSERT_TRUE(
        ce.env.sing([&](Id id) { return id == ids[0] ? game::good() : game::partly(0.4); }));
    EXPECT_EQ(ce.champs().on_song_finished(ce.state(), ce.games(), false, true, false, 90),
              PostSongRoute::championship);
    EXPECT_TRUE(ce.state().championship.finished());
    EXPECT_EQ(ce.state().championship.winners[0], ids[0]);
}

TEST(ChampionshipRecovery, AtomicWriteFailurePreservesPreviousValidSaveAndRejectsCorrupt)
{
    MemFS fs;
    ChampEvening ce(2, 6, 4);
    auto ids = ce.people(4);
    auto &cfg = ce.champs().draft.config;
    cfg = {};
    cfg.format = Format::league;
    cfg.round_count = 3;
    ce.champs().draft.ids = ids;

    ASSERT_TRUE(ce.champs().begin(ce.state(), 2, 701));
    ASSERT_TRUE(ce.champs().launch_active_round(ce.state(), ce.games(), 2));
    ASSERT_TRUE(ce.play_launched_game([](Id) { return game::good(); }));
    ASSERT_TRUE(ce.state().save(fs, "/party.dat"));

    // Fault-inject atomic write failure on round 2: previous valid save must remain intact!
    fs.fail_next_write = true;
    EXPECT_FALSE(ce.state().save(fs, "/party.dat"));

    party::State recovered;
    ASSERT_TRUE(recovered.load(fs, "/party.dat"));
    EXPECT_EQ(recovered.championship.completed_rounds.size(), 1u);

    // Unsupported future version rejected safely
    fs.files["/future.dat"] = "GoldenNote party 99\n0\n";
    party::State bad;
    EXPECT_FALSE(bad.load(fs, "/future.dat"));

    // Truncated save rejected safely
    std::string trunc = fs.files["/party.dat"];
    trunc.resize(trunc.size() / 2);
    fs.files["/trunc.dat"] = trunc;
    EXPECT_FALSE(bad.load(fs, "/trunc.dat"));
}

TEST(ChampionshipAudit, MysterySongRedactionAndModifierIsolation)
{
    ChampEvening ce(2, 6, 4);
    auto ids = ce.people(4);
    auto &cfg = ce.champs().draft.config;
    cfg = {};
    cfg.format = Format::league;
    cfg.league_variant = LeagueVariant::challenge;
    cfg.song_policy = SongPolicy::mystery;
    cfg.round_count = 2;
    ce.champs().draft.ids = ids;

    ASSERT_TRUE(ce.champs().begin(ce.state(), 2, 801));
    ASSERT_TRUE(ce.champs().launch_active_round(ce.state(), ce.games(), 2));
    EXPECT_TRUE(ce.state().modifiers.has(mods::ModifierId::mystery));
    ASSERT_TRUE(
        ce.games().choose(ce.state(), *ce.env.library, "champ_song_0", ce.env.read()).empty());
    EXPECT_FALSE(ce.games().mystery_revealed);

    // Phone JSON must NOT reveal the song title while mystery_revealed is false!
    const std::string pj = ce.games().phone(ce.state(), ids[0], 0);
    EXPECT_EQ(pj.find("champ_song_0"), std::string::npos);
    EXPECT_NE(pj.find("Mystery Song"), std::string::npos);

    ASSERT_TRUE(ce.play_launched_game([](Id) { return game::good(); }));
    // After championship round settles & releases owned game, modifiers must NOT leak!
    EXPECT_FALSE(ce.state().modifiers.any());
}

// ---- Phase 3E / 2.1: Centralized Resume Championship Decision & Cold-Restart Paths ----

TEST(ChampionshipResumeUI, OneMicCupBetweenSingersReopensHandoverAndMatchesUninterrupted)
{
    // Reference uninterrupted run
    ChampEvening ref(1, 6, 4);
    auto ref_ids = ref.people(2);
    auto ref_voice = [&](Id id) -> game::Voice
    { return id == ref_ids[0] ? game::good() : game::partly(0.45); };
    ref.champs().draft.config = {};
    ref.champs().draft.config.format = Format::cup;
    ref.champs().draft.config.cup_format = CupMatchFormat::single;
    ref.champs().draft.config.third_place_playoff = false;
    ref.champs().draft.ids = ref_ids;
    ASSERT_TRUE(ref.champs().begin(ref.state(), 1, 901));
    ASSERT_TRUE(ref.champs().launch_active_round(ref.state(), ref.games(), 1));
    ASSERT_TRUE(
        ref.games().choose(ref.state(), *ref.env.library, "champ_song_0", ref.env.read()).empty());
    ref.state().game.deal({0});
    ASSERT_TRUE(ref.play_launched_game(ref_voice));
    ASSERT_TRUE(ref.state().championship.finished());

    // Interrupted + cold-restarted run using Host::resume_session() (the real UI Resume path)
    MemFS fs;
    ChampEvening ce(1, 6, 4);
    auto ids = ce.people(2);
    auto voice = [&](Id id) -> game::Voice
    { return id == ids[0] ? game::good() : game::partly(0.45); };
    ce.champs().draft.config = ref.champs().draft.config;
    ce.champs().draft.ids = ids;
    ASSERT_TRUE(ce.champs().begin(ce.state(), 1, 901));
    ASSERT_TRUE(ce.champs().launch_active_round(ce.state(), ce.games(), 1));
    ASSERT_TRUE(
        ce.games().choose(ce.state(), *ce.env.library, "champ_song_0", ce.env.read()).empty());
    ce.state().game.deal({0});

    // Singer A completes Act 0
    ASSERT_TRUE(ce.env.sing(voice));
    EXPECT_EQ(ce.champs().on_song_finished(ce.state(), ce.games(), false, true, false, 90),
              PostSongRoute::games_next_act);
    const int saved_perf_id = ce.state().championship.active_performance_id;
    ASSERT_GT(saved_perf_id, 0);
    ASSERT_TRUE(ce.state().save(fs, "/party.dat"));

    // Cold restart into fresh state + fresh hosts
    ChampEvening restarted(1, 6, 4);
    ASSERT_TRUE(restarted.state().load(fs, "/party.dat"));
    EXPECT_EQ(restarted.state().championship.stage, Stage::interrupted);
    EXPECT_EQ(Host::page_for(restarted.state().championship), Page::recovery);

    // Selecting Resume Championship must reopen GamesScreen at Page::intro (Singer B handover),
    // NOT route to Page::round_intro / fail launch_active_round, and must NOT allocate a new ID.
    const auto d1 = restarted.champs().resume_session(restarted.state(), restarted.games(), 1,
                                                      restarted.env.library.get());
    EXPECT_EQ(d1.target, ResumeTarget::games_screen);
    EXPECT_EQ(d1.games_page, game::Page::intro);
    EXPECT_EQ(restarted.state().championship.active_performance_id, saved_perf_id);
    ASSERT_TRUE(restarted.state().game.round()->acts[0].done);
    ASSERT_FALSE(restarted.state().game.round()->acts[1].done);

    // Repeated Resume must be completely idempotent
    const auto d2 = restarted.champs().resume_session(restarted.state(), restarted.games(), 1,
                                                      restarted.env.library.get());
    EXPECT_EQ(d2.target, ResumeTarget::games_screen);
    EXPECT_EQ(d2.games_page, game::Page::intro);
    EXPECT_EQ(restarted.state().championship.active_performance_id, saved_perf_id);

    // Finish Singer B without replaying Singer A
    ASSERT_TRUE(restarted.env.sing(voice));
    EXPECT_EQ(restarted.champs().on_song_finished(restarted.state(), restarted.games(), false, true,
                                                  false, 90),
              PostSongRoute::championship);
    ASSERT_TRUE(restarted.state().championship.finished());
    EXPECT_EQ(restarted.state().championship.winners, ref.state().championship.winners);
    EXPECT_EQ(restarted.state().championship.completed_rounds.size(),
              ref.state().championship.completed_rounds.size());
}

TEST(ChampionshipResumeUI, EightPlayerTwoMicLeagueBetweenActs2And3PreservesEarlierActs)
{
    MemFS fs;
    ChampEvening ce(2, 6, 4);
    auto ids = ce.people(8);
    auto voice = [&](Id id) -> game::Voice
    { return game::partly(0.35 + 0.08 * double((id - 1) % 8)); };

    ce.champs().draft.config = {};
    ce.champs().draft.config.format = Format::league;
    ce.champs().draft.config.round_count = 2;
    ce.champs().draft.ids = ids;
    ASSERT_TRUE(ce.champs().begin(ce.state(), 2, 902));
    ASSERT_TRUE(ce.champs().launch_active_round(ce.state(), ce.games(), 2));
    ASSERT_TRUE(
        ce.games().choose(ce.state(), *ce.env.library, "champ_song_0", ce.env.read()).empty());
    ce.state().game.deal({0, 1});
    ASSERT_EQ(ce.state().game.round()->acts.size(), 4u); // 8 singers / 2 mics = 4 acts

    // Complete Acts 0 and 1 (4 singers done, 4 singers remaining)
    for (int a = 0; a < 2; ++a)
    {
        ASSERT_TRUE(ce.env.sing(voice));
        EXPECT_EQ(ce.champs().on_song_finished(ce.state(), ce.games(), false, true, false, 90),
                  PostSongRoute::games_next_act);
    }
    ASSERT_TRUE(ce.state().game.round()->acts[0].done);
    ASSERT_TRUE(ce.state().game.round()->acts[1].done);
    ASSERT_FALSE(ce.state().game.round()->acts[2].done);
    ASSERT_TRUE(ce.state().save(fs, "/party.dat"));

    ChampEvening restarted(2, 6, 4);
    ASSERT_TRUE(restarted.state().load(fs, "/party.dat"));
    const auto dec = restarted.champs().resume_session(restarted.state(), restarted.games(), 2,
                                                       restarted.env.library.get());
    EXPECT_EQ(dec.target, ResumeTarget::games_screen);
    EXPECT_EQ(dec.games_page, game::Page::intro);
    EXPECT_EQ(restarted.state().game.round()->act_index(), 2);

    // Complete Acts 2 and 3 and then Round 2
    ASSERT_TRUE(restarted.play_launched_game(voice));
    EXPECT_EQ(restarted.state().championship.completed_rounds.size(), 1u);
    ASSERT_TRUE(restarted.play_to_completion(voice));
    EXPECT_TRUE(restarted.state().championship.finished());
    EXPECT_EQ(restarted.state().championship.completed_rounds.size(), 2u);
}

TEST(ChampionshipResumeUI, SettledUnappliedResultRecoversOnceAndNeverReplays)
{
    MemFS fs;
    ChampEvening ce(2, 6, 4);
    auto ids = ce.people(4);
    ce.champs().draft.config = {};
    ce.champs().draft.config.format = Format::league;
    ce.champs().draft.config.round_count = 2;
    ce.champs().draft.ids = ids;
    ASSERT_TRUE(ce.champs().begin(ce.state(), 2, 903));
    ASSERT_TRUE(ce.champs().launch_active_round(ce.state(), ce.games(), 2));
    ASSERT_TRUE(
        ce.games().choose(ce.state(), *ce.env.library, "champ_song_0", ce.env.read()).empty());

    // Sing all acts so s.game settles into Stage::results, then crash/save BEFORE ingest!
    while (ce.state().game.stage == game::Stage::intro)
        ASSERT_TRUE(ce.env.sing([](Id) { return game::good(); }));
    ASSERT_TRUE(ce.state().game.round()->settled);
    ASSERT_EQ(ce.state().championship.completed_rounds.size(), 0u);
    ASSERT_TRUE(ce.state().save(fs, "/party.dat"));

    ChampEvening restarted(2, 6, 4);
    ASSERT_TRUE(restarted.state().load(fs, "/party.dat"));
    const auto d1 = restarted.champs().resume_session(restarted.state(), restarted.games(), 2,
                                                      restarted.env.library.get());
    EXPECT_EQ(d1.target, ResumeTarget::championship_page);
    EXPECT_TRUE(d1.settled_pending_result);
    EXPECT_EQ(d1.championship_page, Page::round_results);
    EXPECT_EQ(restarted.state().championship.completed_rounds.size(), 1u);
    EXPECT_FALSE(Host::owns_game(restarted.state()));

    // Calling resume_session again must NOT replay the result
    const auto d2 = restarted.champs().resume_session(restarted.state(), restarted.games(), 2,
                                                      restarted.env.library.get());
    EXPECT_EQ(d2.target, ResumeTarget::championship_page);
    EXPECT_FALSE(d2.settled_pending_result);
    EXPECT_EQ(restarted.state().championship.completed_rounds.size(), 1u);
}

TEST(ChampionshipResumeUI, MidSongInterruptionReopensRetryWithoutAutoStartAndProtectsStandalone)
{
    MemFS fs;
    ChampEvening ce(2, 6, 4);
    auto ids = ce.people(4);
    ce.champs().draft.config = {};
    ce.champs().draft.config.format = Format::league;
    ce.champs().draft.config.round_count = 2;
    ce.champs().draft.ids = ids;
    ASSERT_TRUE(ce.champs().begin(ce.state(), 2, 904));
    ASSERT_TRUE(ce.champs().launch_active_round(ce.state(), ce.games(), 2));
    ASSERT_TRUE(
        ce.games().choose(ce.state(), *ce.env.library, "champ_song_0", ce.env.read()).empty());
    // Enter loading/playing mid-song, then save/crash
    ASSERT_TRUE(ce.games().perform(ce.state()));
    ASSERT_TRUE(ce.state().save(fs, "/party.dat"));

    ChampEvening restarted(2, 6, 4);
    ASSERT_TRUE(restarted.state().load(fs, "/party.dat"));
    EXPECT_EQ(restarted.state().game.stage, game::Stage::interrupted);
    const auto dec = restarted.champs().resume_session(restarted.state(), restarted.games(), 2,
                                                       restarted.env.library.get());
    EXPECT_EQ(dec.target, ResumeTarget::games_screen);
    EXPECT_EQ(dec.games_page, game::Page::interrupted);
    EXPECT_NE(restarted.state().game.stage, game::Stage::playing);

    // Missing media check: empty library must block with a clear explanation
    ::karaoke::Library empty_lib;
    const auto miss =
        restarted.champs().resume_session(restarted.state(), restarted.games(), 2, &empty_lib);
    EXPECT_EQ(miss.target, ResumeTarget::none);
    EXPECT_EQ(miss.championship_page, Page::recovery);
    EXPECT_FALSE(miss.message.empty());

    // Standalone game protection: if an unowned standalone game is active, resume MUST NOT clobber
    restarted.champs().release_owned_game(restarted.state(), restarted.games(), true);
    restarted.state().championship.interrupt("Paused for standalone");
    ASSERT_TRUE(restarted.env.begin(game::Mode::duel, {ids[0], ids[1]}, {}, 555));
    EXPECT_FALSE(Host::owns_game(restarted.state()));
    const auto blocked = restarted.champs().resume_session(restarted.state(), restarted.games(), 2,
                                                           restarted.env.library.get());
    EXPECT_EQ(blocked.target, ResumeTarget::none);
    EXPECT_TRUE(restarted.state().game.active());
    EXPECT_EQ(restarted.state().game.seed, 555u);
    EXPECT_FALSE(blocked.message.empty());
}

// ---- Phase 3E / 2.2: Multi-Heat Cooperative Aggregation ----

TEST(ChampionshipCoopHeatAgg, SixteenSingersFourSaveTheShowHeatsOppositeFirstLastAndOrderInvariance)
{
    // Direct unit check on coop::HeatAggregate for 16 singers across 4 Save the Show heats:
    // Heat 1 fails show, Heats 2-4 succeed at 90% -> primary MUST fail (earlier failure cannot
    // vanish).
    auto make_save_heat = [](int start_id, int count, int energy_pm, bool failed, int acc_pm,
                             int encores_used) -> coop::SavedState
    {
        coop::SavedState s;
        s.active = true;
        s.mode = game::Mode::save_show;
        s.level = 1;
        s.crowd_energy_pm = failed ? 0 : energy_pm;
        s.avg_energy_pm = failed ? 200 : energy_pm;
        s.peak_energy_pm = std::max(600, s.crowd_energy_pm);
        s.low_energy_pm = failed ? 0 : std::min(600, energy_pm);
        s.show_failed = failed;
        s.primary_passed = !failed;
        s.encores_used = encores_used;
        s.encores_left = encores_used > 0 ? 0 : 1;
        s.had_no_encore_objective = true;
        for (int i = 0; i < count; ++i)
        {
            coop::Contribution ct;
            ct.id = start_id + i;
            ct.available_us = 10000000;
            ct.earned_us = (ct.available_us * acc_pm) / 10000;
            ct.accuracy = acc_pm;
            s.contributions.push_back(ct);
        }
        return s;
    };

    // Opposite first/last: Heat 1 fails, Heats 2..4 pass
    {
        coop::HeatAggregate agg;
        ASSERT_TRUE(agg.add_heat(1, make_save_heat(1, 4, 0, true, 1500, 1), game::Mode::save_show));
        ASSERT_TRUE(
            agg.add_heat(2, make_save_heat(5, 4, 900, false, 9000, 0), game::Mode::save_show));
        ASSERT_TRUE(
            agg.add_heat(3, make_save_heat(9, 4, 920, false, 9200, 0), game::Mode::save_show));
        ASSERT_TRUE(
            agg.add_heat(4, make_save_heat(13, 4, 950, false, 9500, 0), game::Mode::save_show));
        // Duplicate perf_id must be rejected idempotently
        EXPECT_FALSE(
            agg.add_heat(2, make_save_heat(5, 4, 900, false, 9000, 0), game::Mode::save_show));

        const auto fin = agg.finalize();
        EXPECT_TRUE(fin.show_failed);
        EXPECT_FALSE(fin.primary_passed);
        EXPECT_EQ(fin.rating, coop::Rating::none);
        EXPECT_EQ(fin.contributions.size(), 16u);
        EXPECT_EQ(fin.encores_used, 1);
    }

    // Uneven groups + order invariance: 4 singers @ 900pm + 1 singer @ 400pm
    // Weighted energy = (4*900 + 1*400) / 5 = 4000 / 5 = 800pm (NOT unweighted 650pm!)
    {
        const auto h_big = make_save_heat(1, 4, 900, false, 8800, 0);
        const auto h_small = make_save_heat(5, 1, 400, false, 5000, 0);

        coop::HeatAggregate fwd;
        ASSERT_TRUE(fwd.add_heat(10, h_big, game::Mode::save_show));
        ASSERT_TRUE(fwd.add_heat(11, h_small, game::Mode::save_show));
        const auto f1 = fwd.finalize();

        coop::HeatAggregate rev;
        ASSERT_TRUE(rev.add_heat(11, h_small, game::Mode::save_show));
        ASSERT_TRUE(rev.add_heat(10, h_big, game::Mode::save_show));
        const auto f2 = rev.finalize();

        EXPECT_EQ(f1.crowd_energy_pm, 800);
        EXPECT_EQ(f1.crowd_energy_pm, f2.crowd_energy_pm);
        EXPECT_EQ(f1.team_accuracy, f2.team_accuracy);
        EXPECT_EQ(f1.rating, f2.rating);
        EXPECT_EQ(f1.primary_passed, f2.primary_passed);
        EXPECT_EQ(f1.objectives.size(), f2.objectives.size());
        EXPECT_EQ(f1.awards.size(), f2.awards.size());
    }
}

TEST(ChampionshipCoopHeatAgg, PerfectHarmonyFourSingersTwoMicsAndRelayFollowUpHeats)
{
    // Perfect Harmony: 2 heats of 2 singers with different overlap durations (weighted by
    // overlap_total_us)
    coop::SavedState hh1;
    hh1.active = true;
    hh1.mode = game::Mode::harmony;
    hh1.level = 1;
    hh1.overlap_hit_us = 9000000;
    hh1.overlap_total_us = 10000000; // 90% coverage on 10s
    hh1.synced_phrases = 4;
    hh1.total_overlap_phrases = 5;
    hh1.best_harmony_streak = 12;
    hh1.harmony_streak_target = 6;
    hh1.contributions = {{1, 9000, 9000000, 10000000, 0, 1, 10},
                         {2, 8600, 8600000, 10000000, 0, 1, 10}};

    coop::SavedState hh2;
    hh2.active = true;
    hh2.mode = game::Mode::harmony;
    hh2.level = 1;
    hh2.overlap_hit_us = 1000000;
    hh2.overlap_total_us = 2000000; // 50% coverage on 2s
    hh2.synced_phrases = 1;
    hh2.total_overlap_phrases = 1;
    hh2.best_harmony_streak = 4;
    hh2.harmony_streak_target = 6;
    hh2.contributions = {{3, 6000, 6000000, 10000000, 0, 0, 3},
                         {4, 6400, 6400000, 10000000, 0, 0, 3}};

    coop::HeatAggregate ha1, ha2;
    ASSERT_TRUE(ha1.add_heat(1, hh1, game::Mode::harmony));
    ASSERT_TRUE(ha1.add_heat(2, hh2, game::Mode::harmony));
    ASSERT_TRUE(ha2.add_heat(2, hh2, game::Mode::harmony));
    ASSERT_TRUE(ha2.add_heat(1, hh1, game::Mode::harmony));
    const auto hf1 = ha1.finalize();
    const auto hf2 = ha2.finalize();

    // Expected: team_acc = (9000+8600+6000+6400)/4 = 7500;
    // coverage = (9M+1M)/(10M+2M) = 10/12 = 8333;
    // sync_timing = (4+1)/(5+1) = 5/6 = 8333;
    // harmony_score = (7500*60 + 8333*30 + 8333*10 + 50)/100 = 7833.
    EXPECT_EQ(hf1.team_accuracy, 7500);
    EXPECT_EQ(hf1.vocal_coverage, 8333);
    EXPECT_EQ(hf1.sync_timing, 8333);
    EXPECT_EQ(hf1.harmony_score, 7833);
    EXPECT_EQ(hf1.best_harmony_streak, 12);
    EXPECT_TRUE(hf1.primary_passed);
    EXPECT_EQ(hf1.harmony_score, hf2.harmony_score);
    EXPECT_EQ(hf1.rating, hf2.rating);

    // Relay Karaoke: main heat (4 singers, 40s) + short follow-up heat (1 singer, 10s)
    // Recovery bonus must stay bounded <= 300 across heats!
    coop::SavedState rh1;
    rh1.active = true;
    rh1.mode = game::Mode::relay;
    rh1.level = 1;
    rh1.relay_target = 6000;
    rh1.completed_sections = 4;
    rh1.total_sections = 4;
    rh1.successful_handovers = 3;
    rh1.best_relay_streak = 4;
    rh1.team_recoveries = 2; // +300
    rh1.contributions = {{1, 8000, 8000000, 10000000, 1, 0, 0},
                         {2, 8000, 8000000, 10000000, 1, 0, 0},
                         {3, 8000, 8000000, 10000000, 1, 0, 0},
                         {4, 8000, 8000000, 10000000, 1, 0, 0}};

    coop::SavedState rh2;
    rh2.active = true;
    rh2.mode = game::Mode::relay;
    rh2.level = 1;
    rh2.relay_target = 6000;
    rh2.completed_sections = 1;
    rh2.total_sections = 2;
    rh2.successful_handovers = 1;
    rh2.best_relay_streak = 1;
    rh2.team_recoveries = 2; // total recoveries = 4, bonus still capped at +300!
    rh2.contributions = {{5, 3000, 3000000, 10000000, 2, 0, 0}};

    coop::HeatAggregate ra;
    ASSERT_TRUE(ra.add_heat(1, rh1, game::Mode::relay));
    ASSERT_TRUE(ra.add_heat(2, rh2, game::Mode::relay));
    const auto rf = ra.finalize();
    // Base acc = (32M + 3M) / 50M = 7000; bounded bonus = +300 -> 7300
    EXPECT_EQ(rf.team_accuracy, 7000);
    EXPECT_EQ(rf.relay_score, 7300);
    EXPECT_EQ(rf.completed_sections, 5);
    EXPECT_EQ(rf.total_sections, 6);
    EXPECT_TRUE(rf.primary_passed);
    // Optional relay_sections objective must be FAILED because 5 < 6!
    bool found_sec_obj = false;
    for (const auto &o : rf.objectives)
        if (o.kind == coop::ObjectiveKind::relay_sections)
        {
            found_sec_obj = true;
            EXPECT_FALSE(o.completed);
        }
    EXPECT_TRUE(found_sec_obj);
}

TEST(ChampionshipCoopHeatAgg, WorldTourMultiHeatSaveReloadBetweenHeatsPersistsAggregate)
{
    MemFS fs;
    ChampEvening ce(2, 8, 6);
    auto ids = ce.people(8); // 8 singers -> 2 Save the Show heats of 4 singers!
    ce.champs().draft.config = {};
    ce.champs().draft.config.format = Format::world_tour;
    ce.champs().draft.config.name = "World Tour 8P";
    ce.champs().draft.config.cooperative = true;
    ce.champs().draft.config.difficulty = 1;
    ce.champs().draft.ids = ids;

    ASSERT_TRUE(ce.champs().begin(ce.state(), 2, 905));
    // Round 0 of World Tour is Save the Show; 8 singers split into 4 + 4 heats
    ASSERT_TRUE(ce.champs().launch_active_round(ce.state(), ce.games(), 2));
    ASSERT_EQ(ce.state().championship.heat_remaining.size(), 4u);

    // Heat 1: terrible singing so Save the Show fails on Heat 1 (or low energy)
    ASSERT_TRUE(ce.play_launched_game([](Id) { return game::partly(0.0); }));
    EXPECT_TRUE(ce.state().championship.has_pending_heats());
    EXPECT_EQ(ce.state().championship.heat_coop.heat_count, 1);

    // Save to party.dat v7 between Heat 1 and Heat 2 and reload into fresh state!
    ASSERT_TRUE(ce.state().save(fs, "/party.dat"));
    ChampEvening restarted(2, 8, 6);
    ASSERT_TRUE(restarted.state().load(fs, "/party.dat"));
    EXPECT_EQ(restarted.state().championship.heat_remaining.size(), 4u);
    EXPECT_EQ(restarted.state().championship.heat_coop.heat_count, 1);

    // Resume via UI path, launch Heat 2, and sing perfectly!
    const auto dec = restarted.champs().resume_session(restarted.state(), restarted.games(), 2,
                                                       restarted.env.library.get());
    EXPECT_EQ(dec.target, ResumeTarget::championship_page);
    ASSERT_TRUE(restarted.champs().launch_active_round(restarted.state(), restarted.games(), 2));
    ASSERT_TRUE(restarted.play_launched_game([](Id) { return game::good(); }));

    // Final aggregated state must reflect ALL 8 singers and persist into phone JSON!
    EXPECT_EQ(restarted.state().coop.contributions.size(), 8u);
    EXPECT_EQ(restarted.state().championship.heat_coop.heat_count, 0); // reset after settlement
    const std::string pj = coop::phone_json(restarted.state().coop, ids[0], false);
    EXPECT_NE(pj.find("\"mode\":\"save_show\""), std::string::npos);
}

} // namespace
