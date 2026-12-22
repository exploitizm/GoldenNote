// GoldenNote - Phase 3D.1 Production-Path Championship Stress Test (1,000+ championships,
// 10,000+ rounds through real champ::Host + game::Host + SingSession + Referee + Scorer).
// Copyright (C) 2026 GoldenNote contributors
// SPDX-License-Identifier: GPL-3.0-or-later

#include "app/championship.hpp"
#include "app/championship_bracket.hpp"
#include "app/championship_campaign.hpp"
#include "app/championship_host.hpp"
#include "app/championship_league.hpp"
#include "app/championship_planner.hpp"
#include "app/game.hpp"
#include "app/game_host.hpp"
#include "app/party.hpp"
#include "game_sim.hpp"
#include "karaoke/file_system.hpp"

#include <gtest/gtest.h>

#include <algorithm>
#include <array>
#include <chrono>
#include <cstdio>
#include <map>
#include <random>
#include <string>
#include <vector>

namespace
{
using namespace hui::app;
using namespace hui::app::champ;

struct StressFS final : ::karaoke::FileSystem
{
    std::map<std::string, std::string> files;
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

TEST(ChampionshipProductionStress, OneThousandCompletedProductionChampionshipsAndTenThousandRounds)
{
    const auto t0 = std::chrono::steady_clock::now();
    constexpr std::uint64_t kSeed = 0x3D1574E550ULL;
    std::mt19937_64 rng(kSeed);

    // Build a fast deterministic library of short valid solo & duet charts.
    game::Evening env;
    env.step = 0.05; // 20 Hz frame step (SingSession still runs full 5ms pitch/scoring)
    for (int i = 0; i < 6; ++i)
    {
        game::Tune tune;
        tune.lines = 12;
        tune.notes = 4;
        tune.rest = 2;
        tune.length = 3;
        tune.golden = 4;
        tune.duet = (i % 2 == 1);
        env.song("stress_song_" + std::to_string(i), tune);
    }
    env.scan();

    StressFS fs;

    // Required telemetry counters (Section 13)
    int attempted = 0;
    int completed = 0;
    int abandoned = 0;
    int rounds_completed = 0;
    int songs_completed = 0;
    int acts_completed = 0;
    int sequential_duels = 0;
    int tiebreaks_completed = 0;
    int interruptions = 0;
    int recoveries = 0;
    int duplicates_rejected = 0;
    int failed_launches = 0;
    int failed_results = 0;
    int unexpected_transitions = 0;
    int deadlocks = 0;
    std::size_t max_save_bytes = 0;
    std::size_t max_phone_bytes = 0;
    std::array<int, kFormats> format_completed{};

    constexpr int kTargetChampionships = 1000;
    constexpr int kTargetRounds = 10000;

    while (completed < kTargetChampionships || rounds_completed < kTargetRounds)
    {
        ++attempted;
        const int fmt_idx = (attempted - 1) % kFormats;
        const Format fmt = Format(fmt_idx);

        // Fresh party every 5 championships so consecutive championships in one party are also
        // exercised heavily!
        if (attempted % 5 == 1 || !env.state().live)
        {
            env.host.state = {};
            env.host.games = {};
            env.host.championships = {};
            env.state().begin();
            const int n_people = (fmt == Format::world_tour || fmt == Format::custom)
                                     ? (1 + int(rng() % 4))
                                     : (2 + int(rng() % 5));
            env.people(n_people);
        }

        std::vector<Id> ids;
        for (const auto &p : env.state().people)
            if (p.here && !p.spectator)
                ids.push_back(p.id);
        if (ids.size() < 2 && fmt != Format::world_tour && fmt != Format::custom)
        {
            env.people(2 - int(ids.size()));
            ids.clear();
            for (const auto &p : env.state().people)
                if (p.here && !p.spectator)
                    ids.push_back(p.id);
        }

        const int mics = 1 + int(rng() % 4);
        env.mics = mics;
        // Vary frame step across 20 Hz, 30 Hz, 60 Hz for frame-rate invariance!
        env.step = (attempted % 3 == 0) ? 0.05 : (attempted % 3 == 1) ? (1.0 / 30.0) : 0.05;

        auto &chost = env.host.championships;
        auto &cfg = chost.draft.config;
        cfg = {};
        cfg.format = fmt;
        cfg.name = std::string(format_def(fmt).title) + " #" + std::to_string(attempted);
        cfg.difficulty = (fmt == Format::world_tour) ? 0 : int(rng() % 3);
        cfg.song_policy = SongPolicy(rng() % kSongPolicies);
        cfg.team_mode = (ids.size() >= 4 && (fmt == Format::league || fmt == Format::decathlon) &&
                         (rng() % 4 == 0));

        if (fmt == Format::cup)
        {
            cfg.cup_format = CupMatchFormat(rng() % 4);
            cfg.third_place_playoff = (ids.size() >= 4 && (rng() % 2 == 0));
            cfg.shuffled_seeding = (rng() % 2 == 0);
            cfg.tiebreak_rule = TiebreakRule::sing_off;
        }
        else if (fmt == Format::league)
        {
            cfg.round_count = 8 + int(rng() % 5); // 8..12 rounds
            cfg.league_variant = LeagueVariant(rng() % 2);
            cfg.league_scoring = LeagueScoring(rng() % 2);
        }
        else if (fmt == Format::decathlon)
        {
            cfg.decathlon_preset = DecathlonPreset(rng() % kDecathlonPresets);
            cfg.round_count = decathlon_preset_rounds(cfg.decathlon_preset);
        }
        else if (fmt == Format::custom)
        {
            const int n_rounds = (attempted % 25 == 0) ? kMaxCustomRounds : (6 + int(rng() % 8));
            cfg.round_count = n_rounds;
            for (int r = 0; r < n_rounds; ++r)
            {
                PlannedRound pr;
                pr.index = r;
                pr.type = (r % 4 == 0)   ? RoundType::standard
                          : (r % 4 == 1) ? RoundType::pass_mic
                          : (r % 4 == 2) ? RoundType::modifier_challenge
                                         : RoundType::save_show;
                if (pr.type == RoundType::modifier_challenge)
                    pr.modifier_mask = 1u << int(mods::ModifierId::combo_rush);
                pr.is_finale = (r == n_rounds - 1);
                cfg.custom_rounds.push_back(pr);
            }
        }

        chost.draft.ids = ids;
        chost.draft.teams = game::split_teams(ids, {});
        const std::uint64_t cseed = kSeed ^ (std::uint64_t(attempted) * 0x9E3779B97F4A7C15ULL);
        ASSERT_TRUE(chost.begin(env.state(), mics, cseed)) << "seed=" << cseed;

        auto voice_for = [&](Id id) -> game::Voice
        {
            if (fmt == Format::world_tour)
                return game::good();
            const double base = 0.45 + 0.08 * double((id + attempted) % 6);
            return game::partly(std::min(1.0, base));
        };

        // Bounded progression watchdog to catch any stall/deadlock immediately!
        int watchdog = 200;
        const bool do_abandon = (attempted % 97 == 0);
        while (!env.state().championship.finished() && watchdog-- > 0)
        {
            auto &s = env.state();
            if (s.championship.stage == Stage::round_results)
                if (!s.championship.advance_stage())
                    ++unexpected_transitions;
            if (s.championship.stage == Stage::standings)
                if (!s.championship.advance_stage())
                    ++unexpected_transitions;
            if (s.championship.finished())
                break;

            if (do_abandon && s.championship.completed_rounds.size() >= 1)
            {
                chost.release_owned_game(s, env.games(), true);
                ASSERT_TRUE(s.championship.abandon());
                ++abandoned;
                break;
            }

            if (s.championship.stage == Stage::tiebreak)
                ++tiebreaks_completed;

            const bool is_seq_cup = (fmt == Format::cup && mics == 1);
            if (!chost.launch_active_round(s, env.games(), mics))
            {
                ++failed_launches;
                break;
            }
            if (is_seq_cup)
                ++sequential_duels;

            std::string sid = chost.pick_song_for_policy(s, *env.library, {});
            ASSERT_FALSE(sid.empty());
            ASSERT_TRUE(env.games().choose(s, *env.library, sid, env.read()).empty());

            // Drive all acts through real SingSession + Referee + Scorer + on_song_finished()
            int act_guard = 32;
            bool song_ok = false;
            while (s.game.stage == game::Stage::intro && act_guard-- > 0)
            {
                ASSERT_TRUE(env.sing(voice_for));
                ++acts_completed;
                const auto route = chost.on_song_finished(s, env.games(), false, true, false, 60);
                if (s.game.stage == game::Stage::intro)
                {
                    ASSERT_EQ(route, PostSongRoute::games_next_act);
                }
                else
                {
                    ASSERT_EQ(route, PostSongRoute::championship);
                    song_ok = true;
                    break;
                }
            }
            if (!song_ok)
            {
                ++failed_results;
                break;
            }
            ++songs_completed;

            // Verify duplicate callback rejection periodically!
            if (songs_completed % 50 == 0)
            {
                EXPECT_FALSE(chost.ingest_game_result(s, env.games(), 60));
                ++duplicates_rejected;
            }

            // Periodic save/reload recovery & phone JSON size check!
            if (songs_completed % 100 == 0 && !s.championship.finished())
            {
                ASSERT_TRUE(s.save(fs, "/stress_party.dat"));
                max_save_bytes = std::max(max_save_bytes, fs.files["/stress_party.dat"].size());
                const std::string pjson = chost.phone_json(s, ids.front());
                max_phone_bytes = std::max(max_phone_bytes, pjson.size());

                party::State reloaded;
                ASSERT_TRUE(reloaded.load(fs, "/stress_party.dat"));
                if (reloaded.championship.stage == Stage::interrupted)
                {
                    ++interruptions;
                    ASSERT_TRUE(reloaded.championship.resume_from_interruption());
                    ++recoveries;
                }
                s = std::move(reloaded);
            }
        }

        if (watchdog <= 0)
            ++deadlocks;

        if (!do_abandon)
        {
            ASSERT_TRUE(env.state().championship.finished())
                << "Championship #" << attempted << " fmt=" << fmt_idx << " did not finish!";
            ++completed;
            ++format_completed[std::size_t(fmt_idx)];
            rounds_completed += int(env.state().championship.completed_rounds.size());
            // Invariants after completion:
            EXPECT_FALSE(env.state().game.active());
            EXPECT_FALSE(champ::Host::owns_game(env.state()));
            EXPECT_FALSE(env.state().modifiers.any());
            EXPECT_EQ(env.games().referee, nullptr);
            EXPECT_EQ(env.games().mod_session, nullptr);
            EXPECT_EQ(env.games().coop_session, nullptr);
            if (!env.state().championship.config.cooperative)
                EXPECT_FALSE(env.state().championship.winners.empty());
        }
    }

    const auto elapsed_ms =
        std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - t0)
            .count();

