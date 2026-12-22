// GoldenNote - Phase 3D Championship, Tournament, League & World Tour core implementation.
// Copyright (C) 2026 GoldenNote contributors
// SPDX-License-Identifier: GPL-3.0-or-later

#include "app/championship.hpp"
#include "app/championship_bracket.hpp"
#include "app/championship_campaign.hpp"
#include "app/championship_league.hpp"
#include "app/championship_planner.hpp"
#include "app/championship_scoring.hpp"

#include <algorithm>

namespace hui::app::champ
{

const std::array<FormatDefinition, kFormats> &format_definitions()
{
    static const std::array<FormatDefinition, kFormats> kDefs = {{
        {Format::cup, "cup", "GoldenNote Cup",
         "Knockout bracket from first-round byes to the Final.", "2-16 singers",
         "1-2 mics (simultaneous or sequential)", "15-45 min", "Competitive", 2, 16, 1, false,
         0xFFFFD700u, 0xFFFF7A00u},
        {Format::league, "league", "Superstar League",
         "Everyone stays in all night earning league points.", "2-16 singers",
         "1-4 mics (shared rotation supported)", "20-45 min", "Competitive", 2, 16, 1, false,
         0xFF00D4FFu, 0xFF3A7BFFu},
        {Format::decathlon, "decathlon", "Party Decathlon",
         "Mixed-mode karaoke show with modifiers and a finale.", "2-16 singers",
         "1-4 mics (auto-adapts rounds)", "15-60 min", "Competitive", 2, 16, 1, false, 0xFFFF2E93u,
         0xFF9E3DF5u},
        {Format::world_tour, "world_tour", "World Tour",
         "Cooperative 5-venue tour to GoldenNote Arena.", "1-16 singers",
         "1-4 mics (1-mic fallback ready)", "30-75 min", "Cooperative", 1, 16, 1, true, 0xFF2EE68Au,
         0xFF00E5FFu},
        {Format::custom, "custom", "Custom Championship",
         "Build, save, and replay your own 20-round event.", "1-16 singers", "1-4 mics", "Custom",
         "Flexible", 1, 16, 1, false, 0xFFE040FBu, 0xFFFFD166u},
    }};
    return kDefs;
}

const FormatDefinition &format_def(Format f)
{
    const auto &defs = format_definitions();
    return defs[std::size_t(std::clamp(int(f), 0, kFormats - 1))];
}

const char *stage_name(Stage s)
{
    switch (s)
    {
    case Stage::draft:
        return "draft";
    case Stage::registration:
        return "registration";
    case Stage::configuration:
        return "configuration";
    case Stage::planning:
        return "planning";
    case Stage::ready:
        return "ready";
    case Stage::round_intro:
        return "round_intro";
    case Stage::song_selection:
        return "song_selection";
    case Stage::performance:
        return "performance";
    case Stage::performance_results:
        return "performance_results";
    case Stage::round_results:
        return "round_results";
    case Stage::standings:
        return "standings";
    case Stage::tiebreak:
        return "tiebreak";
    case Stage::next_round:
        return "next_round";
    case Stage::final_results:
        return "final_results";
    case Stage::completed:
        return "completed";
    case Stage::interrupted:
        return "interrupted";
    case Stage::abandoned:
        return "abandoned";
    }
    return "draft";
}

const char *song_policy_name(SongPolicy p)
{
    switch (p)
    {
    case SongPolicy::host_picks:
        return "Host chooses each song";
    case SongPolicy::turn_taking:
        return "Participants take turns";
    case SongPolicy::random_eligible:
        return "Random eligible songs";
    case SongPolicy::playlist:
        return "Playlist";
    case SongPolicy::favourites:
        return "Favourites";
    case SongPolicy::party_queue:
        return "Party queue";
    case SongPolicy::mystery:
        return "Mystery selection";
    case SongPolicy::balanced_auto:
        return "Balanced auto-select";
    }
    return "Host chooses each song";
}

const char *round_type_name(RoundType t)
{
    switch (t)
    {
    case RoundType::standard:
        return "Standard Karaoke";
    case RoundType::pass_mic:
        return "Pass the Mic";
    case RoundType::golden_duel:
        return "Golden Duel";
    case RoundType::battle_bands:
        return "Battle of the Bands";
    case RoundType::king_stage:
        return "King of the Stage";
    case RoundType::last_standing:
        return "Last Singer Standing";
    case RoundType::modifier_challenge:
        return "Modifier Challenge";
    case RoundType::mystery_song:
        return "Mystery Song";
    case RoundType::chaos_challenge:
        return "Chaos Challenge";
    case RoundType::save_show:
        return "Save the Show";
    case RoundType::perfect_harmony:
        return "Perfect Harmony";
    case RoundType::relay_karaoke:
        return "Relay Karaoke";
    }
    return "Standard Karaoke";
}

const char *decathlon_preset_name(DecathlonPreset p)
{
    switch (p)
    {
    case DecathlonPreset::quick_party:
        return "Quick Party (3 rounds)";
    case DecathlonPreset::party_mix:
        return "Party Mix (5 rounds)";
    case DecathlonPreset::big_night:
        return "Big Night (8 rounds)";
    case DecathlonPreset::decathlon:
        return "Decathlon (10 rounds)";
    case DecathlonPreset::chaos_championship:
        return "Chaos Championship (6 rounds)";
    }
    return "Party Mix (5 rounds)";
}

int decathlon_preset_rounds(DecathlonPreset p)
{
    switch (p)
    {
    case DecathlonPreset::quick_party:
        return 3;
    case DecathlonPreset::party_mix:
        return 5;
    case DecathlonPreset::big_night:
        return 8;
    case DecathlonPreset::decathlon:
        return 10;
    case DecathlonPreset::chaos_championship:
        return 6;
    }
    return 5;
}

bool may_go(Stage from, Stage to)
{
    if (from == to)
        return false;
    if (to == Stage::abandoned)
        return from != Stage::completed && from != Stage::abandoned;
    if (to == Stage::interrupted)
        return from != Stage::draft && from != Stage::completed && from != Stage::abandoned;

    switch (from)
    {
    case Stage::draft:
        return to == Stage::registration || to == Stage::configuration || to == Stage::planning ||
               to == Stage::ready;
    case Stage::registration:
        return to == Stage::configuration || to == Stage::planning || to == Stage::draft;
    case Stage::configuration:
        return to == Stage::planning || to == Stage::ready || to == Stage::registration;
    case Stage::planning:
        return to == Stage::ready || to == Stage::round_intro;
    case Stage::ready:
        return to == Stage::round_intro || to == Stage::song_selection;
    case Stage::round_intro:
        return to == Stage::song_selection || to == Stage::performance;
    case Stage::song_selection:
        return to == Stage::performance || to == Stage::round_intro;
    case Stage::performance:
        return to == Stage::performance_results || to == Stage::round_results;
    case Stage::performance_results:
        return to == Stage::round_results || to == Stage::song_selection || to == Stage::tiebreak;
    case Stage::round_results:
        return to == Stage::standings || to == Stage::tiebreak || to == Stage::next_round ||
               to == Stage::final_results;
    case Stage::standings:
        return to == Stage::next_round || to == Stage::round_intro || to == Stage::tiebreak ||
               to == Stage::final_results;
    case Stage::tiebreak:
        return to == Stage::song_selection || to == Stage::performance ||
               to == Stage::round_results || to == Stage::final_results;
    case Stage::next_round:
        return to == Stage::round_intro || to == Stage::song_selection ||
               to == Stage::final_results;
    case Stage::final_results:
        return to == Stage::completed;
    case Stage::interrupted:
        return to == Stage::ready || to == Stage::round_intro || to == Stage::song_selection ||
               to == Stage::standings || to == Stage::tiebreak || to == Stage::final_results;
    case Stage::completed:
    case Stage::abandoned:
        return false;
    }
    return false;
}

string trouble_with(Format fmt, int participant_count, int available_mics, bool team_mode)
{
    const auto &d = format_def(fmt);
    if (participant_count < d.min_players)
        return "Need at least " + std::to_string(d.min_players) + " singer" +
               (d.min_players > 1 ? "s" : "");
    if (participant_count > d.max_players)
        return "Supports up to " + std::to_string(d.max_players) + " singers";
    if (team_mode && participant_count < 4)
        return "Team format needs at least 4 singers";
    if (available_mics < d.min_mics)
        return "Connect at least " + std::to_string(d.min_mics) + " microphone";
    return {};
}

bool Config::valid() const
{
    if (int(format) < 0 || int(format) >= kFormats)
        return false;
    if (name.empty() || name.size() > 64)
        return false;
    if (difficulty < 0 || difficulty > 3)
        return false;
    if (round_count < 1 || round_count > kMaxCustomRounds)
        return false;
    if (finale_weight_pct < 100 || finale_weight_pct > 250)
        return false;
    if (int(cup_format) < 0 || int(cup_format) > int(CupMatchFormat::escalating))
        return false;
    if (int(league_variant) < 0 || int(league_variant) > int(LeagueVariant::challenge))
        return false;
    if (int(league_scoring) < 0 || int(league_scoring) > int(LeagueScoring::accuracy))
        return false;
    if (int(decathlon_preset) < 0 || int(decathlon_preset) >= kDecathlonPresets)
        return false;
    if (int(tiebreak_rule) < 0 || int(tiebreak_rule) > int(TiebreakRule::shared_title))
        return false;
    if (int(song_policy) < 0 || int(song_policy) >= kSongPolicies)
        return false;
    if (custom_rounds.size() > std::size_t(kMaxCustomRounds))
        return false;
    return true;
}

bool CustomPreset::valid() const
{
    return !id.empty() && id.size() <= 48 && !name.empty() && name.size() <= 64 && config.valid();
}

Member *Session::member(Id id)
{
    for (auto &m : members)
        if (m.id == id)
            return &m;
    return nullptr;
}

const Member *Session::member(Id id) const
{
    for (const auto &m : members)
        if (m.id == id)
            return &m;
    return nullptr;
}

const PlannedRound *Session::active_plan() const
{
    if (current_round < 0 || std::size_t(current_round) >= plan.size())
        return nullptr;
    return &plan[std::size_t(current_round)];
}

BracketMatch *Session::active_match()
{
    for (auto &m : matches)
        if (m.id == current_match_id)
            return &m;
    return nullptr;
}

const BracketMatch *Session::active_match() const
{
    for (const auto &m : matches)
        if (m.id == current_match_id)
            return &m;
    return nullptr;
}

std::uint32_t Session::random(std::uint32_t bound)
{
    if (bound <= 1)
        return 0;
    std::uint64_t x = seed ^ (drawn * 0x9E3779B97F4A7C15ULL + 0xBF58476D1CE4E5B9ULL);
    if (x == 0)
        x = 0x9E3779B97F4A7C15ULL;
    x ^= x >> 12;
    x ^= x << 25;
    x ^= x >> 27;
    ++drawn;
    return std::uint32_t((x * 0x2545F4914F6CDD1DULL) % bound);
}

int Session::allocate_performance_id()
{
    if (next_performance_id < 1 || next_performance_id >= 2000000000)
        next_performance_id = 1;
    // Skip any key already present in applied_keys (e.g. after wrap or migration).
    while (std::find(applied_keys.begin(), applied_keys.end(), next_performance_id) !=
           applied_keys.end())
    {
        next_performance_id = (next_performance_id >= 2000000000) ? 1 : (next_performance_id + 1);
    }
    const int id = next_performance_id;
    next_performance_id = (next_performance_id >= 2000000000) ? 1 : (next_performance_id + 1);
    return id;
}

bool Session::go(Stage to)
{
    if (!may_go(stage, to))
        return false;
    stage = to;
    return true;
}

bool Session::begin(const Config &cfg, const vector<Id> &participant_ids,
                    const vector<int> &team_assign, int available_mics, std::uint64_t rng_seed)
{
    if (!cfg.valid())
        return false;
    const string err =
        trouble_with(cfg.format, int(participant_ids.size()), available_mics, cfg.team_mode);
    if (!err.empty())
        return false;

    *this = {};
    exists_flag = true;
    config = cfg;
    if (config.format == Format::world_tour)
        config.cooperative = true;
    seed = rng_seed ? rng_seed : 1ULL;
    drawn = 0;

    members.reserve(participant_ids.size());
    for (std::size_t i = 0; i < participant_ids.size(); ++i)
    {
        Member m;
        m.id = participant_ids[i];
        m.seed = int(i) + 1;
        m.team = (i < team_assign.size()) ? std::clamp(team_assign[i], 0, 1) : int(i % 2);
        members.push_back(m);
    }

    if (config.team_mode)
    {
        teams = {{"Electric Blue", 0, 0, 0}, {"Neon Pink", 1, 0, 0}};
    }

    stage = Stage::planning;
    bool ok = false;
    if (config.format == Format::cup)
        ok = generate_cup_bracket(*this, available_mics);
    else if (config.format == Format::world_tour)
        ok = init_world_tour(*this, available_mics);
    else
        ok = plan_championship_rounds(*this, available_mics);

    if (!ok)
    {
        *this = {};
        return false;
    }

    stage = Stage::ready;
    return true;
}

bool Session::apply_result(int idempotency_key, const string &song_id, const string &song_title,
                           const string &song_artist, int duration_s,
                           const vector<RoundPerformance> &perfs, coop::Rating coop_rating,
                           int coop_score, bool coop_primary_passed, bool coop_bonus_done)
{
    if (!active() || idempotency_key <= 0)
        return false;
    // Idempotency guard: never apply the same round/song result twice!
    if (std::find(applied_keys.begin(), applied_keys.end(), idempotency_key) != applied_keys.end())
        return false;

    // Transactional pre-validation: reject invalid/out-of-order submissions BEFORE mutating
    // applied_keys, total_duration_s, played_songs, or standings!
    if (config.format == Format::cup)
    {
        auto *m = active_match();
        if (!m || m->completed || m->player_a == 0 || m->player_b == 0)
            return false;
    }
    else
    {
        if (!active_plan())
            return false;
    }

    applied_keys.push_back(idempotency_key);
    if (applied_keys.size() > 512)
        applied_keys.erase(applied_keys.begin());
    if (next_performance_id <= idempotency_key && idempotency_key < 2000000000)
        next_performance_id = idempotency_key + 1;
    total_duration_s += std::max(0, duration_s);
    if (!song_id.empty() &&
        std::find(played_songs.begin(), played_songs.end(), song_id) == played_songs.end())
    {
        played_songs.push_back(song_id);
        if (played_songs.size() > 100)
            played_songs.erase(played_songs.begin());
    }

    RoundRecord rec;
    rec.round_index = current_round;
    rec.match_id = current_match_id;
    rec.song_id = song_id;
    rec.song_title = song_title;
    rec.song_artist = song_artist;
    rec.duration_s = std::max(0, duration_s);
    rec.coop_rating = coop_rating;
    rec.coop_score = std::clamp(coop_score, 0, 10000);
    rec.performances = perfs;

    // Update per-member recorded accuracy & award-backing counters.
    auto update_member_stats = [&](const RoundPerformance &p)
    {
        auto *m = member(p.id);
        if (!m || !p.valid)
            return;
        const int acc = std::clamp(p.raw_accuracy, 0, 10000);
        ++m->rounds_played;
        m->accuracy_sum += acc;
        ++m->accuracy_count;
        m->best_score = std::max(m->best_score, acc);
        m->worst_score = std::min(m->worst_score, acc);
        m->last_round_accuracy = acc;
        m->golden_hits += std::max(0, p.golden_hits);
        m->harmony_syncs += std::max(0, p.harmony_syncs);
        m->relay_handovers += std::max(0, p.relay_handovers);
        if (p.survived_chaos)
            ++m->chaos_survived;
    };

    if (config.format == Format::cup)
    {
        auto *m = active_match();
        if (!m)
            return false;
        rec.type = RoundType::golden_duel;
        int score_a = 0;
        int score_b = 0;
        for (const auto &p : rec.performances)
        {
            update_member_stats(p);
            if (p.id == m->player_a && p.valid)
                score_a = std::clamp(p.raw_accuracy, 0, 10000);
            else if (p.id == m->player_b && p.valid)
                score_b = std::clamp(p.raw_accuracy, 0, 10000);
        }
        bool is_tb = false;
        const bool match_done = record_cup_song(*this, *m, score_a, score_b, is_tb);
        rec.winner = match_done ? m->winner : 0;
        completed_rounds.push_back(std::move(rec));
        if (completed_rounds.size() > 64)
            completed_rounds.erase(completed_rounds.begin());

        if (is_tb)
        {
            ++tiebreak_count;
            stage = Stage::tiebreak;
        }
        else if (!match_done)
        {
            stage = Stage::performance_results;
        }
        else
        {
            ++current_round;
            if (next_cup_match(*this) == nullptr)
            {
                awards = compute_championship_awards(*this);
                stage = Stage::final_results;
            }
            else
            {
                stage = Stage::round_results;
            }
        }
        return true;
    }

    if (config.format == Format::world_tour)
    {
        const auto *pr = active_plan();
        if (!pr)
            return false;
        rec.type = pr->type;
        for (const auto &p : rec.performances)
            update_member_stats(p);
        record_world_tour_song(*this, *pr, coop_rating, coop_score, coop_primary_passed,
                               coop_bonus_done);
        completed_rounds.push_back(std::move(rec));
        if (completed_rounds.size() > 64)
            completed_rounds.erase(completed_rounds.begin());

        if (coop_primary_passed)
        {
            ++current_round;
            if (std::size_t(current_round) >= plan.size())
            {
                awards = compute_championship_awards(*this);
                stage = Stage::final_results;
            }
            else
            {
                stage = Stage::round_results;
            }
        }
        else
        {
            // Venue challenge failed — host can retry or use assisted progression on Casual/Normal.
            stage = Stage::round_results;
        }
        return true;
    }

    // League, Party Decathlon, or Custom Championship.
    const auto *pr = active_plan();
    if (!pr)
        return false;
    rec.type = pr->type;
    normalize_round_scoring(*this, *pr, rec.performances, coop_rating, coop_primary_passed);

    int best_pts = -1;
    Id round_win = 0;
    for (const auto &p : rec.performances)
    {
        update_member_stats(p);
        if (auto *m = member(p.id))
        {
            m->points_x10 += p.points_awarded_x10;
            if (p.placement == 1 && !pr->is_coop_bonus)
                ++m->round_wins;
        }
        if (p.points_awarded_x10 > best_pts)
        {
            best_pts = p.points_awarded_x10;
            round_win = p.id;
        }
    }
    rec.winner = round_win;

    if (config.team_mode && !teams.empty())
    {
        std::array<int, 2> t_pts{0, 0};
        for (const auto &p : rec.performances)
            if (const auto *m = member(p.id); m && m->team >= 0 && m->team < 2)
                t_pts[std::size_t(m->team)] += p.points_awarded_x10;
        if (t_pts[0] != t_pts[1])
        {
            const int wt = (t_pts[0] > t_pts[1]) ? 0 : 1;
            rec.winning_team = wt;
            ++teams[std::size_t(wt)].round_wins;
        }
    }

    completed_rounds.push_back(std::move(rec));
    if (completed_rounds.size() > 64)
        completed_rounds.erase(completed_rounds.begin());

    recompute_standings(*this);
    ++current_round;
    if (!members.empty())
        turn_picker = (turn_picker + 1) % int(members.size());

    if (std::size_t(current_round) >= plan.size())
    {
        determine_points_winners(*this);
        awards = compute_championship_awards(*this);
        stage = Stage::final_results;
    }
    else
    {
        stage = Stage::round_results;
    }
    return true;
}

bool Session::advance_stage()
{
    if (!exists())
        return false;
    switch (stage)
    {
    case Stage::ready:
        return go(Stage::round_intro);
    case Stage::round_intro:
        return go(Stage::song_selection);
    case Stage::performance_results:
        return go(Stage::song_selection);
    case Stage::round_results:
        if (config.format == Format::cup && next_cup_match(*this) == nullptr)
            return go(Stage::final_results);
        if (config.format != Format::cup && std::size_t(current_round) >= plan.size())
            return go(Stage::final_results);
        return go(Stage::standings);
    case Stage::standings:
        return go(Stage::round_intro);
    case Stage::tiebreak:
        return go(Stage::song_selection);
    case Stage::next_round:
        return go(Stage::round_intro);
    case Stage::final_results:
        return go(Stage::completed);
    default:
        return false;
    }
}

bool Session::interrupt(const string &reason)
{
    if (!may_go(stage, Stage::interrupted))
        return false;
    interruption_reason = reason;
    stage = Stage::interrupted;
    return true;
}

bool Session::resume_from_interruption()
{
    if (stage != Stage::interrupted)
        return false;
    interruption_reason.clear();
    if (config.format == Format::cup && next_cup_match(*this) == nullptr)
        stage = Stage::final_results;
    else if (config.format != Format::cup && std::size_t(current_round) >= plan.size())
        stage = Stage::final_results;
    else
        stage = Stage::round_intro;
    return true;
}

bool Session::abandon()
{
    if (!may_go(stage, Stage::abandoned))
        return false;
    stage = Stage::abandoned;
    return true;
}

void Session::recover()
{
    if (!exists())
        return;
    // An interrupted live performance must NEVER automatically become completed!
    if (stage == Stage::performance || stage == Stage::song_selection ||
        stage == Stage::round_intro || stage == Stage::tiebreak)
    {
        interruption_reason = "Session interrupted before completion";
        stage = Stage::interrupted;
    }
}

bool Session::withdraw(Id id)
{
    if (!active())
        return false;
    if (config.format == Format::cup)
    {
        const bool ch = cup_withdraw(*this, id);
        if (ch && next_cup_match(*this) == nullptr)
        {
            awards = compute_championship_awards(*this);
            stage = Stage::final_results;
        }
        return ch;
    }
    if (auto *m = member(id))
    {
        m->away = true;
        recompute_standings(*this);
        return true;
    }
    return false;
}

Summary Session::build_summary() const
{
    Summary sum;
    sum.event_name = config.name;
    sum.format = config.format;
    sum.winners = winners;
    sum.winning_team = winning_team;
    sum.winner_explanation = winner_explanation;
    sum.total_rounds = int(completed_rounds.size());
    sum.total_songs = int(played_songs.size());
    sum.total_duration_s = total_duration_s;
    sum.tour_rating = tour_rating;
    sum.total_retries = total_retries;
    sum.difficulty_changed = difficulty_changed;
    sum.awards = awards;

    for (const auto &v : venues)
    {
        sum.total_stars += v.stars;
        sum.max_stars += 3;
        if (v.assisted)
            sum.assisted_progression = true;
    }

    if (!winner_explanation.empty())
        sum.highlights.push_back(winner_explanation);
    if (sum.total_songs > 0)
        sum.highlights.push_back(std::to_string(sum.total_songs) + " songs performed across " +
                                 std::to_string(sum.total_rounds) + " rounds");
    if (config.format == Format::world_tour)
    {
        sum.highlights.push_back("World Tour Stars: " + std::to_string(sum.total_stars) + " / " +
                                 std::to_string(sum.max_stars));
        if (sum.assisted_progression)
            sum.highlights.push_back("Includes assisted venue progression");
        if (sum.total_retries > 0)
            sum.highlights.push_back("Venue retries: " + std::to_string(sum.total_retries));
    }
    return sum;
}

bool Session::valid() const
{
    if (!exists_flag)
        return true;
    if (int(stage) < 0 || int(stage) >= kStages)
        return false;
    if (!config.valid())
        return false;
    if (members.size() > std::size_t(kMaxParticipants))
        return false;
    if (teams.size() > 4)
        return false;
    if (plan.size() > std::size_t(kMaxCustomRounds) * 2)
        return false;
    if (matches.size() > 32)
        return false;
    if (venues.size() > std::size_t(kWorldTourVenues))
        return false;
    if (completed_rounds.size() > 100 || applied_keys.size() > 512 || played_songs.size() > 128)
        return false;
    if (next_performance_id < 1 || active_performance_id < 0 || heat_duration_s < 0 ||
        heat_remaining.size() > std::size_t(kMaxParticipants) ||
        heat_accumulated.size() > std::size_t(kMaxParticipants) * 2)
        return false;
    if (awards.size() > 24 || winners.size() > std::size_t(kMaxParticipants))
        return false;
    if (int(tour_rating) < 0 || int(tour_rating) > int(coop::Rating::goldennote))
        return false;
    return true;
}

} // namespace hui::app::champ
