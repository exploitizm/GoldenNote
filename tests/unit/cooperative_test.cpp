// GoldenNote - Phase 3C Cooperative Games unit tests & 1,000-round combined stress simulation.
// Copyright (C) 2026 GoldenNote contributors
// SPDX-License-Identifier: GPL-3.0-or-later

#include "app/cooperative.hpp"
#include "app/game.hpp"
#include "app/game_host.hpp"
#include "app/modifiers.hpp"
#include "app/party.hpp"
#include "game_sim.hpp"
#include "karaoke/chart.hpp"
#include "karaoke/file_system.hpp"

#include <gtest/gtest.h>

#include <chrono>
#include <cmath>
#include <map>
#include <random>
#include <string>
#include <vector>

namespace
{
using namespace hui::app;
using namespace hui::app::coop;

struct MemFS final : ::karaoke::FileSystem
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

// ---- Shared Cooperative Framework ----

TEST(CooperativeFrameworkTest, ModeRegistrationAndRequirements)
{
    EXPECT_EQ(game::kModes, 8);
    EXPECT_TRUE(game::is_cooperative(game::Mode::save_show));
    EXPECT_TRUE(game::is_cooperative(game::Mode::harmony));
    EXPECT_TRUE(game::is_cooperative(game::Mode::relay));
    EXPECT_FALSE(game::is_cooperative(game::Mode::pass));
    EXPECT_FALSE(game::is_cooperative(game::Mode::duel));

    // Save the Show supports solo survival (1 singer, 1 mic).
    EXPECT_TRUE(game::Session::trouble_with(game::Mode::save_show, {1}, {0}, 1).empty());
    // Perfect Harmony requires at least 2 singers and 2 independent microphones.
    EXPECT_FALSE(game::Session::trouble_with(game::Mode::harmony, {1, 2}, {0, 0}, 1).empty());
    EXPECT_TRUE(game::Session::trouble_with(game::Mode::harmony, {1, 2}, {0, 0}, 2).empty());
    EXPECT_FALSE(
        game::Session::trouble_with(game::Mode::harmony, {1, 2, 3, 4, 5}, {0, 0, 0, 0, 0}, 4)
            .empty());
    // Relay Karaoke supports 2-16 singers on 1-4 mics.
    EXPECT_TRUE(game::Session::trouble_with(game::Mode::relay, {1, 2}, {0, 0}, 1).empty());
    EXPECT_FALSE(game::Session::trouble_with(game::Mode::relay, {1}, {0}, 1).empty());
}

TEST(CooperativeFrameworkTest, PresetsAndModifierCompatibility)
{
    const auto &plist = presets();
    ASSERT_EQ(plist.size(), 8u);

    // Every cooperative mode supports all 9 modifiers with clear validation.
    for (auto mode : {game::Mode::save_show, game::Mode::harmony, game::Mode::relay})
    {
        for (int i = 0; i < mods::kModifierCount; ++i)
        {
            mods::ModifierConfig cfg;
            const auto res = mods::can_enable(cfg, mods::ModifierId(i), mode, 0);
            EXPECT_TRUE(res.ok) << "Mode " << int(mode) << " mod " << i << ": " << res.reason;
        }
    }

    // Applying a preset updates draft rules and modifiers cleanly.
    game::Evening e;
    e.people(2);
    e.games().apply_coop_preset(e.state(), plist[1]); // Stadium Tour (Golden Fever, 5-song)
    EXPECT_EQ(e.games().draft.mode, game::Mode::save_show);
    EXPECT_EQ(e.games().draft.rule().format, 2);
    EXPECT_TRUE(e.state().modifiers.has(mods::ModifierId::golden_fever));
}

// ---- Save the Show ----

TEST(SaveTheShowTest, InitialEnergyAndPerfectSurvival)
{
    EXPECT_EQ(initial_crowd_energy_pct(0), 75);
    EXPECT_EQ(initial_crowd_energy_pct(1), 60);
    EXPECT_EQ(initial_crowd_energy_pct(2), 50);
    EXPECT_EQ(initial_crowd_energy_pct(3), 40);

    game::Evening e;
    e.mics = 2;
    e.song("concert_hit", {.lines = 16, .notes = 4, .rest = 2, .length = 4});
    e.scan();
    const auto ids = e.people(2);

    game::Rules r;
    r.format = 0; // Single Song
    r.level = 1;  // Normal (60% start)
    r.lives = 1;  // 1 Encore
    ASSERT_TRUE(e.begin(game::Mode::save_show, ids, r));
    ASSERT_TRUE(e.pick("concert_hit"));
    ASSERT_TRUE(e.round([](game::Id) { return game::good(); }));

    EXPECT_TRUE(e.state().coop.active);
    EXPECT_FALSE(e.state().coop.show_failed);
    EXPECT_TRUE(e.state().coop.primary_passed);
    EXPECT_GE(e.state().coop.crowd_energy_pm, 900);
    EXPECT_GE(int(e.state().coop.rating), int(Rating::gold));
    EXPECT_EQ(e.state().coop.encores_used, 0);
    EXPECT_FALSE(e.state().coop.curve.empty());
    // Standard personal bests must NOT be corrupted by cooperative play.
    EXPECT_TRUE(e.records.empty());
    EXPECT_TRUE(e.state().player(ids[0])->best.empty());
    EXPECT_EQ(e.state().coop_records.size(), 1u);
}

TEST(SaveTheShowTest, SilenceDrainsEnergyTriggersEncoreAndShowOver)
{
    game::Evening e;
    e.mics = 1;
    e.song("long_silence", {.lines = 28, .notes = 4, .rest = 2, .length = 4});
    e.scan();
    const auto ids = e.people(1); // Solo survival!

    game::Rules r;
    r.format = 0;
    r.level = 3; // Superstar (40% start, high drain)
    r.lives = 1; // 1 Encore
    ASSERT_TRUE(e.begin(game::Mode::save_show, ids, r));
    ASSERT_TRUE(e.pick("long_silence"));
    ASSERT_TRUE(e.round([](game::Id) { return game::silent(); }));

    EXPECT_EQ(e.state().coop.encores_used, 1);
    EXPECT_EQ(e.state().coop.encores_left, 0);
    EXPECT_TRUE(e.state().coop.show_failed);
    EXPECT_EQ(e.state().coop.crowd_energy_pm, 0);
    EXPECT_EQ(e.state().coop.rating, Rating::none);
}

TEST(SaveTheShowTest, ComebackRecoveryAndMultiSongCarryOver)
{
    game::Evening e;
    e.mics = 2;
    e.song("song_1", {.lines = 16, .notes = 4, .rest = 2, .length = 4});
    e.song("song_2", {.lines = 16, .notes = 4, .rest = 2, .length = 4});
    e.song("song_3", {.lines = 16, .notes = 4, .rest = 2, .length = 4});
    e.scan();
    const auto ids = e.people(2);

    game::Rules r;
    r.format = 1; // Mini Concert (3 songs)
    r.level = 1;  // Normal
    r.lives = 1;
    ASSERT_TRUE(e.begin(game::Mode::save_show, ids, r));

    // Song 1: silent first ~8s to drop below 25%, then sing accurately to trigger comeback!
    ASSERT_TRUE(e.pick("song_1"));
    ASSERT_TRUE(e.round(
        [](game::Id) -> game::Voice
        {
            return [](double t) -> std::optional<double>
            { return t < 8.0 ? std::nullopt : std::optional(0.0); };
        }));
    EXPECT_FALSE(e.state().coop.show_failed);
    EXPECT_GE(e.state().coop.recoveries, 1);
    const int after_song1 = e.state().coop.crowd_energy_pm;
    EXPECT_GT(after_song1, 200);

    // Advance to Song 2 and verify carry-over.
    ASSERT_TRUE(e.game().advance());
    ASSERT_TRUE(e.pick("song_2"));
    ASSERT_TRUE(e.round([](game::Id) { return game::good(); }));
    EXPECT_EQ(e.state().coop.songs_completed, 2);
    EXPECT_GE(e.state().coop.crowd_energy_pm, after_song1);
}

// ---- Perfect Harmony ----

TEST(PerfectHarmonyTest, SynchronizedSingersVsSilentPartner)
{
    // 1. Two synchronized singers achieve high harmony score & streak.
    {
        game::Evening e;
        e.mics = 2;
        e.song("harm_unison", {.lines = 12, .notes = 4, .rest = 2, .length = 4});
        e.scan();
        const auto ids = e.people(2);
        game::Rules r;
        r.format = 0; // Sing Together
        r.level = 1;  // Normal (60%)
        r.songs = 1;
        ASSERT_TRUE(e.begin(game::Mode::harmony, ids, r));
        ASSERT_TRUE(e.pick("harm_unison"));
        ASSERT_TRUE(e.round([](game::Id) { return game::good(); }));

        EXPECT_TRUE(e.state().coop.primary_passed);
        EXPECT_GE(e.state().coop.harmony_score, 9000);
        EXPECT_GE(e.state().coop.vocal_coverage, 9000);
        EXPECT_GT(e.state().coop.best_harmony_streak, 10);
        EXPECT_EQ(e.state().coop.rating, Rating::goldennote);
    }

    // 2. One strong singer + one silent singer must NOT achieve high harmony!
    {
        game::Evening e;
        e.mics = 2;
        e.song("harm_half", {.lines = 12, .notes = 4, .rest = 2, .length = 4});
        e.scan();
        const auto ids = e.people(2);
        game::Rules r;
        r.format = 0;
        r.level = 1; // Normal (60% target)
        r.songs = 1;
        ASSERT_TRUE(e.begin(game::Mode::harmony, ids, r));
        ASSERT_TRUE(e.pick("harm_half"));
        ASSERT_TRUE(
            e.round([&](game::Id id) { return id == ids[0] ? game::good() : game::silent(); }));

        EXPECT_EQ(e.state().coop.vocal_coverage, 0);
        EXPECT_EQ(e.state().coop.best_harmony_streak, 0);
        EXPECT_LT(e.state().coop.harmony_score, 4000);
        EXPECT_FALSE(e.state().coop.primary_passed);
        EXPECT_EQ(e.state().coop.rating, Rating::none);
    }
}

TEST(PerfectHarmonyTest, FourSingersAndDuetHarmony)
{
    game::Evening e;
    e.mics = 4;
    e.song("harm_duet", {.lines = 12, .notes = 4, .rest = 2, .duet = true, .length = 4});
    e.scan();
    const auto ids = e.people(4);

    game::Rules r;
    r.format = 1; // Duet Harmony (independent duet tracks!)
    r.level = 2;  // Hard (75%)
    r.songs = 1;
    ASSERT_TRUE(e.begin(game::Mode::harmony, ids, r));
    ASSERT_TRUE(e.pick("harm_duet"));
    ASSERT_TRUE(e.round([](game::Id) { return game::good(); }));

    EXPECT_TRUE(e.state().coop.primary_passed);
    EXPECT_GE(e.state().coop.harmony_score, 8500);
    EXPECT_EQ(e.state().coop.contributions.size(), 4u);
}

// ---- Relay Karaoke ----

TEST(RelayKaraokeTest, EightSingersSharedMicAndTeamRecovery)
{
    game::Evening e;
    e.mics = 1; // Single shared microphone across 8 participants!
    e.song("relay_party", {.lines = 48, .notes = 4, .rest = 2, .length = 4});
    e.scan();
    const auto ids = e.people(8);

    e.state().modifiers.set(mods::ModifierId::combo_rush, true);
    game::Rules r;
    r.format = 0; // Classic Relay
    r.own_mics = 0;
    r.section_s = 10;
    r.lives = 1; // Team Recovery enabled
    r.level = 1;
    r.songs = 1;
    ASSERT_TRUE(e.begin(game::Mode::relay, ids, r));
    ASSERT_TRUE(e.pick("relay_party"));

    // Participant 1 misses their turn; everyone else sings accurately -> Team Recovery triggers!
    ASSERT_TRUE(e.round([&](game::Id id) { return id == ids[1] ? game::silent() : game::good(); }));

    EXPECT_TRUE(e.state().coop.active);
    EXPECT_GT(e.state().coop.relay_score, 6000);
    EXPECT_TRUE(e.state().coop.primary_passed);
    EXPECT_GE(e.state().coop.team_recoveries, 1);
    EXPECT_EQ(e.state().coop.contributions.size(), 8u);
    // Individual contribution of silent participant 1 is NOT fabricated by Team Recovery!
    for (const auto &co : e.state().coop.contributions)
    {
        if (co.id == ids[1])
            EXPECT_EQ(co.accuracy, 0);
        else
            EXPECT_GT(co.accuracy, 8000);
    }
}

TEST(RelayKaraokeTest, PhoneCompanionAndPersistenceV4Migration)
{
    game::Evening e;
    e.mics = 2;
    e.song("coop_save_song", {.lines = 16, .notes = 4, .rest = 2, .length = 4});
    e.scan();
    const auto ids = e.people(2);

    e.state().modifiers.set(mods::ModifierId::mystery, true);
    game::Rules r;
    r.format = 1; // Mini Concert
    r.level = 1;
    r.lives = 1;
    ASSERT_TRUE(e.begin(game::Mode::save_show, ids, r));
    ASSERT_TRUE(e.pick("coop_save_song"));

    // Phone JSON hides Mystery Song title before reveal and includes "coop" state.
    const std::string pre = e.games().phone(e.state(), ids[0], 0);
    EXPECT_EQ(pre.find("coop_save_song"), std::string::npos);
    EXPECT_NE(pre.find("\"coop\":"), std::string::npos);
    EXPECT_NE(pre.find("\"energy\":"), std::string::npos);

    ASSERT_TRUE(e.round([](game::Id) { return game::good(); }));

    // Save v4 party.dat, reload into a fresh State, and verify complete recovery!
    MemFS fs;
    ASSERT_TRUE(e.state().save(fs, "/party.dat"));
    EXPECT_TRUE(fs.files["/party.dat"].starts_with("GoldenNote party 4\n"));

    party::State loaded;
    ASSERT_TRUE(loaded.load(fs, "/party.dat"));
    EXPECT_TRUE(loaded.coop.active);
    EXPECT_EQ(loaded.coop.mode, game::Mode::save_show);
    EXPECT_EQ(loaded.coop.songs_completed, 1);
    EXPECT_EQ(loaded.coop.crowd_energy_pm, e.state().coop.crowd_energy_pm);
    EXPECT_EQ(loaded.coop_records.size(), 1u);

    // Unsupported future format version must be rejected safely.
    fs.files["/future.dat"] = "GoldenNote party 99\n12345\n";
    party::State bad;
    EXPECT_FALSE(bad.load(fs, "/future.dat"));
}

// ---- Section 21: 1,000-round combined Phase 3A + 3B + 3C stress simulation ----

TEST(ExtendedStressSimulation, OneThousandCombinedRoundsDeterministicAndBounded)
{
    const auto t0 = std::chrono::steady_clock::now();
    std::mt19937_64 rng(0xC00B3C1000ULL);

    const std::array<game::Mode, 8> all_modes = {
        game::Mode::pass, game::Mode::duel,      game::Mode::battle,  game::Mode::king,
        game::Mode::last, game::Mode::save_show, game::Mode::harmony, game::Mode::relay,
    };

    // Build a fast reusable synthetic chart.
    std::string chart_txt =
        "#TITLE:Stress Song\n#ARTIST:Sim\n#BPM:120\n#GAP:500\n#VIDEO:v=dQw4w9WgXcQ\n";
    int beat = 0;
    for (int l = 0; l < 16; ++l)
    {
        for (int n = 0; n < 4; ++n)
        {
            const char type = (n == 3 && l % 2 == 0) ? '*' : ':';
            chart_txt += std::string(1, type) + " " + std::to_string(beat) + " 4 " +
                         std::to_string(60 + n) + " la\n";
            beat += 5;
        }
        if (l + 1 < 16)
        {
            chart_txt += "- " + std::to_string(beat + 2) + "\n";
            beat += 6;
        }
    }
    chart_txt += "E\n";
    const auto chart = ::karaoke::parse_chart(chart_txt);
    const auto prep = ::karaoke::prepare_song(chart, 0, ::karaoke::Difficulty::Normal);

    int coop_rounds = 0;
    int comp_rounds = 0;
    for (int round = 0; round < 1000; ++round)
    {
        const game::Mode mode = all_modes[std::size_t(round) % all_modes.size()];
        const int singers = mode == game::Mode::duel        ? 2
                            : mode == game::Mode::harmony   ? int(2 + (rng() % 3))
                            : mode == game::Mode::battle    ? int(4 + (rng() % 5))
                            : mode == game::Mode::save_show ? int(1 + (rng() % 6))
                                                            : int(3 + (rng() % 14));
        const int mics = std::max(game::definition(mode).mics,
                                  mode == game::Mode::harmony ? singers : int(1 + (rng() % 4)));

        party::State st;
        st.begin();
        std::vector<game::Id> ids;
        std::vector<int> teams;
        for (int i = 0; i < singers; ++i)
        {
            const auto id = st.create("P" + std::to_string(i + 1), true);
            ids.push_back(id);
            teams.push_back(i % 2);
        }

        // Randomly enable 0..2 compatible modifiers (including Chaos Mode).
        mods::ModifierConfig cfg;
        if (round % 3 == 0)
            cfg.set(mods::ModifierId::chaos, true);
        else
        {
            const auto m1 = mods::ModifierId(rng() % 8);
            if (mods::can_enable(cfg, m1, mode, 0).ok)
                cfg.set(m1, true);
            const auto m2 = mods::ModifierId(rng() % 8);
            if (mods::can_enable(cfg, m2, mode, 0).ok)
                cfg.set(m2, true);
        }
        st.modifiers = cfg;

        game::Host host;
        host.draft.mode = mode;
        host.draft.ids = ids;
        host.draft.team = teams;
        host.draft.rule().format = int(rng() % 2);
        host.draft.rule().level = int(rng() % (game::is_cooperative(mode) ? 4 : 3));
        host.draft.rule().songs = 1;
        host.draft.rule().lives = 1;
        ASSERT_TRUE(host.begin(st, mics, std::uint64_t(round + 1)));

        const auto fit = game::suits(chart, st.game);
        ASSERT_TRUE(fit.problem.empty());
        ASSERT_TRUE(st.game.choose_song("stress_" + std::to_string(round), "Stress", "Sim", false,
                                        fit.fits));
        std::vector<int> slots;
        for (int m = 0; m < mics; ++m)
            slots.push_back(m);
        st.game.deal(slots);
        ASSERT_TRUE(host.perform(st));
        ASSERT_TRUE(host.referee_for(st, chart).empty());

        // Construct simulated scorers with deterministic random shares.
        std::array<std::optional<::karaoke::Scorer>, 4> sc_opt;
        game::Referee::Scorers sc_ptrs{};
        for (int s = 0; s < 4; ++s)
        {
            sc_opt[std::size_t(s)].emplace(prep);
            sc_ptrs[std::size_t(s)] = &*sc_opt[std::size_t(s)];
        }
        // Feed brief synthetic frames to scorers.
        const double hit_prob = double(rng() % 101) / 100.0;
        for (const auto &n : prep.notes)
        {
            if (!n.scored)
                continue;
            const double midi = n.target_midi;
            const double hz = 440.0 * std::pow(2.0, (midi - 69.0) / 12.0);
            for (int s = 0; s < mics; ++s)
            {
                const bool hit = (double((rng() % 100)) / 100.0) <= hit_prob;
                const int steps = std::max(0, int((n.end_s - (n.start_s + 0.08)) / 0.05) + 1);
                for (int st_i = 0; st_i < steps; ++st_i)
                {
                    const double t = n.start_s + 0.08 + double(st_i) * 0.05;
                    if (t >= n.end_s)
                        break;
                    ::karaoke::PitchFrame pf;
                    pf.t_s = t;
                    pf.hz = hit ? hz : hz * 1.3;
                    pf.confidence = hit ? 0.95f : 0.1f;
                    pf.rms_db = hit ? -15.0f : -60.0f;
                    pf.voiced = hit;
                    sc_opt[std::size_t(s)]->push(pf, 0.0);
                }
            }
        }
        for (int s = 0; s < 4; ++s)
            sc_opt[std::size_t(s)]->finish();

        const std::array<double, 4> heard{100.0, 100.0, 100.0, 100.0};
        const std::array<bool, 4> live{true, true, true, true};
        host.referee->update(sc_ptrs, heard, live, 50.0);
        if (host.mod_session)
            host.mod_session->update(sc_ptrs, 50.0, heard, 0.016f);
        if (host.coop_session)
        {
            host.coop_session->update(sc_ptrs, heard, live, 50.0, 0.016f, host.mod_session.get());
            host.coop_session->finish(sc_ptrs, host.mod_session.get());
            const auto exported = host.coop_session->export_state();
            EXPECT_TRUE(exported.valid());
            EXPECT_GE(exported.crowd_energy_pm, 0);
            EXPECT_LE(exported.crowd_energy_pm, 1000);
            EXPECT_GE(exported.harmony_score, 0);
            EXPECT_LE(exported.harmony_score, 10000);
            EXPECT_GE(exported.relay_score, 0);
            EXPECT_LE(exported.relay_score, 10000);
            EXPECT_LE(exported.curve.size(), std::size_t(kMaxCurve));
            ++coop_rounds;
        }
        else
        {
            ++comp_rounds;
        }
        // Standard personal bests remain untouched.
        EXPECT_TRUE(st.player(ids[0])->best.empty());
    }

    const auto ms =
        std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - t0)
            .count();
    std::printf("1000-round combined stress sim (%d comp + %d coop): %lld ms\n", comp_rounds,
                coop_rounds, static_cast<long long>(ms));
    EXPECT_EQ(comp_rounds + coop_rounds, 1000);
}

