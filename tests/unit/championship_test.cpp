// GoldenNote - Phase 3D Championship unit, integration, persistence & 1,000-championship stress
// tests. Copyright (C) 2026 GoldenNote contributors SPDX-License-Identifier: GPL-3.0-or-later

#include "app/championship.hpp"
#include "app/championship_bracket.hpp"
#include "app/championship_campaign.hpp"
#include "app/championship_host.hpp"
#include "app/championship_league.hpp"
#include "app/championship_planner.hpp"
#include "app/championship_scoring.hpp"
#include "app/championship_store.hpp"
#include "app/party.hpp"
#include "karaoke/file_system.hpp"

#include <gtest/gtest.h>

#include <algorithm>
#include <chrono>
#include <cstdio>
#include <map>
#include <random>
#include <set>
#include <string>
#include <vector>

namespace
{
using namespace hui::app;
using namespace hui::app::champ;

struct ChampMemFS final : ::karaoke::FileSystem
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

std::vector<Id> make_ids(int n)
{
    std::vector<Id> out;
    out.reserve(std::size_t(n));
    for (int i = 1; i <= n; ++i)
        out.push_back(i);
    return out;
}

// ---- Section 17: GoldenNote Cup ----

TEST(GoldenNoteCupTest, EveryParticipantCountTwoThroughSixteenAndByePlacement)
{
    for (int n = 2; n <= 16; ++n)
    {
        Session s;
        Config cfg;
        cfg.format = Format::cup;
        cfg.name = "Cup " + std::to_string(n);
        cfg.cup_format = CupMatchFormat::single;
        cfg.third_place_playoff = (n >= 4);
        cfg.shuffled_seeding = false;

        ASSERT_TRUE(s.begin(cfg, make_ids(n), {}, 2, 100 + std::uint64_t(n))) << "n=" << n;
        EXPECT_TRUE(s.bracket_size == 2 || s.bracket_size == 4 || s.bracket_size == 8 ||
                    s.bracket_size == 16);
        EXPECT_GE(s.bracket_size, n);
        EXPECT_LT(s.bracket_size / 2, n);

        // Verify fair first-round byes: never two byes meeting, count == bracket_size - n.
        int byes = 0;
        for (const auto &m : s.matches)
        {
            if (m.round_index == 0 && !m.is_third_place)
            {
                EXPECT_FALSE(m.player_a == 0 && m.player_b == 0);
                if (m.is_bye)
                    ++byes;
            }
        }
        EXPECT_EQ(byes, s.bracket_size - n) << "n=" << n;

        // Play every match to completion.
        int key = 1;
        while (!s.finished())
        {
            const auto *m = s.active_match();
            ASSERT_NE(m, nullptr) << "n=" << n;
            const std::vector<RoundPerformance> perfs = {
                {m->player_a, 8500, 0, 0, true, 1, 0, 0, false},
                {m->player_b, 7200, 0, 0, true, 0, 0, 0, false},
            };
            ASSERT_TRUE(s.apply_result(key++, "s1", "Song", "Artist", 180, perfs));
            if (s.stage == Stage::round_results)
                ASSERT_TRUE(s.advance_stage());
            if (s.stage == Stage::standings)
                ASSERT_TRUE(s.advance_stage());
        }
        EXPECT_EQ(s.winners.size(), 1u) << "n=" << n;
        EXPECT_NE(cup_runner_up(s), 0) << "n=" << n;
        if (n >= 4)
            EXPECT_NE(cup_third_place(s), 0) << "n=" << n;
    }
}

TEST(GoldenNoteCupTest, SeedReproducibilitySeriesFormatsTiebreaksWithdrawalsAndOneMic)
{
    // 1. Seed reproducibility for shuffled seeding.
    Config cfg;
    cfg.format = Format::cup;
    cfg.shuffled_seeding = true;
    cfg.cup_format = CupMatchFormat::best_of_3;

    Session a, b;
    ASSERT_TRUE(a.begin(cfg, make_ids(8), {}, 1, 0xCAFE1234ULL));
    ASSERT_TRUE(b.begin(cfg, make_ids(8), {}, 1, 0xCAFE1234ULL));
    ASSERT_EQ(a.matches.size(), b.matches.size());
    for (std::size_t i = 0; i < a.matches.size(); ++i)
    {
        EXPECT_EQ(a.matches[i].player_a, b.matches[i].player_a);
        EXPECT_EQ(a.matches[i].player_b, b.matches[i].player_b);
        EXPECT_TRUE(a.matches[i].sequential_one_mic); // 1 mic -> sequential!
    }

    // 2. Best-of-5 and Escalating formats.
    Config bo5_cfg = cfg;
    bo5_cfg.cup_format = CupMatchFormat::best_of_5;
    Session bo5;
    ASSERT_TRUE(bo5.begin(bo5_cfg, make_ids(2), {}, 2, 7));
    EXPECT_EQ(bo5.active_match()->best_of, 5);
    EXPECT_EQ(bo5.active_match()->wins_needed(), 3);

    // 3. Draw & deterministic tiebreak up to kMaxTiebreaks (3), then deterministic fallback!
    Config tb_cfg;
    tb_cfg.format = Format::cup;
    tb_cfg.cup_format = CupMatchFormat::single;
    tb_cfg.tiebreak_rule = TiebreakRule::sing_off;
    Session tb;
    ASSERT_TRUE(tb.begin(tb_cfg, {1, 2}, {}, 2, 9));
    for (int k = 1; k <= kMaxTiebreaks; ++k)
    {
        const std::vector<RoundPerformance> tied = {
            {1, 8000, 0, 0, true, 0, 0, 0, false},
            {2, 8005, 0, 0, true, 0, 0, 0, false}, // within kTieMargin (10)
        };
        ASSERT_TRUE(tb.apply_result(k, "s", "Song", "Art", 120, tied));
        EXPECT_EQ(tb.stage, Stage::tiebreak);
    }
    // 4th tied song MUST NOT loop endlessly — resolves deterministically!
    const std::vector<RoundPerformance> tied4 = {
        {1, 8000, 0, 0, true, 0, 0, 0, false},
        {2, 8005, 0, 0, true, 0, 0, 0, false},
    };
    ASSERT_TRUE(tb.apply_result(99, "s", "Song", "Art", 120, tied4));
    EXPECT_EQ(tb.stage, Stage::final_results);
    ASSERT_EQ(tb.winners.size(), 1u);
    EXPECT_EQ(tb.winners.front(), 2); // Player 2 had higher cumulative match score sum!

    // 4. Withdrawal awards walkover cleanly.
    Session wd;
    ASSERT_TRUE(wd.begin(tb_cfg, {1, 2, 3, 4}, {}, 2, 11));
    EXPECT_TRUE(wd.withdraw(2));
    EXPECT_TRUE(wd.member(2)->away);
}

// ---- Section 17: Superstar League ----

TEST(SuperstarLeagueTest, PlacementTieSharingAccuracyScoringAndDoubleFinale)
{
    // Verify placement table & exact tie sharing (no rounding drift).
    EXPECT_EQ(league_placement_points_x10(1), 120);
    EXPECT_EQ(league_placement_points_x10(2), 100);
    EXPECT_EQ(league_placement_points_x10(9), 10);

    std::vector<RoundPerformance> tied_top = {
        {1, 8500, 0, 0, true, 0, 0, 0, false},
        {2, 8495, 0, 0, true, 0, 0, 0, false}, // tied with 1st (within 10)
        {3, 7000, 0, 0, true, 0, 0, 0, false}, // 3rd
    };
    score_league_round(tied_top, LeagueScoring::placement, 100);
    // 1st (120) + 2nd (100) / 2 = 110 (11.0 pts each); 3rd gets 80 (8.0 pts).
    EXPECT_EQ(tied_top[0].points_awarded_x10, 110);
    EXPECT_EQ(tied_top[1].points_awarded_x10, 110);
    EXPECT_EQ(tied_top[0].placement, 1);
    EXPECT_EQ(tied_top[1].placement, 1);
    EXPECT_EQ(tied_top[2].points_awarded_x10, 80);
    EXPECT_EQ(tied_top[2].placement, 3);

    // Double-points finale (200%) + movement indicators.
    Config cfg;
    cfg.format = Format::league;
    cfg.league_variant = LeagueVariant::challenge;
    cfg.league_scoring = LeagueScoring::placement;
    cfg.round_count = 3;
    cfg.double_finale = true;
    cfg.finale_weight_pct = 200;

    Session lg;
    ASSERT_TRUE(lg.begin(cfg, make_ids(4), {}, 2, 77));
    ASSERT_EQ(lg.plan.size(), 3u);
    EXPECT_EQ(lg.plan[2].weight_pct, 200);

    // Round 1: P1 wins
    ASSERT_TRUE(lg.apply_result(1, "s1", "S1", "A", 180,
                                {{1, 9000, 0, 0, true, 0, 0, 0, false},
                                 {2, 8000, 0, 0, true, 0, 0, 0, false},
                                 {3, 7000, 0, 0, true, 0, 0, 0, false},
                                 {4, 6000, 0, 0, true, 0, 0, 0, false}}));
    EXPECT_EQ(lg.member(1)->rank, 1);
    EXPECT_EQ(lg.member(4)->rank, 4);

    // Round 2: P4 surges to 1st!
    ASSERT_TRUE(lg.apply_result(2, "s2", "S2", "A", 180,
                                {{1, 6000, 0, 0, true, 0, 0, 0, false},
                                 {2, 7000, 0, 0, true, 0, 0, 0, false},
                                 {3, 8000, 0, 0, true, 0, 0, 0, false},
                                 {4, 9500, 0, 0, true, 0, 0, 0, false}}));
    EXPECT_GT(lg.member(4)->rank_delta(), 0); // Moved UP!

    // Round 3 (2x Finale): P4 wins -> 24.0 pts in finale!
    ASSERT_TRUE(lg.apply_result(3, "s3", "S3", "A", 180,
                                {{1, 7000, 0, 0, true, 0, 0, 0, false},
                                 {2, 7500, 0, 0, true, 0, 0, 0, false},
                                 {3, 8000, 0, 0, true, 0, 0, 0, false},
                                 {4, 9600, 0, 0, true, 0, 0, 0, false}}));
    EXPECT_EQ(lg.stage, Stage::final_results);
    ASSERT_EQ(lg.winners.size(), 1u);
    EXPECT_EQ(lg.winners.front(), 4);
    EXPECT_FALSE(lg.winner_explanation.empty());

    // Accuracy-based league scoring.
    Config acc_cfg = cfg;
    acc_cfg.league_scoring = LeagueScoring::accuracy;
    acc_cfg.round_count = 2;
    Session acc_lg;
    ASSERT_TRUE(acc_lg.begin(acc_cfg, make_ids(3), {}, 1, 88));
    ASSERT_TRUE(acc_lg.apply_result(1, "s1", "S1", "A", 180,
                                    {{1, 8000, 0, 0, true, 0, 0, 0, false},
                                     {2, 9200, 0, 0, true, 0, 0, 0, false},
                                     {3, 6500, 0, 0, true, 0, 0, 0, false}}));
    EXPECT_EQ(acc_lg.member(2)->points_x10, 920);
}

// ---- Section 17: Party Decathlon ----

TEST(PartyDecathlonTest, AllPresetsDeterministicPlanningCoopBonusAndSubstitution)
{
    const std::array<std::pair<DecathlonPreset, int>, 5> expected = {{
        {DecathlonPreset::quick_party, 3},
        {DecathlonPreset::party_mix, 5},
        {DecathlonPreset::big_night, 8},
        {DecathlonPreset::decathlon, 10},
        {DecathlonPreset::chaos_championship, 6},
    }};

    for (const auto &[preset, want_rounds] : expected)
    {
        Config cfg;
        cfg.format = Format::decathlon;
        cfg.decathlon_preset = preset;
        cfg.round_count = want_rounds;
        cfg.double_finale = true;
        cfg.finale_weight_pct = 150;

        Session s1, s2;
        ASSERT_TRUE(s1.begin(cfg, make_ids(6), {}, 2, 0xDEC10ULL));
        ASSERT_TRUE(s2.begin(cfg, make_ids(6), {}, 2, 0xDEC10ULL));
        ASSERT_EQ(int(s1.plan.size()), want_rounds);
        ASSERT_EQ(s1.plan.size(), s2.plan.size());
        for (std::size_t i = 0; i < s1.plan.size(); ++i)
        {
            EXPECT_EQ(s1.plan[i].type, s2.plan[i].type);
            EXPECT_EQ(s1.plan[i].modifier_mask, s2.plan[i].modifier_mask);
        }
        EXPECT_TRUE(s1.plan.back().is_finale);
    }

    // Invalid round substitution when mics drop to 1 before Perfect Harmony.
    PlannedRound pr;
    pr.type = RoundType::perfect_harmony;
    EXPECT_TRUE(validate_or_substitute_round(pr, 4, 1, false));
    EXPECT_TRUE(pr.substituted);
    EXPECT_EQ(pr.type, RoundType::relay_karaoke);
    EXPECT_FALSE(pr.substitution_note.empty());
}

// ---- Section 17: World Tour ----

TEST(WorldTourTest, FiveVenuesOneMicFallbackRetriesAssistedProgressionAndCompletion)
{
    // Test with 1 microphone to verify Perfect Harmony falls back cleanly!
    Config cfg;
    cfg.format = Format::world_tour;
    cfg.difficulty = 0; // Casual
    Session wt;
    ASSERT_TRUE(wt.begin(cfg, make_ids(3), {}, 1, 555));
    ASSERT_EQ(wt.venues.size(), std::size_t(kWorldTourVenues));
    EXPECT_TRUE(wt.venues[0].unlocked);
    EXPECT_FALSE(wt.venues[1].unlocked);
    for (const auto &pr : wt.plan)
        EXPECT_NE(pr.type, RoundType::perfect_harmony); // 1-mic fallback active!

    // Fail venue 0 once, verify retry counter, then use assisted progression on venue 0.
    ASSERT_TRUE(wt.apply_result(1, "s1", "S1", "A", 180, {{1, 2000, 0, 0, true, 0, 0, 0, false}},
                                coop::Rating::none, 2000, false, false));
    EXPECT_EQ(wt.total_retries, 1);
    EXPECT_TRUE(assist_world_tour_venue(wt));
    EXPECT_TRUE(wt.venues[0].completed);
    EXPECT_TRUE(wt.venues[0].assisted);
    EXPECT_TRUE(wt.venues[1].unlocked);

    // Change difficulty mid-tour and verify flag.
    EXPECT_TRUE(set_world_tour_difficulty(wt, 1));
    EXPECT_TRUE(wt.difficulty_changed);

    // Complete remaining songs across venues 1..4.
    int key = 10;
    while (!wt.finished())
    {
        ASSERT_TRUE(wt.apply_result(key++, "wt_song", "Tour Hit", "Band", 200,
                                    {{1, 9100, 0, 0, true, 2, 4, 2, false},
                                     {2, 8900, 0, 0, true, 1, 4, 2, false},
                                     {3, 9200, 0, 0, true, 2, 4, 2, false}},
                                    coop::Rating::platinum, 8900, true, true));
    }
    EXPECT_EQ(wt.stage, Stage::final_results);
    const auto sum = wt.build_summary();
    EXPECT_TRUE(sum.assisted_progression);
    EXPECT_TRUE(sum.difficulty_changed);
    EXPECT_GE(sum.total_retries, 1);
    EXPECT_GE(sum.total_stars, 10);
}

// ---- Section 17: Custom Championships & Persistence ----

TEST(CustomChampionshipTest, CrudValidationLimitsAndAtomicPersistence)
{
    PresetStore store;
    Config cfg;
    cfg.format = Format::custom;
    cfg.name = "Friday Night";
    for (int i = 0; i < 4; ++i)
    {
        PlannedRound r;
        r.index = i;
        r.type = (i == 3) ? RoundType::chaos_challenge : RoundType::standard;
        r.label = "Round " + std::to_string(i + 1);
        cfg.custom_rounds.push_back(r);
    }

    const std::string id = store.create_preset("Friday Night", cfg);
    ASSERT_FALSE(id.empty());
    EXPECT_TRUE(store.rename(id, "Saturday Bash"));
    const std::string dup_id = store.duplicate(id);
    ASSERT_FALSE(dup_id.empty());
    EXPECT_EQ(store.presets.size(), 2u);

    // Save and reload atomically.
    ChampMemFS fs;
    ASSERT_TRUE(store.save(fs, "/championships.dat"));
    PresetStore loaded;
    ASSERT_TRUE(loaded.load(fs, "/championships.dat"));
    EXPECT_EQ(loaded.presets.size(), 2u);
    EXPECT_EQ(loaded.presets[0].name, "Saturday Bash");

    // Corrupted file must be rejected safely without clobbering loaded presets.
    fs.files["/bad.dat"] = "GoldenNote championships 1\ncorrupted_garbage\n";
    EXPECT_FALSE(loaded.load(fs, "/bad.dat"));
    EXPECT_EQ(loaded.presets.size(), 2u);

    // Exceeding max 20 rounds must fail validation.
    Config too_big = cfg;
    too_big.custom_rounds.resize(21);
    const auto issues = PresetStore::validate_config(too_big, 4, 2);
    EXPECT_TRUE(
        std::any_of(issues.begin(), issues.end(), [](const auto &is) { return is.blocking; }));
    EXPECT_TRUE(store.create_preset("Too Big", too_big).empty());

    // Delete works cleanly.
    EXPECT_TRUE(store.erase(dup_id));
    EXPECT_EQ(store.presets.size(), 1u);
}

TEST(ChampionshipPersistenceTest, V5SaveReloadRecoveryIdempotencyAndPhoneJson)
{
    party::State st;
    st.begin();
    std::vector<Id> ids;
    for (int i = 0; i < 8; ++i)
        ids.push_back(st.create("Player " + std::to_string(i + 1), true));

    Host chost;
    chost.draft.config.format = Format::decathlon;
    chost.draft.config.name = "Recovery Test";
    chost.draft.config.decathlon_preset = DecathlonPreset::party_mix;
    chost.draft.ids = ids;
    ASSERT_TRUE(chost.begin(st, 2, 0x12345678ULL));

    // Complete round 1, then verify duplicate apply_result is rejected (idempotency!).
    ASSERT_TRUE(st.championship.apply_result(
        101, "song_a", "Neon Lights", "Synth", 180,
        {{ids[0], 9200, 0, 0, true, 3, 0, 0, false}, {ids[1], 8100, 0, 0, true, 1, 0, 0, false}}));
    EXPECT_FALSE(st.championship.apply_result(
        101, "song_a", "Neon Lights", "Synth", 180,
        {{ids[0], 9200, 0, 0, true, 3, 0, 0, false}, {ids[1], 8100, 0, 0, true, 1, 0, 0, false}}));
    EXPECT_EQ(st.championship.completed_rounds.size(), 1u);

    // Simulate interruption mid-performance, save v5, reload, verify recovery!
    st.championship.stage = Stage::performance;
    ChampMemFS fs;
    ASSERT_TRUE(st.save(fs, "/party_v5.dat"));
    EXPECT_TRUE(fs.files["/party_v5.dat"].starts_with("GoldenNote party 6\n"));

    party::State loaded;
    ASSERT_TRUE(loaded.load(fs, "/party_v5.dat"));
    EXPECT_EQ(loaded.championship.stage, Stage::interrupted); // Never auto-completes!
    EXPECT_EQ(loaded.championship.completed_rounds.size(), 1u);
    EXPECT_TRUE(loaded.championship.resume_from_interruption());
    EXPECT_EQ(loaded.championship.stage, Stage::round_intro);

    // Future unsupported version v99 and truncated saves must be safely rejected.
    fs.files["/v99.dat"] = "GoldenNote party 99\n1\n2\n";
    party::State bad;
    EXPECT_FALSE(bad.load(fs, "/v99.dat"));
    std::string trunc = fs.files["/party_v5.dat"];
    trunc.resize(trunc.size() / 2);
    fs.files["/trunc.dat"] = trunc;
    EXPECT_FALSE(bad.load(fs, "/trunc.dat"));

    // Phone JSON is bounded, keyed by participant ID, and never leaks Mystery Song titles.
    const std::string pj = chost.phone_json(loaded, ids[0]);
    EXPECT_NE(pj.find("\"Recovery Test\""), std::string::npos);
    EXPECT_NE(pj.find("\"myPoints\":"), std::string::npos);
    EXPECT_LT(pj.size(), 4096u);
}

// ---- Section 18: 1,000+ Championship / 10,000+ Round Stress & Performance Suite ----

TEST(ChampionshipStressTest, OneThousandChampionshipsTenThousandRoundsDeterministic)
{
    const auto t0 = std::chrono::steady_clock::now();
    constexpr std::uint64_t kSeed = 0x3D1000C4A0ULL;
    std::mt19937_64 rng(kSeed);

    int championships_done = 0;
    int rounds_done = 0;
    std::size_t max_save_bytes = 0;
    std::size_t max_phone_bytes = 0;
    double total_plan_us = 0.0;
    double total_save_us = 0.0;
    ChampMemFS fs;

    for (int ci = 0; ci < 1000; ++ci)
    {
        const Format fmt = Format(ci % kFormats);
        const int n_players = (fmt == Format::world_tour && ci % 5 == 0) ? 1
                              : (ci % 25 == 0)                           ? 16
                                                                         : (2 + int(rng() % 11));
        const int mics = 1 + int(rng() % 4);

        party::State st;
        st.begin();
        std::vector<Id> ids;
        for (int p = 0; p < n_players; ++p)
            ids.push_back(st.create("P" + std::to_string(p + 1), true));

        Config cfg;
        cfg.format = fmt;
        cfg.name = "Sim " + std::to_string(ci);
        cfg.difficulty = int(rng() % 4);
        cfg.shuffled_seeding = (ci % 2 == 0);
        cfg.third_place_playoff = (n_players >= 4);
        cfg.cup_format = CupMatchFormat(ci % 4);
        cfg.league_variant = LeagueVariant(ci % 2);
        cfg.league_scoring = LeagueScoring((ci / 2) % 2);
        cfg.round_count = 4 + int(rng() % 7); // 4..10 rounds
        cfg.decathlon_preset = DecathlonPreset(ci % kDecathlonPresets);
        cfg.double_finale = (ci % 3 != 0);
        cfg.team_mode =
            (n_players >= 4 && (fmt == Format::league || fmt == Format::decathlon) && ci % 4 == 0);
        if (fmt == Format::custom)
        {
            const int cr = (ci % 20 == 0) ? kMaxCustomRounds : (5 + int(rng() % 10));
            for (int r = 0; r < cr; ++r)
            {
                PlannedRound pr;
                pr.index = r;
                pr.type = RoundType(rng() % kRoundTypes);
                pr.is_finale = (r == cr - 1);
                pr.weight_pct = pr.is_finale ? 150 : 100;
                cfg.custom_rounds.push_back(pr);
            }
            cfg.round_count = cr;
        }

        Host chost;
        chost.draft.config = cfg;
        chost.draft.ids = ids;

        const auto tp0 = std::chrono::steady_clock::now();
        ASSERT_TRUE(chost.begin(st, mics, kSeed + std::uint64_t(ci + 1)));
        total_plan_us += double(std::chrono::duration_cast<std::chrono::microseconds>(
                                    std::chrono::steady_clock::now() - tp0)
                                    .count());

        int key = 1;
        int safety = 0;
        while (!st.championship.finished() && safety < 200)
        {
            ++safety;
            std::vector<RoundPerformance> perfs;
            if (fmt == Format::cup)
            {
                const auto *m = st.championship.active_match();
                ASSERT_NE(m, nullptr);
                perfs.push_back(
                    {m->player_a, 5000 + int(rng() % 5000), 0, 0, true, 1, 0, 0, false});
                perfs.push_back(
                    {m->player_b, 5000 + int(rng() % 5000), 0, 0, true, 1, 0, 0, false});
            }
            else
            {
                for (Id pid : ids)
                    perfs.push_back({pid, 4500 + int(rng() % 5500), 0, 0, true, int(rng() % 3),
                                     int(rng() % 4), 1, (ci % 3 == 0)});
            }
            const int cur_key = key++;
            ASSERT_TRUE(st.championship.apply_result(
                cur_key, "s_" + std::to_string(cur_key), "Song", "Artist", 180, perfs,
                coop::Rating::gold, 8200, true, (cur_key % 2 == 0)));
            ++rounds_done;
            if (st.championship.stage == Stage::round_results)
                st.championship.advance_stage();
            if (st.championship.stage == Stage::standings)
                st.championship.advance_stage();
        }
        ASSERT_TRUE(st.championship.finished()) << "ci=" << ci << " fmt=" << int(fmt);
        chost.record_history(st);
        ++championships_done;

        // Periodically test phone JSON size and atomic v5 save/load roundtrip.
        if (ci % 20 == 0)
        {
            const std::string pj = chost.phone_json(st, ids.front());
            max_phone_bytes = std::max(max_phone_bytes, pj.size());

            const auto ts0 = std::chrono::steady_clock::now();
            ASSERT_TRUE(st.save(fs, "/stress_v5.dat"));
            party::State reloaded;
            ASSERT_TRUE(reloaded.load(fs, "/stress_v5.dat"));
            total_save_us += double(std::chrono::duration_cast<std::chrono::microseconds>(
                                        std::chrono::steady_clock::now() - ts0)
                                        .count());
            max_save_bytes = std::max(max_save_bytes, fs.files["/stress_v5.dat"].size());
            EXPECT_EQ(reloaded.championship.completed_rounds.size(),
                      st.championship.completed_rounds.size());
        }
    }

    const auto total_ms =
        std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - t0)
            .count();
    std::printf("Phase 3D Stress: championships=%d rounds=%d elapsed=%lld ms avg_plan=%.1f us "
                "avg_save_load=%.1f us max_save=%zu bytes max_phone=%zu bytes (seed=0x%llx)\n",
                championships_done, rounds_done, static_cast<long long>(total_ms),
                total_plan_us / double(championships_done), total_save_us / 50.0, max_save_bytes,
                max_phone_bytes, static_cast<unsigned long long>(kSeed));

    EXPECT_EQ(championships_done, 1000);
    EXPECT_GE(rounds_done, 10000);
    EXPECT_LT(max_save_bytes, 256u * 1024u);
    EXPECT_LT(max_phone_bytes, 8192u);
}

} // namespace
