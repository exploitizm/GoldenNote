// GoldenNote - Championship host coordinator (links Session, Party, Game Host, Songs & Phones).
// Copyright (C) 2026 GoldenNote contributors
// SPDX-License-Identifier: GPL-3.0-or-later

#include "app/championship_host.hpp"
#include "app/championship_bracket.hpp"
#include "app/championship_campaign.hpp"
#include "app/championship_league.hpp"
#include "app/championship_planner.hpp"
#include "app/party.hpp"

#include <algorithm>
#include <cmath>
#include <ctime>
#include <set>

namespace hui::app::champ
{
namespace
{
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

void Draft::toggle(Id id)
{
    teams.resize(ids.size(), 0);
    for (std::size_t i = 0; i < ids.size(); ++i)
    {
        if (ids[i] == id)
        {
            ids.erase(ids.begin() + long(i));
            teams.erase(teams.begin() + long(i));
            return;
        }
    }
    if (ids.size() >= std::size_t(kMaxParticipants))
        return;
    const auto second = std::count(teams.begin(), teams.end(), 1);
    ids.push_back(id);
    teams.push_back(second * 2 < long(teams.size()) ? 1 : 0);
}

void Draft::move_team(Id id)
{
    for (std::size_t i = 0; i < ids.size() && i < teams.size(); ++i)
        if (ids[i] == id)
            teams[i] = 1 - teams[i];
}

void Host::suggest(const party::State &s)
{
    const auto fits = [&](Id id)
    {
        for (const auto &p : s.people)
            if (p.id == id)
                return p.here && !p.spectator;
        return false;
    };
    for (std::size_t i = draft.ids.size(); i-- > 0;)
        if (!fits(draft.ids[i]))
            draft.toggle(draft.ids[i]);
    if (draft.ids.empty())
    {
        for (const auto &p : s.people)
            if (p.here && !p.spectator && draft.ids.size() < std::size_t(kMaxParticipants))
                draft.toggle(p.id);
    }
}

bool Host::begin(party::State &s, int available_mics, std::uint64_t seed)
{
    if (!s.live)
        s.begin();
    suggest(s);
    if (!s.championship.begin(draft.config, draft.ids, draft.teams, available_mics, seed))
        return false;
    last_ingested_round_id = -1;
    picking_song = false;
    picked_song.clear();
    page = page_for(s.championship);
    return true;
}

bool Host::owns_game(const party::State &s)
{
    const auto &c = s.championship;
    return c.active() && c.active_game_seed != 0 && s.game.exists() &&
           s.game.seed == c.active_game_seed;
}

void Host::release_owned_game(party::State &s, game::Host &games, bool clear_modifiers)
{
    auto &c = s.championship;
    if (owns_game(s))
    {
        if (s.game.active())
        {
            if (s.game.stage == game::Stage::results || s.game.stage == game::Stage::intro ||
                s.game.stage == game::Stage::song || s.game.stage == game::Stage::interrupted)
            {
                if (!s.game.finish())
                    s.game.cancel();
            }
            else
            {
                s.game.cancel();
            }
        }
        games.referee.reset();
        games.mod_session.reset();
        games.coop_session.reset();
        games.mystery_revealed = true;
        games.reset_search();
        if (clear_modifiers)
            s.modifiers.clear();
    }
    c.active_performance_id = 0;
    c.active_game_seed = 0;
}

bool Host::launch_active_round(party::State &s, game::Host &games, int available_mics)
{
    auto &c = s.championship;
    if (!c.active())
        return false;

    // Never clobber an active standalone party game or an in-progress championship act.
    // If our own previous championship game is sitting in Stage::results, release it cleanly first.
    if (s.game.active())
    {
        if (owns_game(s) &&
            (s.game.stage == game::Stage::results || (s.game.round() && s.game.round()->settled)))
        {
            release_owned_game(s, games, true);
        }
        else
        {
            return false;
        }
    }

    s.modifiers.clear();
    if (c.config.format == Format::cup)
    {
        auto *m = c.active_match();
        if (!m || m->completed || m->player_a == 0 || m->player_b == 0)
            return false;
        // Golden Duel supports both simultaneous (2+ mics) and sequential full-song (1 mic) play.
        const bool one_mic = (available_mics < 2);
        m->sequential_one_mic = one_mic;
        games.draft.mode = game::Mode::duel;
        // Deterministically alternate who sings first across sequential Bo3/Bo5/tiebreak songs.
        if (one_mic && (m->songs_played % 2 == 1))
            games.draft.ids = {m->player_b, m->player_a};
        else
            games.draft.ids = {m->player_a, m->player_b};
        games.draft.team = {0, 1};
        auto &r = games.draft.rule();
        r.level = std::clamp(c.config.difficulty, 0, 2);
        r.best_of = 1; // Championship bracket manages Bo1/Bo3/Bo5 series state!
        r.songs = 1;
        r.tie = int(game::Tie::keep); // Championship bracket manages tiebreaks!
        const int perf_id = c.allocate_performance_id();
        std::uint64_t gseed =
            c.seed ^ (std::uint64_t(perf_id) * 0x9E3779B97F4A7C15ULL) ^ std::uint64_t(m->id * 97);
        if (gseed == 0)
            gseed = std::uint64_t(perf_id) | 1ULL;
        if (c.config.song_policy == SongPolicy::mystery &&
            mods::can_enable(s.modifiers, mods::ModifierId::mystery, game::Mode::duel, 0).ok)
            s.modifiers.set(mods::ModifierId::mystery, true);
        // A6: Reserve accepted audience challenge; commit only after games.begin() succeeds!
        std::uint32_t reserved_cmask = 0;
        bool has_reserved_challenge = false;
        if (s.audience.settings.enabled && s.audience.settings.challenges &&
            s.audience.pending_challenge_poll_id > 0)
        {
            string clabel, creason;
            has_reserved_challenge = s.audience.reserve_pending_challenge(
                game::Mode::duel, 0, reserved_cmask, clabel, creason);
        }
        if (!games.begin(s, std::max(1, available_mics), gseed))
        {
            if (has_reserved_challenge)
                s.audience.release_pending_challenge();
            return false;
        }
        if (has_reserved_challenge)
        {
            std::uint32_t applied = 0;
            for (int i = 0; i < mods::kModifierCount; ++i)
                if ((reserved_cmask & (1u << i)) && !s.modifiers.has(mods::ModifierId(i)) &&
                    mods::can_enable(s.modifiers, mods::ModifierId(i), game::Mode::duel, 0).ok)
                {
                    s.modifiers.set(mods::ModifierId(i), true);
                    applied |= (1u << i);
                }
            s.audience.commit_pending_challenge(applied);
        }
        c.active_performance_id = perf_id;
        c.active_game_seed = s.game.seed;
        // A2: Open scoped prediction using authoritative monotonic contest key + Cup seed!
        if (s.audience.settings.enabled && s.audience.settings.predictions && m->songs_played == 0)
        {
            vector<audience::PredictionOption> popts;
            popts.push_back({1, s.name(m->player_a), m->player_a, -1, 0});
            popts.push_back({2, s.name(m->player_b), m->player_b, -1, 0});
            s.audience.open_scoped_prediction(1, m->id, c.seed,
                                              "Who wins: " + s.name(m->player_a) + " vs " +
                                                  s.name(m->player_b) + "?",
                                              std::move(popts));
        }
        if (c.stage != Stage::song_selection)
            c.go(Stage::song_selection);
        return true;
    }

    auto *pr_mut = (c.current_round >= 0 && std::size_t(c.current_round) < c.plan.size())
                       ? &c.plan[std::size_t(c.current_round)]
                       : nullptr;
    if (!pr_mut)
        return false;

    // Collect live participants; if continuing a multi-heat round, pull from heat_remaining.
    // Do NOT mutate c.heat_remaining until games.begin() succeeds so failed launches never drop
    // pending singers!
    vector<Id> roster_ids;
    vector<int> roster_teams;
    const bool continuing_heats = !c.heat_remaining.empty();
    if (continuing_heats)
    {
        for (Id id : c.heat_remaining)
            if (const auto *m = c.member(id); m && !m->away)
            {
                roster_ids.push_back(m->id);
                roster_teams.push_back(m->team);
            }
    }
    else
    {
        for (const auto &m : c.members)
            if (!m.away)
            {
                roster_ids.push_back(m.id);
                roster_teams.push_back(m.team);
            }
        // Fair round-based rotation so registration order never biases who performs first.
        if (roster_ids.size() > 1)
        {
            const std::size_t shift = std::size_t(std::max(0, c.current_round)) % roster_ids.size();
            std::rotate(roster_ids.begin(), roster_ids.begin() + long(shift), roster_ids.end());
            std::rotate(roster_teams.begin(), roster_teams.begin() + long(shift),
                        roster_teams.end());
        }
    }
    if (roster_ids.empty())
        return false;

    validate_or_substitute_round(*pr_mut, int(roster_ids.size()), available_mics,
                                 c.config.team_mode);

    // Choose the genuine underlying game mode that matches the advertised round experience:
    // Standard / Modifier / Mystery / Chaos rounds give EVERY singer a full-song performance!
    game::Mode launch_mode = pr_mut->game_mode;
    const bool full_song_round =
        (pr_mut->type == RoundType::standard || pr_mut->type == RoundType::modifier_challenge ||
         pr_mut->type == RoundType::mystery_song || pr_mut->type == RoundType::chaos_challenge);
    if (full_song_round)
    {
        if (roster_ids.size() >= 3)
            launch_mode = game::Mode::last; // full song for all singers in multi-act heats of mics
        else if (roster_ids.size() == 2)
            launch_mode = game::Mode::duel; // full song for both singers (1 or 2 mics)
        else
            launch_mode = game::Mode::save_show; // 1-singer full song
    }

    if (pr_mut->type == RoundType::king_stage)
        launch_mode = (roster_ids.size() >= 2) ? game::Mode::duel : game::Mode::save_show;

    // Never silently truncate participants: partition into fair heats when roster > mode capacity.
    const auto &gdef = game::definition(launch_mode);
    int heat_cap = gdef.most;
    if (launch_mode == game::Mode::save_show)
        heat_cap = 4; // Save the Show fields up to 4 singers per song
    else if (launch_mode == game::Mode::harmony)
        heat_cap = std::min(4, std::max(2, available_mics)); // Every harmony heat needs >= 2 mics
    heat_cap = std::max(heat_cap, gdef.least);

    vector<Id> heat_ids = roster_ids;
    vector<int> heat_teams = roster_teams;
    vector<Id> next_remaining;
    if (int(roster_ids.size()) > heat_cap && launch_mode != game::Mode::battle)
    {
        int take = heat_cap;
        const int rem = int(roster_ids.size()) - take;
        if (rem < gdef.least && take - (gdef.least - rem) >= gdef.least)
            take -= (gdef.least - rem);
        heat_ids.assign(roster_ids.begin(), roster_ids.begin() + take);
        heat_teams.assign(roster_teams.begin(), roster_teams.begin() + take);
        next_remaining.assign(roster_ids.begin() + take, roster_ids.end());
    }
    // If a final leftover heat has 1 singer on a 2+-singer mode, run a 1-singer full song cleanly.
    if (heat_ids.size() == 1 && game::definition(launch_mode).least > 1)
        launch_mode = game::Mode::save_show;

    // Apply round modifiers cleanly (and Mystery Song policy redaction when configured).
    if (pr_mut->modifier_mask != 0)
    {
        for (int i = 0; i < mods::kModifierCount; ++i)
        {
            if (pr_mut->modifier_mask & (1u << i))
                if (mods::can_enable(s.modifiers, mods::ModifierId(i), launch_mode, 0).ok)
                    s.modifiers.set(mods::ModifierId(i), true);
        }
    }
    if (c.config.song_policy == SongPolicy::mystery &&
        mods::can_enable(s.modifiers, mods::ModifierId::mystery, launch_mode, 0).ok)
        s.modifiers.set(mods::ModifierId::mystery, true);
    // A6: Reserve accepted audience challenge; commit only after games.begin() succeeds!
    std::uint32_t reserved_cmask = 0;
    bool has_reserved_challenge = false;
    if (!continuing_heats && s.audience.settings.enabled && s.audience.settings.challenges &&
        s.audience.pending_challenge_poll_id > 0)
    {
        string clabel, creason;
        has_reserved_challenge =
            s.audience.reserve_pending_challenge(launch_mode, 0, reserved_cmask, clabel, creason);
    }

    games.draft.mode = launch_mode;
    games.draft.ids = heat_ids;
    games.draft.team = heat_teams;
    auto &r = games.draft.rule();
    r.level = std::clamp(pr_mut->difficulty, 0, game::is_cooperative(launch_mode) ? 3 : 2);
    r.songs = 1;
    r.best_of = 1;
    r.format = 0;
    r.lives = 1;
    r.sections = 0; // Full-song multi-act heats (never partial-song cut unless relay/pass_mic)
    r.tie = int(game::Tie::keep);

    const int perf_id = c.allocate_performance_id();
    std::uint64_t gseed = c.seed ^ (std::uint64_t(perf_id) * 0x9E3779B97F4A7C15ULL) ^
                          std::uint64_t((c.current_round + 1) * 131);
    if (gseed == 0)
        gseed = std::uint64_t(perf_id) | 1ULL;
    if (!games.begin(s, std::max(1, available_mics), gseed))
    {
        if (has_reserved_challenge)
            s.audience.release_pending_challenge();
        return false;
    }
    if (has_reserved_challenge)
    {
        pr_mut->modifier_mask |= reserved_cmask;
        std::uint32_t applied = 0;
        for (int i = 0; i < mods::kModifierCount; ++i)
            if ((reserved_cmask & (1u << i)) && !s.modifiers.has(mods::ModifierId(i)) &&
                mods::can_enable(s.modifiers, mods::ModifierId(i), launch_mode, 0).ok)
            {
                s.modifiers.set(mods::ModifierId(i), true);
                applied |= (1u << i);
            }
        s.audience.commit_pending_challenge(applied);
    }
    // A3: Open scoped prediction for championship team contests (e.g. Battle of the Bands).
    if (!continuing_heats && s.audience.settings.enabled && s.audience.settings.predictions &&
        (launch_mode == game::Mode::battle || c.config.team_mode) && c.teams.size() >= 2)
    {
        vector<audience::PredictionOption> popts;
        for (std::size_t ti = 0; ti < c.teams.size() && popts.size() < 4; ++ti)
        {
            const string tname =
                c.teams[ti].name.empty() ? ("Team " + std::to_string(ti + 1)) : c.teams[ti].name;
            popts.push_back({int(ti) + 1, tname, 0, int(ti), 0});
        }
        if (popts.size() >= 2)
            s.audience.open_scoped_prediction(3, c.current_round + 1, c.seed,
                                              "Which team wins this round?", std::move(popts));
    }
    c.heat_remaining = std::move(next_remaining);
    c.active_performance_id = perf_id;
    c.active_game_seed = s.game.seed;
    if (c.stage != Stage::song_selection)
        c.go(Stage::song_selection);
    return true;
}

string Host::choose_for_policy(party::State &s, game::Host &games,
                               const ::karaoke::Library &library,
                               const ::karaoke::Favourites &hearts,
                               const game::Host::Read &read) const
{
    const auto id = pick_song_for_policy(s, library, hearts);
    if (id.empty())
        return "Choose another song";
    auto &aud = s.audience;
    const auto *plan = s.championship.active_plan();
    const bool ballot =
        id == aud.pending_song_id && aud.settings.enabled && aud.settings.song_choice &&
        s.championship.config.song_policy != SongPolicy::mystery &&
        !s.modifiers.has(mods::ModifierId::mystery) && (!plan || plan->song_id != id);
    string reserved, reason;
    if (ballot && !aud.reserve_pending_song(library, reserved, reason))
        return reason;
    const auto error = games.choose(s, library, id, read);
    if (ballot)
    {
        if (error.empty())
            aud.commit_pending_song(id);
        else
            aud.release_pending_song();
    }
    return error;
}

string Host::pick_song_for_policy(party::State &s, const ::karaoke::Library &library,
                                  const ::karaoke::Favourites &hearts) const
{
    const auto &c = s.championship;
    if (library.songs().empty())
        return {};

    // Pinned song in custom round if still present in library.
    if (const auto *pr = c.active_plan(); pr && !pr->song_id.empty())
        if (library.find(pr->song_id))
            return pr->song_id;

    // A policy preview must never consume the ballot. Only a successful choice commits it.
    if (c.config.song_policy != SongPolicy::mystery && s.audience.settings.enabled &&
        s.audience.settings.song_choice && !s.audience.pending_song_id.empty())
    {
        string picked_id, reason;
        if (!s.modifiers.has(mods::ModifierId::mystery) &&
            s.audience.peek_pending_song(library, picked_id, reason))
            return picked_id;
    }

    const std::set<string> used(c.played_songs.begin(), c.played_songs.end());

    // Party queue policy: pull first approved unplayed song from party queue.
    if (c.config.song_policy == SongPolicy::party_queue)
    {
        for (const auto &e : s.queue)
            if (!e.pending && !used.count(e.song) && library.find(e.song))
                return e.song;
    }

    ::karaoke::SongQuery q;
    q.favourites = &hearts;
    if (c.config.song_policy == SongPolicy::favourites && !hearts.empty())
        q.favourites_only = true;
    const auto *pr = c.active_plan();
    const bool want_duet =
        pr && (pr->type == RoundType::perfect_harmony || pr->type == RoundType::battle_bands);
    q.duets_only = want_duet;

    auto candidates = library.query(q);
    if (candidates.empty() && q.duets_only)
    {
        q.duets_only = false;
        candidates = library.query(q);
    }
    if (candidates.empty() && q.favourites_only)
    {
        q.favourites_only = false;
        candidates = library.query(q);
    }
    if (candidates.empty())
        return {};

    // Filter out songs with too few notes and avoid repeating previously played songs.
    vector<std::size_t> fresh;
    for (std::size_t idx : candidates)
    {
        const auto &si = library.songs()[idx];
        if (si.note_count < 4)
            continue;
        if (!used.count(si.id))
            fresh.push_back(idx);
    }
    if (fresh.empty())
        fresh = candidates;

    // Balanced auto-selection: prefer moderate duration (120..240s) and note density when
    // metadata is available, without making unsupported difficulty claims.
    if (c.config.song_policy == SongPolicy::balanced_auto && fresh.size() > 1)
    {
        std::stable_sort(fresh.begin(), fresh.end(),
                         [&](std::size_t a, std::size_t b)
                         {
                             const auto &sa = library.songs()[a];
                             const auto &sb = library.songs()[b];
                             const double da = std::abs(double(sa.duration_s) - 180.0);
                             const double db = std::abs(double(sb.duration_s) - 180.0);
                             return da < db;
                         });
        const std::size_t top_k = std::min<std::size_t>(fresh.size(), 5);
        const std::size_t pick =
            std::size_t((c.seed + std::uint64_t(c.current_round) * 31ULL) % top_k);
        return library.songs()[fresh[pick]].id;
    }

    const std::size_t pick =
        std::size_t((c.seed + std::uint64_t(c.current_round + 1) * 53ULL) % fresh.size());
    return library.songs()[fresh[pick]].id;
}

bool Host::ingest_game_result(party::State &s, int duration_s)
{
    auto &c = s.championship;
    if (!c.active() || !owns_game(s))
        return false;
    const auto *r = s.game.round();
    if (!r || !r->settled)
        return false;

    // A called-off round (after interruption) never awards points or consumes an identity.
    if (r->off)
    {
        if (s.game.active())
            if (!s.game.finish())
                s.game.cancel();
        c.active_performance_id = 0;
        c.active_game_seed = 0;
        s.modifiers.clear();
        return false;
    }

    const int perf_id = c.active_performance_id;
    if (perf_id <= 0 || perf_id == last_ingested_round_id)
        return false;
    if (std::find(c.applied_keys.begin(), c.applied_keys.end(), perf_id) != c.applied_keys.end())
        return false;

    const auto *pr = c.active_plan();
    const bool is_coop_round =
        c.config.cooperative ||
        (pr && (pr->is_coop_bonus || pr->type == RoundType::save_show ||
                pr->type == RoundType::perfect_harmony || pr->type == RoundType::relay_karaoke));

    vector<RoundPerformance> perfs;
    perfs.reserve(r->cast.size());
    const bool was_chaos = s.modifiers.has(mods::ModifierId::chaos);
    for (const auto &cast : r->cast)
    {
        RoundPerformance rp;
        rp.id = cast.id;
        rp.raw_accuracy = std::clamp(cast.points, 0, 10000);
        rp.valid = cast.valid;
        rp.survived_chaos = was_chaos && cast.valid && cast.points >= 4000;
        if (is_coop_round && s.coop.active)
        {
            for (const auto &ct : s.coop.contributions)
            {
                if (ct.id == cast.id)
                {
                    rp.golden_hits = ct.golden_hits;
                    rp.harmony_syncs = ct.synced_notes;
                    rp.relay_handovers = ct.sections;
                    break;
                }
            }
        }
        perfs.push_back(rp);
    }

    // If a relay song could only fit a subset of active singers, automatically queue the
    // remaining active singers for a follow-up heat so nobody is ever silently excluded.
    if (c.config.format != Format::cup && r->relay && s.game.mode != game::Mode::battle &&
        !c.has_pending_heats())
    {
        std::set<Id> covered;
        for (const auto &prev : c.heat_accumulated)
            covered.insert(prev.id);
        for (const auto &cur : perfs)
            covered.insert(cur.id);
        for (const auto &m : c.members)
            if (!m.away && !covered.count(m.id))
                c.heat_remaining.push_back(m.id);
    }

    const game::Mode round_coop_mode =
        (pr && game::is_cooperative(pr->game_mode)) ? pr->game_mode : s.game.mode;

    // If this is a multi-heat round and more heats remain, accumulate without settling yet.
    if (c.config.format != Format::cup && c.has_pending_heats())
    {
        if (is_coop_round && s.coop.active)
            c.heat_coop.add_heat(perf_id, s.coop, round_coop_mode);
        for (auto &rp : perfs)
            c.heat_accumulated.push_back(std::move(rp));
        c.heat_duration_s += std::max(0, duration_s);
        c.applied_keys.push_back(perf_id);
        if (c.applied_keys.size() > 512)
            c.applied_keys.erase(c.applied_keys.begin());
        last_ingested_round_id = perf_id;
        if (s.game.active())
            if (!s.game.finish())
                s.game.cancel();
        c.active_performance_id = 0;
        c.active_game_seed = 0;
        s.modifiers.clear();
        c.stage = Stage::performance_results;
        page = page_for(c);
        return true;
    }

    // Combine any earlier heats with this final heat.
    vector<RoundPerformance> combined;
    combined.reserve(c.heat_accumulated.size() + perfs.size());
    for (const auto &prev : c.heat_accumulated)
        combined.push_back(prev);
    for (const auto &cur : perfs)
        combined.push_back(cur);
    const int total_dur = c.heat_duration_s + std::max(0, duration_s);

    // Aggregate cooperative results across ALL heats when > 1 heat ran; preserve single-heat
    // s.coop identically when only 1 heat ran.
    if (is_coop_round && c.heat_coop.heat_count > 0)
    {
        if (s.coop.active)
            c.heat_coop.add_heat(perf_id, s.coop, round_coop_mode);
        s.coop = c.heat_coop.finalize();
    }

    const coop::Rating cr = (is_coop_round && s.coop.active) ? s.coop.rating : coop::Rating::none;
    const int cscore = (is_coop_round && s.coop.active)
                           ? (s.coop.mode == game::Mode::save_show ? s.coop.crowd_energy_pm * 10
                              : s.coop.mode == game::Mode::harmony ? s.coop.harmony_score
                                                                   : s.coop.relay_score)
                           : 0;
    const bool cpass = !(is_coop_round && s.coop.active) || s.coop.primary_passed;
    bool cbonus = false;
    if (is_coop_round && s.coop.active)
    {
        for (const auto &obj : s.coop.objectives)
            if (!obj.primary && obj.completed)
                cbonus = true;
    }

    const bool ok = c.apply_result(perf_id, r->song, r->title, r->artist, total_dur, combined, cr,
                                   cscore, cpass, cbonus);
    if (ok)
    {
        c.heat_accumulated.clear();
        c.heat_remaining.clear();
        c.heat_duration_s = 0;
        c.heat_coop.reset();
        last_ingested_round_id = perf_id;
        if (s.game.active())
            if (!s.game.finish())
                s.game.cancel();
        c.active_performance_id = 0;
        c.active_game_seed = 0;
        s.modifiers.clear();
        if (c.finished())
            record_history(s);
        // A2: Settle scoped Cup match prediction using authoritative contest identity + Cup seed.
        if (c.config.format == Format::cup && s.audience.active_prediction.active() &&
            s.audience.active_prediction_owner_kind == 1 &&
            s.audience.active_prediction_owner_session == c.seed)
        {
            for (const auto &bm : c.matches)
            {
                if (bm.id == s.audience.active_prediction_owner_id && bm.completed)
                {
                    vector<int> win_opts;
                    for (const auto &po : s.audience.active_prediction.options)
                        if (po.subject_id == bm.winner)
                            win_opts.push_back(po.id);
                    s.audience.settle_scoped_prediction(1, bm.id, c.seed, win_opts,
                                                        win_opts.empty());
                    break;
                }
            }
        }
        // A3: Settle scoped championship team round prediction.
        else if (s.audience.active_prediction.active() &&
                 s.audience.active_prediction_owner_kind == 3 &&
                 s.audience.active_prediction_owner_session == c.seed)
        {
            // Determine highest-scoring team in this completed round.
            std::map<int, int> team_pts;
            for (const auto &rp : combined)
                if (const auto *m = c.member(rp.id))
                    team_pts[m->team] += rp.raw_accuracy;
            int best = -1;
            for (const auto &[t, sc] : team_pts)
                best = std::max(best, sc);
            vector<int> win_opts;
            if (best > 0)
            {
                for (const auto &po : s.audience.active_prediction.options)
                    if (po.team >= 0 && team_pts[po.team] == best)
                        win_opts.push_back(po.id);
            }
            s.audience.settle_scoped_prediction(
                3, s.audience.active_prediction_owner_id, c.seed, win_opts, win_opts.size() != 1,
                win_opts.size() > 1 ? "Draw — prediction voided." : "");
        }
        s.audience.applied_challenge_mask = 0;
        s.audience.mark_auto_poll_opportunity();
        page = page_for(c);
    }
    return ok;
}

bool Host::ingest_game_result(party::State &s, game::Host &games, int duration_s)
{
    const bool was_owned = owns_game(s);
    const bool ok = ingest_game_result(s, duration_s);
    if (was_owned && !owns_game(s))
    {
        games.referee.reset();
        games.mod_session.reset();
        games.coop_session.reset();
        games.mystery_revealed = true;
        games.reset_search();
    }
    return ok;
}

PostSongRoute Host::on_song_finished(party::State &s, game::Host &games, bool online_mode,
                                     bool gaming, bool party_song, int duration_s)
{
    if (online_mode)
        return PostSongRoute::results;
    if (!gaming)
        return party_song ? PostSongRoute::party : PostSongRoute::results;

    const bool owned = owns_game(s);
    if (s.game.stage == game::Stage::intro)
    {
        // Multi-act performance or sequential 1-mic duel: more acts remain!
        games.page = game::page_for(s.game);
        return PostSongRoute::games_next_act;
    }
    if (s.game.stage == game::Stage::interrupted)
    {
        // Current act interrupted: enter recovery flow without discarding earlier acts.
        games.page = game::page_for(s.game);
        return PostSongRoute::games_interrupted;
    }
    if (owned && (s.game.stage == game::Stage::results || s.game.stage == game::Stage::finished))
    {
        ingest_game_result(s, games, duration_s);
        return PostSongRoute::championship;
    }
    games.page = game::page_for(s.game);
    return PostSongRoute::games_results;
}

ResumeDecision Host::resume_session(party::State &s, game::Host &games, int available_mics,
                                    const ::karaoke::Library *library)
{
    ResumeDecision out;
    auto &c = s.championship;
    if (!c.exists() || c.stage == Stage::draft || c.stage == Stage::abandoned)
    {
        out.target = ResumeTarget::none;
        out.championship_page = Page::hub;
        out.message = "No active championship to resume.";
        return out;
    }
    if (c.finished())
    {
        page = page_for(c);
        out.target = ResumeTarget::championship_page;
        out.championship_page = page;
        return out;
    }

    if (sync_departures(s))
        out.dirty = true;
    if (owns_game(s) && games.sync(s))
        out.dirty = true;

    if (c.finished())
    {
        release_owned_game(s, games, true);
        record_history(s);
        page = page_for(c);
        out.target = ResumeTarget::championship_page;
        out.championship_page = page;
        out.dirty = true;
        return out;
    }

    // Never take over an active standalone party game.
    if (s.game.active() && !owns_game(s))
    {
        out.target = ResumeTarget::none;
        out.championship_page = (c.stage == Stage::interrupted) ? Page::recovery : page_for(c);
        out.message =
            "Finish or cancel the active standalone party game before resuming this championship.";
        return out;
    }

    if (owns_game(s))
    {
        if (c.active_performance_id <= 0)
        {
            out.target = ResumeTarget::none;
            out.championship_page = Page::recovery;
            out.message = "Saved championship performance identity is invalid. Abandon or restart "
                          "the championship.";
            return out;
        }

        const bool already_applied = std::find(c.applied_keys.begin(), c.applied_keys.end(),
                                               c.active_performance_id) != c.applied_keys.end();
        if (already_applied || s.game.stage == game::Stage::cancelled)
        {
            release_owned_game(s, games, true);
            out.dirty = true;
        }
        else
        {
            const auto *r = s.game.round();
            const bool settled = (s.game.stage == game::Stage::results ||
                                  s.game.stage == game::Stage::finished || (r && r->settled));
            if (settled)
            {
                if (r && r->off)
                {
                    release_owned_game(s, games, true);
                    out.dirty = true;
                }
                else
                {
                    int dur = 0;
                    if (library && r && !r->song.empty())
                        if (const auto *si = library->find(r->song))
                            dur = std::max(0, int(si->duration_s));
                    c.interruption_reason.clear();
                    const bool applied = ingest_game_result(s, games, dur);
                    out.settled_pending_result = applied;
                    out.dirty = true;
                    page = page_for(c);
                    out.target = ResumeTarget::championship_page;
                    out.championship_page = page;
                    if (!applied)
                        out.message = "Could not apply pending championship result.";
                    return out;
                }
            }
            else
            {
                // Active unsettled championship-owned performance: reopen without auto-starting.
                if (s.game.stage == game::Stage::loading || s.game.stage == game::Stage::playing ||
                    s.game.stage == game::Stage::paused)
                {
                    s.game.recover();
                    out.dirty = true;
                }
                if (r && !r->song.empty() && library != nullptr && !library->find(r->song))
                {
                    out.target = ResumeTarget::none;
                    out.championship_page = Page::recovery;
                    out.message = "Assigned song is missing from the library. Re-add the song or "
                                  "abandon the championship.";
                    return out;
                }
                const int needed_mics =
                    (s.game.mode == game::Mode::harmony) ? 2 : game::definition(s.game.mode).mics;
                if (available_mics < needed_mics)
                {
                    out.message = "Connect at least " + std::to_string(needed_mics) +
                                  " microphones before starting this act.";
                }
                c.interruption_reason.clear();
                c.stage = (s.game.stage == game::Stage::song) ? Stage::song_selection
                                                              : Stage::performance;
                games.page = game::page_for(s.game);
                out.target = ResumeTarget::games_screen;
                out.games_page = games.page;
                out.dirty = true;
                return out;
            }
        }
    }
    else if (c.active_game_seed != 0)
    {
        const bool already_applied = c.active_performance_id > 0 &&
                                     std::find(c.applied_keys.begin(), c.applied_keys.end(),
                                               c.active_performance_id) != c.applied_keys.end();
        if (already_applied)
        {
            c.active_performance_id = 0;
            c.active_game_seed = 0;
            out.dirty = true;
        }
        else
        {
            out.target = ResumeTarget::none;
            out.championship_page = Page::recovery;
            out.message = "Saved championship game ownership is inconsistent. Abandon this "
                          "championship to recover safely.";
            return out;
        }
    }

    // Detect legacy v6 save captured mid-multi-heat during a cooperative round without
    // HeatAggregate.
    if (!c.heat_accumulated.empty() && !c.heat_coop.active)
    {
        const auto *pr = c.active_plan();
        const bool is_coop_round =
            c.config.cooperative || (pr && (pr->is_coop_bonus || pr->type == RoundType::save_show ||
                                            pr->type == RoundType::perfect_harmony ||
                                            pr->type == RoundType::relay_karaoke));
        if (is_coop_round)
        {
            c.heat_accumulated.clear();
            c.heat_remaining.clear();
            c.heat_duration_s = 0;
            c.heat_coop.reset();
            out.dirty = true;
            out.message = "Older save had incomplete cooperative heat data; restarted this round "
                          "from Heat 1.";
        }
    }

    // No active owned game: verify roster viability and restore the championship screen.
    int active_singers = 0;
    for (const auto &m : c.members)
        if (!m.away)
            ++active_singers;
    const int min_players = format_def(c.config.format).min_players;
    if (c.config.format == Format::cup)
    {
        if (next_cup_match(c) == nullptr && !c.finished())
        {
            c.stage = Stage::final_results;
            out.dirty = true;
        }
    }
    else if (active_singers < min_players && std::size_t(c.current_round) < c.plan.size())
    {
        out.target = ResumeTarget::none;
        out.championship_page = Page::recovery;
        out.message = "Not enough active singers remain to continue this championship.";
        return out;
    }

    if (c.stage == Stage::interrupted)
    {
        c.interruption_reason.clear();
        if (c.config.format == Format::cup && next_cup_match(c) == nullptr)
            c.stage = Stage::final_results;
        else if (c.config.format != Format::cup && std::size_t(c.current_round) >= c.plan.size())
            c.stage = Stage::final_results;
        else if (c.config.format == Format::cup && c.active_match() &&
                 c.active_match()->tiebreaks_played > 0 &&
                 c.active_match()->wins_a == c.active_match()->wins_b)
            c.stage = Stage::tiebreak;
        else if (c.config.format != Format::cup && c.tiebreak_count > 0 &&
                 std::size_t(c.current_round) >= c.plan.size())
            c.stage = Stage::tiebreak;
        else
            c.stage = Stage::round_intro;
        out.dirty = true;
    }

    if (c.config.format == Format::world_tour &&
        (c.stage == Stage::round_intro || c.stage == Stage::ready || c.stage == Stage::standings))
    {
        page = Page::venue_intro;
    }
    else
    {
        page = page_for(c);
    }
    out.target = ResumeTarget::championship_page;
    out.championship_page = page;
    return out;
}

void Host::record_history(party::State &s)
{
    auto &c = s.championship;
    if (!c.finished() || c.history_recorded)
        return;
    c.history_recorded = true;
    HistoryEntry he;
    he.format = c.config.format;
    he.name = c.config.name;
    he.when = std::time(nullptr);
    he.participant_count = int(c.members.size());
    he.rounds_completed = int(c.completed_rounds.size());
    he.duration_s = c.total_duration_s;
    he.winners = c.winners;
    he.tour_rating = c.tour_rating;
    if (c.config.cooperative)
        he.winner_label = string("World Tour: ") + coop::rating_name(c.tour_rating);
    else if (c.config.team_mode && c.winning_team >= 0 &&
             std::size_t(c.winning_team) < c.teams.size())
        he.winner_label = c.teams[std::size_t(c.winning_team)].name;
    else if (!c.winners.empty())
        he.winner_label = s.name(c.winners.front());
    else
        he.winner_label = "Completed";
    s.championship_history.push_back(std::move(he));
    if (s.championship_history.size() > std::size_t(kMaxHistory))
        s.championship_history.erase(s.championship_history.begin());
}

bool Host::sync_departures(party::State &s)
{
    auto &c = s.championship;
    if (!c.active())
        return false;
    bool changed = false;
    for (const auto &m : c.members)
    {
        if (m.away)
            continue;
        auto *p = s.player(m.id);
        if (!p || !p->here || p->spectator)
        {
            if (c.withdraw(m.id))
                changed = true;
        }
    }
    return changed;
}

Page Host::page_for(const Session &c)
{
    if (!c.exists())
        return Page::hub;
    switch (c.stage)
    {
    case Stage::draft:
        return Page::hub;
    case Stage::registration:
        return Page::registration;
    case Stage::configuration:
        return Page::setup;
    case Stage::planning:
    case Stage::ready:
        if (c.config.format == Format::cup)
            return Page::bracket;
        if (c.config.format == Format::world_tour)
            return Page::tour_map;
        return Page::preview;
    case Stage::round_intro:
    case Stage::song_selection:
    case Stage::performance:
    case Stage::performance_results:
        if (const auto *pr = c.active_plan(); pr && pr->is_finale)
            return Page::finale_intro;
        return Page::round_intro;
    case Stage::round_results:
        return Page::round_results;
    case Stage::standings:
        return c.config.format == Format::cup          ? Page::bracket
               : c.config.format == Format::world_tour ? Page::tour_map
                                                       : Page::standings;
    case Stage::tiebreak:
        return Page::tiebreak;
    case Stage::next_round:
        return Page::round_intro;
    case Stage::final_results:
        return Page::podium;
    case Stage::completed:
        return Page::summary;
    case Stage::interrupted:
        return Page::recovery;
    case Stage::abandoned:
        return Page::hub;
    }
    return Page::hub;
}

string Host::phone_json(const party::State &s, Id me) const
{
    const auto &c = s.championship;
    if (!c.exists() || c.stage == Stage::abandoned)
        return {};

    const auto *mine = c.member(me);
    const int total_rounds =
        c.config.format == Format::cup ? int(c.matches.size()) : int(c.plan.size());

    string out = "{\"name\":" + json_quote(c.config.name) +
                 ",\"format\":" + json_quote(format_def(c.config.format).id) +
                 ",\"formatTitle\":" + json_quote(format_def(c.config.format).title) +
                 ",\"stage\":" + json_quote(stage_name(c.stage)) +
                 ",\"round\":" + std::to_string(c.current_round + 1) +
                 ",\"totalRounds\":" + std::to_string(std::max(1, total_rounds)) +
                 ",\"cooperative\":" + string(c.config.cooperative ? "true" : "false");

    // Personal status & notification (keyed strictly by stable participant ID `me`).
    string note;
    if (mine)
    {
        out += ",\"myPoints\":" + std::to_string(mine->points_x10) +
               ",\"myRank\":" + std::to_string(mine->rank) +
               ",\"myDelta\":" + std::to_string(mine->rank_delta()) +
               ",\"myAvg\":" + std::to_string(mine->avg_accuracy() / 100);
        if (c.config.team_mode && mine->team >= 0 && std::size_t(mine->team) < c.teams.size())
            out += ",\"myTeam\":" + json_quote(c.teams[std::size_t(mine->team)].name);
        if (mine->eliminated)
            out += ",\"eliminated\":true";
    }

    if (c.config.format == Format::cup)
    {
        if (const auto *m = c.active_match())
        {
            const string label =
                cup_round_label(m->round_index, c.bracket_rounds, m->is_third_place);
            out += ",\"stageLabel\":" + json_quote(label) +
                   ",\"match\":{\"a\":" + json_quote(s.name(m->player_a)) +
                   ",\"b\":" + json_quote(s.name(m->player_b)) +
                   ",\"winsA\":" + std::to_string(m->wins_a) +
                   ",\"winsB\":" + std::to_string(m->wins_b) +
                   ",\"bestOf\":" + std::to_string(m->best_of) + "}";
            if (mine && (m->player_a == me || m->player_b == me))
            {
                const Id opp = (m->player_a == me) ? m->player_b : m->player_a;
                out += ",\"nextOpponent\":" + json_quote(s.name(opp));
                if (m->round_index == c.bracket_rounds - 1 && !m->is_third_place)
                    note = "You've qualified for the Grand Final!";
                else if (m->round_index == c.bracket_rounds - 2)
                    note = "You've reached the Semifinal! Match vs " + s.name(opp);
                else
                    note = "Your match vs " + s.name(opp) + " starts soon!";
            }
        }
        // Compact bracket summary (bounded <= 16 matches).
        out += ",\"bracket\":[";
        for (std::size_t i = 0; i < c.matches.size() && i < 16; ++i)
        {
            const auto &bm = c.matches[i];
            out += string(i ? "," : "") + "[" + std::to_string(bm.round_index) + "," +
                   json_quote(bm.player_a ? s.name(bm.player_a) : "BYE") + "," +
                   json_quote(bm.player_b ? s.name(bm.player_b) : "BYE") + "," +
                   std::to_string(bm.wins_a) + "," + std::to_string(bm.wins_b) + "," +
                   string(bm.completed ? "1" : "0") + "," +
                   string(bm.id == c.current_match_id ? "1" : "0") + "]";
        }
        out += "]";
    }
    else if (c.config.format == Format::world_tour)
    {
        const auto &vd = venue_def(c.active_venue);
        out += ",\"stageLabel\":" + json_quote(vd.name) +
               ",\"tourRating\":" + json_quote(coop::rating_name(c.tour_rating)) + ",\"venues\":[";
        for (std::size_t i = 0; i < c.venues.size(); ++i)
        {
            const auto &v = c.venues[i];
            out += string(i ? "," : "") + "{\"name\":" + json_quote(venue_def(v.venue_index).name) +
                   ",\"unlocked\":" + string(v.unlocked ? "true" : "false") +
                   ",\"done\":" + string(v.completed ? "true" : "false") +
                   ",\"stars\":" + std::to_string(v.stars) +
                   ",\"assisted\":" + string(v.assisted ? "true" : "false") + "}";
        }
        out += "]";
        if (c.active_venue > 0 && c.venues[std::size_t(c.active_venue)].unlocked &&
            !c.venues[std::size_t(c.active_venue)].completed)
            note = "Your party unlocked " + string(vd.name) + "!";
    }
    else if (const auto *pr = c.active_plan())
    {
        // Never leak Mystery Song info in preview_round_label.
        out += ",\"stageLabel\":" + json_quote(preview_round_label(*pr));
        if (pr->is_finale)
            note = "Grand Finale! " + preview_round_label(*pr);
        else if (mine && !mine->away)
            note = "Up next: " + preview_round_label(*pr);
    }

    if (c.finished())
    {
        out += ",\"finished\":true";
        if (!c.winner_explanation.empty())
            out += ",\"explanation\":" + json_quote(c.winner_explanation);
        if (!c.winners.empty())
            out += ",\"winner\":" + json_quote(s.name(c.winners.front()));
        if (mine && std::find(c.winners.begin(), c.winners.end(), me) != c.winners.end())
            note = "Congratulations — you won the championship!";
    }
    if (!note.empty())
        out += ",\"note\":" + json_quote(note);

    // Compact standings (all up to 16 participants).
    out += ",\"standings\":[";
    vector<const Member *> sorted;
    sorted.reserve(c.members.size());
    for (const auto &m : c.members)
        sorted.push_back(&m);
    std::sort(sorted.begin(), sorted.end(),
              [](const Member *a, const Member *b)
              {
                  if (a->rank != b->rank)
                      return (a->rank > 0 ? a->rank : 99) < (b->rank > 0 ? b->rank : 99);
                  return a->points_x10 > b->points_x10;
              });
    for (std::size_t i = 0; i < sorted.size(); ++i)
    {
        const auto *m = sorted[i];
        out += string(i ? "," : "") + "[" + std::to_string(m->rank) + "," +
               json_quote(s.name(m->id)) + "," + std::to_string(m->points_x10) + "," +
               std::to_string(m->rank_delta()) + "," + std::to_string(m->avg_accuracy() / 100) +
               "," + string(m->id == me ? "1" : "0") + "]";
    }
    out += "]";

    // Upcoming challenges preview (up to 4, never revealing Mystery Song titles).
    if (c.config.format != Format::cup && !c.plan.empty())
    {
        out += ",\"upcoming\":[";
        int shown = 0;
        for (std::size_t i = std::size_t(std::max(0, c.current_round));
             i < c.plan.size() && shown < 4; ++i, ++shown)
        {
            out += string(shown ? "," : "") + json_quote(preview_round_label(c.plan[i]));
        }
        out += "]";
    }

    // Earned awards (bounded to 8).
    if (!c.awards.empty())
    {
        out += ",\"awards\":[";
        const std::size_t max_aw = std::min<std::size_t>(c.awards.size(), 8);
        for (std::size_t i = 0; i < max_aw; ++i)
        {
            const auto &aw = c.awards[i];
            const string who = aw.recipient ? s.name(aw.recipient) : "Team";
            out += string(i ? "," : "") + "{\"title\":" + json_quote(aw.title) +
                   ",\"who\":" + json_quote(who) + "}";
        }
        out += "]";
    }

    out += "}";
    return out;
}

} // namespace hui::app::champ