// ---- Part A1: Comprehensive Perfect Harmony overlap scoring regression tests ----

namespace
{
// Helper: run a custom UltraStar chart through RuntimeSession with exact per-singer voices,
// configurable step dt, optional dropout window on a given slot, and custom singer-to-track map.
SavedState run_harmony_custom(const std::string &chart_txt, const std::vector<int> &tracks,
                              const std::vector<game::Voice> &voices, double step_s = 1.0 / 60.0,
                              int drop_slot = -1, double drop_from = 0.0, double drop_to = 0.0)
{
    const auto chart = ::karaoke::parse_chart(chart_txt);
    const std::size_t n = tracks.size();

    party::State st;
    st.begin();
    std::vector<game::Id> ids;
    for (std::size_t i = 0; i < n; ++i)
        ids.push_back(st.create("S" + std::to_string(i + 1), true));

    game::Rules r;
    r.format = 1; // Duet Harmony
    r.level = 1;
    r.songs = 1;
    st.game.begin(game::Mode::harmony, r, ids, game::split_teams(ids, {}), 42);
    st.game.choose_song("custom_h", "Custom", "Test", chart.is_duet(), 16);
    std::vector<int> slots;
    for (std::size_t i = 0; i < n; ++i)
        slots.push_back(int(i));
    st.game.deal(slots);
    // Override track assignments on the round's cast directly so 3-4 singers can map to any track.
    auto *rnd = st.game.round();
    for (std::size_t i = 0; i < n && i < rnd->cast.size(); ++i)
        rnd->cast[i].track = tracks[i];

    game::Referee ref(st.game, chart);
    RuntimeSession sess;
    sess.prepare(st.game, ref, chart, {}, {});

    std::array<std::optional<::karaoke::Scorer>, 4> sc_opt;
    game::Referee::Scorers sc_ptrs{};
    double end_s = 1.0;
    for (std::size_t i = 0; i < n; ++i)
    {
        const std::size_t tr =
            chart.tracks.empty()
                ? 0
                : std::min<std::size_t>(std::size_t(tracks[i]), chart.tracks.size() - 1);
        auto prep = ::karaoke::prepare_song(chart, tr, ::karaoke::Difficulty::Normal);
        if (!prep.notes.empty())
            end_s = std::max(end_s, prep.notes.back().end_s);
        sc_opt[i].emplace(std::move(prep));
        sc_ptrs[i] = &*sc_opt[i];
    }

    // Drive pitch frames at 5 ms hop, calling RuntimeSession::update at the requested frame rate.
    double next_frame = 0.0;
    const int total_steps = int(std::ceil((end_s + 0.5) / step_s));
    for (int step_i = 0; step_i <= total_steps; ++step_i)
    {
        const double t = double(step_i) * step_s;
        std::array<double, 4> heard{t, t, t, t};
        std::array<bool, 4> live{true, true, true, true};
        if (drop_slot >= 0 && drop_slot < 4 && t >= drop_from && t <= drop_to)
            live[std::size_t(drop_slot)] = false;

        while (next_frame <= t)
        {
            for (std::size_t i = 0; i < n; ++i)
            {
                const bool dropped =
                    (int(i) == drop_slot && next_frame >= drop_from && next_frame <= drop_to);
                if (dropped)
                    continue;
                const auto &notes = sc_opt[i]->song().notes;
                double target_midi = 60.0;
                for (const auto &nt : notes)
                {
                    if (nt.scored && next_frame >= nt.start_s && next_frame <= nt.end_s)
                    {
                        target_midi = nt.target_midi;
                        break;
                    }
                }
                auto semi = voices[i](next_frame);
                ::karaoke::PitchFrame pf;
                pf.t_s = next_frame;
                if (semi)
                {
                    const double midi = target_midi + *semi;
                    pf.hz = float(440.0 * std::pow(2.0, (midi - 69.0) / 12.0));
                    pf.confidence = 0.95f;
                    pf.rms_db = -16.0f;
                    pf.voiced = true;
                }
                else
                {
                    pf.voiced = false;
                    pf.confidence = 0.0f;
                    pf.rms_db = -70.0f;
                }
                sc_opt[i]->push(pf, 0.0);
            }
            next_frame += 0.005;
        }
        sess.update(sc_ptrs, heard, live, t, float(step_s), nullptr);
    }
    for (std::size_t i = 0; i < n; ++i)
        sc_opt[i]->finish();
    sess.finish(sc_ptrs, nullptr);
    return sess.export_state();
}
} // namespace

