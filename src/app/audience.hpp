// GoldenNote - Phase 3E Audience participation, live reactions, voting, predictions & highlights.
// Copyright (C) 2026 GoldenNote contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// Platform-neutral, rendering-independent audience state machine owned by the party frame thread.
// Strictly isolated from pitch scoring, competitive records, elimination, cooperative objectives,
// Save the Show energy, venue stars, and championship points.

#pragma once

#include "app/game.hpp"
#include "app/modifiers.hpp"
#include "karaoke/library.hpp"

#include <array>
#include <cstdint>
#include <string>
#include <vector>

namespace hui::app::party
{
struct State;
}

namespace hui::app::audience
{
using std::string;
using std::vector;
using Id = game::Id;

inline constexpr int kMaxReactions = 5;
inline constexpr int kMaxPollOptions = 4;
inline constexpr int kMaxBursts = 12;
// Audience Buzz, in permille. The boost and the floor are shared by the room.
inline constexpr int kEnergyBoost = 360;
inline constexpr int kEnergyDecayPerS = 80;
inline constexpr int kEnergyFloor = 200;
inline constexpr int kMaxCelebrated = 64;
inline constexpr int kMaxSpectatorScores = 128;
inline constexpr int kMaxSettledKeys = 256;
inline constexpr int kMaxMutedGuests = 128;
inline constexpr int kMaxAwards = 8;

enum class ReactionKind
{
    applause = 0,
    heart = 1,
    cheer = 2,
    star = 3,
    fire = 4,
};

struct ReactionDef
{
    ReactionKind kind;
    const char *id;
    const char *label;
    const char *glyph; // Cross-platform BMP/ASCII glyph safe in GoldenNote SDF fonts
    std::uint32_t accent;
};

const std::array<ReactionDef, kMaxReactions> &reaction_defs();
const ReactionDef &reaction_def(ReactionKind k);
bool parse_reaction_kind(const string &id, ReactionKind &out);

enum class PollKind
{
    none = 0,
    favourite_performance = 1,
    favourite_singer = 2,
    favourite_team = 3,
    song_choice = 4,
    challenge_modifier = 5,
};

enum class PollState
{
    idle = 0,
    open = 1,
    locked = 2,
    closed = 3,
    cancelled = 4,
    settled = 5,
};

const char *poll_kind_name(PollKind k);
const char *poll_state_name(PollState st);

// Host configuration (defaults preserve pre-3E party behaviour with audience off).
struct Settings
{
    bool enabled = false;     // Master toggle
    bool reactions = true;    // 3.2 Live reactions
    bool voting = true;       // 3.3 Audience voting
    bool song_choice = false; // 3.4 Explicit host-enabled next-song ballot
    bool challenges = false;  // 3.5 Host-enabled modifier/challenge ballot
    bool crowd_energy = true; // 3.6 Audience excitement meter
    bool predictions = true;  // 3.7 Prediction game
    bool awards = true;       // 3.8 Audience awards
    bool highlights = true;   // 3.9 End-of-party highlights recap
    bool quiet_mode = false;  // Immediate host quiet mode (suppresses TV bursts/meter)
    bool auto_polls = false;  // Manual (false) vs automatic poll opening
    int poll_duration_s = 25; // 10..90s

    bool valid() const;
    template <class A> void fields(A &a)
    {
        a(enabled, reactions, voting, song_choice, challenges, crowd_energy, predictions, awards,
          highlights, quiet_mode, auto_polls, poll_duration_s);
    }
};

struct PollOption
{
    int id = 0;
    string label;
    string detail;
    string song_id;
    std::uint32_t modifier_mask = 0;
    Id subject_id = 0; // Singer ID or performance Entry ID
    int team = -1;     // Team index (0/1) for team polls
    int votes = 0;
    vector<Id> blocked_voters; // Self-vote / own-team exclusion list (never leaked to phones)

    template <class A> void fields(A &a)
    {
        a(id, label, detail, song_id, modifier_mask, subject_id, team, votes, blocked_voters);
    }
};

struct Ballot
{
    Id voter = 0;
    int option_id = 0;

    template <class A> void fields(A &a)
    {
        a(voter, option_id);
    }
};

struct Poll
{
    int poll_id = 0;
    Id party_session = 0;
    PollKind kind = PollKind::none;
    PollState state = PollState::idle;
    int subject_id = 0;
    string question;
    vector<PollOption> options;
    vector<Ballot> ballots; // Private: never sent to other guests!
    std::int64_t opened_ms = 0;
    std::int64_t closes_ms = 0;
    int winner_option_id = 0;
    vector<int> tied_option_ids;
    bool host_overridden = false;
    string explanation;

