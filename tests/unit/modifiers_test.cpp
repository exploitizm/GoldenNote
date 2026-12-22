// GoldenNote - Unit tests and 500-round stress simulation for Phase 3B modifiers & Chaos Mode.
// Copyright (C) 2026 GoldenNote contributors
// SPDX-License-Identifier: GPL-3.0-or-later

#include "app/game.hpp"
#include "app/game_host.hpp"
#include "app/high_scores.hpp"
#include "app/modifier_schedule.hpp"
#include "app/modifier_session.hpp"
#include "app/modifiers.hpp"
#include "app/party.hpp"
#include "game_sim.hpp"
#include "karaoke/chart.hpp"
#include "karaoke/file_system.hpp"

#include <gtest/gtest.h>

#include <chrono>
#include <map>
#include <random>
#include <string>
#include <vector>

namespace
{
using namespace hui::app;
using namespace hui::app::mods;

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

// Build a synthetic UltraStar chart with `lines` lyric lines and `notes_per_line` notes each.
::karaoke::Chart make_synthetic_chart(int lines = 16, int notes_per_line = 4,
                                      bool include_golden = true, bool include_utf8 = false)
{
    std::string txt = "#TITLE:Synthetic Test Song\n#ARTIST:Test Artist\n#BPM:120\n#GAP:1000\n"
                      "#VIDEO:v=dQw4w9WgXcQ\n";
    int beat = 0;
    for (int l = 0; l < lines; ++l)
    {
        for (int n = 0; n < notes_per_line; ++n)
        {
            const bool gold = include_golden && (n == notes_per_line - 1) && (l % 2 == 0);
            const char type = gold ? '*' : ':';
            std::string word = include_utf8 ? (n == 0 ? "café" : (n == 1 ? " 日本" : " naïve"))
                                            : (n == 0 ? "Sing" : " note");
            txt += std::string(1, type) + " " + std::to_string(beat) + " 4 " +
                   std::to_string(60 + (n % 5)) + " " + word + "\n";
            beat += 5;
        }
        if (l + 1 < lines)
        {
            txt += "- " + std::to_string(beat + 2) + "\n";
            beat += 6;
        }
    }
    txt += "E\n";
    return ::karaoke::parse_chart(txt);
}

TEST(ModifiersTest, RegistryAndLookup)
{
    const auto &defs = definitions();
    EXPECT_EQ(defs.size(), std::size_t(kModifierCount));
    EXPECT_TRUE(find_by_key("blind").has_value());
    EXPECT_EQ(*find_by_key("blind"), ModifierId::blind);
    EXPECT_EQ(*find_by_key("disappearing"), ModifierId::disappearing);
    EXPECT_EQ(*find_by_key("sudden_death"), ModifierId::sudden_death);
    EXPECT_EQ(*find_by_key("combo_rush"), ModifierId::combo_rush);
    EXPECT_EQ(*find_by_key("mystery"), ModifierId::mystery);
    EXPECT_EQ(*find_by_key("golden_fever"), ModifierId::golden_fever);
    EXPECT_EQ(*find_by_key("memory_lane"), ModifierId::memory_lane);
    EXPECT_EQ(*find_by_key("perfect"), ModifierId::perfect);
    EXPECT_EQ(*find_by_key("chaos"), ModifierId::chaos);
    EXPECT_FALSE(find_by_key("nonexistent").has_value());
}

TEST(ModifiersTest, DisabledByDefaultAndConfigSanitize)
{
    ModifierConfig cfg;
    EXPECT_FALSE(cfg.any());
    EXPECT_EQ(cfg.active_count(), 0);
    EXPECT_FALSE(cfg.excludes_standard_records());
    EXPECT_TRUE(cfg.is_valid_values());
    EXPECT_EQ(cfg.summary(), "Classic (no challenges)");

    cfg.sudden_death.lives = 99;
    cfg.blind.difficulty = -5;
    EXPECT_FALSE(cfg.is_valid_values());
    cfg.sanitize();
    EXPECT_TRUE(cfg.is_valid_values());
    EXPECT_EQ(cfg.sudden_death.lives, 5);
    EXPECT_EQ(cfg.blind.difficulty, 0);
}

TEST(ModifiersTest, CompatibilityMatrix)
{
    ModifierConfig cfg;
    // Blind + Memory Lane blocked.
    EXPECT_FALSE(check_pair(ModifierId::blind, ModifierId::memory_lane, cfg).ok);

    // Blind + Disappearing allowed when not both Expert, blocked when both Expert.
    EXPECT_TRUE(check_pair(ModifierId::blind, ModifierId::disappearing, cfg).ok);
    cfg.blind.difficulty = int(Diff::expert);
    cfg.disappearing.difficulty = int(Diff::expert);
    EXPECT_FALSE(check_pair(ModifierId::blind, ModifierId::disappearing, cfg).ok);

    // Combo Rush + Perfect allowed with conditional rule.
    auto cp = check_pair(ModifierId::combo_rush, ModifierId::perfect, cfg);
    EXPECT_TRUE(cp.ok);
    EXPECT_TRUE(cp.conditional);

    // Chaos + dynamic modifiers blocked; Chaos + Mystery & Sudden Death allowed.
    EXPECT_FALSE(check_pair(ModifierId::chaos, ModifierId::blind, cfg).ok);
    EXPECT_FALSE(check_pair(ModifierId::chaos, ModifierId::golden_fever, cfg).ok);
    EXPECT_TRUE(check_pair(ModifierId::chaos, ModifierId::mystery, cfg).ok);
    EXPECT_TRUE(check_pair(ModifierId::chaos, ModifierId::sudden_death, cfg).ok);

    // Sudden Death + Last Singer Standing (Lives format = 1) blocked; Classic format = 0
    // conditional.
    EXPECT_FALSE(check_mode(ModifierId::sudden_death, game::Mode::last, 1).ok);
    auto sd_last = check_mode(ModifierId::sudden_death, game::Mode::last, 0);
    EXPECT_TRUE(sd_last.ok);
    EXPECT_TRUE(sd_last.conditional);

    // Ordinary karaoke supports every modifier.
    for (int i = 0; i < kModifierCount; ++i)
        EXPECT_TRUE(check_mode(ModifierId(i), std::nullopt).ok);
}

TEST(ModifiersTest, PresetsAndAtomicPersistence)
{
    const auto &builtins = builtin_presets();
    EXPECT_EQ(builtins.size(), 8u);
    EXPECT_EQ(builtins.front().name, "Classic Karaoke");
    EXPECT_FALSE(builtins.front().config.any());

    MemFS fs;
    PresetStore store;
    ModifierConfig mix;
    mix.set(ModifierId::blind, true);
    mix.set(ModifierId::combo_rush, true);
    EXPECT_TRUE(store.save_preset("Friday Mix", "Blind + Combo", mix));
    EXPECT_EQ(store.custom_presets.size(), 1u);
    const std::string id = store.custom_presets.front().id;
    EXPECT_TRUE(store.rename_preset(id, "Party Friday"));
    EXPECT_EQ(store.custom_presets.front().name, "Party Friday");

    ChallengeRecord rec;
    rec.player_id = 1;
    rec.song_id = "song_a";
    rec.config_hash = mix.config_hash();
    rec.enabled_mask = mix.enabled_mask;
    rec.difficulty = 1;
    rec.challenge_score = 4200;
    EXPECT_TRUE(store.record_result(rec));
    rec.challenge_score = 3000;
    EXPECT_FALSE(store.record_result(rec)); // Lower score does not overwrite PB.
    rec.challenge_score = 5500;
    EXPECT_TRUE(store.record_result(rec)); // Higher score updates PB.

    EXPECT_TRUE(store.save(fs, "/challenges.dat"));

    PresetStore loaded;
    EXPECT_TRUE(loaded.load(fs, "/challenges.dat"));
    EXPECT_EQ(loaded.custom_presets.size(), 1u);
    EXPECT_EQ(loaded.custom_presets.front().name, "Party Friday");
    const auto *best = loaded.best_for(1, "song_a", mix, 1);
    ASSERT_NE(best, nullptr);
    EXPECT_EQ(best->challenge_score, 5500);

    // Corrupt file must fail safely.
    fs.files["/challenges.dat"][10] ^= 0x55;
    PresetStore bad;
    EXPECT_FALSE(bad.load(fs, "/challenges.dat"));
}

TEST(ModifiersTest, PartySaveMigrationV2ToV3)
{
    MemFS fs;
    party::State s;
    s.begin();
    const int p1 = s.create("Alice", false);
    const int p2 = s.create("Bob", false);
    s.game.begin(game::Mode::duel, game::Rules{}, {p1, p2}, {0, 1}, 42);

    // Without modifiers, save stays v2 (Phase 3A compatible).
    EXPECT_TRUE(s.save(fs, "/party.dat"));
    EXPECT_TRUE(fs.files["/party.dat"].starts_with("GoldenNote party 2\n"));

    party::State loaded_v2;
    EXPECT_TRUE(loaded_v2.load(fs, "/party.dat"));
    EXPECT_FALSE(loaded_v2.modifiers.any());
    EXPECT_TRUE(loaded_v2.challenge_records.empty());

    // With modifiers active, save upgrades to v3 and round-trips cleanly.
    s.modifiers.set(ModifierId::golden_fever, true);
    s.modifiers.golden_fever.periods = 4;
    EXPECT_TRUE(s.save(fs, "/party.dat"));
    EXPECT_TRUE(fs.files["/party.dat"].starts_with("GoldenNote party 3\n"));

    party::State loaded_v3;
    EXPECT_TRUE(loaded_v3.load(fs, "/party.dat"));
    EXPECT_TRUE(loaded_v3.modifiers.has(ModifierId::golden_fever));
    EXPECT_EQ(loaded_v3.modifiers.golden_fever.periods, 4);
}

TEST(ModifiersTest, BlindKaraokeUtf8AndDeterminism)
{
    const auto chart = make_synthetic_chart(12, 4, true, true);
    ModifierConfig cfg;
    cfg.set(ModifierId::blind, true);
    cfg.blind.difficulty = int(Diff::normal);

    const auto s1 = build_schedule(cfg, chart, 123456ULL);
    const auto s2 = build_schedule(cfg, chart, 123456ULL);
    ASSERT_EQ(s1.lyric_masks[0].size(), s2.lyric_masks[0].size());
    for (std::size_t li = 0; li < s1.lyric_masks[0].size(); ++li)
        EXPECT_EQ(s1.lyric_masks[0][li].hide_note, s2.lyric_masks[0][li].hide_note);

    // Masking UTF-8 preserves spaces and does not emit partial UTF-8 bytes.
    const std::string masked = ModifierSchedule::mask_syllable("café! ");
    EXPECT_EQ(masked, "____! ");
    const std::string masked_jp = ModifierSchedule::mask_syllable("日本");
    EXPECT_EQ(masked_jp, "__");

    // Expert hides every line and next-line previews.
    cfg.blind.difficulty = int(Diff::expert);
    const auto sexpert = build_schedule(cfg, chart, 999ULL);
    EXPECT_TRUE(sexpert.note_text_hidden(0, 0, 0, 5.0));
    EXPECT_TRUE(sexpert.next_line_hidden(0, 0, 5.0));
}

TEST(ModifiersTest, DisappearingNotesAndMemoryLane)
{
    const auto chart = make_synthetic_chart(16, 4);
    ModifierConfig cfg;
    cfg.set(ModifierId::disappearing, true);
    cfg.disappearing.difficulty = int(Diff::normal);
    cfg.disappearing.duration_s = 10;
    cfg.disappearing.show_live_trail = false;

    const auto sched = build_schedule(cfg, chart, 777ULL);
    ASSERT_FALSE(sched.windows.empty());
    const auto &w = sched.windows.front();
    EXPECT_TRUE(sched.notes_hidden_at(w.start_s + 1.0));
    EXPECT_FALSE(sched.live_trail_visible(w.start_s + 1.0));
    EXPECT_FALSE(sched.notes_hidden_at(w.end_s + 0.5));

    ModifierConfig mem;
    mem.set(ModifierId::memory_lane, true);
    mem.memory_lane.difficulty = int(Diff::easy);
    const auto msched = build_schedule(mem, chart, 888ULL);
    EXPECT_FALSE(msched.lyric_masks[0].empty());
    // Easy keeps first word visible even when hidden.
    EXPECT_FALSE(msched.note_text_hidden(0, 0, 0, msched.lyric_masks[0][0].hide_start_s + 0.1));
}

TEST(ModifiersTest, SuddenDeathLivesRecoveryAndTiebreak)
{
    const auto chart = make_synthetic_chart(10, 4);
    ModifierConfig cfg;
    cfg.set(ModifierId::sudden_death, true);
    cfg.sudden_death.lives = 3;
    cfg.sudden_death.difficulty = int(Diff::normal); // 45% min
    cfg.sudden_death.recovery = true;
    cfg.sudden_death.recovery_streak = 2;

    ModifierSession sess;
    sess.prepare(cfg, chart, {true, true, false, false}, {0, 0, 0, 0}, 42ULL);
    EXPECT_EQ(sess.player(0).lives, 3);

    // Poor eligible line costs 1 life.
    sess.judge_note(0, 0, 0, 1.0, 2.0, 0.1, false, false, false);
    sess.flush_line(0);
    EXPECT_EQ(sess.player(0).lives, 2);

    // Interrupted line costs NO lives.
    sess.judge_note(0, 1, 1, 3.0, 4.0, 0.0, false, false, true);
    sess.flush_line(0);
    EXPECT_EQ(sess.player(0).lives, 2);

    // Too-short line (< 0.4s) costs NO lives.
    sess.judge_note(0, 2, 2, 5.0, 5.2, 0.0, false, false, false);
    sess.flush_line(0);
    EXPECT_EQ(sess.player(0).lives, 2);

    // Two consecutive excellent lines restore 1 life (capped at max_lives = 3).
    sess.judge_note(0, 3, 3, 6.0, 7.0, 0.95, false, false, false);
    sess.flush_line(0);
    sess.judge_note(0, 4, 4, 8.0, 9.0, 0.95, false, false, false);
    sess.flush_line(0);
    EXPECT_EQ(sess.player(0).lives, 3);

    // Eliminate slot 1 -> slot 0 wins.
    sess.judge_note(1, 0, 0, 1.0, 2.0, 0.0, false, false, false);
    sess.flush_line(1);
    sess.judge_note(1, 1, 1, 3.0, 4.0, 0.0, false, false, false);
    sess.flush_line(1);
    sess.judge_note(1, 2, 2, 5.0, 6.0, 0.0, false, false, false);
    sess.flush_line(1);
    EXPECT_TRUE(sess.player(1).eliminated);
    EXPECT_EQ(sess.sudden_death_winner(), 0);
}

TEST(ModifiersTest, ComboRushTiersAndDuplicateGuard)
{
    EXPECT_EQ(ModifierSession::combo_multiplier_tenths(0), 10);
    EXPECT_EQ(ModifierSession::combo_multiplier_tenths(4), 10);
    EXPECT_EQ(ModifierSession::combo_multiplier_tenths(5), 15);
    EXPECT_EQ(ModifierSession::combo_multiplier_tenths(9), 15);
    EXPECT_EQ(ModifierSession::combo_multiplier_tenths(10), 20);
    EXPECT_EQ(ModifierSession::combo_multiplier_tenths(25), 30);
    EXPECT_EQ(ModifierSession::combo_multiplier_tenths(50), 40);
    EXPECT_EQ(ModifierSession::combo_multiplier_tenths(100), 50);

    const auto chart = make_synthetic_chart(20, 4);
    ModifierConfig cfg;
    cfg.set(ModifierId::combo_rush, true);
    cfg.combo_rush.difficulty = int(ComboDiff::standard);

    ModifierSession sess;
    sess.prepare(cfg, chart, {true, false, false, false}, {0, 0, 0, 0}, 99ULL);

    for (std::size_t i = 0; i < 10; ++i)
        sess.judge_note(0, i, i / 4, double(i) * 1.0, double(i) * 1.0 + 0.5, 0.9, false, false,
                        false);
    EXPECT_EQ(sess.player(0).combo, 10);
    EXPECT_EQ(sess.player(0).multiplier_tenths(), 20);

    // Duplicate note index must be ignored.
    sess.judge_note(0, 9, 2, 9.0, 9.5, 0.0, false, false, false);
    EXPECT_EQ(sess.player(0).combo, 10);

    // Restart preserves schedule and resets player stats.
    sess.handle_event(LifecycleEvent::restart);
    EXPECT_EQ(sess.player(0).combo, 0);
    EXPECT_EQ(sess.player(0).challenge_points, 0);
}

TEST(ModifiersTest, GoldenFeverAndPerfectOrNothing)
{
    const auto chart = make_synthetic_chart(16, 4);
    ModifierConfig cfg;
    cfg.set(ModifierId::golden_fever, true);
    cfg.set(ModifierId::perfect, true);
    cfg.perfect.difficulty = int(Diff::normal); // 80% threshold

    ModifierSession sess;
    sess.prepare(cfg, chart, {true, false, false, false}, {0, 0, 0, 0}, 555ULL);
    ASSERT_FALSE(sess.schedule().windows.empty());

    // Note below threshold (79%) earns 0 challenge points; note at 80% earns full credit.
    sess.judge_note(0, 0, 0, 1.0, 2.0, 0.79, false, false, false);
    EXPECT_EQ(sess.player(0).perfect_notes, 0);
    EXPECT_EQ(sess.player(0).challenge_points, 0);
    EXPECT_GT(sess.player(0).std_got_us, 0); // Standard accuracy still recorded separately!

    sess.judge_note(0, 1, 0, 2.0, 3.0, 0.80, false, false, false);
    EXPECT_EQ(sess.player(0).perfect_notes, 1);
    EXPECT_GT(sess.player(0).challenge_points, 0);
}

TEST(ModifiersTest, MysteryCluesAndPhoneVisibility)
{
    ::karaoke::SongInfo info;
    info.title = "Neon Midnight Run";
    info.artist = "Starlight";
    info.languages.push_back("English");
    info.year = 2004;
    info.duration_s = 215.0;
    info.duet = false;

    const auto clues = build_mystery_clues(info);
    EXPECT_GE(clues.size(), 5u);
    EXPECT_EQ(clues[0].label, "Language");
    EXPECT_EQ(clues[0].value, "English");

    // Empty metadata yields no fabricated clues.
    ::karaoke::SongInfo empty;
    EXPECT_TRUE(build_mystery_clues(empty).empty());

    // Phone JSON hides mystery answer before reveal.
    const auto chart = make_synthetic_chart(10, 4);
    ModifierConfig cfg;
    cfg.set(ModifierId::mystery, true);
    cfg.set(ModifierId::blind, true);
    ModifierSession sess;
    sess.prepare(cfg, chart, {true, false, false, false}, {0, 0, 0, 0}, 321ULL);
    const std::string hidden = sess.phone_json(0, false);
    EXPECT_NE(hidden.find("\"hideMystery\":true"), std::string::npos);
    EXPECT_NE(hidden.find("\"hideLyrics\":true"), std::string::npos);
    const std::string revealed = sess.phone_json(0, true);
    EXPECT_NE(revealed.find("\"hideMystery\":false"), std::string::npos);
}

TEST(ModifiersTest, ChaosDirectorDeterministicAndSafeguards)
{
    const auto chart = make_synthetic_chart(32, 4);
    ModifierConfig cfg;
    cfg.set(ModifierId::chaos, true);
    cfg.chaos.intensity = int(ChaosIntensity::extreme);
    cfg.chaos.final_challenge = true;

    const auto s1 = build_schedule(cfg, chart, 2026ULL);
    const auto s2 = build_schedule(cfg, chart, 2026ULL);
    ASSERT_FALSE(s1.windows.empty());
    ASSERT_EQ(s1.windows.size(), s2.windows.size());
    for (std::size_t i = 0; i < s1.windows.size(); ++i)
    {
        EXPECT_EQ(s1.windows[i].id, s2.windows[i].id);
        EXPECT_DOUBLE_EQ(s1.windows[i].start_s, s2.windows[i].start_s);
        EXPECT_DOUBLE_EQ(s1.windows[i].end_s, s2.windows[i].end_s);
        // Never dynamically schedule Sudden Death or Mystery Song mid-song.
        EXPECT_NE(s1.windows[i].id, ModifierId::sudden_death);
        EXPECT_NE(s1.windows[i].id, ModifierId::mystery);
    }
    EXPECT_TRUE(s1.windows.back().is_final);
}

TEST(ModifiersTest, StressSimulation500Rounds)
{
    const auto chart = make_synthetic_chart(18, 4);
    std::mt19937_64 rng(0xC0FFEEULL);
    const auto &presets = builtin_presets();

    for (int round = 0; round < 500; ++round)
    {
        const auto &preset = presets[std::size_t(round) % presets.size()];
        ModifierConfig cfg = preset.config;
        cfg.seed = rng();
        const int active_singers = 1 + int(rng() % 4);
        std::array<bool, kMaxPlayers> slots{};
        for (int s = 0; s < active_singers; ++s)
            slots[std::size_t(s)] = true;

        ModifierSession sess;
        sess.prepare(cfg, chart, slots, {0, 0, 0, 0}, cfg.seed);

        const std::size_t total_notes = 40;
        for (std::size_t n = 0; n < total_notes; ++n)
        {
            for (int s = 0; s < active_singers; ++s)
            {
                const bool interrupted = (rng() % 25 == 0);
                const double share = double(rng() % 101) / 100.0;
                sess.judge_note(std::size_t(s), n, n / 4, double(n) * 0.8, double(n) * 0.8 + 0.6,
                                share, (n % 5 == 0), false, interrupted);
            }
            if (round % 37 == 0 && n == 10)
                sess.handle_event(LifecycleEvent::restart);
        }
        for (int s = 0; s < active_singers; ++s)
        {
            sess.flush_line(std::size_t(s));
            const auto &p = sess.player(std::size_t(s));
            EXPECT_GE(p.multiplier_tenths(), 10);
            EXPECT_LE(p.multiplier_tenths(), 50);
            EXPECT_GE(p.challenge_points, 0);
            EXPECT_LE(p.challenge_points, kMaxChallengePoints);
            EXPECT_GE(p.lives, 0);
            EXPECT_LE(p.lives, p.max_lives);
        }
        sess.handle_event(LifecycleEvent::playback_complete);
        EXPECT_TRUE(sess.completed());
    }
}

// ---- Phase 3B Integration & Regression Tests ----

TEST(ModifiersIntegrationTest, ComboRushAffectsGoldenDuelWinner)
{
    game::Evening e;
    e.mics = 2;
    e.song("combo_song", {.lines = 10, .notes = 6, .rest = 2, .length = 4});
    e.scan();
    const auto ids = e.people(2);

    // Enable Combo Rush (Standard).
    e.state().modifiers.set(ModifierId::combo_rush, true);
    e.state().modifiers.combo_rush.difficulty = int(ComboDiff::standard);
    e.state().modifiers.combo_rush.note_threshold_pct = 60;

    game::Rules r_duel;
    r_duel.best_of = 1;
    ASSERT_TRUE(e.begin(game::Mode::duel, ids, r_duel));
    ASSERT_TRUE(e.pick("combo_song"));
    // Singer 0 sings consecutive notes cleanly (builds high combo multiplier) then misses end.
    // Singer 1 alternates hit/miss every second (never builds combo >= 5) with similar total hit %.
    const bool ok = e.round(
        [&](game::Id id) -> game::Voice
        {
            if (id == ids[0])
                return [](double t) -> std::optional<double>
                { return t < 20.0 ? std::optional(0.0) : std::nullopt; };
            return [](double t) -> std::optional<double>
            { return (int(std::floor(t * 1.0)) % 2 == 0) ? std::optional(0.0) : std::nullopt; };
        });
    ASSERT_TRUE(ok);
    const auto *r = e.game().round();
    ASSERT_NE(r, nullptr);
    EXPECT_EQ(r->winner, ids[0]);
    // Standard personal bests must be protected (no standard Performance records returned).
    EXPECT_TRUE(e.records.empty());
    EXPECT_TRUE(e.state().player(ids[0])->best.empty());
    EXPECT_EQ(e.state().challenge_records.size(), 2u);
}

TEST(ModifiersIntegrationTest, PerfectOrNothingAffectsGoldenDuelWinner)
{
    game::Evening e;
    e.mics = 2;
    e.song("perf_song", {.lines = 10, .notes = 4, .rest = 2, .length = 4});
    e.scan();
    const auto ids = e.people(2);

    e.state().modifiers.set(ModifierId::perfect, true);
    e.state().modifiers.perfect.difficulty = int(Diff::hard); // 90% threshold

    game::Rules r_duel;
    r_duel.best_of = 1;
    ASSERT_TRUE(e.begin(game::Mode::duel, ids, r_duel));
    ASSERT_TRUE(e.pick("perf_song"));
    // Singer 0 sings 100% on first half, silent on second half (~50% standard, ~50% perfect).
    // Singer 1 sings 65% of every half-second (~65% standard, 0% perfect!).
    const bool ok = e.round(
        [&](game::Id id) -> game::Voice
        {
            if (id == ids[0])
                return [](double t) -> std::optional<double>
                { return t < 13.0 ? std::optional(0.0) : std::nullopt; };
            return game::partly(0.65);
        });
    ASSERT_TRUE(ok);
    const auto *r = e.game().round();
    ASSERT_NE(r, nullptr);
    EXPECT_EQ(r->winner, ids[0]);
    EXPECT_GT(r->of(ids[0])->points, r->of(ids[1])->points);
}

TEST(ModifiersIntegrationTest, GoldenFeverAffectsDuelWinner)
{
    game::Evening e;
    e.mics = 2;
    e.song("fever_song", {.lines = 24, .notes = 4, .rest = 2, .length = 4});
    e.scan();
    const auto ids = e.people(2);

    e.state().modifiers.set(ModifierId::golden_fever, true);
    e.state().modifiers.golden_fever.periods = 2;
    e.state().modifiers.golden_fever.duration_s = 14;

    game::Rules r_duel;
    r_duel.best_of = 1;
    ASSERT_TRUE(e.begin(game::Mode::duel, ids, r_duel));
    ASSERT_TRUE(e.pick("fever_song"));

    // Read the chart to find the exact Golden Fever windows for this seed.
    std::string bytes;
    ASSERT_TRUE(e.read()("fever_song", bytes));
    const auto chart = ::karaoke::parse_chart(bytes);
    const auto seed = derive_seed(e.state().modifiers, "fever_song", e.game().seed);
    const auto sched = build_schedule(e.state().modifiers, chart, seed);
    ASSERT_FALSE(sched.windows.empty());

    // Singer 0 sings ONLY during fever windows; Singer 1 sings ONLY outside fever windows
    // for an equal duration of notes -> Singer 0's fever notes are 2x weighted!
    const double fever_start = sched.windows.front().start_s;
    const double fever_end = sched.windows.front().end_s;
    const double span = fever_end - fever_start;
    const bool ok = e.round(
        [&](game::Id id) -> game::Voice
        {
            if (id == ids[0])
                return [fever_start, fever_end](double t) -> std::optional<double> {
                    return (t >= fever_start && t <= fever_end) ? std::optional(0.0) : std::nullopt;
                };
            return [fever_end, span](double t) -> std::optional<double>
            {
                return (t >= fever_end + 1.0 && t <= fever_end + 1.0 + span) ? std::optional(0.0)
                                                                             : std::nullopt;
            };
        });
    ASSERT_TRUE(ok);
    const auto *r = e.game().round();
    ASSERT_NE(r, nullptr);
    EXPECT_EQ(r->winner, ids[0]);
}

TEST(ModifiersIntegrationTest, SuddenDeathAffectsSurvivalInDuelKingAndLastStanding)
{
    // 1. King of the Stage: survivor beats eliminated challenger.
    {
        game::Evening e;
        e.mics = 2;
        e.song("sd_song", {.lines = 12, .notes = 4, .rest = 2, .length = 4});
        e.scan();
        const auto ids = e.people(3);
        e.state().modifiers.set(ModifierId::sudden_death, true);
        e.state().modifiers.sudden_death.lives = 2;
        e.state().modifiers.sudden_death.difficulty = int(Diff::hard); // 65% min

        game::Rules r_king;
        r_king.opening = 1;
        ASSERT_TRUE(e.begin(game::Mode::king, ids, r_king));
        ASSERT_TRUE(e.pick("sd_song"));
        const game::Id first = e.game().round()->cast[0].id;
        const bool ok = e.round([&](game::Id id) -> game::Voice
                                { return id == first ? game::good() : game::partly(0.25); });
        ASSERT_TRUE(ok);
        EXPECT_EQ(e.game().champion, first);
    }

    // 2. Last Singer Standing (Classic): Sudden Death eliminated singer is eliminated from game.
    {
        game::Evening e;
        e.mics = 3;
        e.song("sd_lss", {.lines = 10, .notes = 4, .rest = 2, .length = 4});
        e.scan();
        const auto ids = e.people(3);
        e.state().modifiers.set(ModifierId::sudden_death, true);
        e.state().modifiers.sudden_death.lives = 2;
        e.state().modifiers.sudden_death.difficulty = int(Diff::normal);

        // Lives format (1) is blocked by compatibility rules.
        EXPECT_FALSE(validate(e.state().modifiers, game::Mode::last, 1).ok());
        // Classic format (0) is allowed.
        EXPECT_TRUE(validate(e.state().modifiers, game::Mode::last, 0).ok());

        game::Rules r_last;
        r_last.format = 0;
        ASSERT_TRUE(e.begin(game::Mode::last, ids, r_last));
        ASSERT_TRUE(e.pick("sd_lss"));
        const bool ok = e.round([&](game::Id id) -> game::Voice
                                { return id == ids[2] ? game::partly(0.15) : game::good(); });
        ASSERT_TRUE(ok);
        EXPECT_FALSE(e.game().member(ids[2])->in());
        EXPECT_TRUE(e.game().member(ids[0])->in());
        EXPECT_TRUE(e.game().member(ids[1])->in());
    }
}

TEST(ModifiersIntegrationTest, BattleOfTheBandsReceivesNormalizedChallengeScores)
{
    game::Evening e;
    e.mics = 2;
    e.song("battle_song", {.lines = 12, .notes = 4, .rest = 2, .length = 4});
    e.scan();
    const auto ids = e.people(4);
    e.state().modifiers.set(ModifierId::combo_rush, true);

    game::Rules r_battle;
    r_battle.battle = 0;
    ASSERT_TRUE(e.begin(game::Mode::battle, ids, r_battle));
    ASSERT_TRUE(e.pick("battle_song"));
    const int side0_id = e.game().round()->cast[0].id;
    const bool ok = e.round([&](game::Id id) -> game::Voice
                            { return id == side0_id ? game::good() : game::partly(0.5); });
    ASSERT_TRUE(ok);
    const auto *r = e.game().round();
    ASSERT_NE(r, nullptr);
    EXPECT_EQ(r->winner, 1); // Team A (side 0) wins
    EXPECT_GT(e.game().teams[0].score, e.game().teams[1].score);
}

TEST(ModifiersIntegrationTest, PassTheMicSharedMicAttributesIndependently)
{
    game::Evening e;
    e.mics = 1; // Single shared physical microphone slot 0!
    e.song("relay_song", {.lines = 24, .notes = 4, .rest = 2, .length = 4});
    e.scan();
    const auto ids = e.people(4);

    e.state().modifiers.set(ModifierId::combo_rush, true);
    e.state().modifiers.set(ModifierId::sudden_death, true);
    e.state().modifiers.sudden_death.lives = 1;
    e.state().modifiers.sudden_death.difficulty = int(Diff::normal);

    game::Rules r_pass;
    r_pass.own_mics = 0;
    r_pass.section_s = 10;
    ASSERT_TRUE(e.begin(game::Mode::pass, ids, r_pass));
    ASSERT_TRUE(e.pick("relay_song"));
    // Singer 0 and 2 sing accurately; Singer 1 and 3 stay silent — all sharing mic slot 0!
    const bool ok =
        e.round([&](game::Id id) -> game::Voice
                { return (id == ids[0] || id == ids[2]) ? game::good() : game::silent(); });
    ASSERT_TRUE(ok);

    ASSERT_EQ(e.state().challenge_records.size(), 4u);
    std::map<int, ChallengeRecord> by_id;
    for (const auto &rec : e.state().challenge_records)
        by_id[rec.player_id] = rec;

    // Independent participants must NOT receive identical shared-mic stats!
    EXPECT_GT(by_id[ids[0]].challenge_score, 0);
    EXPECT_GT(by_id[ids[0]].best_combo, 0);
    EXPECT_TRUE(by_id[ids[0]].survived);

    EXPECT_EQ(by_id[ids[1]].challenge_score, 0);
    EXPECT_EQ(by_id[ids[1]].best_combo, 0);
    EXPECT_FALSE(by_id[ids[1]].survived);

    EXPECT_GT(by_id[ids[2]].challenge_score, 0);
    EXPECT_TRUE(by_id[ids[2]].survived);

    EXPECT_EQ(by_id[ids[3]].challenge_score, 0);
    EXPECT_FALSE(by_id[ids[3]].survived);
}

TEST(ModifiersIntegrationTest, StandardScoringUnchangedWhenModifiersDisabled)
{
    game::Evening e;
    e.mics = 2;
    e.song("classic_song", {.lines = 10, .notes = 4, .rest = 2, .length = 4});
    e.scan();
    const auto ids = e.people(2);
    ASSERT_FALSE(e.state().modifiers.any());

    game::Rules r_duel;
    r_duel.best_of = 1;
    ASSERT_TRUE(e.begin(game::Mode::duel, ids, r_duel));
    ASSERT_TRUE(e.pick("classic_song"));
    ASSERT_TRUE(e.round([&](game::Id id) -> game::Voice
                        { return id == ids[0] ? game::good() : game::partly(0.5); }));
    EXPECT_EQ(e.game().round()->winner, ids[0]);
    // Standard personal bests ARE recorded when modifiers are off.
    EXPECT_EQ(e.records.size(), 2u);
    EXPECT_FALSE(e.state().player(ids[0])->best.empty());
    EXPECT_TRUE(e.state().challenge_records.empty());
}

TEST(ModifiersIntegrationTest, MysterySongSelectionRerollAndPhoneProtection)
{
    game::Evening e;
    e.mics = 2;
    e.song("secret_a", {.lines = 10, .notes = 4, .rest = 2, .length = 4});
    e.song("secret_b", {.lines = 10, .notes = 4, .rest = 2, .length = 4});
    e.song("secret_c", {.lines = 10, .notes = 4, .rest = 2, .length = 4});
    e.scan();

    MysterySettings ms;
    ms.pool = int(MysteryPool::all);
    ::karaoke::Favourites favs;
    const auto *p1 = pick_mystery_song(*e.library, favs, ms, 100ULL);
    ASSERT_NE(p1, nullptr);
    const auto *p2 = pick_mystery_song(*e.library, favs, ms, 101ULL, {p1->id});
    ASSERT_NE(p2, nullptr);
    EXPECT_NE(p1->id, p2->id);

    // Phone JSON must hide title & artist before reveal, then show after reveal.
    const auto ids = e.people(2);
    e.state().modifiers.set(ModifierId::mystery, true);
    game::Rules r_duel;
    r_duel.best_of = 1;
    ASSERT_TRUE(e.begin(game::Mode::duel, ids, r_duel));
    ASSERT_TRUE(e.pick("secret_a"));
    EXPECT_FALSE(e.games().mystery_revealed);
    const std::string before = e.games().phone(e.state(), ids[0], 0);
    EXPECT_EQ(before.find("secret_a"), std::string::npos);
    EXPECT_NE(before.find("\"song\":\"Mystery Song\""), std::string::npos);
    EXPECT_NE(before.find("\"hideMystery\":true"), std::string::npos);

    e.games().mystery_revealed = true;
    const std::string after = e.games().phone(e.state(), ids[0], 0);
    EXPECT_NE(after.find("secret_a"), std::string::npos);
    EXPECT_NE(after.find("\"hideMystery\":false"), std::string::npos);
}

TEST(ModifiersIntegrationTest, InterruptedPerformanceDoesNotSaveChallengeRecord)
{
    game::Evening e;
    e.mics = 2;
    e.song("short_stop", {.lines = 12, .notes = 4, .rest = 2, .length = 4});
    e.scan();
    const auto ids = e.people(2);
    e.state().modifiers.set(ModifierId::combo_rush, true);

    game::Rules r_duel;
    r_duel.best_of = 1;
    ASSERT_TRUE(e.begin(game::Mode::duel, ids, r_duel));
    ASSERT_TRUE(e.pick("short_stop"));
    // Stop halfway through the song.
    EXPECT_FALSE(e.sing([](game::Id) { return game::good(); }, 5.0));
    e.games().stop(e.state(), "Interrupted");
    EXPECT_TRUE(e.state().challenge_records.empty());
    EXPECT_TRUE(e.state().player(ids[0])->best.empty());
}

TEST(ModifiersStabilizationTest, FiveParticipantsSharedMicBeyondFirstFour)
{
    game::Evening e;
    e.mics = 1; // Single shared physical microphone slot 0
    e.song("five_relay", {.lines = 40, .notes = 4, .rest = 2, .length = 4});
    e.scan();
    const auto ids = e.people(5);

    e.state().modifiers.set(ModifierId::combo_rush, true);
    e.state().modifiers.set(ModifierId::perfect, true);
    e.state().modifiers.perfect.difficulty = int(Diff::normal);

    game::Rules r_pass;
    r_pass.own_mics = 0;
    r_pass.section_s = 10;
    ASSERT_TRUE(e.begin(game::Mode::pass, ids, r_pass));
    ASSERT_TRUE(e.pick("five_relay"));

    // Participant 4 (5th singer, index 4 >= 4) and participant 0 sing accurately;
    // participants 1, 2, 3 stay silent — all sharing mic slot 0.
    const bool ok =
        e.round([&](game::Id id) -> game::Voice
                { return (id == ids[0] || id == ids[4]) ? game::good() : game::silent(); });
    ASSERT_TRUE(ok);

    ASSERT_EQ(e.state().challenge_records.size(), 5u);
    std::map<int, ChallengeRecord> by_id;
    for (const auto &rec : e.state().challenge_records)
        by_id[rec.player_id] = rec;

    // 5th participant (index 4) must receive accurate independent attribution.
    EXPECT_GT(by_id[ids[4]].challenge_score, 0);
    EXPECT_GT(by_id[ids[4]].best_combo, 0);
    EXPECT_GT(by_id[ids[4]].perfect_notes, 0);

    // Silent participants must have zero challenge points and combos.
    for (int idx : {1, 2, 3})
    {
        EXPECT_EQ(by_id[ids[std::size_t(idx)]].challenge_score, 0);
        EXPECT_EQ(by_id[ids[std::size_t(idx)]].best_combo, 0);
        EXPECT_EQ(by_id[ids[std::size_t(idx)]].perfect_notes, 0);
    }
}

TEST(ModifiersStabilizationTest, SixteenParticipantsFourMicsAndPhoneIdAttribution)
{
    const auto chart = make_synthetic_chart(32, 4);
    ModifierConfig cfg;
    cfg.set(ModifierId::combo_rush, true);
    cfg.set(ModifierId::sudden_death, true);
    cfg.sudden_death.lives = 3;
    cfg.set(ModifierId::perfect, true);

    std::vector<ParticipantSpec> specs;
    specs.reserve(16);
    for (int i = 0; i < 16; ++i)
        specs.push_back({100 + i, std::size_t(i % 4), 0});

    ModifierSession sess;
    sess.prepare_participants(cfg, chart, specs, 4242ULL);
    ASSERT_EQ(sess.participant_count(), 16u);

    // Give participants 0..15 distinct combos and lives, including indices 4..15.
    for (std::size_t p = 0; p < 16; ++p)
    {
        const double share = (p % 2 == 0) ? 0.98 : 0.10;
        for (std::size_t n = 0; n < (p + 1) * 2 && n < 32; ++n)
            sess.judge_note(p, n, n / 4, double(n), double(n) + 0.8, share, false, false, false);
        sess.flush_line(p);
    }

    // Verify participant 12 (id 112) and participant 13 (id 113) have distinct stats & phone JSON.
    EXPECT_EQ(sess.index_of_participant(112), 12u);
    EXPECT_EQ(sess.index_of_participant(113), 13u);
    EXPECT_EQ(sess.index_of_participant(999), kMaxParticipants);

    EXPECT_GT(sess.player(12).combo, 0);
    EXPECT_EQ(sess.player(12).lives, 3);
    EXPECT_EQ(sess.player(13).combo, 0);
    EXPECT_LT(sess.player(13).lives, 3);

    const std::string json12 = sess.phone_json_for_id(112, true);
    const std::string json13 = sess.phone_json_for_id(113, true);
    const std::string json_other = sess.phone_json_for_id(999, true);
    EXPECT_NE(json12.find("\"me\":"), std::string::npos);
    EXPECT_NE(json12.find("\"lives\":3"), std::string::npos);
    EXPECT_NE(json13.find("\"me\":"), std::string::npos);
    EXPECT_NE(json13.find("\"combo\":0"), std::string::npos);
    EXPECT_EQ(json_other.find("\"me\":"), std::string::npos);

    // Reassigning microphone slot updates participant_slot cleanly.
    sess.set_participant_slot(12, 3);
    EXPECT_EQ(sess.participant_slot(12), 3u);

    // Restart resets all 16 participants while preserving schedule.
    sess.handle_event(LifecycleEvent::restart);
    for (std::size_t p = 0; p < 16; ++p)
    {
        EXPECT_EQ(sess.player(p).combo, 0);
        EXPECT_EQ(sess.player(p).lives, 3);
        EXPECT_EQ(sess.player(p).perfect_notes, 0);
    }
}

TEST(ModifiersStabilizationTest, MultiActPhoneDoesNotLeakOtherActStats)
{
    game::Evening e;
    e.mics = 2; // 4 singers in Last Singer Standing -> 2 acts of 2 singers
    e.song("multi_act", {.lines = 12, .notes = 4, .rest = 2, .length = 4});
    e.scan();
    const auto ids = e.people(4);

    e.state().modifiers.set(ModifierId::combo_rush, true);
    game::Rules r_last;
    r_last.format = 0;
    ASSERT_TRUE(e.begin(game::Mode::last, ids, r_last));
    ASSERT_TRUE(e.pick("multi_act"));

    // Sing Act 1 only (first 2 singers).
    ASSERT_TRUE(e.sing([](game::Id) { return game::good(); }));
    // Complete Act 1.
    // Now mod_session holds Act 1's participants, while ids[2] and ids[3] haven't sung yet.
    const std::string wait_phone = e.games().phone(e.state(), ids[3], 0);
    // Participant waiting for Act 2 must NOT receive Act 1 participant's "me" stats.
    EXPECT_EQ(wait_phone.find("\"me\":"), std::string::npos);
}

} // namespace