TEST(PerfectHarmonyA1Test, OneLongNoteOverlappingFourShortNotes)
{
    // BPM:120 -> 8 beats = 1 second. GAP:0.
    // P1: one long note beats 8..24 (1.0s..3.0s).
    // P2: four short notes beats 8..12 (1.0..1.5), 12..16 (1.5..2.0), 16..20 (2.0..2.5), 20..24
    // (2.5..3.0).
    const std::string chart =
        "#TITLE:LongVsShort\n#ARTIST:Test\n#BPM:120\n#GAP:0\n#VIDEO:v=PKfake10000\n"
        "P1\n: 8 16 60 hold\n"
        "P2\n: 8 4 64 a\n: 12 4 65 b\n: 16 4 67 c\n: 20 4 69 d\nE\n";

    // Both sing everything -> ~100% simultaneous coverage.
    const auto full = run_harmony_custom(chart, {0, 1}, {game::good(), game::good()});
    EXPECT_GE(full.vocal_coverage, 9800);
    EXPECT_GE(full.harmony_score, 9800);

    // P1 holds entire note, P2 only sings first 2 of the 4 short notes (1.0..2.0s).
    const game::Voice first_half = [](double t) -> std::optional<double>
    { return t < 2.0 ? std::optional(0.0) : std::nullopt; };
    const auto half = run_harmony_custom(chart, {0, 1}, {game::good(), first_half});
    EXPECT_NEAR(half.vocal_coverage, 5000, 400);
    EXPECT_GT(half.team_accuracy, 7000);
    EXPECT_LT(half.harmony_score, full.harmony_score);
}

