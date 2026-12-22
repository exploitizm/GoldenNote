// GoldenNote - Phase 3D Championship, Tournament, League & World Tour core model.
// Copyright (C) 2026 GoldenNote contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// Platform-neutral, rendering-independent championship state machine, configuration,
// participant/team tracking, awards, summaries and serialization schemas.
// All persisted numeric quantities use deterministic integers (no locale-dependent floats).

#pragma once

#include "app/cooperative.hpp"
#include "app/game.hpp"
#include "app/modifiers.hpp"

#include <array>
#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

namespace hui::app::champ
{
using std::string;
using std::vector;
using Id = game::Id;

inline constexpr int kMaxParticipants = 16;
inline constexpr int kMaxCustomRounds = 20;
inline constexpr int kMaxCustomPresets = 24;
inline constexpr int kMaxHistory = 64;
inline constexpr int kMaxTiebreaks = 3;
inline constexpr int kWorldTourVenues = 5;

enum class Format
{
    cup = 0,        // GoldenNote Cup (knockout tournament)
    league = 1,     // Superstar League (points / accuracy league)
    decathlon = 2,  // Party Decathlon (flagship mixed-mode championship)
    world_tour = 3, // World Tour (cooperative 5-venue campaign)
    custom = 4,     // Custom Championship (user-defined rounds & presets)
};
inline constexpr int kFormats = 5;

// Explicit championship lifecycle states (validated by may_go()).
enum class Stage
{
    draft = 0,
    registration,
    configuration,
    planning,
    ready,
    round_intro,
    song_selection,
    performance,
    performance_results,
    round_results,
    standings,
    tiebreak,
    next_round,
    final_results,
    completed,
    interrupted,
    abandoned,
};
inline constexpr int kStages = 17;

enum class CupMatchFormat
{
    single = 0,     // 1 song
    best_of_3 = 1,  // Best of 3
    best_of_5 = 2,  // Best of 5
    escalating = 3, // Short early rounds (Bo1), Bo3 semis, Bo5 final
};

enum class LeagueVariant
{
    classic = 0,   // Same song per round, normalized comparison
    challenge = 1, // Rotating compatible modifiers / challenges per round
};

enum class LeagueScoring
{
    placement = 0, // 12/10/8/7/6/5/4/3/1 with exact tie sharing (stored x10)
    accuracy = 1,  // Normalized accuracy points (0..10000 scaled to x10)
};

enum class DecathlonPreset
{
    quick_party = 0,        // 3 rounds
    party_mix = 1,          // 5 rounds
    big_night = 2,          // 8 rounds
    decathlon = 3,          // 10 rounds
    chaos_championship = 4, // 6 rounds, modifier-heavy
};
inline constexpr int kDecathlonPresets = 5;

enum class SongPolicy
{
    host_picks = 0,
    turn_taking = 1,
    random_eligible = 2,
    playlist = 3,
    favourites = 4,
    party_queue = 5,
    mystery = 6,
    balanced_auto = 7,
};
inline constexpr int kSongPolicies = 8;

enum class TiebreakRule
{
    sing_off = 0,       // Additional performance up to kMaxTiebreaks, then deterministic fallback
    accuracy_first = 1, // Average accuracy -> round wins -> head-to-head / seed
    shared_title = 2,   // Tied top contenders share the title
};

enum class RoundType
{
    standard = 0,
    pass_mic = 1,
    golden_duel = 2,
    battle_bands = 3,
    king_stage = 4,
    last_standing = 5,
    modifier_challenge = 6,
    mystery_song = 7,
    chaos_challenge = 8,
    save_show = 9,
    perfect_harmony = 10,
    relay_karaoke = 11,
};
inline constexpr int kRoundTypes = 12;

struct FormatDefinition
{
    Format format;
    const char *id;
    const char *title;
    const char *tagline;
    const char *players_text;
    const char *mics_text;
    const char *duration_text;
    const char *category; // "Competitive", "Cooperative", "Flexible"
    int min_players;
    int max_players;
    int min_mics;
    bool cooperative;
    std::uint32_t accent;
    std::uint32_t accent2;
};

const std::array<FormatDefinition, kFormats> &format_definitions();
const FormatDefinition &format_def(Format f);
const char *stage_name(Stage s);
const char *song_policy_name(SongPolicy p);
const char *round_type_name(RoundType t);
const char *decathlon_preset_name(DecathlonPreset p);
int decathlon_preset_rounds(DecathlonPreset p);
bool may_go(Stage from, Stage to);

// Planned round in a League, Decathlon, World Tour, or Custom Championship.
struct PlannedRound
{
    int index = 0;
    RoundType type = RoundType::standard;
    game::Mode game_mode = game::Mode::pass;
    std::uint32_t modifier_mask = 0;
    int difficulty = 1;   // 0=Casual/Easy, 1=Normal, 2=Hard, 3=Expert/Superstar
    int weight_pct = 100; // 100 = 1.0x, 150 = 1.5x, 200 = 2.0x finale
    int venue_index = -1; // World Tour venue (0..4), -1 otherwise
    bool is_finale = false;
    bool is_headline = false;
    bool is_coop_bonus = false;
    bool substituted = false;
    string label;
    string song_id; // optional pinned song or chosen song
    string substitution_note;

