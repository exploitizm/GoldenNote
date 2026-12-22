// GoldenNote - Cooperative game modes: Save the Show, Perfect Harmony, Relay Karaoke.
// Copyright (C) 2026 GoldenNote contributors
// SPDX-License-Identifier: GPL-3.0-or-later

#include "app/cooperative.hpp"

#include <algorithm>
#include <cmath>
#include <numeric>

namespace hui::app::coop
{
namespace
{
namespace k = ::karaoke;

string json_quote(const string &value)
{
    string out = "\"";
    for (unsigned char ch : value)
    {
        if (ch == '"' || ch == '\\')
            out += '\\';
        out += ch < 32 ? ' ' : char(ch);
    }
    return out + '"';
}

double drain_mult(int level)
{
    switch (std::clamp(level, 0, 3))
    {
    case 0:
        return 0.65; // Casual
    case 1:
        return 1.00; // Normal
    case 2:
        return 1.30; // Hard
    default:
        return 1.60; // Superstar
    }
}

double gain_mult(int level)
{
    switch (std::clamp(level, 0, 3))
    {
    case 0:
        return 1.25; // Casual
    case 1:
        return 1.00; // Normal
    case 2:
        return 0.85; // Hard
    default:
        return 0.72; // Superstar
    }
}

int carry_over_recovery_pm(int level)
{
    switch (std::clamp(level, 0, 3))
    {
    case 0:
        return 150; // +15%
    case 1:
        return 100; // +10%
    case 2:
        return 50; // +5%
    default:
        return 0; // Superstar: no free recovery
    }
}

bool is_gold_note(k::NoteType t)
{
    return t == k::NoteType::Golden || t == k::NoteType::RapGolden;
}

constexpr double kMinOverlapIntervalS = 0.02;
constexpr double kMaxSamePhraseGapS = 0.75;

struct RawOverlapInterval
{
    double start_s = 0.0;
    double end_s = 0.0;
    std::array<int, 4> note_idx{-1, -1, -1, -1};
    std::uint8_t active_mask = 0;
    std::size_t phrase_group = 0;
};

struct OverlapAnalysis
{
    OverlapInfo info;
    vector<RawOverlapInterval> intervals;
    std::size_t phrase_count = 0;
};

// Sweep-line overlap analysis over each singer's actual assigned scored notes.
// Completely independent of singer ordering.
template <typename TrackNotesFn>
OverlapAnalysis compute_overlap_analysis(std::size_t n_singers, TrackNotesFn &&notes_of)
{
    OverlapAnalysis out;
    const std::size_t count = std::min<std::size_t>(n_singers, 4);
    if (count < 2)
        return out;

    vector<double> bounds;
    std::size_t total_notes = 0;
    for (std::size_t ci = 0; ci < count; ++ci)
        total_notes += notes_of(ci).size();
    bounds.reserve(total_notes * 2);

    for (std::size_t ci = 0; ci < count; ++ci)
    {
        for (const auto &n : notes_of(ci))
        {
            if (!n.scored || n.end_s <= n.counted_start_s + 1e-9)
                continue;
            bounds.push_back(n.counted_start_s);
            bounds.push_back(n.end_s);
        }
    }
    if (bounds.size() < 2)
        return out;

    std::sort(bounds.begin(), bounds.end());
    vector<double> uniq;
    uniq.reserve(bounds.size());
    for (double t : bounds)
    {
        if (uniq.empty() || t - uniq.back() > 1e-9)
            uniq.push_back(t);
    }
    if (uniq.size() < 2)
        return out;

    std::array<std::size_t, 4> cursors{};
    std::array<std::size_t, 4> prev_phrases{};
    std::uint8_t prev_mask = 0;
    double prev_end_s = -1e9;
    std::size_t cur_phrase_group = std::size_t(-1);

    for (std::size_t bi = 0; bi + 1 < uniq.size(); ++bi)
    {
        const double t0 = uniq[bi];
        const double t1 = uniq[bi + 1];
        const double dur = t1 - t0;
        if (dur <= 1e-6)
            continue;

        std::array<int, 4> active_idx{-1, -1, -1, -1};
        std::array<std::size_t, 4> active_phrase{};
        std::uint8_t mask = 0;
        int active_count = 0;

        for (std::size_t ci = 0; ci < count; ++ci)
        {
            const auto &notes = notes_of(ci);
            std::size_t &cur = cursors[ci];
            while (cur < notes.size() && (!notes[cur].scored || notes[cur].end_s <= t0 + 1e-9))
            {
                ++cur;
            }
            if (cur < notes.size())
            {
                const auto &n = notes[cur];
                if (n.scored && n.counted_start_s <= t0 + 1e-9 && n.end_s >= t1 - 1e-9)
                {
                    active_idx[ci] = int(cur);
                    active_phrase[ci] = n.phrase;
                    mask |= std::uint8_t(1u << ci);
                    ++active_count;
                }
            }
        }

        if (active_count >= 1)
            out.info.total_vocal_s += dur;
        if (active_count < 2 || dur < kMinOverlapIntervalS)
            continue;

        // Symmetric phrase grouping: stays in the same overlap phrase iff gap <= 0.75 s,
        // at least one singer participates in both intervals, and every common singer remains
        // in the same chart phrase. Completely invariant under singer permutations.
        bool same_phrase = false;
        if (cur_phrase_group != std::size_t(-1) && (t0 - prev_end_s) <= kMaxSamePhraseGapS)
        {
            const std::uint8_t common = std::uint8_t(mask & prev_mask);
            if (common != 0)
            {
                same_phrase = true;
                for (std::size_t ci = 0; ci < count; ++ci)
                {
                    if ((common & (1u << ci)) && active_phrase[ci] != prev_phrases[ci])
                    {
                        same_phrase = false;
                        break;
                    }
                }
            }
        }
        if (!same_phrase)
            cur_phrase_group = out.phrase_count++;

        RawOverlapInterval iv;
        iv.start_s = t0;
        iv.end_s = t1;
        iv.note_idx = active_idx;
        iv.active_mask = mask;
        iv.phrase_group = cur_phrase_group;
        out.intervals.push_back(iv);

        out.info.overlap_s += dur;
        ++out.info.overlapping_notes;
        prev_mask = mask;
        prev_phrases = active_phrase;
        prev_end_s = t1;
    }

    out.info.overlapping_phrases = int(out.phrase_count);
    out.info.sufficient =
        out.info.overlapping_notes >= 4 && out.info.overlap_s >= 0.20 &&
        (out.info.total_vocal_s <= 0.0 || out.info.overlap_s >= out.info.total_vocal_s * 0.20);
    return out;
}

CrowdState crowd_state_from_energy(int energy_pm, bool show_failed)
{
    if (show_failed || energy_pm <= 0)
        return CrowdState::show_over;
    const int pct = energy_pm / 10;
    if (pct >= 100)
        return CrowdState::standing_ovation;
    if (pct >= 80)
        return CrowdState::going_wild;
    if (pct >= 60)
        return CrowdState::loving_it;
    if (pct >= 40)
        return CrowdState::warming_up;
    if (pct >= 20)
        return CrowdState::losing;
    return CrowdState::critical;
}

} // namespace

const char *rating_name(Rating r)
{
    switch (r)
    {
    case Rating::bronze:
        return "Bronze";
    case Rating::silver:
        return "Silver";
    case Rating::gold:
        return "Gold";
    case Rating::platinum:
        return "Platinum";
    case Rating::goldennote:
        return "GoldenNote";
    case Rating::none:
        break;
    }
    return "Incomplete";
}

const char *crowd_state_name(CrowdState s)
{
    switch (s)
    {
    case CrowdState::show_over:
        return "SHOW OVER";
    case CrowdState::critical:
        return "CRITICAL!";
    case CrowdState::losing:
        return "LOSING THE CROWD";
    case CrowdState::warming_up:
        return "WARMING UP";
    case CrowdState::loving_it:
        return "LOVING IT!";
    case CrowdState::going_wild:
        return "GOING WILD!";
    case CrowdState::standing_ovation:
        return "STANDING OVATION!";
    }
    return "WARMING UP";
}

const vector<Preset> &presets()
{
    using M = game::Mode;
    const auto bit = [](mods::ModifierId id) -> std::uint32_t { return 1u << int(id); };
    static const vector<Preset> list = {
        {"family_night", "Family Night",
         "Casual Save the Show with generous crowd energy, an encore, and simple objectives.",
         M::save_show, 0, 0, 1, 1, 0},
        {"stadium_tour", "Stadium Tour",
         "Five-song World Tour with increasing difficulty and Golden Fever.", M::save_show, 2, 1, 5,
         1, bit(mods::ModifierId::golden_fever)},
        {"perfect_pair", "Perfect Pair",
         "Two singers in Perfect Harmony with duet or shared track streak objectives.", M::harmony,
         1, 1, 1, 0, 0},
        {"vocal_ensemble", "Vocal Ensemble",
         "Three or four singers harmonising together towards shared accuracy targets.", M::harmony,
         0, 1, 1, 0, 0},
        {"around_the_room", "Around the Room",
         "Classic Relay Karaoke rotating through every singer on a shared microphone.", M::relay, 0,
         1, 1, 0, 0},
        {"relay_rush", "Relay Rush",
         "Rapid Relay with Combo Rush enabled for high-energy shared streaks.", M::relay, 1, 1, 1,
         1, bit(mods::ModifierId::combo_rush)},
        {"mystery_concert", "Mystery Concert",
         "Three-song Save the Show Mini Concert with Mystery Song selections.", M::save_show, 1, 1,
         3, 1, bit(mods::ModifierId::mystery)},
        {"coop_chaos", "Cooperative Chaos",
         "Save the Show combined with Chaos Mode dynamic challenges and warnings.", M::save_show, 0,
         1, 1, 1, bit(mods::ModifierId::chaos)},
    };
    return list;
}

bool SavedState::valid() const
{
    if (int(mode) < 0 || int(mode) >= game::kModes)
        return false;
    if (crowd_energy_pm < 0 || crowd_energy_pm > 1000 || peak_energy_pm < 0 ||
        peak_energy_pm > 1000 || low_energy_pm < 0 || low_energy_pm > 1000 || avg_energy_pm < 0 ||
        avg_energy_pm > 1000)
        return false;
    if (encores_left < 0 || encores_left > 10 || encores_used < 0 || encores_used > 100)
        return false;
    if (int(rating) < 0 || int(rating) > int(Rating::goldennote))
        return false;
    if (objectives.size() > 16 || awards.size() > 16 || contributions.size() > 32 ||
        curve.size() > std::size_t(kMaxCurve))
        return false;
    return true;
}

int initial_crowd_energy_pct(int level)
{
    switch (std::clamp(level, 0, 3))
    {
    case 0:
        return 75;
    case 1:
        return 60;
    case 2:
        return 50;
    default:
        return 40;
    }
}

int default_encores(int level)
{
    return std::clamp(level, 0, 3) <= 1 ? 1 : 0;
}

int target_accuracy_pct(game::Mode mode, int level)
{
    const int lv = std::clamp(level, 0, 3);
    if (mode == game::Mode::harmony)
    {
        static constexpr int kTargets[4] = {40, 60, 75, 90};
        return kTargets[lv];
    }
    static constexpr int kRelayTargets[4] = {45, 60, 75, 85};
    return kRelayTargets[lv];
}

int cooperative_song_count(game::Mode mode, const game::Rules &rules)
{
    if (mode == game::Mode::save_show)
    {
        switch (rules.format)
        {
        case 0:
            return 1; // Single Song
        case 1:
            return 3; // Mini Concert
        case 2:
            return 5; // World Tour
        default:
            return 0; // Endless Show
        }
    }
    if (mode == game::Mode::relay && rules.format == 3)
        return 0; // Endless Relay
    return std::max(1, rules.songs);
}

OverlapInfo analyze_harmony_overlap(const k::Chart &chart, const vector<std::size_t> &tracks)
{
    OverlapInfo info;
    if (tracks.size() < 2 || chart.tracks.empty())
        return info;

    const std::size_t count = std::min<std::size_t>(tracks.size(), 4);
    vector<k::PreparedSong> preps;
    preps.reserve(count);
    for (std::size_t ci = 0; ci < count; ++ci)
    {
        const std::size_t clamped = std::min(tracks[ci], chart.tracks.size() - 1);
        preps.push_back(k::prepare_song(chart, clamped, k::Difficulty::Normal));
    }

    auto analysis = compute_overlap_analysis(count, [&](std::size_t ci) -> const auto &
                                             { return preps[ci].notes; });
    return analysis.info;
}

void RuntimeSession::prepare(const game::Session &game_sess, const game::Referee &referee,
                             const k::Chart &chart, const SavedState &carry_over,
                             const mods::ModifierConfig &mods_cfg)
{
    active_ = game::is_cooperative(game_sess.mode);
    finished_ = false;
    mode_ = game_sess.mode;
    level_ = std::clamp(game_sess.rules.level, 0, 3);
    format_ = game_sess.rules.format;
    song_total_ = cooperative_song_count(mode_, game_sess.rules);
    song_num_ = carry_over.active ? (carry_over.songs_completed + 1) : 1;
    // World Tour progressive difficulty increases by +1 every two songs.
    if (mode_ == game::Mode::save_show && format_ == 2 && game_sess.rules.progressive)
        level_ = std::clamp(level_ + (song_num_ - 1) / 2, 0, 3);

    team_recovery_enabled_ = (mode_ == game::Mode::relay && game_sess.rules.lives > 0);
    modifiers_active_ = mods_cfg.any();

    cast_.clear();
    contributions_.clear();
    for (const auto &c : referee.cast())
    {
        CastInfo ci;
        ci.id = c.id;
        ci.slot = std::size_t(std::clamp(c.slot, 0, 3));
        ci.track = std::size_t(std::max(0, c.track));
        ci.team = c.side;
        cast_.push_back(ci);
        Contribution contrib;
        contrib.id = c.id;
        contributions_.push_back(contrib);
    }

    sections_ = referee.sections();
    note_owners_.clear();
    note_open_times_.clear();
    if (referee.relay() && !cast_.empty())
    {
        const std::size_t tr = std::min(cast_.front().track, chart.tracks.size() - 1);
        const auto prep = k::prepare_song(chart, tr, k::Difficulty::Normal);
        note_owners_.assign(prep.notes.size(), -1);
        note_open_times_.assign(prep.notes.size(), 0.0);
        for (std::size_t ni = 0; ni < prep.notes.size(); ++ni)
        {
            note_owners_[ni] = referee.owner(ni);
            for (const auto &sec : sections_)
            {
                if (prep.notes[ni].phrase >= sec.first && prep.notes[ni].phrase < sec.last)
                {
                    note_open_times_[ni] = sec.open;
                    break;
                }
            }
        }
    }

    // Determine song bounds & precompute track note metadata for Harmony / Save the Show.
    song_start_s_ = 1e9;
    song_end_s_ = 0.0;
    for (std::size_t i = 0; i < 4; ++i)
    {
        cast_notes_[i].clear();
        cast_shares_[i].clear();
        cast_settled_[i].clear();
        cast_interrupted_[i].clear();
    }
    for (std::size_t ci = 0; ci < cast_.size() && ci < 16; ++ci)
    {
        const std::size_t tr =
            chart.tracks.empty() ? 0 : std::min(cast_[ci].track, chart.tracks.size() - 1);
        const auto prep = k::prepare_song(chart, tr, k::Difficulty::Normal);
        judged_[ci].assign(prep.notes.size(), 0);
        next_note_[ci] = 0;
        if (!prep.notes.empty())
        {
            song_start_s_ = std::min(song_start_s_, prep.notes.front().start_s);
            song_end_s_ = std::max(song_end_s_, prep.notes.back().end_s);
        }
        if (ci < 4)
        {
            cast_notes_[ci].reserve(prep.notes.size());
            for (const auto &n : prep.notes)
                cast_notes_[ci].push_back({n.start_s, n.counted_start_s, n.end_s, n.phrase,
                                           is_gold_note(n.type), n.scored});
            cast_shares_[ci].assign(prep.notes.size(), 0.0);
            cast_settled_[ci].assign(prep.notes.size(), 0);
            cast_interrupted_[ci].assign(prep.notes.size(), 0);
        }
    }
    if (song_start_s_ >= song_end_s_)
    {
        song_start_s_ = 0.0;
        song_end_s_ = 1.0;
    }

    // Carry over crowd energy & encores for multi-song Save the Show concerts.
    if (mode_ == game::Mode::save_show && carry_over.active && carry_over.songs_completed > 0)
    {
        const int rec = carry_over_recovery_pm(level_);
        initial_energy_pm_ = std::clamp(carry_over.crowd_energy_pm + rec, 150, 1000);
        encores_initial_ = carry_over.encores_left;
    }
    else
    {
        initial_energy_pm_ = initial_crowd_energy_pct(level_) * 10;
        encores_initial_ = game_sess.rules.lives >= 0 ? std::min(game_sess.rules.lives, 2)
                                                      : default_encores(level_);
    }

    // Precompute sweep-line overlap intervals & phrase groups once for Perfect Harmony.
    overlap_intervals_.clear();
    overlap_checked_.clear();
    overlap_phrases_.clear();
    overlap_cursor_ = 0;
    const std::size_t n_harm = std::min<std::size_t>(cast_.size(), 4);
    auto analysis = compute_overlap_analysis(n_harm, [&](std::size_t ci) -> const auto &
                                             { return cast_notes_[ci]; });
    overlap_ = analysis.info;
    overlap_intervals_.reserve(analysis.intervals.size());
    overlap_phrases_.assign(analysis.phrase_count, OverlapPhraseState{});
    for (const auto &raw : analysis.intervals)
    {
        OverlapInterval iv;
        iv.start_s = raw.start_s;
        iv.end_s = raw.end_s;
        iv.note_idx = raw.note_idx;
        iv.active_mask = raw.active_mask;
        iv.phrase_group = raw.phrase_group;
        overlap_intervals_.push_back(iv);
        if (iv.phrase_group < overlap_phrases_.size())
            ++overlap_phrases_[iv.phrase_group].total_intervals;
    }
    overlap_checked_.assign(overlap_intervals_.size(), 0);
    shared_note_judged_.assign(cast_.empty() ? 0 : cast_notes_[0].size(), 0);

    // Relay section accumulators.
    total_sections_ = int(sections_.size());
    relay_target_ = target_accuracy_pct(game::Mode::relay, level_) * 100;

    restart();
}

void RuntimeSession::restart()
{
    finished_ = false;
    next_note_.fill(0);
    for (auto &j : judged_)
        j.assign(j.size(), 0);
    shared_note_judged_.assign(shared_note_judged_.size(), 0);
    overlap_checked_.assign(overlap_intervals_.size(), 0);
    overlap_cursor_ = 0;
    for (auto &ps : overlap_phrases_)
    {
        ps.settled_intervals = 0;
        ps.dur_s = 0.0;
        ps.hit_s = 0.0;
        ps.counted = false;
    }
    for (std::size_t i = 0; i < 4; ++i)
    {
        cast_shares_[i].assign(cast_shares_[i].size(), 0.0);
        cast_settled_[i].assign(cast_settled_[i].size(), 0);
        cast_interrupted_[i].assign(cast_interrupted_[i].size(), 0);
    }
    for (auto &c : contributions_)
    {
        c.accuracy = 0;
        c.earned_us = 0;
        c.available_us = 0;
        c.sections = 0;
        c.golden_hits = 0;
        c.synced_notes = 0;
    }

    // Save the Show reset.
    energy_pm_ = initial_energy_pm_;
    peak_energy_pm_ = energy_pm_;
    low_energy_pm_ = energy_pm_;
    energy_sum_ = energy_pm_;
    energy_samples_ = 1;
    encores_left_ = encores_initial_;
    encores_used_ = 0;
    show_failed_ = false;
    recovery_armed_ = false;
    encore_recovery_ = false;
    recovery_cooldown_until_ = 0.0;
    recoveries_ = 0;
    standing_ovations_ = 0;
    was_standing_ovation_ = (energy_pm_ >= 1000);
    phrase_streak_ = 0;
    cur_phrase_ = std::size_t(-1);
    phrase_got_ = 0.0;
    phrase_out_ = 0.0;
    phrase_interrupted_ = false;
    banner_.clear();
    banner_timer_ = 0.0f;
    crowd_state_ = CrowdState::warming_up;
    update_crowd_state();

    // Perfect Harmony reset.
    harmony_score_ = 0;
    team_accuracy_ = 0;
    vocal_coverage_ = 0;
    sync_timing_ = 0;
    overlap_hit_s_ = 0.0;
    overlap_total_s_ = 0.0;
    harmony_streak_ = 0;
    best_harmony_streak_ = 0;
    synced_phrases_ = 0;
    total_overlap_phrases_ = 0;
    all_on_pitch_ = false;

    // Relay Karaoke reset.
    relay_score_ = 0;
    completed_sections_ = 0;
    relay_streak_ = 0;
    best_relay_streak_ = 0;
    successful_handovers_ = 0;
    team_recoveries_ = 0;
    recovery_bonus_pts_ = 0;
    prev_section_missed_ = false;
    sec_got_us_.assign(sections_.size(), 0);
    sec_out_us_.assign(sections_.size(), 0);
    sec_closed_.assign(sections_.size(), 0);
    sec_interrupted_.assign(sections_.size(), 0);

    rating_ = Rating::none;
    awards_.clear();
    curve_.clear();
    curve_.reserve(kMaxCurve);
    curve_sampled_ = 0;

    init_objectives();
}

void RuntimeSession::init_objectives()
{
    objectives_.clear();
    if (mode_ == game::Mode::save_show)
    {
        objectives_.push_back({ObjectiveKind::survive_show, "Keep the Show Alive",
                               "Finish the song with crowd energy above 0%", true, 100, 0, false,
                               false});
        objectives_.push_back({ObjectiveKind::finish_energy, "Crowd Favourite",
                               "Finish with at least 75% crowd energy", false, 75, energy_pm_ / 10,
                               false, false});
        if (encores_initial_ > 0)
        {
            objectives_.push_back({ObjectiveKind::no_encore, "No Encore Needed",
                                   "Complete the song without using an encore", false, 1, 1, false,
                                   false});
        }
        objectives_.push_back({ObjectiveKind::team_accuracy, "Tight Performance",
                               "Reach 70% shared team accuracy", false, 70, 0, false, false});
    }
    else if (mode_ == game::Mode::harmony)
    {
        const int target = target_accuracy_pct(game::Mode::harmony, level_);
        objectives_.push_back({ObjectiveKind::harmony_accuracy, "In Perfect Harmony",
                               "Reach " + std::to_string(target) + "% cooperative harmony score",
                               true, target, 0, false, false});
        if (overlap_.sufficient)
        {
            objectives_.push_back({ObjectiveKind::harmony_coverage, "Shared Vocals",
                                   "Maintain 75% simultaneous vocal coverage", false, 75, 0, false,
                                   false});
            const int streak_target = std::clamp(overlap_.overlapping_notes / 3, 4, 15);
            objectives_.push_back(
                {ObjectiveKind::harmony_streak, "Harmony Streak",
                 "Achieve " + std::to_string(streak_target) + " synchronized notes in a row", false,
                 streak_target, 0, false, false});
        }
        else
        {
            objectives_.push_back({ObjectiveKind::team_accuracy, "United Voices",
                                   "Reach 75% combined vocal accuracy", false, 75, 0, false,
                                   false});
        }
    }
    else if (mode_ == game::Mode::relay)
    {
        const int target = target_accuracy_pct(game::Mode::relay, level_);
        objectives_.push_back({ObjectiveKind::team_accuracy, "Shared Team Score",
                               "Reach " + std::to_string(target) + "% shared relay accuracy", true,
                               target, 0, false, false});
        if (total_sections_ > 0)
        {
            objectives_.push_back({ObjectiveKind::relay_sections, "Complete Every Section",
                                   "Succeed on every assigned vocal section", false,
                                   total_sections_, 0, false, false});
            const int handovers = std::max(1, total_sections_ - 1);
            objectives_.push_back(
                {ObjectiveKind::relay_handovers, "Smooth Handovers",
                 "Complete " + std::to_string(handovers) + " successful handovers", false,
                 handovers, 0, false, false});
        }
        objectives_.push_back({ObjectiveKind::everybody_sings, "Everybody Contributes",
                               "Every assigned singer hits notes on their turn", false,
                               int(cast_.size()), 0, false, false});
    }
}

void RuntimeSession::update_crowd_state()
{
    if (show_failed_ || energy_pm_ <= 0)
    {
        crowd_state_ = CrowdState::show_over;
        return;
    }
    const int pct = energy_pm_ / 10;
    // Hysteresis (+/- 2%) prevents flickering near state boundaries.
    const int hyst = 2;
    auto band = [&](int p) -> CrowdState
    {
        if (p >= 100)
            return CrowdState::standing_ovation;
        if (p >= 80)
            return CrowdState::going_wild;
        if (p >= 60)
            return CrowdState::loving_it;
        if (p >= 40)
            return CrowdState::warming_up;
        if (p >= 20)
            return CrowdState::losing;
        return CrowdState::critical;
    };
    const CrowdState raw = band(pct);
    if (raw == crowd_state_)
        return;
    // Only cross boundary if past hysteresis margin (or at exact 0 / 100 extremes).
    if (pct == 100 || pct <= 1)
    {
        crowd_state_ = raw;
        return;
    }
    const int thresholds[] = {0, 1, 20, 40, 60, 80, 100};
    const int cur_i = int(crowd_state_);
    const int raw_i = int(raw);
    if (raw_i > cur_i)
    {
        if (pct >= thresholds[raw_i] + hyst || raw == CrowdState::standing_ovation)
            crowd_state_ = raw;
    }
    else
    {
        if (pct <= thresholds[cur_i] - hyst)
            crowd_state_ = raw;
    }
}

void RuntimeSession::record_curve_sample(double song_t, int value_0_100)
{
    const double span = std::max(0.1, song_end_s_ - song_start_s_);
    const int slot =
        std::clamp(int(((song_t - song_start_s_) / span) * kMaxCurve), 0, kMaxCurve - 1);
    while (curve_sampled_ <= slot && int(curve_.size()) < kMaxCurve)
    {
        curve_.push_back(std::clamp(value_0_100, 0, 100));
        ++curve_sampled_;
    }
}

void RuntimeSession::flush_save_show_phrase()
{
    if (cur_phrase_ == std::size_t(-1))
        return;
    if (!phrase_interrupted_ && phrase_out_ > 0.25 && !show_failed_)
    {
        const double p_acc = phrase_got_ / phrase_out_;
        if (p_acc >= 0.70)
        {
            ++phrase_streak_;
            const int streak_bonus = std::min(20, phrase_streak_ * 5); // up to +2.0%
            energy_pm_ = std::clamp(energy_pm_ + streak_bonus, 0, 1000);
            if (recovery_armed_ || encore_recovery_)
            {
                const int comeback_bonus = encore_recovery_ ? 150 : 120; // +12..15% bounded
                energy_pm_ = std::clamp(energy_pm_ + comeback_bonus, 0, 1000);
                ++recoveries_;
                recovery_armed_ = false;
                encore_recovery_ = false;
                banner_ = "What a comeback!";
                banner_timer_ = 2.6f;
            }
        }
        else if (p_acc < 0.35)
        {
            phrase_streak_ = 0;
            const int miss_pen = int(std::llround(30.0 * drain_mult(level_)));
            energy_pm_ = std::max(0, energy_pm_ - miss_pen);
            if (encore_recovery_)
                encore_recovery_ = false;
        }
        else
        {
            phrase_streak_ = 0;
        }
    }
    cur_phrase_ = std::size_t(-1);
    phrase_got_ = 0.0;
    phrase_out_ = 0.0;
    phrase_interrupted_ = false;
}

void RuntimeSession::evaluate_save_show_note(std::size_t note_idx, double dur, double mean_share,
                                             bool is_golden, bool interrupted, std::size_t phrase)
{
    if (show_failed_ || dur <= 0.0)
        return;
    if (note_idx < shared_note_judged_.size())
    {
        if (shared_note_judged_[note_idx])
            return;
        shared_note_judged_[note_idx] = 1;
    }

    if (cur_phrase_ != phrase)
    {
        if (cur_phrase_ != std::size_t(-1))
            flush_save_show_phrase();
        cur_phrase_ = phrase;
    }
    if (interrupted)
    {
        phrase_interrupted_ = true;
        return;
    }

    const double w = is_golden ? 2.0 : 1.0;
    const double wd = w * dur;
    const double share = std::clamp(mean_share, 0.0, 1.0);
    phrase_out_ += wd;
    phrase_got_ += wd * share;

    // Piecewise normalized energy delta (permille per weighted second).
    double delta_pct = 0.0;
    if (share >= 0.85)
    {
        delta_pct = (4.2 + (is_golden ? 1.5 : 0.0)) * gain_mult(level_) * wd;
    }
    else if (share >= 0.65)
    {
        delta_pct = 2.2 * gain_mult(level_) * wd;
    }
    else if (share >= 0.45)
    {
        delta_pct = 0.4 * gain_mult(level_) * wd;
    }
    else if (share >= 0.20)
    {
        delta_pct = -3.2 * drain_mult(level_) * wd;
    }
    else
    {
        delta_pct = -5.8 * drain_mult(level_) * wd;
    }

    const int delta_pm = int(std::llround(delta_pct * 10.0));
    energy_pm_ = std::clamp(energy_pm_ + delta_pm, 0, 1000);

    // Standing ovation counter (triggers once per climb to 100%).
    if (energy_pm_ >= 1000 && !was_standing_ovation_)
    {
        ++standing_ovations_;
        was_standing_ovation_ = true;
        banner_ = "STANDING OVATION!";
        banner_timer_ = 2.4f;
    }
    else if (energy_pm_ < 920)
    {
        was_standing_ovation_ = false;
    }

    // Encore trigger on zero energy (never consumed on technical interruption).
    if (energy_pm_ <= 0)
    {
        if (encores_left_ > 0)
        {
            --encores_left_;
            ++encores_used_;
            energy_pm_ = 300; // Restore 30% for final chance
            encore_recovery_ = true;
            recovery_armed_ = false;
            banner_ = "ENCORE! Sing together!";
            banner_timer_ = 3.2f;
        }
        else
        {
            show_failed_ = true;
            banner_ = "SHOW OVER";
            banner_timer_ = 3.0f;
        }
    }

    peak_energy_pm_ = std::max(peak_energy_pm_, energy_pm_);
    low_energy_pm_ = std::min(low_energy_pm_, energy_pm_);
    energy_sum_ += energy_pm_;
    ++energy_samples_;
    update_crowd_state();
}

void RuntimeSession::evaluate_harmony(const game::Referee::Scorers &scorers,
                                      const std::array<double, 4> &heard,
                                      const std::array<bool, 4> &live, bool finalizing)
{
    const std::size_t n_singers = std::min<std::size_t>(cast_.size(), 4);
    if (n_singers < 2)
        return;

    // 1. Settle each singer's own notes on their calibrated timeline (`heard[slot]`).
    double max_heard = -1e9;
    for (std::size_t ci = 0; ci < n_singers; ++ci)
    {
        const std::size_t sl = cast_[ci].slot;
        const auto *sc = scorers[sl];
        if (!sc)
            continue;
        const auto &notes = cast_notes_[ci];
        const double settled_t = finalizing ? 1e9 : heard[sl];
        max_heard = std::max(max_heard, settled_t);
        while (next_note_[ci] < notes.size())
        {
            const std::size_t idx = next_note_[ci];
            const auto &n = notes[idx];
            if (!finalizing && n.end_s > settled_t)
                break;
            ++next_note_[ci];
            if (!n.scored || n.end_s <= n.start_s)
                continue;
            const bool interrupted = !finalizing && !live[sl];
            const double share = interrupted ? 0.0 : std::clamp(sc->note_share(idx), 0.0, 1.0);
            cast_shares_[ci][idx] = share;
            cast_settled_[ci][idx] = 1;
            cast_interrupted_[ci][idx] = interrupted ? 1 : 0;
            if (!interrupted)
            {
                const double w = n.golden ? 2.0 : 1.0;
                const std::int64_t out_us =
                    std::int64_t(std::llround(w * (n.end_s - n.start_s) * 1e6));
                const std::int64_t got_us = std::int64_t(std::llround(double(out_us) * share));
                contributions_[ci].available_us += out_us;
                contributions_[ci].earned_us += got_us;
                if (n.golden && share >= 0.70)
                    ++contributions_[ci].golden_hits;
                contributions_[ci].accuracy = contributions_[ci].available_us > 0
                                                  ? int((contributions_[ci].earned_us * 10000 +
                                                         contributions_[ci].available_us / 2) /
                                                        contributions_[ci].available_us)
                                                  : 0;
            }
        }
    }

    // Normalized mean individual accuracy (order-independent; prevents one singer carrying silent
    // partners).
    std::int64_t acc_sum = 0;
    for (std::size_t ci = 0; ci < n_singers; ++ci)
        acc_sum += contributions_[ci].accuracy;
    team_accuracy_ =
        n_singers > 0 ? int((acc_sum + std::int64_t(n_singers / 2)) / std::int64_t(n_singers)) : 0;

    // 2. Incrementally settle precomputed sweep-line overlap intervals (O(1) amortized per frame).
    bool latest_all_right = false;
    bool had_recent_overlap = false;

    while (overlap_cursor_ < overlap_intervals_.size() && overlap_checked_[overlap_cursor_])
        ++overlap_cursor_;

    for (std::size_t k = overlap_cursor_; k < overlap_intervals_.size(); ++k)
    {
        if (overlap_checked_[k])
            continue;
        const auto &iv = overlap_intervals_[k];
        if (!finalizing && iv.start_s > max_heard)
            break;

        bool all_settled = true;
        bool any_interrupted = false;
        for (std::size_t ci = 0; ci < n_singers; ++ci)
        {
            if (!(iv.active_mask & (1u << ci)))
                continue;
            const int ni = iv.note_idx[ci];
            if (ni < 0 || std::size_t(ni) >= cast_settled_[ci].size())
            {
                any_interrupted = true;
                continue;
            }
            if (!cast_settled_[ci][std::size_t(ni)])
            {
                if (!finalizing)
                {
                    all_settled = false;
                    break;
                }
                any_interrupted = true;
            }
            else if (cast_interrupted_[ci][std::size_t(ni)])
            {
                any_interrupted = true;
            }
        }
        if (!all_settled)
            continue;

        overlap_checked_[k] = 1;
        const double iv_dur = iv.end_s - iv.start_s;
        if (iv_dur <= 0.0)
            continue;

        auto &ps = overlap_phrases_[iv.phrase_group];
        ++ps.settled_intervals;

        if (!any_interrupted)
        {
            // Compute genuine simultaneous vocal coverage via intersection of Scorer::hits()
            // stretches across every singer assigned to this overlap interval (zero allocations).
            std::array<k::HitStretch, 128> cur{};
            std::array<k::HitStretch, 128> nxt{};
            std::size_t cur_n = 1;
            cur[0] = {iv.start_s, iv.end_s};
            double min_sat_scale = 1.0;

            for (std::size_t ci = 0; ci < n_singers && cur_n > 0; ++ci)
            {
                if (!(iv.active_mask & (1u << ci)))
                    continue;
                const int ni = iv.note_idx[ci];
                const std::size_t sl = cast_[ci].slot;
                const auto *sc = scorers[sl];
                if (!sc || ni < 0)
                {
                    cur_n = 0;
                    break;
                }
                const auto hs = sc->hits(std::size_t(ni));
                if (hs.size() >= sc->song().config.max_hit_stretches)
                    min_sat_scale = std::min(min_sat_scale, cast_shares_[ci][std::size_t(ni)]);
                std::size_t a = 0;
                std::size_t b = 0;
                std::size_t nxt_n = 0;
                while (a < cur_n && b < hs.size() && nxt_n < nxt.size())
                {
                    const double s = std::max(cur[a].start_s, hs[b].start_s);
                    const double e = std::min(cur[a].end_s, hs[b].end_s);
                    if (e > s + 1e-9)
                        nxt[nxt_n++] = {s, e};
                    if (cur[a].end_s < hs[b].end_s)
                        ++a;
                    else
                        ++b;
                }
                cur_n = nxt_n;
                for (std::size_t m = 0; m < cur_n; ++m)
                    cur[m] = nxt[m];
            }

            double sim_hit_s = 0.0;
            for (std::size_t m = 0; m < cur_n; ++m)
                sim_hit_s += (cur[m].end_s - cur[m].start_s);
            sim_hit_s = std::clamp(sim_hit_s * min_sat_scale, 0.0, iv_dur);

            overlap_total_s_ += iv_dur;
            overlap_hit_s_ += sim_hit_s;
            ps.dur_s += iv_dur;
            ps.hit_s += sim_hit_s;

            const bool synced = (sim_hit_s + 1e-9 >= iv_dur * 0.60);
            if (synced)
            {
                ++harmony_streak_;
                best_harmony_streak_ = std::max(best_harmony_streak_, harmony_streak_);
                for (std::size_t ci = 0; ci < n_singers; ++ci)
                    if (iv.active_mask & (1u << ci))
                        ++contributions_[ci].synced_notes;
            }
            else
            {
                harmony_streak_ = 0;
            }
            had_recent_overlap = true;
            latest_all_right = synced;
        }

        if (!ps.counted && (ps.settled_intervals >= ps.total_intervals || finalizing))
        {
            ps.counted = true;
            if (ps.dur_s > 0.0)
            {
                ++total_overlap_phrases_;
                if (ps.hit_s + 1e-9 >= ps.dur_s * 0.65)
                    ++synced_phrases_;
            }
        }
    }

    while (overlap_cursor_ < overlap_intervals_.size() && overlap_checked_[overlap_cursor_])
        ++overlap_cursor_;

    if (finalizing)
    {
        for (auto &ps : overlap_phrases_)
        {
            if (!ps.counted && ps.dur_s > 0.0)
            {
                ps.counted = true;
                ++total_overlap_phrases_;
                if (ps.hit_s + 1e-9 >= ps.dur_s * 0.65)
                    ++synced_phrases_;
            }
        }
    }

    if (had_recent_overlap)
        all_on_pitch_ = latest_all_right;

    // 3. Normalized cooperative Harmony score:
    //    60% individual team accuracy + 30% simultaneous vocal coverage + 10% phrase sync.
    //    If no overlapping phrases exist, redistribute cleanly without fabricating metrics.
    vocal_coverage_ =
        overlap_total_s_ > 0.0
            ? std::clamp(int(std::llround((overlap_hit_s_ / overlap_total_s_) * 10000.0)), 0, 10000)
            : 0;
    sync_timing_ =
        total_overlap_phrases_ > 0
            ? std::clamp(int(std::llround(
                             (double(synced_phrases_) / double(total_overlap_phrases_)) * 10000.0)),
                         0, 10000)
            : 0;

    if (overlap_total_s_ > 0.0 && total_overlap_phrases_ > 0)
    {
        harmony_score_ =
            (team_accuracy_ * 60 + vocal_coverage_ * 30 + sync_timing_ * 10 + 50) / 100;
    }
    else if (overlap_total_s_ > 0.0)
    {
        harmony_score_ = (team_accuracy_ * 70 + vocal_coverage_ * 30 + 50) / 100;
    }
    else
    {
        harmony_score_ = team_accuracy_;
    }
    harmony_score_ = std::clamp(harmony_score_, 0, 10000);
}

void RuntimeSession::evaluate_relay(const game::Referee::Scorers &scorers,
                                    const std::array<double, 4> &heard,
                                    const std::array<bool, 4> &live, bool finalizing,
                                    const mods::ModifierSession *mod_sess)
{
    (void)mod_sess;
    if (cast_.empty() || sections_.empty())
        return;

    const std::size_t n_cast = std::min<std::size_t>(cast_.size(), 16);
    for (std::size_t ci = 0; ci < n_cast; ++ci)
    {
        const std::size_t sl = cast_[ci].slot;
        const auto *sc = scorers[sl];
        if (!sc)
            continue;
        const auto &notes = sc->song().notes;
        const double settled_t = finalizing ? 1e9 : heard[sl];
        while (next_note_[ci] < notes.size())
        {
            const std::size_t idx = next_note_[ci];
            const auto &n = notes[idx];
            if (!finalizing && n.end_s > settled_t)
                break;
            ++next_note_[ci];
            if (!n.scored || n.end_s <= n.start_s)
                continue;
            if (idx >= note_owners_.size() || note_owners_[idx] != int(ci))
                continue;
            if (idx < note_open_times_.size() && n.start_s < note_open_times_[idx] - 1e-9)
                continue; // Handover grace period excluded consistently.
            if (idx < judged_[ci].size())
            {
                if (judged_[ci][idx])
                    continue;
                judged_[ci][idx] = 1;
            }
            const bool interrupted = !finalizing && !live[sl];
            // Find which section this note belongs to.
            int sec_idx = -1;
            for (std::size_t si = 0; si < sections_.size(); ++si)
            {
                if (n.phrase >= sections_[si].first && n.phrase < sections_[si].last)
                {
                    sec_idx = int(si);
                    break;
                }
            }
            if (interrupted)
            {
                if (sec_idx >= 0)
                    sec_interrupted_[std::size_t(sec_idx)] = 1;
                continue;
            }
            const double share = std::clamp(sc->note_share(idx), 0.0, 1.0);
            const double w = is_gold_note(n.type) ? 2.0 : 1.0;
            const std::int64_t out_us = std::int64_t(std::llround(w * (n.end_s - n.start_s) * 1e6));
            const std::int64_t got_us = std::int64_t(std::llround(double(out_us) * share));

            contributions_[ci].available_us += out_us;
            contributions_[ci].earned_us += got_us;
            if (is_gold_note(n.type) && share >= 0.70)
                ++contributions_[ci].golden_hits;
            contributions_[ci].accuracy = contributions_[ci].available_us > 0
                                              ? int((contributions_[ci].earned_us * 10000 +
                                                     contributions_[ci].available_us / 2) /
                                                    contributions_[ci].available_us)
                                              : 0;

            if (sec_idx >= 0)
            {
                sec_out_us_[std::size_t(sec_idx)] += out_us;
                sec_got_us_[std::size_t(sec_idx)] += got_us;
            }
        }
    }

    // Close any sections whose end time has passed on their assigned singer's mic.
    for (std::size_t si = 0; si < sections_.size(); ++si)
    {
        if (sec_closed_[si])
            continue;
        const int owner_ci = sections_[si].cast;
        if (owner_ci < 0 || std::size_t(owner_ci) >= cast_.size())
            continue;
        const std::size_t sl = cast_[std::size_t(owner_ci)].slot;
        const double settled_t = finalizing ? 1e9 : heard[sl];
        if (!finalizing && sections_[si].to > settled_t)
            continue;

        sec_closed_[si] = 1;
        if (sec_interrupted_[si] || sec_out_us_[si] <= 0)
            continue;

        const int sec_acc = int((sec_got_us_[si] * 100 + sec_out_us_[si] / 2) / sec_out_us_[si]);
        ++contributions_[std::size_t(owner_ci)].sections;
        if (sec_acc >= 55)
        {
            ++completed_sections_;
            ++relay_streak_;
            best_relay_streak_ = std::max(best_relay_streak_, relay_streak_);
            if (si > 0)
                ++successful_handovers_;
            if (team_recovery_enabled_ && prev_section_missed_ && sec_acc >= 75)
            {
                // Bounded cooperative recovery bonus (+150 pts per recovery, max +300 total).
                recovery_bonus_pts_ = std::min(300, recovery_bonus_pts_ + 150);
                ++team_recoveries_;
                banner_ = "Team Recovery!";
                banner_timer_ = 2.2f;
            }
            prev_section_missed_ = false;
        }
        else
        {
            relay_streak_ = 0;
            prev_section_missed_ = (sec_acc < 45);
        }
    }

    // Duration-weighted shared team score across all eligible notes.
    std::int64_t total_got = 0;
    std::int64_t total_out = 0;
    for (const auto &c : contributions_)
    {
        total_got += c.earned_us;
        total_out += c.available_us;
    }
    const int base_score = total_out > 0 ? int((total_got * 10000 + total_out / 2) / total_out) : 0;
    relay_score_ = std::clamp(base_score + recovery_bonus_pts_, 0, 10000);
}

void RuntimeSession::update(const game::Referee::Scorers &scorers,
                            const std::array<double, 4> &heard, const std::array<bool, 4> &live,
                            double song_t, float dt, const mods::ModifierSession *mod_sess)
{
    if (!active_ || finished_)
        return;
    banner_timer_ = std::max(0.0f, banner_timer_ - dt);

    if (mode_ == game::Mode::save_show)
    {
        if (!cast_.empty() && !show_failed_)
        {
            // Collect settled notes on lead track across all active simultaneous singers.
            const std::size_t n_singers = std::min<std::size_t>(cast_.size(), 4);
            double min_heard = 1e9;
            bool any_interrupted = false;
            for (std::size_t ci = 0; ci < n_singers; ++ci)
            {
                const std::size_t sl = cast_[ci].slot;
                min_heard = std::min(min_heard, heard[sl]);
                if (!live[sl])
                    any_interrupted = true;
            }
            const std::size_t lead_sl = cast_[0].slot;
            if (const auto *lead_sc = scorers[lead_sl])
            {
                const auto &notes = lead_sc->song().notes;
                while (next_note_[0] < notes.size())
                {
                    const std::size_t idx = next_note_[0];
                    const auto &n = notes[idx];
                    if (n.end_s > min_heard)
                        break;
                    ++next_note_[0];
                    if (!n.scored || n.end_s <= n.start_s)
                        continue;

                    // Average normalized share across all active singers assigned to this track.
                    double share_sum = 0.0;
                    int active_n = 0;
                    for (std::size_t ci = 0; ci < n_singers; ++ci)
                    {
                        const std::size_t sl = cast_[ci].slot;
                        const auto *sc = scorers[sl];
                        if (!sc || idx >= sc->song().notes.size())
                            continue;
                        const double sh = std::clamp(sc->note_share(idx), 0.0, 1.0);
                        share_sum += sh;
                        ++active_n;
                        if (!any_interrupted)
                        {
                            const double w = is_gold_note(n.type) ? 2.0 : 1.0;
                            const std::int64_t out_us =
                                std::int64_t(std::llround(w * (n.end_s - n.start_s) * 1e6));
                            const std::int64_t got_us =
                                std::int64_t(std::llround(double(out_us) * sh));
                            contributions_[ci].available_us += out_us;
                            contributions_[ci].earned_us += got_us;
                            if (is_gold_note(n.type) && sh >= 0.70)
                                ++contributions_[ci].golden_hits;
                            contributions_[ci].accuracy =
                                contributions_[ci].available_us > 0
                                    ? int((contributions_[ci].earned_us * 10000 +
                                           contributions_[ci].available_us / 2) /
                                          contributions_[ci].available_us)
                                    : 0;
                        }
                    }
                    const double mean_share = active_n > 0 ? (share_sum / double(active_n)) : 0.0;
                    evaluate_save_show_note(idx, n.end_s - n.start_s, mean_share,
                                            is_gold_note(n.type), any_interrupted, n.phrase);
                    // Arm crowd recovery opportunity when energy drops below 25% outside cooldown.
                    if (!show_failed_ && !recovery_armed_ && !encore_recovery_ &&
                        energy_pm_ < 250 && song_t >= recovery_cooldown_until_)
                    {
                        recovery_armed_ = true;
                        recovery_cooldown_until_ = song_t + 15.0;
                        banner_ = "Bring them back!";
                        banner_timer_ = 2.6f;
                    }
                }
            }
        }
        record_curve_sample(song_t, energy_pm_ / 10);
    }
    else if (mode_ == game::Mode::harmony)
    {
        evaluate_harmony(scorers, heard, live, false);
        record_curve_sample(song_t, (harmony_score_ + 50) / 100);
    }
    else if (mode_ == game::Mode::relay)
    {
        evaluate_relay(scorers, heard, live, false, mod_sess);
        record_curve_sample(song_t, (relay_score_ + 50) / 100);
    }

    update_objectives();
}

void RuntimeSession::finish(const game::Referee::Scorers &scorers,
                            const mods::ModifierSession *mod_sess)
{
    if (!active_ || finished_)
        return;

    const std::array<double, 4> end_heard{1e9, 1e9, 1e9, 1e9};
    const std::array<bool, 4> all_live{true, true, true, true};

    if (mode_ == game::Mode::save_show)
    {
        update(scorers, end_heard, all_live, song_end_s_, 0.0f, mod_sess);
        flush_save_show_phrase();
        update_crowd_state();
        record_curve_sample(song_end_s_, energy_pm_ / 10);
    }
    else if (mode_ == game::Mode::harmony)
    {
        evaluate_harmony(scorers, end_heard, all_live, true);
        record_curve_sample(song_end_s_, (harmony_score_ + 50) / 100);
    }
    else if (mode_ == game::Mode::relay)
    {
        evaluate_relay(scorers, end_heard, all_live, true, mod_sess);
        record_curve_sample(song_end_s_, (relay_score_ + 50) / 100);
    }

    finished_ = true;
    update_objectives();
    compute_rating_and_awards();
}

void RuntimeSession::update_objectives()
{
    std::int64_t tot_got = 0;
    std::int64_t tot_out = 0;
    int active_contributors = 0;
    for (const auto &c : contributions_)
    {
        tot_got += c.earned_us;
        tot_out += c.available_us;
        if (c.earned_us > 0)
            ++active_contributors;
    }
    const int shared_acc_pct = tot_out > 0 ? int((tot_got * 100 + tot_out / 2) / tot_out) : 0;

    for (auto &obj : objectives_)
    {
        switch (obj.kind)
        {
        case ObjectiveKind::survive_show:
            obj.progress = show_failed_ ? 0 : (finished_ ? 100 : std::min(99, energy_pm_ / 10));
            obj.completed = finished_ && !show_failed_ && energy_pm_ > 0;
            obj.failed = show_failed_;
            break;
        case ObjectiveKind::finish_energy:
            obj.progress = energy_pm_ / 10;
            obj.completed = finished_ && !show_failed_ && (energy_pm_ / 10) >= obj.target;
            obj.failed = show_failed_ || (finished_ && !obj.completed);
            break;
        case ObjectiveKind::no_encore:
            obj.progress = encores_used_ == 0 ? 1 : 0;
            obj.completed = finished_ && !show_failed_ && encores_used_ == 0;
            obj.failed = encores_used_ > 0 || show_failed_;
            break;
        case ObjectiveKind::team_accuracy:
            obj.progress = mode_ == game::Mode::relay ? (relay_score_ + 50) / 100 : shared_acc_pct;
            obj.completed = obj.progress >= obj.target;
            obj.failed = finished_ && !obj.completed;
            break;
        case ObjectiveKind::harmony_accuracy:
            obj.progress = (harmony_score_ + 50) / 100;
            obj.completed = obj.progress >= obj.target;
            obj.failed = finished_ && !obj.completed;
            break;
        case ObjectiveKind::harmony_coverage:
            obj.progress = (vocal_coverage_ + 50) / 100;
            obj.completed = obj.progress >= obj.target;
            obj.failed = finished_ && !obj.completed;
            break;
        case ObjectiveKind::harmony_streak:
            obj.progress = best_harmony_streak_;
            obj.completed = best_harmony_streak_ >= obj.target;
            obj.failed = finished_ && !obj.completed;
            break;
        case ObjectiveKind::relay_sections:
            obj.progress = completed_sections_;
            obj.completed = total_sections_ > 0 && completed_sections_ >= obj.target;
            obj.failed = finished_ && !obj.completed;
            break;
        case ObjectiveKind::relay_handovers:
            obj.progress = successful_handovers_;
            obj.completed = successful_handovers_ >= obj.target;
            obj.failed = finished_ && !obj.completed;
            break;
        case ObjectiveKind::relay_streak:
            obj.progress = best_relay_streak_;
            obj.completed = best_relay_streak_ >= obj.target;
            obj.failed = finished_ && !obj.completed;
            break;
        case ObjectiveKind::everybody_sings:
            obj.progress = active_contributors;
            obj.completed = !cast_.empty() && active_contributors >= int(cast_.size());
            obj.failed = finished_ && !obj.completed;
            break;
        }
    }
}

void RuntimeSession::compute_rating_and_awards()
{
    bool primary_ok = false;
    int opt_done = 0;
    for (const auto &obj : objectives_)
    {
        if (obj.primary)
            primary_ok = obj.completed;
        else if (obj.completed)
            ++opt_done;
    }

    // Compute normalized team score (0..10000) for rating thresholds.
    std::int64_t tot_got = 0;
    std::int64_t tot_out = 0;
    int total_golden = 0;
    int active_contributors = 0;
    for (const auto &c : contributions_)
    {
        tot_got += c.earned_us;
        tot_out += c.available_us;
        total_golden += c.golden_hits;
        if (c.earned_us > 0)
            ++active_contributors;
    }
    const int team_acc = tot_out > 0 ? int((tot_got * 10000 + tot_out / 2) / tot_out) : 0;

    if (!primary_ok)
    {
        rating_ = Rating::none;
    }
    else
    {
        int metric = 0;
        if (mode_ == game::Mode::save_show)
        {
            // Combine final crowd energy (50%) + team accuracy (50%) + small optional bonus.
            metric = (energy_pm_ * 10 + team_acc) / 2 + opt_done * 250;
        }
        else if (mode_ == game::Mode::harmony)
        {
            metric = harmony_score_ + opt_done * 200;
        }
        else
        {
            metric = relay_score_ + opt_done * 200;
        }

        if (metric >= 9200)
            rating_ = Rating::goldennote;
        else if (metric >= 8200)
            rating_ = Rating::platinum;
        else if (metric >= 7000)
            rating_ = Rating::gold;
        else if (metric >= 5500)
            rating_ = Rating::silver;
        else
            rating_ = Rating::bronze;
    }

    // Generate positive-only awards strictly backed by recorded measurements.
    awards_.clear();
    if (rating_ == Rating::goldennote)
        awards_.push_back({"Golden Team", "Achieved the GoldenNote cooperative rating!"});

    if (mode_ == game::Mode::save_show)
    {
        if (standing_ovations_ > 0)
            awards_.push_back({"Standing Ovation", "Reached 100% crowd energy!"});
        if (recoveries_ > 0)
            awards_.push_back({"Comeback Heroes",
                               "Brought the crowd back " + std::to_string(recoveries_) + "x!"});
        if (encores_used_ > 0 && !show_failed_)
            awards_.push_back({"Encore Legends", "Saved the concert on an encore!"});
        if (!show_failed_ && energy_pm_ >= 800)
            awards_.push_back({"Crowd Champions", "Finished with the crowd going wild!"});
    }
    else if (mode_ == game::Mode::harmony)
    {
        if (harmony_score_ >= 8500)
            awards_.push_back({"Perfect Harmony", "Outstanding synchronized performance!"});
        if (best_harmony_streak_ >= 10)
            awards_.push_back({"In Perfect Sync", "Hit " + std::to_string(best_harmony_streak_) +
                                                      " synchronized notes in a row!"});
    }
    else if (mode_ == game::Mode::relay)
    {
        if (best_relay_streak_ >= 4)
            awards_.push_back({"Unstoppable Relay", std::to_string(best_relay_streak_) +
                                                        " successful sections in a row!"});
        if (total_sections_ > 1 && successful_handovers_ >= total_sections_ - 1)
            awards_.push_back({"Flawless Handover", "Every microphone handover succeeded!"});
    }

    if (!cast_.empty() && active_contributors == int(cast_.size()) && cast_.size() >= 2)
        awards_.push_back({"Everybody Sings", "Every team member contributed to the performance!"});
    (void)total_golden;
}

const char *RuntimeSession::harmony_milestone_label() const
{
    if (harmony_streak_ >= 50)
        return "GOLDEN HARMONY";
    if (harmony_streak_ >= 35)
        return "INCREDIBLE HARMONY";
    if (harmony_streak_ >= 20)
        return "PERFECT ENSEMBLE";
    if (harmony_streak_ >= 10)
        return "GREAT TOGETHER";
    if (harmony_streak_ >= 5)
        return "IN SYNC";
    return "";
}

SavedState RuntimeSession::export_state() const
{
    SavedState s;
    s.active = active_;
    s.mode = mode_;
    s.songs_completed = finished_ && !show_failed_ ? song_num_ : std::max(0, song_num_ - 1);
    s.songs_target = song_total_;
    s.crowd_energy_pm = energy_pm_;
    s.peak_energy_pm = peak_energy_pm_;
    s.low_energy_pm = low_energy_pm_;
    s.avg_energy_pm = energy_samples_ > 0 ? int(energy_sum_ / energy_samples_) : energy_pm_;
    s.encores_left = encores_left_;
    s.encores_used = encores_used_;
    s.recoveries = recoveries_;
    s.standing_ovations = standing_ovations_;
    s.harmony_score = harmony_score_;
    s.team_accuracy = team_accuracy_;
    s.vocal_coverage = vocal_coverage_;
    s.sync_timing = sync_timing_;
    s.best_harmony_streak = best_harmony_streak_;
    s.synced_phrases = synced_phrases_;
    s.relay_score = relay_score_;
    s.relay_target = relay_target_;
    s.completed_sections = completed_sections_;
    s.total_sections = total_sections_;
    s.best_relay_streak = best_relay_streak_;
    s.successful_handovers = successful_handovers_;
    s.team_recoveries = team_recoveries_;
    s.rating = rating_;
    s.show_failed = show_failed_;
    s.primary_passed = false;
    for (const auto &obj : objectives_)
        if (obj.primary)
            s.primary_passed = obj.completed;
    s.objectives = objectives_;
    s.awards = awards_;
    s.contributions = contributions_;
    s.curve = curve_;
    s.overlap_hit_us = std::max<std::int64_t>(0, std::llround(overlap_hit_s_ * 1e6));
    s.overlap_total_us = std::max<std::int64_t>(0, std::llround(overlap_total_s_ * 1e6));
    s.total_overlap_phrases = total_overlap_phrases_;
    s.level = level_;
    s.had_no_encore_objective = (encores_initial_ > 0);
    s.harmony_streak_target = 0;
    for (const auto &obj : objectives_)
        if (obj.kind == ObjectiveKind::harmony_streak)
            s.harmony_streak_target = obj.target;
    return s;
}

void HeatAggregate::reset()
{
    *this = {};
}

bool HeatAggregate::valid() const
{
    if (int(mode) < 0 || int(mode) >= game::kModes)
        return false;
    if (level < 0 || level > 3 || heat_count < 0 || heat_count > 64)
        return false;
    if (energy_weighted_sum < 0 || avg_energy_weighted_sum < 0 || energy_weight_total < 0)
        return false;
    if (peak_energy_pm < 0 || peak_energy_pm > 1000 || low_energy_pm < 0 || low_energy_pm > 1000)
        return false;
    if (encores_used < 0 || encores_used > 256 || encores_left_min < 0 || encores_left_min > 10)
        return false;
    if (overlap_hit_us < 0 || overlap_total_us < 0 || overlap_hit_us > overlap_total_us + 1000000)
        return false;
    if (heat_keys.size() > 64 || contributions.size() > 32)
        return false;
    return true;
}

bool HeatAggregate::add_heat(int perf_id, const SavedState &heat, game::Mode round_mode)
{
    if (perf_id <= 0 || !heat.active || !heat.valid())
        return false;
    if (std::find(heat_keys.begin(), heat_keys.end(), perf_id) != heat_keys.end())
        return false;
    if (heat_keys.size() >= 64)
        return false;

    if (!active)
    {
        reset();
        active = true;
        mode = game::is_cooperative(round_mode) ? round_mode : heat.mode;
        level = std::clamp(heat.level, 0, 3);
        relay_target = heat.relay_target > 0 ? heat.relay_target
                                             : target_accuracy_pct(game::Mode::relay, level) * 100;
    }

    const int n_part = std::max(1, int(heat.contributions.size()));
    heat_keys.push_back(perf_id);
    ++heat_count;

    // Merge participant contributions (order-invariant: sorted by id).
    for (const auto &c : heat.contributions)
    {
        auto it = std::find_if(contributions.begin(), contributions.end(),
                               [&](const Contribution &x) { return x.id == c.id; });
        if (it == contributions.end())
        {
            if (contributions.size() < 32)
                contributions.push_back(c);
        }
        else
        {
            it->earned_us += c.earned_us;
            it->available_us += c.available_us;
            it->sections += c.sections;
            it->golden_hits += c.golden_hits;
            it->synced_notes += c.synced_notes;
            it->accuracy =
                it->available_us > 0
                    ? int((it->earned_us * 10000 + it->available_us / 2) / it->available_us)
                    : std::max(it->accuracy, c.accuracy);
        }
    }
    std::sort(contributions.begin(), contributions.end(),
              [](const Contribution &a, const Contribution &b) { return a.id < b.id; });

    // Save the Show accumulators (participant-weighted so undersized heats never dominate).
    if (heat.mode == game::Mode::save_show)
    {
        const bool heat_failed = heat.show_failed || heat.crowd_energy_pm <= 0;
        if (heat_failed)
            any_show_failed = true;
        energy_weighted_sum += std::int64_t(heat.crowd_energy_pm) * n_part;
        avg_energy_weighted_sum += std::int64_t(heat.avg_energy_pm) * n_part;
        energy_weight_total += n_part;
        peak_energy_pm = std::max(peak_energy_pm, heat.peak_energy_pm);
        low_energy_pm = std::min(low_energy_pm, heat.low_energy_pm);
        encores_used += heat.encores_used;
        encores_left_min = std::min(encores_left_min, heat.encores_left);
        if (heat.had_no_encore_objective ||
            std::any_of(heat.objectives.begin(), heat.objectives.end(),
                        [](const Objective &o) { return o.kind == ObjectiveKind::no_encore; }))
        {
            had_no_encore_objective = true;
        }
        recoveries += heat.recoveries;
        standing_ovations += heat.standing_ovations;
    }

    // Perfect Harmony accumulators (duration-weighted overlap & phrase counts).
    if (heat.mode == game::Mode::harmony)
    {
        if (heat.overlap_total_us > 0)
        {
            overlap_hit_us += heat.overlap_hit_us;
            overlap_total_us += heat.overlap_total_us;
        }
        else if (heat.vocal_coverage > 0)
        {
            fallback_coverage_weighted += std::int64_t(heat.vocal_coverage) * n_part;
            fallback_coverage_weight += n_part;
        }
        synced_phrases += heat.synced_phrases;
        total_overlap_phrases += heat.total_overlap_phrases;
        best_harmony_streak = std::max(best_harmony_streak, heat.best_harmony_streak);
        int st = heat.harmony_streak_target;
        if (st <= 0)
        {
            for (const auto &o : heat.objectives)
                if (o.kind == ObjectiveKind::harmony_streak)
                    st = o.target;
        }
        if (st > 0)
            harmony_streak_target = std::max(harmony_streak_target, st);
    }

    // Relay Karaoke accumulators (earned/available weights, section outcomes, handovers, bonus).
    if (heat.mode == game::Mode::relay)
    {
        if (heat.relay_target > 0)
            relay_target = heat.relay_target;
        completed_sections += heat.completed_sections;
        total_sections += heat.total_sections;
        best_relay_streak = std::max(best_relay_streak, heat.best_relay_streak);
        successful_handovers += heat.successful_handovers;
        if (heat.total_sections > 0)
            handover_target_sum += std::max(1, heat.total_sections - 1);
        team_recoveries += heat.team_recoveries;
    }

    return true;
}

SavedState HeatAggregate::finalize() const
{
    SavedState s;
    if (!active || heat_count <= 0)
        return s;

    s.active = true;
    s.mode = mode;
    s.level = level;
    s.songs_completed = 1;
    s.songs_target = 1;
    s.contributions = contributions;

    std::int64_t tot_got = 0;
    std::int64_t tot_out = 0;
    int active_contributors = 0;
    for (const auto &c : contributions)
    {
        tot_got += c.earned_us;
        tot_out += c.available_us;
        if (c.earned_us > 0)
            ++active_contributors;
    }
    const int duration_team_acc = tot_out > 0 ? int((tot_got * 10000 + tot_out / 2) / tot_out) : 0;
    const int shared_acc_pct = (duration_team_acc + 50) / 100;

    if (mode == game::Mode::save_show)
    {
        s.show_failed = any_show_failed;
        s.crowd_energy_pm = energy_weight_total > 0
                                ? std::clamp(int((energy_weighted_sum + energy_weight_total / 2) /
                                                 energy_weight_total),
                                             0, 1000)
                                : 0;
        s.avg_energy_pm = energy_weight_total > 0
                              ? std::clamp(int((avg_energy_weighted_sum + energy_weight_total / 2) /
                                               energy_weight_total),
                                           0, 1000)
                              : s.crowd_energy_pm;
        s.peak_energy_pm = std::clamp(peak_energy_pm, 0, 1000);
        s.low_energy_pm = std::clamp(low_energy_pm, 0, 1000);
        s.encores_used = encores_used;
        s.encores_left = std::clamp(encores_left_min, 0, 10);
        s.recoveries = recoveries;
        s.standing_ovations = standing_ovations;
        s.team_accuracy = duration_team_acc;
        if (s.show_failed)
            s.songs_completed = 0;

        // Objectives: survive_show requires EVERY heat to survive.
        const bool survived = !s.show_failed && s.crowd_energy_pm > 0;
        s.objectives.push_back({ObjectiveKind::survive_show, "Keep the Show Alive",
                                "Every heat finishes with crowd energy above 0%", true, 100,
                                survived ? 100 : 0, survived, !survived});
        const int fin_pct = s.crowd_energy_pm / 10;
        const bool fin_ok = survived && fin_pct >= 75;
        s.objectives.push_back({ObjectiveKind::finish_energy, "Crowd Favourite",
                                "Finish with at least 75% combined crowd energy", false, 75,
                                fin_pct, fin_ok, !fin_ok});
        if (had_no_encore_objective)
        {
            const bool no_enc = survived && s.encores_used == 0;
            s.objectives.push_back({ObjectiveKind::no_encore, "No Encore Needed",
                                    "Complete every heat without using an encore", false, 1,
                                    no_enc ? 1 : 0, no_enc, !no_enc});
        }
        const bool acc_ok = shared_acc_pct >= 70;
        s.objectives.push_back({ObjectiveKind::team_accuracy, "Tight Performance",
                                "Reach 70% shared team accuracy", false, 70, shared_acc_pct, acc_ok,
                                !acc_ok});
    }
    else if (mode == game::Mode::harmony)
    {
        // Mean of each distinct participant's duration-weighted accuracy (matches single heat).
        std::int64_t acc_sum = 0;
        int acc_n = 0;
        for (const auto &c : contributions)
        {
            if (c.available_us > 0)
            {
                acc_sum += c.accuracy;
                ++acc_n;
            }
        }
        s.team_accuracy = acc_n > 0 ? std::clamp(int((acc_sum + acc_n / 2) / acc_n), 0, 10000)
                                    : duration_team_acc;

        if (overlap_total_us > 0)
        {
            s.vocal_coverage = std::clamp(
                int((overlap_hit_us * 10000 + overlap_total_us / 2) / overlap_total_us), 0, 10000);
        }
        else if (fallback_coverage_weight > 0)
        {
            s.vocal_coverage =
                std::clamp(int((fallback_coverage_weighted + fallback_coverage_weight / 2) /
                               fallback_coverage_weight),
                           0, 10000);
        }
        s.sync_timing = total_overlap_phrases > 0
                            ? std::clamp(int((std::int64_t(synced_phrases) * 10000 +
                                              total_overlap_phrases / 2) /
                                             total_overlap_phrases),
                                         0, 10000)
                            : 0;
        if (overlap_total_us > 0 && total_overlap_phrases > 0)
        {
            s.harmony_score =
                (s.team_accuracy * 60 + s.vocal_coverage * 30 + s.sync_timing * 10 + 50) / 100;
        }
        else if (overlap_total_us > 0 || fallback_coverage_weight > 0)
        {
            s.harmony_score = (s.team_accuracy * 70 + s.vocal_coverage * 30 + 50) / 100;
        }
        else
        {
            s.harmony_score = s.team_accuracy;
        }
        s.harmony_score = std::clamp(s.harmony_score, 0, 10000);
        s.best_harmony_streak = best_harmony_streak;
        s.synced_phrases = synced_phrases;
        s.overlap_hit_us = overlap_hit_us;
        s.overlap_total_us = overlap_total_us;
        s.total_overlap_phrases = total_overlap_phrases;

        const int target = target_accuracy_pct(game::Mode::harmony, level);
        const int h_pct = (s.harmony_score + 50) / 100;
        const bool h_ok = h_pct >= target;
        s.objectives.push_back({ObjectiveKind::harmony_accuracy, "In Perfect Harmony",
                                "Reach " + std::to_string(target) + "% cooperative harmony score",
                                true, target, h_pct, h_ok, !h_ok});
        if (overlap_total_us > 0 || fallback_coverage_weight > 0)
        {
            const int cov_pct = (s.vocal_coverage + 50) / 100;
            const bool cov_ok = cov_pct >= 75;
            s.objectives.push_back({ObjectiveKind::harmony_coverage, "Shared Vocals",
                                    "Maintain 75% simultaneous vocal coverage", false, 75, cov_pct,
                                    cov_ok, !cov_ok});
            if (harmony_streak_target > 0)
            {
                const bool st_ok = best_harmony_streak >= harmony_streak_target;
                s.objectives.push_back({ObjectiveKind::harmony_streak, "Harmony Streak",
                                        "Achieve " + std::to_string(harmony_streak_target) +
                                            " synchronized notes in a row",
                                        false, harmony_streak_target, best_harmony_streak, st_ok,
                                        !st_ok});
            }
        }
        else
        {
            const int ta_pct = (s.team_accuracy + 50) / 100;
            const bool ta_ok = ta_pct >= 75;
            s.objectives.push_back({ObjectiveKind::team_accuracy, "United Voices",
                                    "Reach 75% combined vocal accuracy", false, 75, ta_pct, ta_ok,
                                    !ta_ok});
        }
    }
    else if (mode == game::Mode::relay)
    {
        const int bounded_bonus = std::min(300, team_recoveries * 150);
        s.relay_score = std::clamp(duration_team_acc + bounded_bonus, 0, 10000);
        s.relay_target =
            relay_target > 0 ? relay_target : target_accuracy_pct(game::Mode::relay, level) * 100;
        s.completed_sections = completed_sections;
        s.total_sections = total_sections;
        s.best_relay_streak = best_relay_streak;
        s.successful_handovers = successful_handovers;
        s.team_recoveries = team_recoveries;
        s.team_accuracy = duration_team_acc;

        const int target_pct = (s.relay_target + 50) / 100;
        const int r_pct = (s.relay_score + 50) / 100;
        const bool r_ok = r_pct >= target_pct;
        s.objectives.push_back({ObjectiveKind::team_accuracy, "Shared Team Score",
                                "Reach " + std::to_string(target_pct) + "% shared relay accuracy",
                                true, target_pct, r_pct, r_ok, !r_ok});
        if (total_sections > 0)
        {
            const bool sec_ok = completed_sections >= total_sections;
            s.objectives.push_back({ObjectiveKind::relay_sections, "Complete Every Section",
                                    "Succeed on every assigned vocal section", false,
                                    total_sections, completed_sections, sec_ok, !sec_ok});
            const int ho_target = std::max(1, handover_target_sum);
            const bool ho_ok = successful_handovers >= ho_target;
            s.objectives.push_back(
                {ObjectiveKind::relay_handovers, "Smooth Handovers",
                 "Complete " + std::to_string(ho_target) + " successful handovers", false,
                 ho_target, successful_handovers, ho_ok, !ho_ok});
        }
        const bool all_sang =
            !contributions.empty() && active_contributors >= int(contributions.size());
        s.objectives.push_back({ObjectiveKind::everybody_sings, "Everybody Contributes",
                                "Every assigned singer hits notes on their turn", false,
                                int(contributions.size()), active_contributors, all_sang,
                                !all_sang});
    }

    // Derive rating & awards from aggregated metrics (identical thresholds to single-heat).
    bool primary_ok = false;
    int opt_done = 0;
    for (const auto &obj : s.objectives)
    {
        if (obj.primary)
            primary_ok = obj.completed;
        else if (obj.completed)
            ++opt_done;
    }
    s.primary_passed = primary_ok;

    if (!primary_ok)
    {
        s.rating = Rating::none;
    }
    else
    {
        int metric = 0;
        if (mode == game::Mode::save_show)
            metric = (s.crowd_energy_pm * 10 + duration_team_acc) / 2 + opt_done * 250;
        else if (mode == game::Mode::harmony)
            metric = s.harmony_score + opt_done * 200;
        else
            metric = s.relay_score + opt_done * 200;

        if (metric >= 9200)
            s.rating = Rating::goldennote;
        else if (metric >= 8200)
            s.rating = Rating::platinum;
        else if (metric >= 7000)
            s.rating = Rating::gold;
        else if (metric >= 5500)
            s.rating = Rating::silver;
        else
            s.rating = Rating::bronze;
    }

    if (s.rating == Rating::goldennote)
        s.awards.push_back({"Golden Team", "Achieved the GoldenNote cooperative rating!"});
    if (mode == game::Mode::save_show)
    {
        if (s.standing_ovations > 0)
            s.awards.push_back({"Standing Ovation", "Reached 100% crowd energy!"});
        if (s.recoveries > 0)
            s.awards.push_back({"Comeback Heroes",
                                "Brought the crowd back " + std::to_string(s.recoveries) + "x!"});
        if (s.encores_used > 0 && !s.show_failed)
            s.awards.push_back({"Encore Legends", "Saved the concert on an encore!"});
        if (!s.show_failed && s.crowd_energy_pm >= 800)
            s.awards.push_back({"Crowd Champions", "Finished with the crowd going wild!"});
    }
    else if (mode == game::Mode::harmony)
    {
        if (s.harmony_score >= 8500)
            s.awards.push_back({"Perfect Harmony", "Outstanding synchronized performance!"});
        if (s.best_harmony_streak >= 10)
            s.awards.push_back({"In Perfect Sync", "Hit " + std::to_string(s.best_harmony_streak) +
                                                       " synchronized notes in a row!"});
    }
    else if (mode == game::Mode::relay)
    {
        if (s.best_relay_streak >= 4)
            s.awards.push_back({"Unstoppable Relay", std::to_string(s.best_relay_streak) +
                                                         " successful sections in a row!"});
        if (s.total_sections > 1 && s.successful_handovers >= std::max(1, handover_target_sum))
            s.awards.push_back({"Flawless Handover", "Every microphone handover succeeded!"});
    }
    if (!contributions.empty() && active_contributors == int(contributions.size()) &&
        contributions.size() >= 2)
    {
        s.awards.push_back(
            {"Everybody Sings", "Every team member contributed to the performance!"});
    }
    return s;
}

string phone_json(const SavedState &state, game::Id me, bool live_session, const string &banner,
                  bool recovery_armed, int live_harmony_streak, int live_relay_streak,
                  int song_num_override, int my_part)
{
    if (!state.active)
        return "{}";

    const int song_num =
        song_num_override > 0 ? song_num_override : std::max(1, state.songs_completed);
    const int final_team_score = state.mode == game::Mode::save_show ? state.crowd_energy_pm * 10
                                 : state.mode == game::Mode::harmony ? state.harmony_score
                                                                     : state.relay_score;

    string out = "{\"mode\":" + json_quote(game::definition(state.mode).id) +
                 ",\"modeName\":" + json_quote(game::definition(state.mode).title) +
                 ",\"rating\":" + json_quote(rating_name(state.rating)) +
                 ",\"live\":" + string(live_session ? "true" : "false") +
                 ",\"primaryPassed\":" + string(state.primary_passed ? "true" : "false") +
                 ",\"showFailed\":" + string(state.show_failed ? "true" : "false") +
                 ",\"finalScore\":" + std::to_string(final_team_score) +
                 ",\"songNum\":" + std::to_string(song_num) +
                 ",\"songsDone\":" + std::to_string(state.songs_completed) +
                 ",\"songTotal\":" + std::to_string(state.songs_target);

    if (state.mode == game::Mode::save_show)
    {
        const CrowdState cs = crowd_state_from_energy(state.crowd_energy_pm, state.show_failed);
        out += ",\"energy\":" + std::to_string(state.crowd_energy_pm / 10) +
               ",\"crowdState\":" + json_quote(crowd_state_name(cs)) +
               ",\"encores\":" + std::to_string(state.encores_left) +
               ",\"encoresUsed\":" + std::to_string(state.encores_used) +
               ",\"recovery\":" + string(recovery_armed ? "true" : "false");
    }
    else if (state.mode == game::Mode::harmony)
    {
        const int streak_val =
            live_harmony_streak >= 0 ? live_harmony_streak : state.best_harmony_streak;
        out += ",\"harmony\":" + std::to_string((state.harmony_score + 50) / 100) +
               ",\"teamAcc\":" + std::to_string((state.team_accuracy + 50) / 100) +
               ",\"coverage\":" + std::to_string((state.vocal_coverage + 50) / 100) +
               ",\"sync\":" + std::to_string((state.sync_timing + 50) / 100) +
               ",\"streak\":" + std::to_string(streak_val) +
               ",\"bestStreak\":" + std::to_string(state.best_harmony_streak);
        if (my_part > 0)
            out += ",\"part\":" + std::to_string(my_part);
    }
    else if (state.mode == game::Mode::relay)
    {
        const int streak_val = live_relay_streak >= 0 ? live_relay_streak : state.best_relay_streak;
        out += ",\"teamScore\":" + std::to_string(state.relay_score) +
               ",\"target\":" + std::to_string(state.relay_target) +
               ",\"streak\":" + std::to_string(streak_val) +
               ",\"bestStreak\":" + std::to_string(state.best_relay_streak) +
               ",\"doneSec\":" + std::to_string(state.completed_sections) +
               ",\"totalSec\":" + std::to_string(state.total_sections) +
               ",\"handovers\":" + std::to_string(state.successful_handovers) +
               ",\"recoveries\":" + std::to_string(state.team_recoveries);
    }

    // Personal contribution keyed strictly by stable participant ID (spectators get none).
    if (me > 0)
    {
        for (const auto &c : state.contributions)
        {
            if (c.id == me)
            {
                out += ",\"myAcc\":" + std::to_string((c.accuracy + 50) / 100) +
                       ",\"mySections\":" + std::to_string(c.sections) +
                       ",\"mySynced\":" + std::to_string(c.synced_notes);
                break;
            }
        }
    }

    if (!banner.empty())
        out += ",\"banner\":" + json_quote(banner);

    // Objectives (bounded to 8 entries for compact phone payloads).
    out += ",\"objectives\":[";
    const std::size_t max_obj = std::min<std::size_t>(state.objectives.size(), 8);
    for (std::size_t i = 0; i < max_obj; ++i)
    {
        const auto &o = state.objectives[i];
        out += string(i ? "," : "") + "{\"title\":" + json_quote(o.title) +
               ",\"primary\":" + string(o.primary ? "true" : "false") +
               ",\"progress\":" + std::to_string(o.progress) +
               ",\"target\":" + std::to_string(o.target) +
               ",\"done\":" + string(o.completed ? "true" : "false") +
               ",\"failed\":" + string(o.failed ? "true" : "false") + "}";
    }
    out += "]";

    // Earned awards (bounded to 8 entries).
    if (!state.awards.empty())
    {
        out += ",\"awards\":[";
        const std::size_t max_aw = std::min<std::size_t>(state.awards.size(), 8);
        for (std::size_t i = 0; i < max_aw; ++i)
            out += string(i ? "," : "") + json_quote(state.awards[i].title);
        out += "]";
    }

    out += "}";
    return out;
}

string RuntimeSession::phone_json(game::Id me) const
{
    if (!active_)
        return "{}";
    int my_part = 0;
    for (const auto &c : cast_)
    {
        if (c.id == me)
        {
            my_part = int(c.track) + 1;
            break;
        }
    }
    return coop::phone_json(export_state(), me, !finished_,
                            banner_timer_ > 0.0f ? banner_ : string{}, recovery_armed_,
                            harmony_streak_, relay_streak_, song_num_, my_part);
}

} // namespace hui::app::coop