TEST(PerfectHarmonyA1Test, SingersHitDifferentPortionsOfSameNote)
{
    // Both singers share a 2.0s unison note (1.0..3.0s).
    // Singer 0 sings [1.0, 2.0), Singer 1 sings [2.0, 3.0).
    // Genuine simultaneous overlap is 0%!
    const std::string chart =
        "#TITLE:SplitNote\n#ARTIST:Test\n#BPM:120\n#GAP:0\n#VIDEO:v=PKfake10000\n"
        ": 8 16 60 aaa\n- 28\n: 32 16 62 bbb\nE\n";

    const game::Voice v0 = [](double t) -> std::optional<double> {
        return ((t >= 1.0 && t < 2.0) || (t >= 4.0 && t < 5.0)) ? std::optional(0.0) : std::nullopt;
    };
    const game::Voice v1 = [](double t) -> std::optional<double> {
        return ((t >= 2.0 && t <= 3.0) || (t >= 5.0 && t <= 6.0)) ? std::optional(0.0)
                                                                  : std::nullopt;
    };
    const auto res = run_harmony_custom(chart, {0, 0}, {v0, v1});
    EXPECT_NEAR(res.team_accuracy, 5000, 400);
    EXPECT_LE(res.vocal_coverage, 150); // Zero simultaneous singing (only <=5ms boundary hop)
    EXPECT_EQ(res.best_harmony_streak, 0);
}

