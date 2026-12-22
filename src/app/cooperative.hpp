// GoldenNote - Cooperative game modes: Save the Show, Perfect Harmony, Relay Karaoke.
// Copyright (C) 2026 GoldenNote contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// Platform-neutral cooperative judging, shared objectives, ratings, awards and saved state.
// Consumes settled note shares from karaoke::Scorer on the calibrated song timeline.
// No allocations during update(); deterministic and frame-rate independent.

#pragma once

#include "app/game.hpp"
#include "app/game_referee.hpp"
#include "app/modifier_session.hpp"
#include "karaoke/chart.hpp"
#include "karaoke/scoring.hpp"

#include <array>
#include <cstdint>
#include <string>
#include <vector>

namespace hui::app::coop
{
using std::string;
using std::vector;

inline constexpr int kMaxCurve = 64;
inline constexpr int kMaxCoopRecords = 100;

enum class Rating
{
    none = 0,
    bronze,
    silver,
    gold,
    platinum,
    goldennote,
};
const char *rating_name(Rating r);

enum class CrowdState
{
    show_over = 0,
    critical,
    losing,
    warming_up,
    loving_it,
    going_wild,
    standing_ovation,
};
const char *crowd_state_name(CrowdState s);

enum class ObjectiveKind
{
    team_accuracy,    // Reach target shared accuracy (%)
    survive_show,     // Complete song(s) without crowd energy hitting 0
    finish_energy,    // Finish with at least target crowd energy (%)
    no_encore,        // Complete without using an encore
    harmony_accuracy, // Reach target harmony score (%)
    harmony_coverage, // Reach target simultaneous vocal coverage (%)
    harmony_streak,   // Reach target harmony streak
    relay_sections,   // Complete all assigned sections
    relay_handovers,  // Achieve target successful handovers
    relay_streak,     // Reach target shared section streak
    everybody_sings,  // Every assigned participant contributes
};

struct Objective
{
    ObjectiveKind kind = ObjectiveKind::team_accuracy;
    string title;
    string detail;
    bool primary = false;
    int target = 60;
    int progress = 0;
    bool completed = false;
    bool failed = false;

    template <class A> void fields(A &a)
    {
        a(kind, title, detail, primary, target, progress, completed, failed);
    }
};

struct Award
{
    string title;
    string detail;

    template <class A> void fields(A &a)
    {
        a(title, detail);
    }
};

struct Contribution
{
    game::Id id = 0;
    int accuracy = 0; // 0..10000
    std::int64_t earned_us = 0;
    std::int64_t available_us = 0;
    int sections = 0;
    int golden_hits = 0;
    int synced_notes = 0;

    template <class A> void fields(A &a)
    {
        a(id, accuracy, earned_us, available_us, sections, golden_hits, synced_notes);
    }
};

// Built-in cooperative preset descriptor (maps to mode + rules + optional modifiers).
struct Preset
{
    const char *id;
    const char *name;
    const char *description;
    game::Mode mode;
    int format;
    int level;
    int songs;
    int extra; // encore / team_recovery / own_mics
    std::uint32_t modifier_mask;
};
const vector<Preset> &presets();

// Persisted cooperative state stored in party.dat v4 (omitted from v1..v3 saves).
struct SavedState
{
    bool active = false;
    game::Mode mode = game::Mode::save_show;
    int songs_completed = 0;
    int songs_target = 1;
    // Save the Show persistent concert state (energy in permille 0..1000).
    int crowd_energy_pm = 600;
    int peak_energy_pm = 600;
    int low_energy_pm = 600;
    int avg_energy_pm = 600;
    int encores_left = 1;
    int encores_used = 0;
    int recoveries = 0;
    int standing_ovations = 0;
    // Perfect Harmony persistent stats (0..10000).
    int harmony_score = 0;
    int team_accuracy = 0;
    int vocal_coverage = 0;
    int sync_timing = 0;
    int best_harmony_streak = 0;
    int synced_phrases = 0;
    // Relay Karaoke persistent stats.
    int relay_score = 0;
    int relay_target = 6000;
    int completed_sections = 0;
    int total_sections = 0;
    int best_relay_streak = 0;
    int successful_handovers = 0;
    int team_recoveries = 0;
    // Shared results & progression.
    Rating rating = Rating::none;
    bool primary_passed = false;
    bool show_failed = false;
    vector<Objective> objectives;
    vector<Award> awards;
    vector<Contribution> contributions;
    vector<int> curve; // bounded <= kMaxCurve, 0..100