    template <class A> void fields(A &a)
    {
        a(index, type, game_mode, modifier_mask, difficulty, weight_pct, venue_index, is_finale,
          is_headline, is_coop_bonus, substituted, label, song_id, substitution_note);
    }
};

// Knockout match in GoldenNote Cup.
struct BracketMatch
{
    int id = 0;
    int round_index = 0; // 0 = first round, ..., final_round
    int slot_index = 0;  // position within round
    Id player_a = 0;
    Id player_b = 0;
    bool is_bye = false;
    bool is_third_place = false;
    bool sequential_one_mic = false;
    int best_of = 1;
    int wins_a = 0;
    int wins_b = 0;
    int songs_played = 0;
    int tiebreaks_played = 0;
    std::int64_t score_sum_a = 0; // cumulative accuracy across match songs (tiebreak fallback)
    std::int64_t score_sum_b = 0;
    Id winner = 0;
    bool completed = false;
    string resolution_note;

    int wins_needed() const
    {
        return best_of / 2 + 1;
    }

    template <class A> void fields(A &a)
    {
        a(id, round_index, slot_index, player_a, player_b, is_bye, is_third_place,
          sequential_one_mic, best_of, wins_a, wins_b, songs_played, tiebreaks_played, score_sum_a,
          score_sum_b, winner, completed, resolution_note);
    }
};

// Per-participant standings and recorded statistics (stable party::Id).
struct Member
{
    Id id = 0;
    int team = 0;
    int seed = 0;       // 1-based initial seeding
    int points_x10 = 0; // championship points * 10 (exact tie sharing, no rounding drift)
    int rounds_played = 0;
    int round_wins = 0;
    std::int64_t accuracy_sum = 0; // sum of normalized 0..10000 accuracies
    int accuracy_count = 0;
    int best_score = 0;
    int worst_score = 10000;
    int rank = 0;
    int prev_rank = 0;
    int peak_rank = 0;
    int low_rank = 0;
    bool eliminated = false;
    int eliminated_round = 0;
    bool away = false;
    // Award-backing counters (strictly recorded, never fabricated).
    int golden_hits = 0;
    int harmony_syncs = 0;
    int relay_handovers = 0;
    int chaos_survived = 0;
    int crowd_applause = 0;
    int last_round_accuracy = 0;

    int avg_accuracy() const
    {
        return accuracy_count > 0 ? int((accuracy_sum + accuracy_count / 2) / accuracy_count) : 0;
    }
    int rank_delta() const
    {
        return (prev_rank > 0 && rank > 0) ? (prev_rank - rank) : 0; // positive = moved up
    }

    template <class A> void fields(A &a)
    {
        a(id, team, seed, points_x10, rounds_played, round_wins, accuracy_sum, accuracy_count,
          best_score, worst_score, rank, prev_rank, peak_rank, low_rank, eliminated,
          eliminated_round, away, golden_hits, harmony_syncs, relay_handovers, chaos_survived,
          crowd_applause, last_round_accuracy);
    }
};

struct Team
{
    string name;
    int color = 0;
    int points_x10 = 0;
    int round_wins = 0;

    template <class A> void fields(A &a)
    {
        a(name, color, points_x10, round_wins);
    }
};

// One participant's performance entry inside a completed championship round.
struct RoundPerformance
{
    Id id = 0;
    int raw_accuracy = 0; // 0..10000
    int points_awarded_x10 = 0;
    int placement = 0;
    bool valid = true;
    int golden_hits = 0;
    int harmony_syncs = 0;
    int relay_handovers = 0;
    bool survived_chaos = false;