TEST(PerfectHarmonyA1Test, SingersTwoAndThreeOverlapWhileLeadRests)
{
    // Track 0 (lead): sings 0..2s, rests 2..6s.
    // Track 1 (singers 2 & 3): rest 0..2s, sing together 2..6s (4 notes).
    const std::string chart =
        "#TITLE:LeadRests\n#ARTIST:Test\n#BPM:120\n#GAP:0\n#VIDEO:v=PKfake10000\n"
        "P1\n: 0 8 60 a\n: 8 8 62 b\n"
        "P2\n: 16 8 64 c\n: 24 8 65 d\n: 32 8 67 e\n: 40 8 69 f\nE\n";

    // Singer 0 on track 0; Singers 1 & 2 on track 1 -> Singers 1 & 2 overlap while Singer 0 rests!
    const auto res =
        run_harmony_custom(chart, {0, 1, 1}, {game::good(), game::good(), game::good()});
    EXPECT_GE(res.vocal_coverage, 9800);
    EXPECT_GE(res.best_harmony_streak, 4);
    EXPECT_GE(res.harmony_score, 9800);

    // Permute singer order: {1, 0, 1} and {1, 1, 0} must yield identical results!
    const auto perm1 =
        run_harmony_custom(chart, {1, 0, 1}, {game::good(), game::good(), game::good()});
    const auto perm2 =
        run_harmony_custom(chart, {1, 1, 0}, {game::good(), game::good(), game::good()});
    EXPECT_EQ(res.harmony_score, perm1.harmony_score);
    EXPECT_EQ(res.harmony_score, perm2.harmony_score);
    EXPECT_EQ(res.vocal_coverage, perm1.vocal_coverage);
    EXPECT_EQ(res.vocal_coverage, perm2.vocal_coverage);
    EXPECT_EQ(res.sync_timing, perm1.sync_timing);
    EXPECT_EQ(res.best_harmony_streak, perm1.best_harmony_streak);
}

