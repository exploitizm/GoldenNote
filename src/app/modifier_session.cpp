// GoldenNote - Runtime modifier session and deterministic challenge scoring.
// Copyright (C) 2026 GoldenNote contributors
// SPDX-License-Identifier: GPL-3.0-or-later

#include "app/modifier_session.hpp"

#include <algorithm>
#include <cmath>

namespace hui::app::mods
{
namespace
{
namespace k = ::karaoke;
constexpr double kMinLineDurationS = 0.40;
constexpr double kMinNoteDurationS = 0.03;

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
} // namespace

int ModifierSession::combo_multiplier_tenths(int combo)
{
    if (combo >= 100)
        return 50; // x5.0
    if (combo >= 50)
        return 40; // x4.0
    if (combo >= 25)
        return 30; // x3.0
    if (combo >= 10)
        return 20; // x2.0
    if (combo >= 5)
        return 15; // x1.5
    return 10;     // x1.0
}

int PlayerModifierState::multiplier_tenths() const
{
    return ModifierSession::combo_multiplier_tenths(combo);
}

float PlayerModifierState::next_tier_progress() const
{
    if (combo >= 100)
        return 1.0f;
    if (combo >= 50)
        return float(combo - 50) / 50.0f;
    if (combo >= 25)
        return float(combo - 25) / 25.0f;
    if (combo >= 10)
        return float(combo - 10) / 15.0f;
    if (combo >= 5)
        return float(combo - 5) / 5.0f;
    return float(combo) / 5.0f;
}

int PlayerModifierState::standard_accuracy() const
{
    return std_out_us > 0 ? int((std_got_us * 10000 + std_out_us / 2) / std_out_us) : 0;
}

int PlayerModifierState::challenge_accuracy() const
{
    return max_challenge_points > 0
               ? int((std::min(challenge_points, max_challenge_points) * 10000 +
                      max_challenge_points / 2) /
                     max_challenge_points)
               : standard_accuracy();
}

int PlayerModifierState::perfect_pct() const
{
    return total_eligible_notes > 0
               ? int((perfect_notes * 100 + total_eligible_notes / 2) / total_eligible_notes)
               : 0;
}

int PlayerModifierState::fever_accuracy_pct() const
{
    return fever_out_us > 0 ? int((fever_got_us * 100 + fever_out_us / 2) / fever_out_us) : 0;
}

void ModifierSession::init_players()
{
    const auto &cfg = schedule_.config;
    for (std::size_t i = 0; i < kMaxParticipants; ++i)
    {
        players_[i] = {};
        players_[i].active = (i < participant_count_) && active_slots_[i];
        players_[i].lives = cfg.sudden_death.lives;
        players_[i].max_lives = cfg.sudden_death.lives;
        next_note_[i] = 0;
        note_judged_[i].assign(note_judged_[i].size(), 0);
    }
    paused_ = false;
    completed_ = false;
    failed_ = false;
    last_song_t_ = 0.0;
}

void ModifierSession::prepare(const ModifierConfig &cfg, const k::Chart &chart,
                              const std::array<bool, kMaxPlayers> &active_slots,
                              const std::array<std::size_t, kMaxPlayers> &slot_tracks,
                              std::uint64_t seed, const std::vector<double> &handover_times)
{
    participant_count_ = kMaxPlayers;
    active_slots_.fill(false);
    participant_id_.fill(0);
    slot_tracks_.fill(0);
    for (std::size_t i = 0; i < kMaxParticipants; ++i)
        participant_slot_[i] = i % kMaxPlayers;
    note_owners_.clear();
    note_open_times_.clear();
    for (std::size_t i = 0; i < kMaxPlayers; ++i)
    {
        active_slots_[i] = active_slots[i];
        participant_slot_[i] = i;
        slot_tracks_[i] = slot_tracks[i];
    }
    schedule_ = build_schedule(cfg, chart, seed, handover_times);
    for (std::size_t i = 0; i < kMaxParticipants; ++i)
    {
        std::size_t n = 0;
        if (i < kMaxPlayers && slot_tracks_[i] < chart.tracks.size())
            n = k::prepare_song(chart, slot_tracks_[i], k::Difficulty::Normal).notes.size();
        note_judged_[i].assign(n, 0);
    }
    init_players();
}

void ModifierSession::prepare_participants(const ModifierConfig &cfg, const k::Chart &chart,
                                           const std::vector<ParticipantSpec> &participants,
                                           std::uint64_t seed,
                                           const std::vector<double> &handover_times,
                                           const std::vector<int> &note_owners,
                                           const std::vector<double> &note_open_times)
{
    participant_count_ = std::min(participants.size(), kMaxParticipants);
    active_slots_.fill(false);
    participant_id_.fill(0);
    slot_tracks_.fill(0);
    participant_slot_.fill(0);
    note_owners_ = note_owners;
    note_open_times_ = note_open_times;
    schedule_ = build_schedule(cfg, chart, seed, handover_times);
    for (std::size_t i = 0; i < kMaxParticipants; ++i)
    {
        std::size_t n = 0;
        if (i < participant_count_)
        {
            active_slots_[i] = true;
            participant_id_[i] = participants[i].id;
            participant_slot_[i] = std::min(participants[i].slot, kMaxPlayers - 1);
            slot_tracks_[i] = participants[i].track;
            if (slot_tracks_[i] < chart.tracks.size())
                n = k::prepare_song(chart, slot_tracks_[i], k::Difficulty::Normal).notes.size();
        }
        note_judged_[i].assign(n, 0);
    }
    init_players();
}

void ModifierSession::handle_event(LifecycleEvent ev)
{
    switch (ev)
    {
    case LifecycleEvent::playback_start:
        paused_ = false;
        failed_ = false;
        break;
    case LifecycleEvent::pause:
        paused_ = true;
        break;
    case LifecycleEvent::resume:
        paused_ = false;
        break;
    case LifecycleEvent::restart:
        // Preserve the generated schedule deterministically on restart.
        init_players();
        break;
    case LifecycleEvent::handover:
        for (auto &p : players_)
            p.protected_interval = false;
        break;
    case LifecycleEvent::instrumental_break:
        // Breaks preserve combos and never cost lives.
        break;
    case LifecycleEvent::playback_complete:
        if (!completed_)
        {
            for (std::size_t i = 0; i < participant_count_; ++i)
                if (active_slots_[i])
                    flush_line(i);
            completed_ = true;
        }
        break;
    case LifecycleEvent::playback_failed:
        failed_ = true;
        break;
    case LifecycleEvent::reset:
        schedule_ = {};
        participant_count_ = kMaxPlayers;
        active_slots_.fill(false);
        participant_id_.fill(0);
        slot_tracks_.fill(0);
        participant_slot_.fill(0);
        note_owners_.clear();
        note_open_times_.clear();
        for (auto &v : note_judged_)
            v.clear();
        init_players();
        break;
    }
}

void ModifierSession::set_slot_protected(std::size_t slot, bool protected_now)
{
    if (slot >= kMaxPlayers)
        return;
    for (std::size_t i = 0; i < participant_count_; ++i)
    {
        if (participant_slot_[i] != slot)
            continue;
        players_[i].protected_interval = protected_now;
        if (protected_now)
            players_[i].line_interrupted = true;
    }
}

void ModifierSession::flush_line(std::size_t slot)
{
    if (slot >= kMaxParticipants)
        return;
    auto &p = players_[slot];
    if (p.cur_line == std::size_t(-1))
        return;

    const auto &cfg = schedule_.config;
    if (cfg.has(ModifierId::sudden_death) && !p.eliminated && !p.line_interrupted &&
        p.line_out_us > 0 && p.line_dur_s >= kMinLineDurationS)
    {
        const int line_acc = int((p.line_got_us * 100 + p.line_out_us / 2) / p.line_out_us);
        const int threshold = sudden_death_threshold_pct(cfg.sudden_death);
        if (line_acc < threshold)
        {
            p.lives = std::max(0, p.lives - 1);
            p.excellent_streak = 0;
            p.last_life_event = -1;
            p.life_event_timer = 1.6f;
            if (p.lives == 0)
            {
                p.eliminated = true;
                p.eliminated_line = int(p.cur_line);
            }
        }
        else if (cfg.sudden_death.recovery && line_acc >= 85)
        {
            ++p.excellent_streak;
            if (p.excellent_streak >= cfg.sudden_death.recovery_streak)
            {
                p.excellent_streak = 0;
                if (p.lives < p.max_lives)
                {
                    ++p.lives;
                    p.last_life_event = 1;
                    p.life_event_timer = 1.6f;
                }
            }
        }
        else
        {
            p.excellent_streak = 0;
        }
    }

    p.cur_line = std::size_t(-1);
    p.line_got_us = 0;
    p.line_out_us = 0;
    p.line_dur_s = 0.0;
    p.line_interrupted = false;
}

void ModifierSession::judge_note(std::size_t slot, std::size_t note_index, std::size_t phrase_index,
                                 double start_s, double end_s, double share, bool is_golden,
                                 bool is_freestyle, bool interrupted)
{
    if (slot >= kMaxParticipants || !active_slots_[slot] || is_freestyle || end_s <= start_s)
        return;

    // Duplicate-event guard: each note is judged at most once.
    if (note_index < note_judged_[slot].size())
    {
        if (note_judged_[slot][note_index])
            return;
        note_judged_[slot][note_index] = 1;
    }

    auto &p = players_[slot];
    const auto &cfg = schedule_.config;
    const double dur = end_s - start_s;
    const double clamped_share = std::clamp(share, 0.0, 1.0);

    // Line transition check for Sudden Death.
    if (p.cur_line != phrase_index)
    {
        if (p.cur_line != std::size_t(-1))
            flush_line(slot);
        p.cur_line = phrase_index;
    }
    if (interrupted || p.protected_interval)
    {
        p.line_interrupted = true;
        return;
    }

    const bool fever_now = schedule_.golden_fever_at(0.5 * (start_s + end_s));
    const bool combo_now =
        cfg.has(ModifierId::combo_rush) || schedule_.is_active(ModifierId::combo_rush, start_s);
    const bool perfect_now =
        cfg.has(ModifierId::perfect) || schedule_.is_active(ModifierId::perfect, start_s);

    // Golden Fever rule: ordinary notes become x2, existing golden notes stay x2 (never x4).
    const double std_weight = is_golden ? 2.0 : 1.0;
    const double eff_weight = (is_golden || fever_now) ? 2.0 : 1.0;

    const std::int64_t std_out = std::int64_t(std::llround(std_weight * dur * 1e6));
    const std::int64_t std_got = std::int64_t(std::llround(std_out * clamped_share));
    p.std_out_us += std_out;
    p.std_got_us += std_got;

    const std::int64_t eff_out = std::int64_t(std::llround(eff_weight * dur * 1e6));
    const std::int64_t eff_got = std::int64_t(std::llround(eff_out * clamped_share));
    p.base_eligible_us += eff_out;

    // Accumulate line stats for Sudden Death.
    p.line_out_us += std_out;
    p.line_got_us += std_got;
    p.line_dur_s += dur;

    // Golden Fever tracking.
    if (fever_now)
    {
        p.fever_out_us += eff_out;
        p.fever_got_us += eff_got;
        p.cur_fever_out_us += eff_out;
        p.cur_fever_got_us += eff_got;
        if (clamped_share >= 0.6)
            ++p.fever_bonus_notes;
        const int sec_pct =
            p.cur_fever_out_us > 0
                ? int((p.cur_fever_got_us * 100 + p.cur_fever_out_us / 2) / p.cur_fever_out_us)
                : 0;
        p.fever_best_section_pct = std::max(p.fever_best_section_pct, sec_pct);
    }
    else
    {
        p.cur_fever_out_us = 0;
        p.cur_fever_got_us = 0;
    }

    // Perfect or Nothing gating.
    const double min_perf_dur = std::max(kMinNoteDurationS, cfg.perfect.min_note_ms * 0.001);
    double credit_share = clamped_share;
    if (perfect_now && dur >= min_perf_dur)
    {
        const double need = double(perfect_threshold_pct(cfg.perfect)) * 0.01;
        ++p.total_eligible_notes;
        p.perfect_out_us += eff_out;
        if (clamped_share + 1e-6 >= need)
        {
            ++p.perfect_notes;
            ++p.perfect_streak;
            p.best_perfect_streak = std::max(p.best_perfect_streak, p.perfect_streak);
            p.perfect_got_us += eff_out;
            credit_share = 1.0; // Full contribution for qualifying note.
        }
        else
        {
            ++p.missed_perfect_notes;
            p.perfect_streak = 0;
            credit_share = 0.0; // Zero challenge points for missed target.
        }
    }

    // Combo Rush multiplier (applies on top of qualifying note contribution).
    int mult_tenths = 10;
    if (combo_now && dur >= kMinNoteDurationS)
    {
        const double need = double(combo_threshold_pct(cfg.combo_rush)) * 0.01;
        const bool hit = perfect_now ? (credit_share >= 1.0) : (clamped_share + 1e-6 >= need);
        if (hit)
        {
            ++p.combo;
            ++p.successful_notes;
            p.miss_streak = 0;
            p.best_combo = std::max(p.best_combo, p.combo);
            mult_tenths = combo_multiplier_tenths(p.combo);
            p.max_multiplier_tenths = std::max(p.max_multiplier_tenths, mult_tenths);
            if (p.combo == 5 || p.combo == 10 || p.combo == 25 || p.combo == 50 || p.combo == 100)
            {
                p.last_milestone = p.combo;
                p.milestone_timer = 1.4f;
            }
        }
        else
        {
            ++p.miss_streak;
            const bool break_now = cfg.combo_rush.difficulty == int(ComboDiff::casual)
                                       ? (p.miss_streak >= cfg.combo_rush.casual_misses)
                                       : true;
            if (break_now)
            {
                if (p.combo >= 5)
                    ++p.combo_breaks;
                p.combo = 0;
                p.miss_streak = 0;
            }
            mult_tenths = combo_multiplier_tenths(p.combo);
        }
    }

    // Bounded challenge points (in integer points scaled from duration).
    const std::int64_t base_pts = std::int64_t(std::llround(eff_weight * dur * 100.0));
    const std::int64_t max_add = combo_now ? (base_pts * 50) / 10 : base_pts;
    const std::int64_t earned_add =
        std::int64_t(std::llround(double(base_pts * mult_tenths) * 0.1 * credit_share));
    p.max_challenge_points = std::min(kMaxChallengePoints, p.max_challenge_points + max_add);
    p.challenge_points = std::min(kMaxChallengePoints, p.challenge_points + earned_add);
}

void ModifierSession::update(const std::array<const k::Scorer *, kMaxPlayers> &scorers,
                             double song_t, float dt)
{
    const std::array<double, kMaxPlayers> heard{song_t, song_t, song_t, song_t};
    update(scorers, song_t, heard, dt);
}

void ModifierSession::update(const std::array<const k::Scorer *, kMaxPlayers> &scorers,
                             double song_t, const std::array<double, kMaxPlayers> &heard, float dt)
{
    last_song_t_ = song_t;
    for (auto &p : players_)
    {
        p.life_event_timer = std::max(0.0f, p.life_event_timer - dt);
        p.milestone_timer = std::max(0.0f, p.milestone_timer - dt);
    }
    if (paused_ || !active())
        return;

    for (std::size_t p_idx = 0; p_idx < participant_count_; ++p_idx)
    {
        if (!active_slots_[p_idx])
            continue;
        const std::size_t mic_slot = participant_slot_[p_idx];
        if (mic_slot >= kMaxPlayers || !scorers[mic_slot])
            continue;
        const double settled_t = heard[mic_slot];
        const auto &notes = scorers[mic_slot]->song().notes;
        while (next_note_[p_idx] < notes.size())
        {
            const std::size_t idx = next_note_[p_idx];
            const auto &n = notes[idx];
            if (n.end_s > settled_t)
                break;
            ++next_note_[p_idx];
            if (!n.scored)
                continue;
            if (!note_owners_.empty())
            {
                if (idx >= note_owners_.size() || note_owners_[idx] != int(p_idx))
                    continue;
                if (idx < note_open_times_.size() && n.start_s < note_open_times_[idx] - 1e-9)
                    continue;
            }
            const bool is_gold =
                (n.type == k::NoteType::Golden || n.type == k::NoteType::RapGolden);
            const double share = scorers[mic_slot]->note_share(idx);
            judge_note(p_idx, idx, n.phrase, n.start_s, n.end_s, share, is_gold, false, false);
        }
    }
}

void ModifierSession::finish(const std::array<const k::Scorer *, kMaxPlayers> &scorers)
{
    for (std::size_t p_idx = 0; p_idx < participant_count_; ++p_idx)
    {
        if (!active_slots_[p_idx])
            continue;
        const std::size_t mic_slot = participant_slot_[p_idx];
        if (mic_slot >= kMaxPlayers || !scorers[mic_slot])
            continue;
        const auto &notes = scorers[mic_slot]->song().notes;
        while (next_note_[p_idx] < notes.size())
        {
            const std::size_t idx = next_note_[p_idx]++;
            const auto &n = notes[idx];
            if (!n.scored)
                continue;
            if (!note_owners_.empty())
            {
                if (idx >= note_owners_.size() || note_owners_[idx] != int(p_idx))
                    continue;
                if (idx < note_open_times_.size() && n.start_s < note_open_times_[idx] - 1e-9)
                    continue;
            }
            const bool is_gold =
                (n.type == k::NoteType::Golden || n.type == k::NoteType::RapGolden);
            const double share = scorers[mic_slot]->note_share(idx);
            judge_note(p_idx, idx, n.phrase, n.start_s, n.end_s, share, is_gold, false, false);
        }
        flush_line(p_idx);
    }
    handle_event(LifecycleEvent::playback_complete);
}

int ModifierSession::sudden_death_winner() const
{
    int alive = -1;
    int alive_count = 0;
    for (std::size_t i = 0; i < participant_count_; ++i)
    {
        if (!active_slots_[i])
            continue;
        if (!players_[i].eliminated)
        {
            alive = int(i);
            ++alive_count;
        }
    }
    if (alive_count == 1)
        return alive;
    if (alive_count == 0)
    {
        // Deterministic tiebreak when both lose final life on the same interval:
        // higher standard accuracy wins; otherwise -1 (draw).
        int best = -1;
        int best_acc = -1;
        bool tied = false;
        for (std::size_t i = 0; i < participant_count_; ++i)
        {
            if (!active_slots_[i])
                continue;
            const int acc = players_[i].standard_accuracy();
            if (acc > best_acc)
            {
                best_acc = acc;
                best = int(i);
                tied = false;
            }
            else if (std::abs(acc - best_acc) <= 10)
            {
                tied = true;
            }
        }
        return tied ? -1 : best;
    }
    return -1;
}

std::size_t ModifierSession::index_of_participant(int id) const
{
    if (id <= 0)
        return kMaxParticipants;
    for (std::size_t i = 0; i < participant_count_; ++i)
        if (participant_id_[i] == id)
            return i;
    return kMaxParticipants;
}

void ModifierSession::set_participant_slot(std::size_t idx, std::size_t slot)
{
    if (idx < participant_count_ && slot < kMaxPlayers)
        participant_slot_[idx] = slot;
}

string ModifierSession::phone_json_for_id(int participant_id, bool mystery_revealed) const
{
    return phone_json(index_of_participant(participant_id), mystery_revealed);
}

string ModifierSession::phone_json(std::size_t my_slot, bool mystery_revealed) const
{
    const auto &cfg = schedule_.config;
    if (!cfg.any())
        return "{}";

    string out = "{\"enabled\":[";
    bool first = true;
    for (auto id : cfg.active_ids())
    {
        out += (first ? "" : ",") + json_quote(definition(id).name);
        first = false;
    }
    out += "]";

    // Enforce visibility policy server-side (never rely on phone CSS alone).
    const bool hide_lyrics =
        schedule_.blind_active_at(last_song_t_) || schedule_.memory_active_at(last_song_t_);
    const bool hide_pitches = schedule_.notes_hidden_at(last_song_t_);
    const bool hide_mystery = cfg.has(ModifierId::mystery) && !mystery_revealed;
    out += ",\"hideLyrics\":" + string(hide_lyrics ? "true" : "false");
    out += ",\"hidePitches\":" + string(hide_pitches ? "true" : "false");
    out += ",\"hideMystery\":" + string(hide_mystery ? "true" : "false");

    if (const auto *w = schedule_.warning_window(last_song_t_))
    {
        const int eta = std::max(1, int(std::ceil(w->start_s - last_song_t_)));
        out += ",\"warn\":" + json_quote(definition(w->id).name) +
               ",\"warnIn\":" + std::to_string(eta);
    }
    if (const auto *a = schedule_.any_active_window(last_song_t_))
    {
        const int rem = std::max(0, int(std::ceil(a->end_s - last_song_t_)));
        out += ",\"active\":" + json_quote(definition(a->id).name) +
               ",\"activeLeft\":" + std::to_string(rem);
    }

    if (my_slot < participant_count_ && players_[my_slot].active)
    {
        const auto &p = players_[my_slot];
        out += ",\"me\":{\"score\":" + std::to_string(p.challenge_points) +
               ",\"acc\":" + std::to_string(p.challenge_accuracy());
        if (cfg.has(ModifierId::sudden_death))
            out += ",\"lives\":" + std::to_string(p.lives) +
                   ",\"maxLives\":" + std::to_string(p.max_lives) +
                   ",\"out\":" + string(p.eliminated ? "true" : "false");
        if (cfg.has(ModifierId::combo_rush) || cfg.has(ModifierId::chaos))
            out += ",\"combo\":" + std::to_string(p.combo) +
                   ",\"mult\":" + std::to_string(p.multiplier_tenths());
        if (cfg.has(ModifierId::perfect))
            out += ",\"perfect\":" + std::to_string(p.perfect_notes) +
                   ",\"total\":" + std::to_string(p.total_eligible_notes);
        out += "}";
    }
    out += "}";
    return out;
}

} // namespace hui::app::mods