    // Transient exact runtime metrics exported by RuntimeSession::export_state() for multi-heat
    // aggregation (persisted inside HeatAggregate in party.dat v7; not in v4..v6 SavedState).
    std::int64_t overlap_hit_us = 0;
    std::int64_t overlap_total_us = 0;
    int total_overlap_phrases = 0;
    int level = 1;
    bool had_no_encore_objective = false;
    int harmony_streak_target = 0;

    bool valid() const;
    template <class A> void fields(A &a)
    {
        a(active, mode, songs_completed, songs_target, crowd_energy_pm, peak_energy_pm,
          low_energy_pm, avg_energy_pm, encores_left, encores_used, recoveries, standing_ovations,
          harmony_score, team_accuracy, vocal_coverage, sync_timing, best_harmony_streak,
          synced_phrases, relay_score, relay_target, completed_sections, total_sections,
          best_relay_streak, successful_handovers, team_recoveries, rating, primary_passed,
          show_failed, objectives, awards, contributions, curve);
    }
};

// Bounded, order-invariant multi-heat cooperative accumulator persisted in party.dat v7.
struct HeatAggregate
{
    bool active = false;
    game::Mode mode = game::Mode::save_show;
    int level = 1;
    int heat_count = 0;
    // Save the Show (weighted by heat participant count)
    std::int64_t energy_weighted_sum = 0;
    std::int64_t avg_energy_weighted_sum = 0;
    std::int64_t energy_weight_total = 0;
    int peak_energy_pm = 0;
    int low_energy_pm = 1000;
    int encores_used = 0;
    int encores_left_min = 10;
    bool had_no_encore_objective = false;
    int recoveries = 0;
    int standing_ovations = 0;
    bool any_show_failed = false;
    // Perfect Harmony
    std::int64_t overlap_hit_us = 0;
    std::int64_t overlap_total_us = 0;
    std::int64_t fallback_coverage_weighted = 0;
    std::int64_t fallback_coverage_weight = 0;
    int synced_phrases = 0;
    int total_overlap_phrases = 0;
    int best_harmony_streak = 0;
    int harmony_streak_target = 0;
    // Relay Karaoke
    int relay_target = 6000;
    int completed_sections = 0;
    int total_sections = 0;
    int best_relay_streak = 0;
    int successful_handovers = 0;
    int handover_target_sum = 0;
    int team_recoveries = 0;
    // Deduplication & merged per-participant contributions
    vector<int> heat_keys;
    vector<Contribution> contributions;

    void reset();
    bool valid() const;
    bool add_heat(int perf_id, const SavedState &heat, game::Mode round_mode);
    SavedState finalize() const;

    template <class A> void fields(A &a)
    {
        a(active, mode, level, heat_count, energy_weighted_sum, avg_energy_weighted_sum,
          energy_weight_total, peak_energy_pm, low_energy_pm, encores_used, encores_left_min,
          had_no_encore_objective, recoveries, standing_ovations, any_show_failed, overlap_hit_us,
          overlap_total_us, fallback_coverage_weighted, fallback_coverage_weight, synced_phrases,
          total_overlap_phrases, best_harmony_streak, harmony_streak_target, relay_target,
          completed_sections, total_sections, best_relay_streak, successful_handovers,
          handover_target_sum, team_recoveries, heat_keys, contributions);
    }
};

struct CoopRecord
{
    game::Mode mode = game::Mode::save_show;
    string song_id;
    int level = 1;
    int team_score = 0; // 0..10000
    Rating rating = Rating::none;
    int participant_count = 0;
    std::uint32_t modifier_mask = 0;
    std::int64_t when = 0;

    template <class A> void fields(A &a)
    {
        a(mode, song_id, level, team_score, rating, participant_count, modifier_mask, when);
    }
};

// Precomputed overlap summary for Perfect Harmony song eligibility and judging.
struct OverlapInfo
{
    double total_vocal_s = 0.0;
    double overlap_s = 0.0;
    int overlapping_notes = 0;
    int overlapping_phrases = 0;
    bool sufficient = false;
};
OverlapInfo analyze_harmony_overlap(const ::karaoke::Chart &chart,
                                    const vector<std::size_t> &tracks);

// Initial crowd energy (%) by difficulty (0=Casual, 1=Normal, 2=Hard, 3=Superstar).
int initial_crowd_energy_pct(int level);
// Default encore count by difficulty.
int default_encores(int level);
// Target accuracy (%) for Perfect Harmony & Relay Karaoke by difficulty.
int target_accuracy_pct(game::Mode mode, int level);
// Number of songs in a cooperative format.
int cooperative_song_count(game::Mode mode, const game::Rules &rules);

// Authoritative phone JSON serializer shared by live RuntimeSession and persisted SavedState.
string phone_json(const SavedState &state, game::Id me, bool live_session = false,
                  const string &banner = {}, bool recovery_armed = false,
                  int live_harmony_streak = -1, int live_relay_streak = -1,
                  int song_num_override = -1, int my_part = 0);

// Live runtime cooperative evaluator (one per active song, owned by game::Host).
class RuntimeSession
{
  public:
    RuntimeSession() = default;