TEST(PerfectHarmonyA1Test, AlternatingSolosAndZeroOverlapFallback)
{
    // Completely independent duet: P1 sings 0..2s, P2 sings 3..5s -> zero overlap.
    const std::string zero_ov =
        "#TITLE:Independent\n#ARTIST:Test\n#BPM:120\n#GAP:0\n#VIDEO:v=PKfake10000\n"
        "P1\n: 0 8 60 a\n: 8 8 62 b\n"
        "P2\n: 24 8 67 c\n: 32 8 69 d\nE\n";

    const auto ov_info = analyze_harmony_overlap(::karaoke::parse_chart(zero_ov), {0, 1});
    EXPECT_DOUBLE_EQ(ov_info.overlap_s, 0.0);
    EXPECT_FALSE(ov_info.sufficient);

    const auto res_zero = run_harmony_custom(zero_ov, {0, 1}, {game::good(), game::good()});
    EXPECT_EQ(res_zero.vocal_coverage, 0);
    EXPECT_EQ(res_zero.sync_timing, 0);
    // Fallback to 100% team accuracy without fabricating coverage.
    EXPECT_EQ(res_zero.harmony_score, res_zero.team_accuracy);
    EXPECT_GE(res_zero.harmony_score, 9800);

    // Alternating solos (P1 solo, P2 solo) then simultaneous chorus (different pitches 60 vs 67).
    const std::string alt_chart =
        "#TITLE:AltDuet\n#ARTIST:Test\n#BPM:120\n#GAP:0\n#VIDEO:v=PKfake10000\n"
        "P1\n: 0 8 60 solo1\n- 12\n: 32 8 60 ch1\n: 40 8 62 ch2\n: 48 8 64 ch3\n: 56 8 65 ch4\n"
        "P2\n: 16 8 67 solo2\n- 28\n: 32 8 67 ch1\n: 40 8 69 ch2\n: 48 8 71 ch3\n: 56 8 72 "
        "ch4\nE\n";
    const auto res_alt = run_harmony_custom(alt_chart, {0, 1}, {game::good(), game::good()});
    EXPECT_GE(res_alt.vocal_coverage, 9800);
    EXPECT_GE(res_alt.best_harmony_streak, 4);
    EXPECT_GE(res_alt.harmony_score, 9800);
}