    std::printf(
        "Phase 3D.1 Production Stress: attempted=%d completed=%d abandoned=%d rounds=%d songs=%d "
        "acts=%d seq_duels=%d tiebreaks=%d interrupts=%d recoveries=%d dup_rejected=%d "
        "launch_fail=%d result_fail=%d deadlocks=%d max_save=%zu bytes max_phone=%zu bytes "
        "elapsed=%lld ms (seed=0x%llx)\n",
        attempted, completed, abandoned, rounds_completed, songs_completed, acts_completed,
        sequential_duels, tiebreaks_completed, interruptions, recoveries, duplicates_rejected,
        failed_launches, failed_results, deadlocks, max_save_bytes, max_phone_bytes,
        static_cast<long long>(elapsed_ms), static_cast<unsigned long long>(kSeed));

    EXPECT_GE(completed, kTargetChampionships);
    EXPECT_GE(rounds_completed, kTargetRounds);
    EXPECT_EQ(failed_launches, 0);
    EXPECT_EQ(failed_results, 0);
    EXPECT_EQ(unexpected_transitions, 0);
    EXPECT_EQ(deadlocks, 0);
    for (int f = 0; f < kFormats; ++f)
        EXPECT_GT(format_completed[std::size_t(f)], 0) << "format=" << f;
}

} // namespace