    bool active() const
    {
        return state == PollState::open || state == PollState::locked;
    }
    int total_votes() const
    {
        return int(ballots.size());
    }
    int vote_of(Id voter) const;
    bool valid() const;

    template <class A> void fields(A &a)
    {
        a(poll_id, party_session, kind, state, subject_id, question, options, ballots, opened_ms,
          closes_ms, winner_option_id, tied_option_ids, host_overridden, explanation);
    }
};

enum class PredictionState
{
    idle = 0,
    open = 1,
    locked = 2,
    settled = 3,
    voided = 4,
};

struct PredictionOption
{
    int id = 0;
    string label;
    Id subject_id = 0;
    int team = -1;
    int picks = 0;

    template <class A> void fields(A &a)
    {
        a(id, label, subject_id, team, picks);
    }
};

struct Prediction
{
    int prediction_id = 0;
    int contest_key = 0;
    string label;
    PredictionState state = PredictionState::idle;
    vector<PredictionOption> options;
    vector<Ballot> picks; // Private: never sent to other guests!
    vector<int> winning_option_ids;
    string note;

    bool active() const
    {
        return state == PredictionState::open || state == PredictionState::locked;
    }
    int pick_of(Id voter) const;
    bool valid() const;

    template <class A> void fields(A &a)
    {
        a(prediction_id, contest_key, label, state, options, picks, winning_option_ids, note);
    }
};

struct SpectatorScore
{
    Id voter = 0;
    int points = 0;
    int correct = 0;
    int total_picks = 0;
    int reactions_sent = 0;

    template <class A> void fields(A &a)
    {
        a(voter, points, correct, total_picks, reactions_sent);
    }
};

// Bounded celebration counter for a completed performance (never stores audio or raw logs).
struct CelebratedPerformance
{
    int perf_id = 0;
    string song_id;
    string title;
    string artist;
    bool duet = false;
    vector<Id> singers;
    int reaction_count = 0;
    vector<Id> unique_reactors;
    int favourite_votes = 0;

    template <class A> void fields(A &a)
    {
        a(perf_id, song_id, title, artist, duet, singers, reaction_count, unique_reactors,
          favourite_votes);
    }
};

struct AudienceAward
{
    string id;
    string title;
    string detail;
    vector<Id> recipients; // Shared ties
    string subject_label;  // Song or team title when applicable

    template <class A> void fields(A &a)
    {
        a(id, title, detail, recipients, subject_label);
    }
};

// Transient live reaction burst (NEVER persisted across restarts).
struct ReactionBurst
{
    ReactionKind kind = ReactionKind::applause;
    int count = 1;
    std::int64_t updated_ms = 0;
    float age_s = 0.0f;
    float ttl_s = 3.0f;
    float x_norm = 0.5f;
};

// Transient rate-limiter state per guest (NEVER persisted across restarts).
struct GuestRate
{
    Id voter = 0;
    std::int64_t window_start_ms = 0;
    int count_in_window = 0;
    std::int64_t last_ms = 0;
};

// Bounded summary for 3.9 Party Highlights.
struct Highlights
{
    int songs_performed = 0;
    int distinct_singers = 0;
    int audience_participants = 0;
    int total_reactions = 0;
    int total_poll_votes = 0;
    int total_predictions = 0;
    bool is_championship_scope = false;
    string scope_name;
    vector<CelebratedPerformance> top_celebrated;
    vector<AudienceAward> awards;
    vector<SpectatorScore> prediction_leaders;
};

// Persisted + live audience coordinator stored in party::State (party.dat v7).
struct State
{
    Settings settings;
    int next_poll_id = 1;
    int next_prediction_id = 1;
    Poll active_poll;
    Poll last_settled_poll;
    Prediction active_prediction;
    vector<SpectatorScore> spectator_scores;
    vector<CelebratedPerformance> celebrated;
    vector<AudienceAward> settled_awards;
    vector<int> settled_prediction_keys; // Idempotency guard against duplicate settlement
    vector<Id> muted_guests;             // Host moderation: muted reactors/voters
    // Accepted future choices (apply once at next eligible launch, never mutate ongoing contests)
    string pending_song_id;
    string pending_song_title;
    int pending_song_poll_id = 0;
    std::uint32_t pending_challenge_mask = 0;
    int pending_challenge_poll_id = 0;
    string pending_challenge_label;
    int total_accepted_reactions = 0;
    int total_accepted_votes = 0;
    int total_accepted_predictions = 0;
    string recovery_note;