TEST(PerfectHarmonyA1Test, FourSingersPermutationsFrameRatesAndMicDropout)
{
    // Four singers on duet tracks (two on P1, two on P2) with differing pitches and phrase breaks.
    const std::string chart =
        "#TITLE:Quartet\n#ARTIST:Test\n#BPM:120\n#GAP:0\n#VIDEO:v=PKfake10000\n"
        "P1\n: 0 8 60 a\n: 8 8 62 b\n- 18\n: 20 8 64 c\n: 28 8 65 d\n- 38\n: 40 8 67 e\n: 48 8 69 "
        "f\n"
        "P2\n: 0 16 67 x\n- 18\n: 20 8 69 y\n: 28 8 71 z\n- 38\n: 40 16 72 w\nE\n";

    // Different voices for each singer to prove non-trivial permutation invariance.
    const game::Voice v_good = game::good();
    const game::Voice v_late = [](double t) -> std::optional<double>
    { return t >= 2.5 ? std::optional(0.0) : std::nullopt; };

    const auto r_a = run_harmony_custom(chart, {0, 0, 1, 1}, {v_good, v_late, v_good, v_good});
    const auto r_b = run_harmony_custom(chart, {1, 0, 1, 0}, {v_good, v_late, v_good, v_good});
    const auto r_c = run_harmony_custom(chart, {1, 1, 0, 0}, {v_good, v_good, v_good, v_late});
    EXPECT_EQ(r_a.harmony_score, r_b.harmony_score);
    EXPECT_EQ(r_a.harmony_score, r_c.harmony_score);
    EXPECT_EQ(r_a.vocal_coverage, r_b.vocal_coverage);
    EXPECT_EQ(r_a.vocal_coverage, r_c.vocal_coverage);
    EXPECT_EQ(r_a.sync_timing, r_b.sync_timing);
    EXPECT_EQ(r_a.best_harmony_streak, r_c.best_harmony_streak);

    // Frame-rate independence: 15 fps, 30 fps, 60 fps, 120 fps yield identical scores!
    const auto f15 = run_harmony_custom(chart, {0, 1}, {game::good(), game::good()}, 1.0 / 15.0);
    const auto f30 = run_harmony_custom(chart, {0, 1}, {game::good(), game::good()}, 1.0 / 30.0);
    const auto f60 = run_harmony_custom(chart, {0, 1}, {game::good(), game::good()}, 1.0 / 60.0);
    const auto f120 = run_harmony_custom(chart, {0, 1}, {game::good(), game::good()}, 1.0 / 120.0);
    EXPECT_EQ(f15.harmony_score, f60.harmony_score);
    EXPECT_EQ(f30.harmony_score, f60.harmony_score);
    EXPECT_EQ(f120.harmony_score, f60.harmony_score);
    EXPECT_EQ(f15.vocal_coverage, f120.vocal_coverage);

    // Mic disconnect/reconnect during middle phrase (2.4..4.6s): interrupted intervals excluded,
    // remaining intervals still score cleanly!
    const auto drop =
        run_harmony_custom(chart, {0, 1}, {game::good(), game::good()}, 1.0 / 60.0, 1, 2.4, 4.6);
    EXPECT_GE(drop.vocal_coverage, 9500);
    EXPECT_GE(drop.harmony_score, 9500);
}