    template <class A> void fields(A &a)
    {
        a(id, raw_accuracy, points_awarded_x10, placement, valid, golden_hits, harmony_syncs,
          relay_handovers, survived_chaos);
    }
};

// Completed round audit record (idempotency + event summary).
struct RoundRecord
{
    int round_index = 0;
    int match_id = -1;
    RoundType type = RoundType::standard;
    string song_id;
    string song_title;
    string song_artist;
    Id winner = 0;
    int winning_team = -1;
    int duration_s = 0;
    coop::Rating coop_rating = coop::Rating::none;
    int coop_score = 0;
    vector<RoundPerformance> performances;

    template <class A> void fields(A &a)
    {
        a(round_index, match_id, type, song_id, song_title, song_artist, winner, winning_team,
          duration_s, coop_rating, coop_score, performances);
    }
};

// World Tour venue progression state.
struct VenueProgress
{
    int venue_index = 0;
    bool unlocked = false;
    bool completed = false;
    bool assisted = false;
    int stars = 0; // 0..3
    int retries = 0;
    int songs_done = 0;
    int songs_total = 2;
    coop::Rating best_rating = coop::Rating::none;
    int best_score = 0;
    bool bonus_objective_done = false;

    template <class A> void fields(A &a)
    {
        a(venue_index, unlocked, completed, assisted, stars, retries, songs_done, songs_total,
          best_rating, best_score, bonus_objective_done);
    }
};

struct Award
{
    string id;
    string title;
    string detail;
    Id recipient = 0; // 0 = whole party / team
    int team = -1;

    template <class A> void fields(A &a)
    {
        a(id, title, detail, recipient, team);
    }
};

struct Config
{
    Format format = Format::decathlon;
    string name = "Party Decathlon";
    string preset_id;
    bool team_mode = false;
    bool cooperative = false;
    int difficulty = 1; // 0=Casual, 1=Normal, 2=Hard, 3=Expert
    int round_count = 5;
    CupMatchFormat cup_format = CupMatchFormat::single;
    bool third_place_playoff = true;
    bool shuffled_seeding = false;
    LeagueVariant league_variant = LeagueVariant::classic;
    LeagueScoring league_scoring = LeagueScoring::placement;
    DecathlonPreset decathlon_preset = DecathlonPreset::party_mix;
    bool double_finale = true;
    int finale_weight_pct = 150; // 100..200% (bounded so early rounds always matter)
    TiebreakRule tiebreak_rule = TiebreakRule::sing_off;
    SongPolicy song_policy = SongPolicy::host_picks;
    bool auto_advance = true;
    vector<PlannedRound> custom_rounds;

    bool valid() const;
    template <class A> void fields(A &a)
    {
        a(format, name, preset_id, team_mode, cooperative, difficulty, round_count, cup_format,
          third_place_playoff, shuffled_seeding, league_variant, league_scoring, decathlon_preset,
          double_finale, finale_weight_pct, tiebreak_rule, song_policy, auto_advance,
          custom_rounds);
    }
};

// Saved custom championship preset (stored in championships.dat).
struct CustomPreset
{
    string id;
    string name;
    Config config;
    std::int64_t created = 0;
    std::int64_t updated = 0;

    bool valid() const;
    template <class A> void fields(A &a)
    {
        a(id, name, config, created, updated);
    }
};

// Compact history entry kept separate from standard karaoke records.
struct HistoryEntry
{
    Format format = Format::decathlon;
    string name;
    std::int64_t when = 0;
    int participant_count = 0;
    int rounds_completed = 0;
    int duration_s = 0;
    vector<Id> winners;
    string winner_label;
    coop::Rating tour_rating = coop::Rating::none;

    template <class A> void fields(A &a)
    {
        a(format, name, when, participant_count, rounds_completed, duration_s, winners,
          winner_label, tour_rating);
    }
};

struct Summary
{
    string event_name;
    Format format = Format::decathlon;
    vector<Id> winners;
    int winning_team = -1;
    string winner_explanation;
    int total_rounds = 0;
    int total_songs = 0;
    int total_duration_s = 0;
    int total_stars = 0;
    int max_stars = 0;
    coop::Rating tour_rating = coop::Rating::none;
    bool assisted_progression = false;
    int total_retries = 0;
    bool difficulty_changed = false;
    vector<Award> awards;
    vector<string> highlights;
};

// Complete persisted championship session (stored in party.dat v5 when active/completed).
struct Session
{
    bool exists_flag = false;
    Stage stage = Stage::draft;
    Config config;
    std::uint64_t seed = 1;
    std::uint64_t drawn = 0;
    int current_round = 0; // 0-based index into plan (or bracket match sequence)
    int current_match_id = -1;
    int bracket_size = 0;   // 2, 4, 8, or 16
    int bracket_rounds = 0; // 1..4
    int total_duration_s = 0;
    int tiebreak_count = 0;
    int turn_picker = 0;  // index into members for turn-taking song policy
    int active_venue = 0; // World Tour current venue (0..4)
    int total_retries = 0;
    bool difficulty_changed = false;
    bool history_recorded = false;
    string interruption_reason;
    string winner_explanation;

