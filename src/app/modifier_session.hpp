// GoldenNote - Runtime modifier session and deterministic challenge scoring.
// Copyright (C) 2026 GoldenNote contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// Evaluates each scored note once when sealed and each lyric line once when closed.
// Allocation-free during gameplay update(). Keeps standard karaoke accuracy strictly separate
// from challenge points so existing scoring and personal bests are untouched.

#pragma once

#include "app/modifier_schedule.hpp"
#include "karaoke/chart.hpp"
#include "karaoke/scoring.hpp"

#include <array>
#include <cstdint>
#include <string>
#include <vector>

namespace hui::app::mods
{
inline constexpr std::size_t kMaxPlayers = 4;
inline constexpr std::size_t kMaxParticipants = 16;
inline constexpr std::int64_t kMaxChallengePoints = 1000000000LL;

struct ParticipantSpec
{
    int id = 0;
    std::size_t slot = 0;
    std::size_t track = 0;
};

struct PlayerModifierState
{
    bool active = false;
    bool eliminated = false;
    bool protected_interval = false; // True while mic disconnected / handover grace
    int eliminated_line = -1;

    // Standard unmodified tallies (weighted microseconds).
    std::int64_t std_got_us = 0;
    std::int64_t std_out_us = 0;

    // Challenge score (normalized + raw arcade points).
    std::int64_t challenge_points = 0;
    std::int64_t max_challenge_points = 0;
    std::int64_t base_eligible_us = 0;

    // Sudden Death
    int lives = 3;
    int max_lives = 3;
    int excellent_streak = 0;
    int last_life_event = 0; // -1 lost, +1 restored, 0 none
    float life_event_timer = 0.0f;

    // Combo Rush
    int combo = 0;
    int best_combo = 0;
    int combo_breaks = 0;
    int successful_notes = 0;
    int miss_streak = 0;
    int max_multiplier_tenths = 10; // 10 = x1.0, 15 = x1.5, 20 = x2.0, ..., 50 = x5.0
    int last_milestone = 0;
    float milestone_timer = 0.0f;

    // Golden Fever
    std::int64_t fever_got_us = 0;
    std::int64_t fever_out_us = 0;
    int fever_bonus_notes = 0;
    int fever_best_section_pct = 0;
    std::int64_t cur_fever_got_us = 0;
    std::int64_t cur_fever_out_us = 0;

    // Perfect or Nothing
    int perfect_notes = 0;
    int total_eligible_notes = 0;
    int perfect_streak = 0;
    int best_perfect_streak = 0;
    int missed_perfect_notes = 0;
    std::int64_t perfect_got_us = 0;
    std::int64_t perfect_out_us = 0;

    // Current lyric line accumulator for Sudden Death
    std::size_t cur_line = std::size_t(-1);
    std::int64_t line_got_us = 0;
    std::int64_t line_out_us = 0;
    double line_dur_s = 0.0;
    bool line_interrupted = false;

    int multiplier_tenths() const; // 10..50
    float next_tier_progress() const;
    int standard_accuracy() const;  // 0..10000
    int challenge_accuracy() const; // 0..10000
    int perfect_pct() const;        // 0..100
    int fever_accuracy_pct() const; // 0..100
};

enum class LifecycleEvent
{
    playback_start,
    pause,
    resume,
    restart,
    handover,
    instrumental_break,
    playback_complete,
    playback_failed,
    reset,
};

struct PhoneModifierSnapshot
{
    string json;
};

class ModifierSession
{
  public:
    ModifierSession() = default;

    // Prepare once per song/round. Allocates line/note tracking up front.
    void prepare(const ModifierConfig &cfg, const ::karaoke::Chart &chart,
                 const std::array<bool, kMaxPlayers> &active_slots,
                 const std::array<std::size_t, kMaxPlayers> &slot_tracks, std::uint64_t seed,
                 const std::vector<double> &handover_times = {});

    // Participant-aware preparation for competitive games (supports shared microphones / relays).
    void prepare_participants(const ModifierConfig &cfg, const ::karaoke::Chart &chart,
                              const std::vector<ParticipantSpec> &participants, std::uint64_t seed,
                              const std::vector<double> &handover_times = {},
                              const std::vector<int> &note_owners = {},
                              const std::vector<double> &note_open_times = {});

    void handle_event(LifecycleEvent ev);
    void set_slot_protected(std::size_t slot, bool protected_now);

    // Advance visuals/timers and judge newly sealed notes from each slot's Scorer.
    // `heard` (per mic slot) is the song time up to which that mic's frames have been scored,
    // ensuring notes are never judged before round-trip audio delay finishes arriving.
    void update(const std::array<const ::karaoke::Scorer *, kMaxPlayers> &scorers, double song_t,
                float dt);
    void update(const std::array<const ::karaoke::Scorer *, kMaxPlayers> &scorers, double song_t,
                const std::array<double, kMaxPlayers> &heard, float dt);
    // Finalize all remaining notes and open lyric lines at song end.
    void finish(const std::array<const ::karaoke::Scorer *, kMaxPlayers> &scorers);

    // Direct note injection for deterministic unit testing without needing a full Scorer.
    void judge_note(std::size_t slot, std::size_t note_index, std::size_t phrase_index,
                    double start_s, double end_s, double share, bool is_golden, bool is_freestyle,
                    bool interrupted);
    void flush_line(std::size_t slot);

    const ModifierConfig &config() const
    {
        return schedule_.config;
    }
    const ModifierSchedule &schedule() const
    {
        return schedule_;
    }
    bool active() const
    {
        return schedule_.config.any();
    }
    bool paused() const
    {
        return paused_;
    }
    bool completed() const
    {
        return completed_;
    }
    bool failed() const
    {
        return failed_;
    }
    double song_time() const
    {
        return last_song_t_;
    }
    std::size_t participant_count() const
    {
        return participant_count_;
    }
    int participant_id(std::size_t idx) const
    {
        return idx < participant_count_ ? participant_id_[idx] : 0;
    }
    std::size_t participant_slot(std::size_t idx) const
    {
        return idx < participant_count_ ? participant_slot_[idx] : 0;
    }
    std::size_t index_of_participant(int id) const;
    void set_participant_slot(std::size_t idx, std::size_t slot);
    const PlayerModifierState &player(std::size_t idx) const
    {
        return players_[std::min(idx, kMaxParticipants - 1)];
    }
    // Returns winning participant index, or -1 if no unique survivor.
    int sudden_death_winner() const;
    // Build a bounded JSON fragment for the phone companion with visibility enforced.
    string phone_json(std::size_t my_participant, bool mystery_revealed) const;
    string phone_json_for_id(int participant_id, bool mystery_revealed) const;

    static int combo_multiplier_tenths(int combo);

  private:
    void init_players();

    ModifierSchedule schedule_;
    std::size_t participant_count_ = kMaxPlayers;
    std::array<bool, kMaxParticipants> active_slots_{};
    std::array<int, kMaxParticipants> participant_id_{};
    std::array<std::size_t, kMaxParticipants> participant_slot_{};
    std::array<std::size_t, kMaxParticipants> slot_tracks_{};
    std::array<PlayerModifierState, kMaxParticipants> players_{};
    std::array<std::size_t, kMaxParticipants> next_note_{};
    std::array<std::vector<std::uint8_t>, kMaxParticipants> note_judged_{};
    std::vector<int> note_owners_;
    std::vector<double> note_open_times_;
    bool paused_ = false;
    bool completed_ = false;
    bool failed_ = false;
    double last_song_t_ = 0.0;
};

} // namespace hui::app::mods