TEST(PerfectHarmonyA1Test, DenseLongChartPerformanceAndFinalSettling)
{
    // 1,000 notes per track (2,000 total) to verify O(M log M) precompute and O(1)/frame update.
    std::string dense = "#TITLE:Dense\n#ARTIST:Test\n#BPM:240\n#GAP:0\n#VIDEO:v=PKfake10000\nP1\n";
    for (int i = 0; i < 1000; ++i)
    {
        dense += ": " + std::to_string(i * 4) + " 3 " + std::to_string(60 + (i % 12)) + " a\n";
        if ((i + 1) % 8 == 0)
            dense += "- " + std::to_string(i * 4 + 3) + "\n";
    }
    dense += "P2\n";
    for (int i = 0; i < 1000; ++i)
    {
        dense += ": " + std::to_string(i * 4) + " 3 " + std::to_string(64 + (i % 12)) + " b\n";
        if ((i + 1) % 8 == 0)
            dense += "- " + std::to_string(i * 4 + 3) + "\n";
    }
    dense += "E\n";

    const auto t0 = std::chrono::steady_clock::now();
    const auto chart = ::karaoke::parse_chart(dense);
    const auto info = analyze_harmony_overlap(chart, {0, 1});
    const auto ms =
        std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - t0)
            .count();
    EXPECT_EQ(info.overlapping_notes, 1000);
    EXPECT_TRUE(info.sufficient);
    EXPECT_LT(ms, 500);
}

// ---- Part A2: Cooperative phone results persistence across teardown & reload ----

TEST(CooperativePhoneA2Test, ResultsPersistAfterTeardownAndSaveReload)
{
    game::Evening e;
    e.mics = 2;
    e.song("a2_song", {.lines = 16, .notes = 4, .rest = 2, .length = 4});
    e.scan();
    const auto ids = e.people(2);
    const auto spectator = e.state().create("Spec", true);
    e.state().player(spectator)->spectator = true;

    game::Rules r;
    r.format = 0; // Single Song
    r.level = 1;  // Normal
    r.lives = 1;
    ASSERT_TRUE(e.begin(game::Mode::save_show, ids, r));
    ASSERT_TRUE(e.pick("a2_song"));
    ASSERT_TRUE(e.round([](game::Id) { return game::good(); }));

    // Runtime coop_session is destroyed after Host::complete().
    ASSERT_EQ(e.games().coop_session, nullptr);
    ASSERT_TRUE(e.state().coop.active);
    ASSERT_FALSE(e.state().coop.objectives.empty());
    ASSERT_FALSE(e.state().coop.awards.empty());

    // Phone JSON for participant 0 must still carry full objectives, awards, rating, crowdState,
    // and personal accuracy!
    const std::string post_p0 = e.games().phone(e.state(), ids[0], 0);
    EXPECT_NE(post_p0.find("\"objectives\":["), std::string::npos);
    EXPECT_NE(post_p0.find("Keep the Show Alive"), std::string::npos);
    EXPECT_NE(post_p0.find("\"awards\":["), std::string::npos);
    EXPECT_NE(post_p0.find("\"crowdState\":"), std::string::npos);
    EXPECT_NE(post_p0.find("\"myAcc\":"), std::string::npos);
    EXPECT_NE(post_p0.find("\"rating\":"), std::string::npos);
    EXPECT_LT(post_p0.size(), 4096u); // Bounded payload

    // Spectator receives team results/objectives/awards but NO personal myAcc.
    const std::string post_spec = e.games().phone(e.state(), spectator, 0);
    EXPECT_NE(post_spec.find("\"objectives\":["), std::string::npos);
    EXPECT_NE(post_spec.find("\"awards\":["), std::string::npos);
    EXPECT_EQ(post_spec.find("\"myAcc\":"), std::string::npos);

    // Save v4 party.dat, reload into a fresh Host + State, verify phone JSON still has results!
    MemFS fs;
    ASSERT_TRUE(e.state().save(fs, "/a2.dat"));
    party::State reloaded;
    ASSERT_TRUE(reloaded.load(fs, "/a2.dat"));
    game::Host fresh_host;
    const std::string restored_json = fresh_host.phone(reloaded, ids[0], 0);
    EXPECT_NE(restored_json.find("Keep the Show Alive"), std::string::npos);
    EXPECT_NE(restored_json.find("\"awards\":["), std::string::npos);
    EXPECT_NE(restored_json.find("\"myAcc\":"), std::string::npos);

    // Starting a subsequent competitive game must NOT leak stale cooperative results!
    ASSERT_TRUE(e.game().advance());
    ASSERT_TRUE(e.begin(game::Mode::duel, ids, {}));
    const std::string duel_json = e.games().phone(e.state(), ids[0], 0);
    EXPECT_EQ(duel_json.find("\"coop\":"), std::string::npos);
}

} // namespace