    // Prepare once per song. Precomputes eligible overlap and initializes objectives.
    void prepare(const game::Session &game_sess, const game::Referee &referee,
                 const ::karaoke::Chart &chart, const SavedState &carry_over,
                 const mods::ModifierConfig &mods_cfg);

    void restart();

    // Advance cooperative evaluation from settled note shares (frame-rate independent).
    void update(const game::Referee::Scorers &scorers, const std::array<double, 4> &heard,
                const std::array<bool, 4> &live, double song_t, float dt,
                const mods::ModifierSession *mod_sess = nullptr);

    // Finalize remaining notes, compute ratings, objectives and awards.
    void finish(const game::Referee::Scorers &scorers,
                const mods::ModifierSession *mod_sess = nullptr);

    // Export updated persistent state (for checkpointing at song end).
    SavedState export_state() const;

    // Accessors for HUD and phone companion.
    game::Mode mode() const
    {
        return mode_;
    }
    bool active() const
    {
        return active_;
    }
    bool finished() const
    {
        return finished_;
    }
    bool show_over() const
    {
        return show_failed_;
    }

    // Save the Show HUD accessors.
    float crowd_energy() const
    {
        return float(energy_pm_) * 0.1f;
    } // 0..100
    CrowdState crowd_state() const
    {
        return crowd_state_;
    }
    int encores_left() const
    {
        return encores_left_;
    }
    bool recovery_active() const
    {
        return recovery_armed_;
    }
    const string &feedback_banner() const
    {
        return banner_;
    }
    float feedback_timer() const
    {
        return banner_timer_;
    }
    int song_number() const
    {
        return song_num_;
    }
    int song_total() const
    {
        return song_total_;
    }

    // Perfect Harmony HUD accessors.
    int harmony_pct() const
    {
        return (harmony_score_ + 50) / 100;
    } // 0..100
    int harmony_streak() const
    {
        return harmony_streak_;
    }
    int best_harmony_streak() const
    {
        return best_harmony_streak_;
    }
    const char *harmony_milestone_label() const;
    bool all_on_pitch() const
    {
        return all_on_pitch_;
    }
    bool limited_overlap() const
    {
        return !overlap_.sufficient;
    }

    // Relay Karaoke HUD accessors.
    int relay_score() const
    {
        return relay_score_;
    }
    int relay_target() const
    {
        return relay_target_;
    }
    int relay_streak() const
    {
        return relay_streak_;
    }
    int completed_sections() const
    {
        return completed_sections_;
    }
    int total_sections() const
    {
        return total_sections_;
    }

    // Shared accessors.
    Rating rating() const
    {
        return rating_;
    }
    const vector<Objective> &objectives() const
    {
        return objectives_;
    }
    const vector<Award> &awards() const
    {
        return awards_;
    }
    const vector<Contribution> &contributions() const
    {
        return contributions_;
    }
    const vector<int> &curve() const
    {
        return curve_;
    }

    // Bounded JSON fragment for the phone companion.
    string phone_json(game::Id me) const;

  private:
    struct CastInfo
    {
        game::Id id = 0;
        std::size_t slot = 0;
        std::size_t track = 0;
        int team = 0;
    };

    struct OverlapInterval
    {
        double start_s = 0.0;
        double end_s = 0.0;
        std::array<int, 4> note_idx{-1, -1, -1, -1};
        std::uint8_t active_mask = 0;
        std::size_t phrase_group = 0;
    };

    struct OverlapPhraseState
    {
        int total_intervals = 0;
        int settled_intervals = 0;
        double dur_s = 0.0;
        double hit_s = 0.0;
        bool counted = false;
    };

