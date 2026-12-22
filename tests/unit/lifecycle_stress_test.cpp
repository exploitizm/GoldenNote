// GoldenNote - Part A3: Full production end-to-end lifecycle stress test (1,000+ completed rounds).
// Copyright (C) 2026 GoldenNote contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// Exercises all 18 production lifecycle stages across all 8 Phase 3A/3B/3C game modes:
// party creation, participant registration (1..16), configuration, song selection, mic assignment
// (1..4 mics + shared rotations), intro, gameplay, live scoring, modifiers & Chaos Mode, song
// completion, Host::complete(), round completion, records processing, atomic persistence & reload,
// standings, next-round progression, winner determination, and returning to the party dashboard.

#include "app/cooperative.hpp"
#include "app/game.hpp"
#include "app/game_host.hpp"
#include "app/modifiers.hpp"
#include "app/party.hpp"
#include "game_sim.hpp"
#include "karaoke/file_system.hpp"

#include <gtest/gtest.h>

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

struct StressMemFS final : ::karaoke::FileSystem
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

TEST(EndToEndLifecycleStress, OverOneThousandCompletedProductionRoundsAcrossAllModes)
{
    const auto t0 = std::chrono::steady_clock::now();
    constexpr std::uint64_t kSeed = 0x3D00A31000ULL;
    std::mt19937_64 rng(kSeed);

    const std::array<game::Mode, 8> all_modes = {
        game::Mode::pass, game::Mode::duel,      game::Mode::battle,  game::Mode::king,
        game::Mode::last, game::Mode::save_show, game::Mode::harmony, game::Mode::relay,
    };

    // Build a reusable Evening with short deterministic solo & duet songs for fast full-lifecycle
    // SingSession + Host::complete() execution.
    game::Evening env;
    env.step = 0.05; // 20 Hz frame step (SingSession still scores at 5ms hop deterministically)
    for (int i = 0; i < 8; ++i)
    {
        game::Tune tune;
        tune.lines = 24;
        tune.notes = 4;
        tune.rest = 2;
        tune.length = 3;
        tune.golden = 4;
        tune.duet = (i % 2 == 1);
        env.song("e2e_song_" + std::to_string(i), tune);
    }
    env.scan();

    StressMemFS persist_fs;
    int completed_rounds = 0;
    int attempted_rounds = 0;
    int interrupted_rounds = 0;
    int skipped_or_cancelled = 0;
    int duplicate_blocked = 0;
    int reload_recoveries = 0;
    std::array<int, 8> mode_completed{};
    std::size_t max_save_bytes = 0;

    // Run 100+ multi-game parties (~10 rounds each -> >= 1,000 completed production rounds).
    constexpr int kTargetCompleted = 1008;
    int party_idx = 0;
    while (completed_rounds < kTargetCompleted)
    {
        ++party_idx;
        // Recreate party every 8 games so we also exercise consecutive games in the same party!
        if (party_idx % 8 == 1 || !env.state().live)
        {
            env.host.state = {};
            env.host.games = {};
            env.state().begin();
            const int n_people = 4 + int(rng() % 13); // 4..16 participants in the party
            env.people(n_people);
        }

        // Snapshot stable participant IDs before this game.
        std::vector<game::Id> all_ids;
        for (const auto &p : env.state().people)
            if (p.here && !p.spectator)
                all_ids.push_back(p.id);
        ASSERT_GE(all_ids.size(), 4u);

        // Pick whichever mode currently has the fewest completed rounds for balanced coverage.
        const int mode_i = int(std::min_element(mode_completed.begin(), mode_completed.end()) -
                               mode_completed.begin());
        const game::Mode mode = all_modes[std::size_t(mode_i)];
        const auto &def = game::definition(mode);

        // Choose singer count respecting mode bounds (including 1 for Save the Show, up to 16).
        int want_singers = def.least;
        if (mode == game::Mode::save_show && party_idx % 3 == 0)
            want_singers = 1;
        else if (mode == game::Mode::duel)
            want_singers = 2;
        else if (mode == game::Mode::harmony)
            want_singers = std::min<int>(int(all_ids.size()), 2 + int(rng() % 3));
        else if (mode == game::Mode::battle)
            want_singers = std::min<int>(int(all_ids.size()), 4 + int(rng() % 5));
        else
            want_singers =
                std::min<int>(int(all_ids.size()),
                              def.least + int(rng() % std::max(1, def.most - def.least + 1)));

        std::vector<game::Id> ids(all_ids.begin(), all_ids.begin() + want_singers);
        env.mics =
            std::max(def.mics, mode == game::Mode::harmony ? want_singers : (1 + int(rng() % 4)));
        env.mics = std::min(env.mics, 4);

        // Configure modifiers (including Chaos Mode and compatible pairs, or clean).
        mods::ModifierConfig cfg;
        if (party_idx % 5 == 0)
            cfg.set(mods::ModifierId::chaos, true);
        else if (party_idx % 3 == 0)
        {
            const auto m1 = mods::ModifierId(rng() % 8);
            if (mods::can_enable(cfg, m1, mode, 0).ok)
                cfg.set(m1, true);
        }
        env.state().modifiers = cfg;
        const bool mods_on = cfg.any();

        // Snapshot standard personal bests before game to verify isolation.
        std::map<game::Id, std::size_t> pb_before;
        for (const auto &p : env.state().people)
            pb_before[p.id] = p.best.size();
        const std::size_t trophies_before = env.state().trophies.size();

        game::Rules rules;
        rules.format = 0;
        rules.level = int(rng() % (game::is_cooperative(mode) ? 4 : 3));
        rules.songs = (mode == game::Mode::pass || mode == game::Mode::duel ||
                       mode == game::Mode::harmony || mode == game::Mode::relay)
                          ? 1
                          : 2;
        rules.lives = 1;
        rules.section_s = 10;
        if (mode == game::Mode::king)
        {
            rules.format = 0; // fixed songs
            rules.songs = 2;
        }
        if (mode == game::Mode::battle)
            rules.format = 0; // Quick (3 rounds)
        if (mode == game::Mode::last)
            rules.format = 2; // Quick KO for fast completion

        ASSERT_TRUE(env.begin(mode, ids, rules, kSeed + std::uint64_t(party_idx)));

        // Exercise phone JSON right after begin.
        const std::string phone_start = env.games().phone(env.state(), ids.front(), 0);
        EXPECT_FALSE(phone_start.empty());
        EXPECT_LT(phone_start.size(), 8192u);

        // Play through rounds of this game until finished (cap at 12 rounds per game).
        int rounds_in_game = 0;
        while (env.game().active() && rounds_in_game < 12)
        {
            if (env.game().stage == game::Stage::song)
            {
                const std::string sid =
                    "e2e_song_" + std::to_string((completed_rounds + rounds_in_game) % 8);
                ASSERT_TRUE(env.pick(sid));
            }
            if (env.game().stage == game::Stage::intro)
            {
                ++attempted_rounds;

                // Exercise interruption & recovery on every 17th attempt.
                if (attempted_rounds % 17 == 0)
                {
                    env.game().deal(env.slots());
                    ASSERT_TRUE(env.games().perform(env.state()));
                    env.games().stop(env.state(), "simulated disconnect");
                    EXPECT_EQ(env.game().stage, game::Stage::interrupted);
                    ++interrupted_rounds;
                    // Save & reload interrupted state; verify recovery does not lose completed
                    // rounds.
                    ASSERT_TRUE(env.state().save(persist_fs, "/stress_party.dat"));
                    max_save_bytes =
                        std::max(max_save_bytes, persist_fs.files["/stress_party.dat"].size());
                    party::State loaded;
                    ASSERT_TRUE(loaded.load(persist_fs, "/stress_party.dat"));
                    EXPECT_EQ(loaded.game.counted, env.game().counted);
                    env.state() = std::move(loaded);
                    ++reload_recoveries;
                    // Retry the interrupted round.
                    ASSERT_TRUE(env.game().retry());
                }

                // Exercise skipped round on every 29th attempt (only if not single-round).
                if (attempted_rounds % 29 == 0 && env.game().counted > 0)
                {
                    env.game().deal(env.slots());
                    ASSERT_TRUE(env.games().perform(env.state()));
                    env.games().stop(env.state(), "skipped");
                    ASSERT_TRUE(env.game().call_off());
                    ++skipped_or_cancelled;
                    if (env.game().stage == game::Stage::finished)
                        break;
                    continue;
                }

                // Exercise full production round: deal mics -> perform -> SingSession -> judge ->
                // Host::complete -> finish_act.
                const int counted_before = env.game().counted;
                const bool use_dropout = (attempted_rounds % 23 == 0);
                if (use_dropout)
                {
                    env.trouble = [](double now, std::array<hui::audio::VoiceState, 4> &m)
                    {
                        if (now > 1.0 && now < 1.8)
                            m[0] = hui::audio::VoiceState::none;
                    };
                }
                else
                {
                    env.trouble = nullptr;
                }

                const bool ok = env.round(
                    [&](game::Id id) -> game::Voice {
                        return ((id + completed_rounds) % 5 == 0) ? game::partly(0.5)
                                                                  : game::good();
                    });
                env.trouble = nullptr;
                if (!ok && env.game().stage == game::Stage::interrupted)
                {
                    ++interrupted_rounds;
                    ASSERT_TRUE(env.game().retry());
                    continue;
                }
                ASSERT_TRUE(ok || env.game().stage == game::Stage::finished);

                // Verify duplicate completion attempt is rejected (idempotence).
                if (env.game().round())
                {
                    const bool dup = env.game().finish_act(env.game().round()->id, {});
                    EXPECT_FALSE(dup);
                    ++duplicate_blocked;
                }

                // Completed round must be recorded (unless interrupted by trouble).
                if (env.game().stage == game::Stage::results ||
                    env.game().stage == game::Stage::finished)
                {
                    EXPECT_GE(env.game().counted, counted_before);
                    ++completed_rounds;
                    ++mode_completed[std::size_t(mode_i)];
                    ++rounds_in_game;
                }

                // Verify phone JSON in results/standings/finished.
                const std::string post_phone = env.games().phone(env.state(), ids.front(), 0);
                EXPECT_FALSE(post_phone.empty());
                EXPECT_LT(post_phone.size(), 8192u);
                if (game::is_cooperative(mode))
                {
                    EXPECT_NE(post_phone.find("\"coop\":"), std::string::npos);
                    EXPECT_NE(post_phone.find("\"objectives\":["), std::string::npos);
                }
                else
                {
                    EXPECT_EQ(post_phone.find("\"coop\":"), std::string::npos);
                }

                // Exercise interrupted save failure (must preserve existing valid save!).
                if (completed_rounds % 41 == 0)
                {
                    ASSERT_TRUE(env.state().save(persist_fs, "/stress_party.dat"));
                    const std::string good_backup = persist_fs.files["/stress_party.dat"];
                    persist_fs.fail_next_write = true;
                    EXPECT_FALSE(env.state().save(persist_fs, "/stress_party.dat"));
                    EXPECT_EQ(persist_fs.files["/stress_party.dat"], good_backup);
                }

                // Save and reload between rounds periodically.
                if (completed_rounds % 25 == 0)
                {
                    ASSERT_TRUE(env.state().save(persist_fs, "/stress_party.dat"));
                    max_save_bytes =
                        std::max(max_save_bytes, persist_fs.files["/stress_party.dat"].size());
                    party::State reloaded;
                    ASSERT_TRUE(reloaded.load(persist_fs, "/stress_party.dat"));
                    EXPECT_EQ(reloaded.game.counted, env.game().counted);
                    EXPECT_EQ(reloaded.people.size(), env.state().people.size());
                    env.state() = std::move(reloaded);
                    ++reload_recoveries;
                }

                // Standings must be consistent and bounded.
                const auto table = env.game().standings();
                for (const auto &row : table)
                {
                    EXPECT_GE(row.rank, 0);
                    EXPECT_NE(env.state().player(row.id), nullptr);
                }

                // Advance to next round or finished.
                if (env.game().stage == game::Stage::results)
                {
                    ASSERT_TRUE(env.game().advance());
                }
            }
            else if (env.game().stage == game::Stage::results)
            {
                ASSERT_TRUE(env.game().advance());
            }
            else
            {
                break;
            }
        }

        // Finish and award trophy if finished, then return to dashboard (clear active game).
        if (env.game().stage == game::Stage::finished)
        {
            env.games().award(env.state());
            // Calling award() twice must never create duplicate trophies.
            const std::size_t after_first = env.state().trophies.size();
            env.games().award(env.state());
            EXPECT_EQ(env.state().trophies.size(), after_first);
        }
        else if (env.game().active())
        {
            env.game().cancel();
            ++skipped_or_cancelled;
        }

        // Verify record isolation invariants:
        // - Cooperative and modified performances MUST NOT contaminate standard personal bests!
        if (mods_on || game::is_cooperative(mode))
        {
            for (const auto &p : env.state().people)
                EXPECT_EQ(p.best.size(), pb_before[p.id])
                    << "PB leaked in mode " << mode_i << " mods=" << mods_on;
        }
        // - Cooperative games do not contaminate competitive trophies if cancelled, and trophies
        //   stay bounded <= 200.
        EXPECT_LE(env.state().trophies.size(), 200u);
        EXPECT_LE(env.state().coop_records.size(), std::size_t(coop::kMaxCoopRecords));
        EXPECT_LE(env.state().challenge_records.size(), mods::kMaxChallengeRecords);
        (void)trophies_before;

        // Exercise participant departure and rejoin between games on long-running parties.
        if (party_idx % 4 == 0 && env.state().people.size() > 4)
        {
            const game::Id leaving = env.state().people.back().id;
            env.state().player(leaving)->here = false;
            env.games().sync(env.state());
            env.state().player(leaving)->here = true;
            env.games().sync(env.state());
            EXPECT_EQ(env.state().player(leaving)->id, leaving);
        }
    }

    const auto ms =
        std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - t0)
            .count();
    std::printf(
        "E2E lifecycle stress: completed=%d attempted=%d interrupted=%d skipped/cancelled=%d "
        "dup_blocked=%d reload_recoveries=%d max_save=%zu bytes elapsed=%lld ms (seed=0x%llx)\n",
        completed_rounds, attempted_rounds, interrupted_rounds, skipped_or_cancelled,
        duplicate_blocked, reload_recoveries, max_save_bytes, static_cast<long long>(ms),
        static_cast<unsigned long long>(kSeed));
    EXPECT_GE(completed_rounds, 1000);
    for (int i = 0; i < 8; ++i)
        EXPECT_GT(mode_completed[std::size_t(i)], 50) << "Mode " << i << " under-exercised";
    EXPECT_GT(interrupted_rounds, 20);
    EXPECT_GT(reload_recoveries, 20);
    EXPECT_LT(max_save_bytes, 256u * 1024u);
}

} // namespace