    // Phase 3E.1 persisted identity & lifecycle state (party.dat v8; v7 saves migrate cleanly).
    int next_contest_key = 1;
    int next_perf_uid = 1;
    int auto_poll_opp = 0;
    int last_auto_poll_opp = 0;
    int auto_poll_cursor = 0;
    int active_prediction_owner_kind = 0; // 0=none, 1=cup_match, 2=game_round, 3=champ_round
    int active_prediction_owner_id = 0;
    std::uint64_t active_prediction_owner_session = 0;
    int active_perf_uid = 0;
    int active_perf_owner_kind = 0; // 0=none, 1=party_queue, 2=game_round, 3=champ_round
    int active_perf_owner_id = 0;
    std::uint32_t applied_challenge_mask = 0;

    // Transient runtime fields (dropped on restart, NEVER serialized)
    std::int64_t clock_ms = 0;
    int active_perf_id = 0;
    bool pending_song_reserved = false;
    bool pending_challenge_reserved = false;
    vector<ReactionBurst> bursts;
    vector<GuestRate> guest_rates;
    std::int64_t party_rate_window_ms = 0;
    int party_rate_count = 0;
    int dropped_reactions = 0;
    // 3.6 Crowd Energy (0..1000 permille, strictly separate from Save the Show energy)
    int crowd_energy_pm = 0;
    int energy_decay_rest = 0; // thousandths of a permille carried to the next tick
    int recent_reactor_count = 0;
    vector<std::pair<Id, std::int64_t>> recent_reactors; // (voter_id, last_ms) within 12s window

    void reset_for_new_party();
    bool valid() const;
    // Called on load from party.dat: safely cancels open polls, drops transient bursts,
    // preserves settled awards, accepted future choices, and prediction points.
    void recover();

    // Advance host-controlled monotonic clock, decay crowd energy, expire bursts, auto-close polls.
    // Returns true if poll state changed (dirty for persistence).
    bool tick(std::int64_t dt_ms, int active_audience_count = 0,
              const party::State *party = nullptr, const ::karaoke::Library *library = nullptr);

    // Host moderation
    bool is_muted(Id voter) const;
    void set_muted(Id voter, bool muted);

    // 3.2 Live reactions (returns empty string on accept, or short error/throttle reason).
    string submit_reaction(Id voter, ReactionKind kind, int active_audience_count = 1);

    // 3.3 Audience voting: open a favourite performance / singer / team poll.
    bool open_favourite_poll(Id party_session, PollKind kind, const string &question,
                             vector<PollOption> options, int duration_s = 0);

    // 3.4 Audience song choice: build 2..4 eligible candidates and open poll.
    bool open_song_choice_poll(Id party_session, const party::State &party,
                               const ::karaoke::Library &library,
                               const ::karaoke::Favourites &hearts, int available_mics,
                               bool mystery_active, int duration_s = 0);

    // 3.5 Audience challenges: build 2..4 compatible modifier choices (always includes Normal
    // Play).
    bool open_challenge_poll(Id party_session, game::Mode mode, int song_sections,
                             bool locked_event, int duration_s = 0);

    // Phase 3E.1 A7: Authoritative locked-event & target-mode helpers shared by UI, polls & launch.
    static bool is_event_locked_for_challenge(const party::State &party, string &out_reason);
    static game::Mode target_mode_for_challenge(const party::State &party, bool &out_resolved);
    bool open_challenge_poll_for_party(const party::State &party, int song_sections = 0,
                                       int duration_s = 0);

    // Phase 3E.1 A4: Build favourite-team options from the actual active team event.
    static bool build_team_poll_options(const party::State &party, vector<PollOption> &out_opts,
                                        string &out_reason);

    // Phase 3E.1 A1: Advance opportunity sequence and deterministically open at most one auto poll.
    void mark_auto_poll_opportunity();
    bool maybe_open_auto_poll(const party::State &party, const ::karaoke::Library *library,
                              const ::karaoke::Favourites *hearts, int available_mics,
                              bool performing, bool mystery_active);

    // Cast or update a guest's ballot in active_poll (enforces one ballot/id, change-before-close,
    // self-vote & own-team rules, clock deadline, and muted moderation).
    string submit_vote(Id voter, int poll_id, int option_id);
    string submit_vote(Id voter, int poll_id, int option_id, const party::State *party);