    void init_objectives();
    void update_crowd_state();
    void record_curve_sample(double song_t, int value_0_100);
    void evaluate_save_show_note(std::size_t note_idx, double dur, double mean_share,
                                 bool is_golden, bool interrupted, std::size_t phrase);
    void flush_save_show_phrase();
    void evaluate_harmony(const game::Referee::Scorers &scorers, const std::array<double, 4> &heard,
                          const std::array<bool, 4> &live, bool finalizing);
    void evaluate_relay(const game::Referee::Scorers &scorers, const std::array<double, 4> &heard,
                        const std::array<bool, 4> &live, bool finalizing,
                        const mods::ModifierSession *mod_sess);
    void update_objectives();
    void compute_rating_and_awards();

    bool active_ = false;
    bool finished_ = false;
    game::Mode mode_ = game::Mode::save_show;
    int level_ = 1;
    int format_ = 0;
    int song_num_ = 1;
    int song_total_ = 1;
    double song_start_s_ = 0.0;
    double song_end_s_ = 1.0;
    bool team_recovery_enabled_ = false;
    bool modifiers_active_ = false;

    vector<CastInfo> cast_;
    vector<Contribution> contributions_;
    vector<game::Section> sections_;
    vector<int> note_owners_;
    vector<double> note_open_times_;
    OverlapInfo overlap_;

    // Per-cast note cursor and duplicate-judging guard.
    std::array<std::size_t, 16> next_note_{};
    std::array<vector<std::uint8_t>, 16> judged_{};
    // For Save the Show shared note evaluation across simultaneous singers.
    vector<std::uint8_t> shared_note_judged_;

    // Save the Show state (energy in permille 0..1000).
    int initial_energy_pm_ = 600;
    int energy_pm_ = 600;
    int peak_energy_pm_ = 600;
    int low_energy_pm_ = 600;
    std::int64_t energy_sum_ = 0;
    int energy_samples_ = 0;
    CrowdState crowd_state_ = CrowdState::loving_it;
    int encores_initial_ = 1;
    int encores_left_ = 1;
    int encores_used_ = 0;
    bool show_failed_ = false;
    bool recovery_armed_ = false;
    bool encore_recovery_ = false;
    double recovery_cooldown_until_ = 0.0;
    int recoveries_ = 0;
    int standing_ovations_ = 0;
    bool was_standing_ovation_ = false;
    int phrase_streak_ = 0;
    std::size_t cur_phrase_ = std::size_t(-1);
    double phrase_got_ = 0.0;
    double phrase_out_ = 0.0;
    bool phrase_interrupted_ = false;
    string banner_;
    float banner_timer_ = 0.0f;

    // Perfect Harmony state.
    int harmony_score_ = 0;
    int team_accuracy_ = 0;
    int vocal_coverage_ = 0;
    int sync_timing_ = 0;
    double overlap_hit_s_ = 0.0;
    double overlap_total_s_ = 0.0;
    int harmony_streak_ = 0;
    int best_harmony_streak_ = 0;
    int synced_phrases_ = 0;
    int total_overlap_phrases_ = 0;
    bool all_on_pitch_ = false;
    struct TrackNote
    {
        double start_s = 0.0;
        double counted_start_s = 0.0;
        double end_s = 0.0;
        std::size_t phrase = 0;
        bool golden = false;
        bool scored = false;
    };
    std::array<vector<TrackNote>, 4> cast_notes_;
    std::array<vector<double>, 4> cast_shares_;
    std::array<vector<std::uint8_t>, 4> cast_settled_;
    std::array<vector<std::uint8_t>, 4> cast_interrupted_;
    vector<OverlapInterval> overlap_intervals_;
    vector<std::uint8_t> overlap_checked_;
    vector<OverlapPhraseState> overlap_phrases_;
    std::size_t overlap_cursor_ = 0;

    // Relay Karaoke state.
    int relay_score_ = 0;
    int relay_target_ = 6000;
    int completed_sections_ = 0;
    int total_sections_ = 0;
    int relay_streak_ = 0;
    int best_relay_streak_ = 0;
    int successful_handovers_ = 0;
    int team_recoveries_ = 0;
    int recovery_bonus_pts_ = 0;
    bool prev_section_missed_ = false;
    vector<std::int64_t> sec_got_us_;
    vector<std::int64_t> sec_out_us_;
    vector<std::uint8_t> sec_closed_;
    vector<std::uint8_t> sec_interrupted_;

    // Shared output.
    Rating rating_ = Rating::none;
    vector<Objective> objectives_;
    vector<Award> awards_;
    vector<int> curve_;
    int curve_sampled_ = 0;
};

} // namespace hui::app::coop