    vector<Member> members;
    vector<Team> teams;
    vector<PlannedRound> plan;
    vector<BracketMatch> matches;
    vector<VenueProgress> venues;
    vector<RoundRecord> completed_rounds;
    vector<int> applied_keys; // idempotency guard: round/match result keys already applied
    vector<string> played_songs;
    vector<Award> awards;
    vector<Id> winners;
    int winning_team = -1;
    coop::Rating tour_rating = coop::Rating::none;

    // Phase 3D.1 championship-owned game lifecycle, monotonic performance IDs, and multi-heat
    // fairness state (persisted in party.dat v6; v5 saves migrate cleanly on load).
    int next_performance_id = 1;
    int active_performance_id = 0;
    std::uint64_t active_game_seed = 0;
    vector<Id> heat_remaining;
    vector<RoundPerformance> heat_accumulated;
    int heat_duration_s = 0;
    // Phase 3E / 2.2: Multi-heat cooperative accumulator (persisted in party.dat v7).
    coop::HeatAggregate heat_coop;

    bool exists() const
    {
        return exists_flag && !members.empty();
    }
    bool active() const
    {
        return exists() && stage != Stage::draft && stage != Stage::completed &&
               stage != Stage::abandoned;
    }
    bool finished() const
    {
        return exists() && (stage == Stage::final_results || stage == Stage::completed);
    }
    bool has_pending_heats() const
    {
        return !heat_remaining.empty();
    }

    // Allocate a monotonically increasing non-zero performance identifier (overflow-safe).
    int allocate_performance_id();

    Member *member(Id id);
    const Member *member(Id id) const;
    const PlannedRound *active_plan() const;
    BracketMatch *active_match();
    const BracketMatch *active_match() const;

    // Deterministic xorshift64* PRNG (identical across all platforms).
    std::uint32_t random(std::uint32_t bound);

    // Validated state transition.
    bool go(Stage to);

    // Initialize and plan a new championship.
    bool begin(const Config &cfg, const vector<Id> &participant_ids, const vector<int> &team_assign,
               int available_mics, std::uint64_t rng_seed);

    // Record a completed round/match result idempotently (key prevents double application).
    bool apply_result(int idempotency_key, const string &song_id, const string &song_title,
                      const string &song_artist, int duration_s,
                      const vector<RoundPerformance> &perfs,
                      coop::Rating coop_rating = coop::Rating::none, int coop_score = 0,
                      bool coop_primary_passed = true, bool coop_bonus_done = false);

    // Advance after RoundResults / Standings / Tiebreak.
    bool advance_stage();

    // Interruption, recovery, withdrawal, abandon.
    bool interrupt(const string &reason);
    bool resume_from_interruption();
    bool abandon();
    void recover(); // called on load from disk
    bool withdraw(Id id);

    // Build end-of-event summary.
    Summary build_summary() const;
    bool valid() const;

    template <class A> void fields(A &a)
    {
        a(exists_flag, stage, config, seed, drawn, current_round, current_match_id, bracket_size,
          bracket_rounds, total_duration_s, tiebreak_count, turn_picker, active_venue,
          total_retries, difficulty_changed, history_recorded, interruption_reason,
          winner_explanation, members, teams, plan, matches, venues, completed_rounds, applied_keys,
          played_songs, awards, winners, winning_team, tour_rating);
    }
    template <class A> void fields_v6(A &a)
    {
        a(next_performance_id, active_performance_id, active_game_seed, heat_remaining,
          heat_accumulated, heat_duration_s);
    }
    template <class A> void fields_v7(A &a)
    {
        a(heat_coop);
    }
};

// Validation helper for starting a championship format with current party/mics.
string trouble_with(Format fmt, int participant_count, int available_mics, bool team_mode = false);

} // namespace hui::app::champ