    // Host lifecycle controls on active_poll
    bool lock_poll();
    bool close_and_settle_poll(const ::karaoke::Library *library = nullptr, int host_pick_id = 0);
    bool close_and_settle_poll(const party::State *party, const ::karaoke::Library *library,
                               int host_pick_id = 0);
    bool cancel_poll(const string &reason = "Cancelled by host");

    // Phase 3E.1 A5/A6: Separate validation/reservation from commitment.
    bool peek_pending_song(const ::karaoke::Library &library, string &out_song_id,
                           string &out_reason) const;
    bool reserve_pending_song(const ::karaoke::Library &library, string &out_song_id,
                              string &out_reason);
    void commit_pending_song(const string &song_id);
    void release_pending_song();
    void clear_pending_song(const string &reason = {});

    bool peek_pending_challenge(game::Mode mode, int song_sections, std::uint32_t &out_mask,
                                string &out_label, string &out_reason) const;
    bool reserve_pending_challenge(game::Mode mode, int song_sections, std::uint32_t &out_mask,
                                   string &out_label, string &out_reason);
    void commit_pending_challenge(std::uint32_t applied_mask);
    void release_pending_challenge();
    void clear_pending_challenge(const string &reason = {});

    // Consume accepted future song / challenge choice once at launch (revalidates before applying).
    bool consume_pending_song(const ::karaoke::Library &library, string &out_song_id);
    bool consume_pending_challenge(game::Mode mode, int song_sections, std::uint32_t &out_mask,
                                   string &out_label);

    // 3.7 Prediction game (A2/A3: authoritative monotonic contest keys + owner scoping)
    int allocate_contest_key();
    bool open_prediction(int contest_key, const string &label, vector<PredictionOption> options);
    bool open_scoped_prediction(int owner_kind, int owner_id, std::uint64_t owner_session,
                                const string &label, vector<PredictionOption> options);
    string submit_prediction(Id voter, int prediction_id, int option_id);
    bool lock_prediction();
    bool settle_prediction(int contest_key, const vector<int> &winning_option_ids,
                           bool void_contest = false, const string &note = {});
    bool settle_scoped_prediction(int owner_kind, int owner_id, std::uint64_t owner_session,
                                  const vector<int> &winning_option_ids, bool void_contest = false,
                                  const string &note = {});
    bool void_scoped_prediction(int owner_kind, int owner_id, std::uint64_t owner_session,
                                const string &note = {});

    // Track completed performance for reactions & awards (never alters scores).
    // A8: Monotonic party-wide perf UIDs prevent collisions across games, Cups, and queue.
    int allocate_perf_uid();
    int begin_scoped_performance(int owner_kind, int owner_id);
    void record_completed_scoped_performance(int owner_kind, int owner_id, const string &song_id,
                                             const string &title, const string &artist, bool duet,
                                             const vector<Id> &singers);
    void cancel_scoped_performance(int owner_kind, int owner_id);
    void begin_performance(int perf_id);
    void record_completed_performance(int perf_id, const string &song_id, const string &title,
                                      const string &artist, bool duet, const vector<Id> &singers);

    // 3.8 Audience awards & 3.9 Party highlights
    vector<AudienceAward> compute_awards(const party::State &party) const;
    Highlights build_highlights(const party::State &party, bool championship_scope = false) const;

    // Bounded, privacy-safe phone JSON for guest `me` (never leaks other guests' ballots or
    // hidden Mystery Song metadata).
    string phone_json(const party::State &party, Id me, bool hide_mystery = false) const;

    bool has_persisted_data() const;
    bool has_v8_data() const;

    template <class A> void fields(A &a)
    {
        a(settings, next_poll_id, next_prediction_id, active_poll, last_settled_poll,
          active_prediction, spectator_scores, celebrated, settled_awards, settled_prediction_keys,
          muted_guests, pending_song_id, pending_song_title, pending_song_poll_id,
          pending_challenge_mask, pending_challenge_poll_id, pending_challenge_label,
          total_accepted_reactions, total_accepted_votes, total_accepted_predictions,
          recovery_note);
    }

    template <class A> void fields_v8(A &a)
    {
        a(next_contest_key, next_perf_uid, auto_poll_opp, last_auto_poll_opp, auto_poll_cursor,
          active_prediction_owner_kind, active_prediction_owner_id, active_prediction_owner_session,
          active_perf_uid, active_perf_owner_kind, active_perf_owner_id, applied_challenge_mask);
    }
};

} // namespace hui::app::audience
