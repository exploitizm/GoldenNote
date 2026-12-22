// GoldenNote - Phase 3E Audience participation, live reactions, voting, predictions & highlights.
// Copyright (C) 2026 GoldenNote contributors
// SPDX-License-Identifier: GPL-3.0-or-later

#include "app/audience.hpp"
#include "app/party.hpp"

#include <algorithm>
#include <cmath>
#include <set>

namespace hui::app::audience
{
namespace
{
constexpr std::int64_t kGuestWindowMs = 5000;
constexpr int kGuestMaxPerWindow = 4;
constexpr std::int64_t kPartyWindowMs = 5000;
constexpr int kPartyMaxPerWindow = 40;
constexpr std::int64_t kRecentReactorWindowMs = 12000;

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

const std::array<ReactionDef, kMaxReactions> &reaction_defs()
{
    static const std::array<ReactionDef, kMaxReactions> kDefs = {{
        {ReactionKind::applause, "applause", "Applause", "*", 0xFFCA3Au},
        {ReactionKind::heart, "heart", "Love", "<3", 0xFF4DA6u},
        {ReactionKind::cheer, "cheer", "Cheer", "!", 0x2EE68Au},
        {ReactionKind::star, "star", "Star", "+", 0x3A9BFFu},
        {ReactionKind::fire, "fire", "Fire", "^", 0xFF7B3Au},
    }};
    return kDefs;
}

const ReactionDef &reaction_def(ReactionKind k)
{
    const auto &defs = reaction_defs();
    const int idx = std::clamp(int(k), 0, kMaxReactions - 1);
    return defs[std::size_t(idx)];
}

bool parse_reaction_kind(const string &id, ReactionKind &out)
{
    for (const auto &d : reaction_defs())
    {
        if (id == d.id)
        {
            out = d.kind;
            return true;
        }
    }
    return false;
}

const char *poll_kind_name(PollKind k)
{
    switch (k)
    {
    case PollKind::favourite_performance:
        return "favourite_performance";
    case PollKind::favourite_singer:
        return "favourite_singer";
    case PollKind::favourite_team:
        return "favourite_team";
    case PollKind::song_choice:
        return "song_choice";
    case PollKind::challenge_modifier:
        return "challenge_modifier";
    case PollKind::none:
        break;
    }
    return "none";
}

const char *poll_state_name(PollState st)
{
    switch (st)
    {
    case PollState::open:
        return "open";
    case PollState::locked:
        return "locked";
    case PollState::closed:
        return "closed";
    case PollState::cancelled:
        return "cancelled";
    case PollState::settled:
        return "settled";
    case PollState::idle:
        break;
    }
    return "idle";
}

bool Settings::valid() const
{
    return poll_duration_s >= 10 && poll_duration_s <= 90;
}

int Poll::vote_of(Id voter) const
{
    for (const auto &b : ballots)
        if (b.voter == voter)
            return b.option_id;
    return 0;
}

bool Poll::valid() const
{
    if (int(kind) < 0 || int(kind) > int(PollKind::challenge_modifier))
        return false;
    if (int(state) < 0 || int(state) > int(PollState::settled))
        return false;
    if (options.size() > std::size_t(kMaxPollOptions) || ballots.size() > 256 ||
        tied_option_ids.size() > std::size_t(kMaxPollOptions))
        return false;
    return true;
}

int Prediction::pick_of(Id voter) const
{
    for (const auto &b : picks)
        if (b.voter == voter)
            return b.option_id;
    return 0;
}

bool Prediction::valid() const
{
    if (int(state) < 0 || int(state) > int(PredictionState::voided))
        return false;
    if (options.size() > std::size_t(kMaxPollOptions) || picks.size() > 256 ||
        winning_option_ids.size() > std::size_t(kMaxPollOptions))
        return false;
    return true;
}

void State::reset_for_new_party()
{
    const Settings keep_settings = settings;
    *this = {};
    settings = keep_settings;
}

bool State::valid() const
{
    return settings.valid() && active_poll.valid() && last_settled_poll.valid() &&
           active_prediction.valid() &&
           spectator_scores.size() <= std::size_t(kMaxSpectatorScores) &&
           celebrated.size() <= std::size_t(kMaxCelebrated) &&
           settled_awards.size() <= std::size_t(kMaxAwards) &&
           settled_prediction_keys.size() <= std::size_t(kMaxSettledKeys) &&
           muted_guests.size() <= std::size_t(kMaxMutedGuests) && next_poll_id >= 1 &&
           next_prediction_id >= 1 && next_contest_key >= 1 && next_perf_uid >= 1 &&
           active_prediction_owner_kind >= 0 && active_prediction_owner_kind <= 3 &&
           active_perf_owner_kind >= 0 && active_perf_owner_kind <= 3;
}

void State::recover()
{
    // Drop transient bursts and rate-limiter windows on restart.
    bursts.clear();
    guest_rates.clear();
    recent_reactors.clear();
    crowd_energy_pm = 0;
    recent_reactor_count = 0;
    party_rate_window_ms = 0;
    party_rate_count = 0;
    clock_ms = 0;
    active_perf_id = 0;
    pending_song_reserved = false;
    pending_challenge_reserved = false;

    // Ensure v8 identity counters never collide with existing v7 settled keys or performances.
    int max_key = next_contest_key - 1;
    for (int k : settled_prediction_keys)
        max_key = std::max(max_key, k);
    if (active_prediction.contest_key > 0)
        max_key = std::max(max_key, active_prediction.contest_key);
    if (max_key >= next_contest_key && max_key < 2000000000)
        next_contest_key = max_key + 1;

    int max_perf = next_perf_uid - 1;
    for (const auto &cp : celebrated)
        max_perf = std::max(max_perf, cp.perf_id);
    if (max_perf >= next_perf_uid && max_perf < 2000000000)
        next_perf_uid = max_perf + 1;

    // Safely cancel any open poll on restart since guest sessions & deadlines cannot be restored.
    if (active_poll.state == PollState::open || active_poll.state == PollState::locked)
    {
        active_poll.state = PollState::cancelled;
        active_poll.explanation = "Open audience poll was cancelled after restart.";
        recovery_note = active_poll.explanation;
    }
    if (active_prediction.state == PredictionState::open)
    {
        active_prediction.state = PredictionState::voided;
        active_prediction.note = "Open prediction was voided after restart.";
        if (recovery_note.empty())
            recovery_note = active_prediction.note;
    }
}

bool State::tick(std::int64_t dt_ms, int active_audience_count, const party::State *party,
                 const ::karaoke::Library *library)
{
    if (dt_ms < 0)
        dt_ms = 0;
    clock_ms += dt_ms;
    const float dt_s = float(dt_ms) * 0.001f;

    // Expire transient bursts.
    for (auto &b : bursts)
        b.age_s += dt_s;
    bursts.erase(std::remove_if(bursts.begin(), bursts.end(),
                                [](const ReactionBurst &b) { return b.age_s >= b.ttl_s; }),
                 bursts.end());

    // Prune rolling 12-second distinct reactor window.
    recent_reactors.erase(
        std::remove_if(recent_reactors.begin(), recent_reactors.end(), [&](const auto &pair)
                       { return (clock_ms - pair.second) > kRecentReactorWindowMs; }),
        recent_reactors.end());
    recent_reactor_count = int(recent_reactors.size());

    // Smooth decay for Crowd Energy (never penalizes a quiet room).
    if (!settings.enabled || !settings.crowd_energy || settings.quiet_mode ||
        active_audience_count <= 0)
    {
        crowd_energy_pm = 0;
    }
    else if (crowd_energy_pm > 0 && dt_ms > 0)
    {
        // Decay 80 pm/s (8%/s) at any frame rate. Everyone who reacted in the last 12 seconds
        // holds up a small floor, so the meter stays in place between taps.
        const std::int64_t decay = dt_ms * kEnergyDecayPerS + energy_decay_rest;
        energy_decay_rest = int(decay % 1000);
        const int denom = std::clamp(active_audience_count, 1, 8);
        const int floor_pm = std::min(recent_reactor_count, denom) * kEnergyFloor / denom;
        crowd_energy_pm = int(std::max<std::int64_t>(std::min(crowd_energy_pm, floor_pm),
                                                     crowd_energy_pm - decay / 1000));
    }

    // Host-controlled poll timer auto-close.
    bool changed = false;
    if (active_poll.state == PollState::open && active_poll.closes_ms > 0 &&
        clock_ms >= active_poll.closes_ms)
    {
        close_and_settle_poll(party, library, 0);
        changed = true;
    }
    return changed;
}

bool State::is_muted(Id voter) const
{
    return std::find(muted_guests.begin(), muted_guests.end(), voter) != muted_guests.end();
}

void State::set_muted(Id voter, bool muted)
{
    if (voter <= 0)
        return;
    auto it = std::find(muted_guests.begin(), muted_guests.end(), voter);
    if (muted)
    {
        if (it == muted_guests.end() && muted_guests.size() < std::size_t(kMaxMutedGuests))
            muted_guests.push_back(voter);
    }
    else if (it != muted_guests.end())
    {
        muted_guests.erase(it);
    }
}

string State::submit_reaction(Id voter, ReactionKind kind, int active_audience_count)
{
    if (!settings.enabled || !settings.reactions)
        return "Live reactions are disabled.";
    if (voter <= 0)
        return "Join the party first.";
    if (is_muted(voter))
        return "Reactions are paused for this guest.";

    // Per-party sliding window cap.
    if (clock_ms - party_rate_window_ms >= kPartyWindowMs)
    {
        party_rate_window_ms = clock_ms;
        party_rate_count = 0;
    }
    if (party_rate_count >= kPartyMaxPerWindow)
    {
        ++dropped_reactions;
        return "Crowd is busy — try again in a moment.";
    }

    // Per-guest rate limit (max 4 reactions per 5s).
    auto git = std::find_if(guest_rates.begin(), guest_rates.end(),
                            [&](const GuestRate &g) { return g.voter == voter; });
    if (git == guest_rates.end())
    {
        if (guest_rates.size() >= 128)
            guest_rates.erase(guest_rates.begin());
        guest_rates.push_back({voter, clock_ms, 0, -kGuestWindowMs});
        git = guest_rates.end() - 1;
    }
    if (clock_ms - git->window_start_ms >= kGuestWindowMs)
    {
        git->window_start_ms = clock_ms;
        git->count_in_window = 0;
    }
    if (git->count_in_window >= kGuestMaxPerWindow)
    {
        ++dropped_reactions;
        return "Easy there — wait a moment before reacting again.";
    }
    ++git->count_in_window;
    git->last_ms = clock_ms;
    ++party_rate_count;
    ++total_accepted_reactions;

    // Update spectator engagement counter.
    auto sit = std::find_if(spectator_scores.begin(), spectator_scores.end(),
                            [&](const SpectatorScore &sc) { return sc.voter == voter; });
    if (sit == spectator_scores.end())
    {
        if (spectator_scores.size() < std::size_t(kMaxSpectatorScores))
            spectator_scores.push_back({voter, 0, 0, 0, 1});
    }
    else
    {
        ++sit->reactions_sent;
    }

    // Track distinct reactors in 12s window (caps single-guest influence on Crowd Energy).
    auto rit = std::find_if(recent_reactors.begin(), recent_reactors.end(),
                            [&](const auto &p) { return p.first == voter; });
    const bool new_recent = (rit == recent_reactors.end());
    if (new_recent)
    {
        if (recent_reactors.size() < 128)
            recent_reactors.push_back({voter, clock_ms});
    }
    else
    {
        rit->second = clock_ms;
    }
    recent_reactor_count = int(recent_reactors.size());

    // Update Audience Crowd Energy (3.6): normalized for room size, capped per guest.
    if (settings.crowd_energy && !settings.quiet_mode)
    {
        const int denom = std::clamp(active_audience_count, 1, 8);
        // One guest reacting alone can reach at most ~35% in a 4+ person room;
        // multiple distinct guests lift energy smoothly up to 100%.
        // The whole room tapping once every five seconds or so holds the meter steady.
        const int base_boost = kEnergyBoost / denom;
        const int boost = new_recent ? std::min(kEnergyBoost, base_boost * 2) : base_boost;
        const int cap_pm = std::min(1000, std::max(350, (recent_reactor_count * 1000) / denom));
        crowd_energy_pm = std::min(cap_pm, crowd_energy_pm + boost);
    }

    // Coalesce into bounded transient bursts on TV/phone unless quiet_mode is on.
    if (!settings.quiet_mode)
    {
        auto bit = std::find_if(bursts.begin(), bursts.end(), [&](const ReactionBurst &b)
                                { return b.kind == kind && (clock_ms - b.updated_ms) <= 750; });
        if (bit != bursts.end())
        {
            bit->count = std::min(99, bit->count + 1);
            bit->updated_ms = clock_ms;
            bit->age_s = 0.0f;
        }
        else
        {
            if (bursts.size() >= std::size_t(kMaxBursts))
                bursts.erase(bursts.begin());
            ReactionBurst b;
            b.kind = kind;
            b.count = 1;
            b.updated_ms = clock_ms;
            b.age_s = 0.0f;
            b.ttl_s = 3.0f;
            b.x_norm = 0.14f + 0.72f * float((total_accepted_reactions * 37) % 100) / 100.0f;
            bursts.push_back(b);
        }
    }

    // Attribute to active performance for "Most Entertaining Performance" award.
    const int target_perf_uid = active_perf_uid > 0 ? active_perf_uid : active_perf_id;
    if (target_perf_uid > 0)
    {
        auto cit =
            std::find_if(celebrated.begin(), celebrated.end(), [&](const CelebratedPerformance &cp)
                         { return cp.perf_id == target_perf_uid; });
        if (cit == celebrated.end() && celebrated.size() < std::size_t(kMaxCelebrated))
        {
            CelebratedPerformance cp;
            cp.perf_id = target_perf_uid;
            celebrated.push_back(cp);
            cit = celebrated.end() - 1;
        }
        if (cit != celebrated.end())
        {
            ++cit->reaction_count;
            if (std::find(cit->unique_reactors.begin(), cit->unique_reactors.end(), voter) ==
                    cit->unique_reactors.end() &&
                cit->unique_reactors.size() < 128)
            {
                cit->unique_reactors.push_back(voter);
            }
        }
    }
    return {};
}

bool State::open_favourite_poll(Id party_session, PollKind kind, const string &question,
                                vector<PollOption> options, int duration_s)
{
    if (!settings.enabled || !settings.voting)
        return false;
    if (kind != PollKind::favourite_performance && kind != PollKind::favourite_singer &&
        kind != PollKind::favourite_team)
        return false;
    if (active_poll.active())
        return false; // Only one actionable poll at a time
    if (options.size() < 2 || options.size() > std::size_t(kMaxPollOptions))
        return false;

    const int dur = std::clamp(duration_s > 0 ? duration_s : settings.poll_duration_s, 10, 90);
    Poll p;
    p.poll_id = next_poll_id++;
    p.party_session = party_session;
    p.kind = kind;
    p.state = PollState::open;
    p.question = question.empty() ? "Audience Vote" : question;
    for (std::size_t i = 0; i < options.size(); ++i)
    {
        options[i].id = int(i) + 1;
        options[i].votes = 0;
    }
    p.options = std::move(options);
    p.opened_ms = clock_ms;
    p.closes_ms = clock_ms + std::int64_t(dur) * 1000;
    active_poll = std::move(p);
    return true;
}

bool State::open_song_choice_poll(Id party_session, const party::State &party,
                                  const ::karaoke::Library &library,
                                  const ::karaoke::Favourites &hearts, int available_mics,
                                  bool mystery_active, int duration_s)
{
    if (!settings.enabled || !settings.song_choice)
        return false;
    if (active_poll.active() || library.songs().empty())
        return false;
    // Never reveal a Mystery Song via candidate titles!
    if (mystery_active || party.modifiers.has(mods::ModifierId::mystery))
    {
        recovery_note = "Audience song choice is disabled while Mystery Song is active.";
        return false;
    }

    // Collect already-played songs to prefer fresh candidates.
    std::set<string> used;
    for (const auto &h : party.history)
        used.insert(h.song);
    for (const auto &ps : party.championship.played_songs)
        used.insert(ps);

    vector<PollOption> opts;
    std::set<string> picked;

    // 1. Prefer approved party queue entries first (without modifying or reordering the queue!).
    for (const auto &qe : party.queue)
    {
        if (opts.size() >= std::size_t(kMaxPollOptions))
            break;
        if (qe.pending || picked.count(qe.song))
            continue;
        const auto *si = library.find(qe.song);
        if (!si || si->note_count < 4)
            continue;
        if (si->duet && available_mics < 1)
            continue;
        PollOption o;
        o.id = int(opts.size()) + 1;
        o.label = si->title;
        o.detail = si->artist;
        o.song_id = si->id;
        opts.push_back(std::move(o));
        picked.insert(si->id);
    }

    // 2. Fill remaining slots from favourites, then general library.
    auto add_from_query = [&](bool fav_only)
    {
        if (opts.size() >= std::size_t(kMaxPollOptions))
            return;
        ::karaoke::SongQuery q;
        q.favourites = &hearts;
        q.favourites_only = fav_only;
        auto rows = library.query(q);
        for (std::size_t idx : rows)
        {
            if (opts.size() >= std::size_t(kMaxPollOptions))
                break;
            const auto &si = library.songs()[idx];
            if (si.note_count < 4 || picked.count(si.id) || used.count(si.id))
                continue;
            PollOption o;
            o.id = int(opts.size()) + 1;
            o.label = si.title;
            o.detail = si.artist;
            o.song_id = si.id;
            opts.push_back(std::move(o));
            picked.insert(si.id);
        }
    };
    if (!hearts.empty())
        add_from_query(true);
    add_from_query(false);

    // Fallback: allow previously played songs if library is tiny (< 2 fresh songs).
    if (opts.size() < 2)
    {
        for (const auto &si : library.songs())
        {
            if (opts.size() >= std::size_t(kMaxPollOptions))
                break;
            if (si.note_count < 4 || picked.count(si.id))
                continue;
            PollOption o;
            o.id = int(opts.size()) + 1;
            o.label = si.title;
            o.detail = si.artist;
            o.song_id = si.id;
            opts.push_back(std::move(o));
            picked.insert(si.id);
        }
    }

    if (opts.size() < 2)
        return false;

    const int dur = std::clamp(duration_s > 0 ? duration_s : settings.poll_duration_s, 10, 90);
    Poll p;
    p.poll_id = next_poll_id++;
    p.party_session = party_session;
    p.kind = PollKind::song_choice;
    p.state = PollState::open;
    p.question = "Vote for the Next Song!";
    p.options = std::move(opts);
    p.opened_ms = clock_ms;
    p.closes_ms = clock_ms + std::int64_t(dur) * 1000;
    active_poll = std::move(p);
    return true;
}

bool State::open_challenge_poll(Id party_session, game::Mode mode, int song_sections,
                                bool locked_event, int duration_s)
{
    if (!settings.enabled || !settings.challenges)
        return false;
    if (active_poll.active())
        return false;
    if (locked_event)
    {
        recovery_note = "Audience challenges are disabled for locked events.";
        return false;
    }

    vector<PollOption> opts;
    // Always include a Normal Play option so the audience is never forced into a modifier.
    PollOption normal;
    normal.id = 1;
    normal.label = "Normal Play";
    normal.detail = "Classic rules — no modifier";
    normal.modifier_mask = 0;
    opts.push_back(std::move(normal));

    // Reuse the existing modifier compatibility matrix!
    static constexpr mods::ModifierId kCandidates[] = {
        mods::ModifierId::golden_fever, mods::ModifierId::combo_rush,  mods::ModifierId::blind,
        mods::ModifierId::disappearing, mods::ModifierId::memory_lane, mods::ModifierId::chaos,
    };
    mods::ModifierConfig empty_cfg;
    for (mods::ModifierId mid : kCandidates)
    {
        if (opts.size() >= std::size_t(kMaxPollOptions))
            break;
        if (!mods::can_enable(empty_cfg, mid, mode, song_sections).ok)
            continue;
        const auto &def = mods::definition(mid);
        PollOption o;
        o.id = int(opts.size()) + 1;
        o.label = def.name;
        o.detail = def.description;
        o.modifier_mask = (1u << int(mid));
        opts.push_back(std::move(o));
    }

    if (opts.size() < 2)
    {
        recovery_note = "No compatible modifiers available for this round.";
        return false;
    }

    const int dur = std::clamp(duration_s > 0 ? duration_s : settings.poll_duration_s, 10, 90);
    Poll p;
    p.poll_id = next_poll_id++;
    p.party_session = party_session;
    p.kind = PollKind::challenge_modifier;
    p.state = PollState::open;
    p.question = "Vote for the Next Challenge!";
    p.options = std::move(opts);
    p.opened_ms = clock_ms;
    p.closes_ms = clock_ms + std::int64_t(dur) * 1000;
    active_poll = std::move(p);
    return true;
}

bool State::is_event_locked_for_challenge(const party::State &party, string &out_reason)
{
    out_reason.clear();
    if (!party.live)
    {
        out_reason = "Start a party first.";
        return true;
    }
    if (party.paused)
    {
        out_reason = "Party is paused.";
        return true;
    }
    if (party.current.id != 0)
    {
        out_reason = "A song is already performing — wait until it finishes.";
        return true;
    }
    if (party.championship.active())
    {
        if (!party.championship.heat_remaining.empty())
        {
            out_reason = "Cannot change challenge midway through multi-heat round.";
            return true;
        }
        if (party.championship.config.format == champ::Format::cup)
        {
            if (const auto *bm = party.championship.active_match(); bm && bm->songs_played > 0)
            {
                out_reason = "Cannot change challenge midway through a Cup series.";
                return true;
            }
        }
        if (party.championship.config.song_policy == champ::SongPolicy::mystery)
        {
            out_reason = "Audience challenges are disabled while Mystery Song policy is active.";
            return true;
        }
    }
    if (party.game.active())
    {
        if (party.game.stage == game::Stage::playing || party.game.stage == game::Stage::loading)
        {
            out_reason = "Cannot change challenge while a round is performing.";
            return true;
        }
        if (const auto *r = party.game.round(); r && r->act_index() > 0)
        {
            out_reason = "Cannot change challenge midway through a multi-act round.";
            return true;
        }
    }
    if (party.modifiers.has(mods::ModifierId::mystery))
    {
        out_reason = "Audience challenges are disabled while Mystery Song is active.";
        return true;
    }
    return false;
}

game::Mode State::target_mode_for_challenge(const party::State &party, bool &out_resolved)
{
    if (party.game.active())
    {
        out_resolved = true;
        return party.game.mode;
    }
    if (party.championship.active())
    {
        if (party.championship.config.format == champ::Format::cup)
        {
            out_resolved = true;
            return game::Mode::duel;
        }
        if (const auto *pr = party.championship.active_plan())
        {
            out_resolved = true;
            return pr->game_mode;
        }
        out_resolved = false;
        return game::Mode::duel;
    }
    // Ordinary party karaoke supports compatible modifiers directly (uses duel compatibility set).
    out_resolved = true;
    return game::Mode::duel;
}

bool State::open_challenge_poll_for_party(const party::State &party, int song_sections,
                                          int duration_s)
{
    string reason;
    if (is_event_locked_for_challenge(party, reason))
    {
        recovery_note = reason;
        return false;
    }
    bool resolved = false;
    const game::Mode mode = target_mode_for_challenge(party, resolved);
    if (!resolved)
    {
        recovery_note = "Upcoming event mode is not yet determined.";
        return false;
    }
    return open_challenge_poll(party.session, mode, song_sections, false, duration_s);
}

bool State::build_team_poll_options(const party::State &party, vector<PollOption> &out_opts,
                                    string &out_reason)
{
    out_opts.clear();
    out_reason.clear();

    if (party.championship.active() && party.championship.config.team_mode &&
        party.championship.teams.size() >= 2)
    {
        for (std::size_t i = 0; i < party.championship.teams.size() && out_opts.size() < 4; ++i)
        {
            const auto &t = party.championship.teams[i];
            PollOption o;
            o.label = t.name.empty() ? ("Team " + std::to_string(i + 1)) : t.name;
            o.team = int(i);
            o.subject_id = int(i) + 1;
            string roster;
            for (const auto &m : party.championship.members)
            {
                if (m.team == int(i))
                {
                    o.blocked_voters.push_back(m.id);
                    if (!roster.empty())
                        roster += ", ";
                    roster += party.name(m.id);
                }
            }
            o.detail = roster;
            out_opts.push_back(std::move(o));
        }
        return out_opts.size() >= 2;
    }

    if (party.game.active() &&
        (party.game.mode == game::Mode::battle || party.game.rules.format == 1))
    {
        for (int side = 0; side < 2; ++side)
        {
            vector<Id> members;
            string roster;
            for (const auto &m : party.game.members)
            {
                if (m.team == side && m.in())
                {
                    members.push_back(m.id);
                    if (!roster.empty())
                        roster += ", ";
                    roster += party.name(m.id);
                }
            }
            if (members.empty())
                continue;
            PollOption o;
            o.label = side == 0 ? "Team Gold" : "Team Blue";
            o.detail = roster;
            o.team = side;
            o.subject_id = side + 1;
            o.blocked_voters = std::move(members);
            out_opts.push_back(std::move(o));
        }
        if (out_opts.size() >= 2)
            return true;
    }

    out_reason = "No active team event with 2+ teams.";
    return false;
}

void State::mark_auto_poll_opportunity()
{
    if (auto_poll_opp < 2000000000)
        ++auto_poll_opp;
}

bool State::maybe_open_auto_poll(const party::State &party, const ::karaoke::Library *library,
                                 const ::karaoke::Favourites *hearts, int available_mics,
                                 bool performing, bool mystery_active)
{
    if (!settings.enabled || !settings.auto_polls)
        return false;
    if (!party.live || party.paused || performing)
        return false;
    if (active_poll.active() || active_prediction.active())
        return false;
    if (auto_poll_opp <= 0 || auto_poll_opp == last_auto_poll_opp)
        return false;

    // Require at least one eligible guest present (preferring spectators, or any present guest).
    int eligible_guests = 0;
    for (const auto &p : party.people)
        if (p.here && !is_muted(p.id))
            ++eligible_guests;
    if (eligible_guests <= 0)
        return false;

    // Deterministic rotation across enabled poll types; never blocks singing on failure.
    for (int step = 0; step < 5; ++step)
    {
        const int slot = (auto_poll_cursor + step) % 5;
        bool opened = false;
        if (slot == 0 && settings.song_choice && library && !library->songs().empty() &&
            !mystery_active)
        {
            const ::karaoke::Favourites empty_hearts;
            opened = open_song_choice_poll(party.session, party, *library,
                                           hearts ? *hearts : empty_hearts,
                                           std::max(1, available_mics), mystery_active);
        }
        else if (slot == 1 && settings.challenges)
        {
            opened = open_challenge_poll_for_party(party, 0);
        }
        else if (slot == 2 && settings.voting && party.history.size() >= 2)
        {
            vector<PollOption> opts;
            const std::size_t n = std::min<std::size_t>(party.history.size(), 4);
            for (std::size_t i = party.history.size() - n; i < party.history.size(); ++i)
            {
                const auto &h = party.history[i];
                PollOption o;
                o.label = h.title;
                o.detail = h.artist;
                o.subject_id = h.id;
                for (const auto &sl : h.slots)
                    if (sl.id)
                        o.blocked_voters.push_back(sl.id);
                opts.push_back(std::move(o));
            }
            opened = open_favourite_poll(party.session, PollKind::favourite_performance,
                                         "Favourite performance so far?", std::move(opts));
        }
        else if (slot == 3 && settings.voting)
        {
            vector<PollOption> opts;
            string unused;
            if (build_team_poll_options(party, opts, unused))
                opened = open_favourite_poll(party.session, PollKind::favourite_team,
                                             "Favourite team tonight?", std::move(opts));
        }
        else if (slot == 4 && settings.voting)
        {
            vector<PollOption> opts;
            for (const auto &p : party.people)
            {
                if (!p.here || p.spectator || opts.size() >= 4)
                    continue;
                PollOption o;
                o.label = p.name;
                o.subject_id = p.id;
                o.blocked_voters.push_back(p.id);
                opts.push_back(std::move(o));
            }
            if (opts.size() >= 2)
                opened = open_favourite_poll(party.session, PollKind::favourite_singer,
                                             "Favourite singer tonight?", std::move(opts));
        }

        if (opened)
        {
            last_auto_poll_opp = auto_poll_opp;
            auto_poll_cursor = (slot + 1) % 5;
            return true;
        }
    }
    return false;
}

string State::submit_vote(Id voter, int poll_id, int option_id)
{
    return submit_vote(voter, poll_id, option_id, nullptr);
}

string State::submit_vote(Id voter, int poll_id, int option_id, const party::State *party)
{
    if (!settings.enabled)
        return "Audience participation is off.";
    if (voter <= 0)
        return "Join the party first.";
    if (is_muted(voter))
        return "Voting is paused for this guest.";
    if (active_poll.state != PollState::open || active_poll.poll_id != poll_id)
        return "This poll is no longer open.";
    if (active_poll.closes_ms > 0 && clock_ms >= active_poll.closes_ms)
        return "Voting has closed.";
    if (party && active_poll.kind == PollKind::challenge_modifier)
    {
        string reason;
        if (is_event_locked_for_challenge(*party, reason))
            return reason;
    }

    PollOption *opt = nullptr;
    for (auto &o : active_poll.options)
        if (o.id == option_id)
            opt = &o;
    if (!opt)
        return "Invalid choice.";

    // Enforce self-vote and own-team exclusions.
    if (std::find(opt->blocked_voters.begin(), opt->blocked_voters.end(), voter) !=
        opt->blocked_voters.end())
    {
        return active_poll.kind == PollKind::favourite_team ? "You cannot vote for your own team."
                                                            : "You cannot vote for yourself.";
    }

    // One ballot per eligible stable identity; change-before-close updates atomically.
    auto bit = std::find_if(active_poll.ballots.begin(), active_poll.ballots.end(),
                            [&](const Ballot &b) { return b.voter == voter; });
    if (bit != active_poll.ballots.end())
    {
        if (bit->option_id == option_id)
            return {}; // Idempotent duplicate tap
        for (auto &o : active_poll.options)
            if (o.id == bit->option_id && o.votes > 0)
                --o.votes;
        bit->option_id = option_id;
        ++opt->votes;
        return {};
    }

    if (active_poll.ballots.size() >= 256)
        return "Poll ballot limit reached.";
    active_poll.ballots.push_back({voter, option_id});
    ++opt->votes;
    ++total_accepted_votes;
    return {};
}

bool State::lock_poll()
{
    if (active_poll.state != PollState::open)
        return false;
    active_poll.state = PollState::locked;
    return true;
}

bool State::close_and_settle_poll(const ::karaoke::Library *library, int host_pick_id)
{
    return close_and_settle_poll(nullptr, library, host_pick_id);
}

bool State::close_and_settle_poll(const party::State *party, const ::karaoke::Library *library,
                                  int host_pick_id)
{
    if (active_poll.state != PollState::open && active_poll.state != PollState::locked)
        return false;

    // A7: Recheck locked-event eligibility at settlement time for challenge polls.
    if (party && active_poll.kind == PollKind::challenge_modifier)
    {
        string lock_reason;
        if (is_event_locked_for_challenge(*party, lock_reason))
        {
            active_poll.state = PollState::cancelled;
            active_poll.explanation = "Challenge cancelled: " + lock_reason;
            last_settled_poll = active_poll;
            return true;
        }
    }

    active_poll.state = PollState::closed;
    active_poll.tied_option_ids.clear();
    active_poll.winner_option_id = 0;

    if (host_pick_id > 0)
    {
        for (const auto &o : active_poll.options)
        {
            if (o.id == host_pick_id)
            {
                active_poll.winner_option_id = host_pick_id;
                active_poll.host_overridden = true;
                active_poll.explanation = "Host selected: " + o.label;
                break;
            }
        }
    }

    if (active_poll.winner_option_id == 0)
    {
        int best = 0;
        for (const auto &o : active_poll.options)
            best = std::max(best, o.votes);

        if (best <= 0)
        {
            active_poll.state = PollState::settled;
            active_poll.explanation = "No votes cast — keeping default selection.";
            last_settled_poll = active_poll;
            return true;
        }

        for (const auto &o : active_poll.options)
            if (o.votes == best)
                active_poll.tied_option_ids.push_back(o.id);

        if (active_poll.tied_option_ids.size() == 1)
        {
            active_poll.winner_option_id = active_poll.tied_option_ids.front();
        }
        else if (active_poll.kind == PollKind::song_choice ||
                 active_poll.kind == PollKind::challenge_modifier)
        {
            // Tied content poll: keep explained deterministic fallback (first tied option unless
            // host overrides).
            active_poll.winner_option_id = active_poll.tied_option_ids.front();
            active_poll.explanation = "Tied vote — selected first tied option (host can override).";
        }
        else
        {
            active_poll.explanation = "Shared tie among top favourites!";
        }
    }

    // Apply accepted future choice (never alters an ongoing contest!).
    if (active_poll.kind == PollKind::song_choice && active_poll.winner_option_id > 0)
    {
        for (const auto &o : active_poll.options)
        {
            if (o.id == active_poll.winner_option_id)
            {
                if (!library || library->find(o.song_id))
                {
                    pending_song_id = o.song_id;
                    pending_song_title = o.label;
                    pending_song_poll_id = active_poll.poll_id;
                    if (active_poll.explanation.empty())
                        active_poll.explanation = "Audience chose: " + o.label;
                }
                else
                {
                    active_poll.explanation =
                        "Winning song is no longer available — using default selection.";
                }
                break;
            }
        }
    }
    else if (active_poll.kind == PollKind::challenge_modifier && active_poll.winner_option_id > 0)
    {
        for (const auto &o : active_poll.options)
        {
            if (o.id == active_poll.winner_option_id)
            {
                pending_challenge_mask = o.modifier_mask;
                pending_challenge_poll_id = active_poll.poll_id;
                pending_challenge_label = o.label;
                if (active_poll.explanation.empty())
                    active_poll.explanation = "Audience challenge: " + o.label;
                break;
            }
        }
    }
    else if (active_poll.kind == PollKind::favourite_performance)
    {
        for (const auto &o : active_poll.options)
        {
            if (o.votes <= 0)
                continue;
            for (auto &cp : celebrated)
                if (cp.perf_id == o.subject_id)
                    cp.favourite_votes += o.votes;
        }
    }

    active_poll.state = PollState::settled;
    last_settled_poll = active_poll;
    return true;
}

bool State::cancel_poll(const string &reason)
{
    if (!active_poll.active())
        return false;
    active_poll.state = PollState::cancelled;
    active_poll.explanation = reason.empty() ? "Cancelled by host." : reason;
    return true;
}

bool State::peek_pending_song(const ::karaoke::Library &library, string &out_song_id,
                              string &out_reason) const
{
    out_song_id.clear();
    out_reason.clear();
    if (pending_song_id.empty())
    {
        out_reason = "No pending audience song.";
        return false;
    }
    if (!library.find(pending_song_id))
    {
        out_reason = "Chosen audience song is no longer available.";
        return false;
    }
    out_song_id = pending_song_id;
    return true;
}

bool State::reserve_pending_song(const ::karaoke::Library &library, string &out_song_id,
                                 string &out_reason)
{
    if (pending_song_reserved)
    {
        out_reason = "Audience song is already reserved for another launch.";
        return false;
    }
    if (!peek_pending_song(library, out_song_id, out_reason))
        return false;
    pending_song_reserved = true;
    return true;
}

void State::commit_pending_song(const string &song_id)
{
    if (!pending_song_id.empty() && (song_id.empty() || pending_song_id == song_id))
    {
        pending_song_id.clear();
        pending_song_title.clear();
        pending_song_poll_id = 0;
        pending_song_reserved = false;
    }
}

void State::release_pending_song()
{
    pending_song_reserved = false;
}

void State::clear_pending_song(const string &reason)
{
    pending_song_id.clear();
    pending_song_title.clear();
    pending_song_poll_id = 0;
    pending_song_reserved = false;
    if (!reason.empty())
        recovery_note = reason;
}

bool State::peek_pending_challenge(game::Mode mode, int song_sections, std::uint32_t &out_mask,
                                   string &out_label, string &out_reason) const
{
    out_mask = 0;
    out_label.clear();
    out_reason.clear();
    if (pending_challenge_poll_id <= 0)
    {
        out_reason = "No pending audience challenge.";
        return false;
    }
    // Revalidate every bit against the modifier compatibility matrix!
    mods::ModifierConfig cfg;
    std::uint32_t valid_mask = 0;
    for (int i = 0; i < mods::kModifierCount; ++i)
    {
        if (pending_challenge_mask & (1u << i))
        {
            if (mods::can_enable(cfg, mods::ModifierId(i), mode, song_sections).ok)
            {
                cfg.set(mods::ModifierId(i), true);
                valid_mask |= (1u << i);
            }
        }
    }
    out_mask = valid_mask;
    out_label = pending_challenge_label;
    return true;
}

bool State::reserve_pending_challenge(game::Mode mode, int song_sections, std::uint32_t &out_mask,
                                      string &out_label, string &out_reason)
{
    if (pending_challenge_reserved)
    {
        out_reason = "Audience challenge is already reserved for another launch.";
        return false;
    }
    if (!peek_pending_challenge(mode, song_sections, out_mask, out_label, out_reason))
        return false;
    pending_challenge_reserved = true;
    return true;
}

void State::commit_pending_challenge(std::uint32_t applied_mask)
{
    pending_challenge_mask = 0;
    pending_challenge_poll_id = 0;
    pending_challenge_label.clear();
    pending_challenge_reserved = false;
    applied_challenge_mask = applied_mask;
}

void State::release_pending_challenge()
{
    pending_challenge_reserved = false;
}

void State::clear_pending_challenge(const string &reason)
{
    pending_challenge_mask = 0;
    pending_challenge_poll_id = 0;
    pending_challenge_label.clear();
    pending_challenge_reserved = false;
    if (!reason.empty())
        recovery_note = reason;
}

bool State::consume_pending_song(const ::karaoke::Library &library, string &out_song_id)
{
    string reason;
    if (!peek_pending_song(library, out_song_id, reason))
    {
        if (!pending_song_id.empty())
            clear_pending_song(reason);
        return false;
    }
    commit_pending_song(out_song_id);
    return true;
}

bool State::consume_pending_challenge(game::Mode mode, int song_sections, std::uint32_t &out_mask,
                                      string &out_label)
{
    string reason;
    if (!peek_pending_challenge(mode, song_sections, out_mask, out_label, reason))
        return false;
    commit_pending_challenge(out_mask);
    return true;
}

int State::allocate_contest_key()
{
    if (next_contest_key < 1 || next_contest_key >= 2000000000)
        next_contest_key = 1;
    int key = next_contest_key++;
    while (std::find(settled_prediction_keys.begin(), settled_prediction_keys.end(), key) !=
           settled_prediction_keys.end())
    {
        key = next_contest_key++;
        if (next_contest_key >= 2000000000)
            next_contest_key = 1;
    }
    return key;
}

bool State::open_prediction(int contest_key, const string &label, vector<PredictionOption> options)
{
    if (!settings.enabled || !settings.predictions)
        return false;
    if (contest_key <= 0 || options.size() < 2 || options.size() > std::size_t(kMaxPollOptions))
        return false;
    if (std::find(settled_prediction_keys.begin(), settled_prediction_keys.end(), contest_key) !=
        settled_prediction_keys.end())
        return false;

    Prediction pred;
    pred.prediction_id = next_prediction_id++;
    pred.contest_key = contest_key;
    pred.label = label.empty() ? "Predict the Winner!" : label;
    pred.state = PredictionState::open;
    for (std::size_t i = 0; i < options.size(); ++i)
    {
        options[i].id = int(i) + 1;
        options[i].picks = 0;
    }
    pred.options = std::move(options);
    active_prediction = std::move(pred);
    active_prediction_owner_kind = 0;
    active_prediction_owner_id = 0;
    active_prediction_owner_session = 0;
    return true;
}

bool State::open_scoped_prediction(int owner_kind, int owner_id, std::uint64_t owner_session,
                                   const string &label, vector<PredictionOption> options)
{
    if (owner_kind <= 0 || owner_id <= 0)
        return false;
    // Do not reopen if a prediction for the exact same contest is already open or locked.
    if (active_prediction.active() && active_prediction_owner_kind == owner_kind &&
        active_prediction_owner_id == owner_id && active_prediction_owner_session == owner_session)
    {
        return false;
    }
    const int key = allocate_contest_key();
    if (!open_prediction(key, label, std::move(options)))
        return false;
    active_prediction_owner_kind = owner_kind;
    active_prediction_owner_id = owner_id;
    active_prediction_owner_session = owner_session;
    return true;
}

string State::submit_prediction(Id voter, int prediction_id, int option_id)
{
    if (!settings.enabled || !settings.predictions)
        return "Predictions are disabled.";
    if (voter <= 0)
        return "Join the party first.";
    if (is_muted(voter))
        return "Predictions are paused for this guest.";
    if (active_prediction.state != PredictionState::open ||
        active_prediction.prediction_id != prediction_id)
        return "Predictions are locked.";

    PredictionOption *opt = nullptr;
    for (auto &o : active_prediction.options)
        if (o.id == option_id)
            opt = &o;
    if (!opt)
        return "Invalid choice.";

    auto pit = std::find_if(active_prediction.picks.begin(), active_prediction.picks.end(),
                            [&](const Ballot &b) { return b.voter == voter; });
    if (pit != active_prediction.picks.end())
    {
        if (pit->option_id == option_id)
            return {};
        for (auto &o : active_prediction.options)
            if (o.id == pit->option_id && o.picks > 0)
                --o.picks;
        pit->option_id = option_id;
        ++opt->picks;
        return {};
    }

    if (active_prediction.picks.size() >= 256)
        return "Prediction limit reached.";
    active_prediction.picks.push_back({voter, option_id});
    ++opt->picks;
    ++total_accepted_predictions;
    return {};
}

bool State::lock_prediction()
{
    if (active_prediction.state != PredictionState::open)
        return false;
    active_prediction.state = PredictionState::locked;
    return true;
}

bool State::settle_prediction(int contest_key, const vector<int> &winning_option_ids,
                              bool void_contest, const string &note)
{
    if (contest_key <= 0 || active_prediction.contest_key != contest_key)
        return false;
    if (active_prediction.state != PredictionState::open &&
        active_prediction.state != PredictionState::locked)
        return false;
    if (std::find(settled_prediction_keys.begin(), settled_prediction_keys.end(), contest_key) !=
        settled_prediction_keys.end())
        return false;

    settled_prediction_keys.push_back(contest_key);
    if (settled_prediction_keys.size() > std::size_t(kMaxSettledKeys))
        settled_prediction_keys.erase(settled_prediction_keys.begin());

    if (void_contest || winning_option_ids.empty())
    {
        active_prediction.state = PredictionState::voided;
        active_prediction.note =
            note.empty() ? "Contest voided — no prediction points awarded." : note;
        return true;
    }

    active_prediction.winning_option_ids = winning_option_ids;
    for (const auto &b : active_prediction.picks)
    {
        const bool right = std::find(winning_option_ids.begin(), winning_option_ids.end(),
                                     b.option_id) != winning_option_ids.end();
        auto sit = std::find_if(spectator_scores.begin(), spectator_scores.end(),
                                [&](const SpectatorScore &sc) { return sc.voter == b.voter; });
        if (sit == spectator_scores.end())
        {
            if (spectator_scores.size() < std::size_t(kMaxSpectatorScores))
                spectator_scores.push_back({b.voter, right ? 1 : 0, right ? 1 : 0, 1, 0});
        }
        else
        {
            ++sit->total_picks;
            if (right)
            {
                ++sit->points;
                ++sit->correct;
            }
        }
    }
    active_prediction.state = PredictionState::settled;
    active_prediction.note = note.empty() ? "Predictions settled!" : note;
    return true;
}

bool State::settle_scoped_prediction(int owner_kind, int owner_id, std::uint64_t owner_session,
                                     const vector<int> &winning_option_ids, bool void_contest,
                                     const string &note)
{
    if (!active_prediction.active())
        return false;
    if (active_prediction_owner_kind != owner_kind || active_prediction_owner_id != owner_id ||
        active_prediction_owner_session != owner_session)
        return false;
    return settle_prediction(active_prediction.contest_key, winning_option_ids, void_contest, note);
}

bool State::void_scoped_prediction(int owner_kind, int owner_id, std::uint64_t owner_session,
                                   const string &note)
{
    return settle_scoped_prediction(owner_kind, owner_id, owner_session, {}, true, note);
}

int State::allocate_perf_uid()
{
    if (next_perf_uid < 1 || next_perf_uid >= 2000000000)
        next_perf_uid = 1;
    return next_perf_uid++;
}

int State::begin_scoped_performance(int owner_kind, int owner_id)
{
    if (owner_kind <= 0 || owner_id <= 0)
        return 0;
    // Sequential acts within the same performance share one UID so reactions aggregate cleanly.
    if (active_perf_uid > 0 && active_perf_owner_kind == owner_kind &&
        active_perf_owner_id == owner_id)
    {
        return active_perf_uid;
    }
    active_perf_uid = allocate_perf_uid();
    active_perf_owner_kind = owner_kind;
    active_perf_owner_id = owner_id;
    active_perf_id = active_perf_uid;
    return active_perf_uid;
}

void State::record_completed_scoped_performance(int owner_kind, int owner_id, const string &song_id,
                                                const string &title, const string &artist,
                                                bool duet, const vector<Id> &singers)
{
    if (!settings.enabled || owner_kind <= 0 || owner_id <= 0)
        return;
    int uid = (active_perf_uid > 0 && active_perf_owner_kind == owner_kind &&
               active_perf_owner_id == owner_id)
                  ? active_perf_uid
                  : allocate_perf_uid();
    record_completed_performance(uid, song_id, title, artist, duet, singers);
    if (active_perf_owner_kind == owner_kind && active_perf_owner_id == owner_id)
    {
        active_perf_uid = 0;
        active_perf_owner_kind = 0;
        active_perf_owner_id = 0;
    }
}

void State::cancel_scoped_performance(int owner_kind, int owner_id)
{
    if (active_perf_owner_kind == owner_kind && active_perf_owner_id == owner_id)
    {
        active_perf_uid = 0;
        active_perf_owner_kind = 0;
        active_perf_owner_id = 0;
        active_perf_id = 0;
    }
}

void State::begin_performance(int perf_id)
{
    active_perf_id = perf_id;
    active_perf_uid = perf_id;
    active_perf_owner_kind = 0;
    active_perf_owner_id = 0;
}

void State::record_completed_performance(int perf_id, const string &song_id, const string &title,
                                         const string &artist, bool duet, const vector<Id> &singers)
{
    if (!settings.enabled || perf_id <= 0)
        return;
    auto it = std::find_if(celebrated.begin(), celebrated.end(),
                           [&](const CelebratedPerformance &cp) { return cp.perf_id == perf_id; });
    if (it == celebrated.end())
    {
        if (celebrated.size() >= std::size_t(kMaxCelebrated))
            celebrated.erase(celebrated.begin());
        CelebratedPerformance cp;
        cp.perf_id = perf_id;
        celebrated.push_back(cp);
        it = celebrated.end() - 1;
    }
    it->song_id = song_id;
    it->title = title;
    it->artist = artist;
    it->duet = duet;
    it->singers = singers;
    if (active_perf_id == perf_id)
        active_perf_id = 0;
}

vector<AudienceAward> State::compute_awards(const party::State &party) const
{
    vector<AudienceAward> out;
    if (!settings.enabled || !settings.awards)
        return out;

    // 1. Crowd Favourite (from favourite poll votes or unique reactors, >= 2 candidates).
    if (celebrated.size() >= 2)
    {
        int best_votes = 0;
        for (const auto &cp : celebrated)
            best_votes = std::max(best_votes, cp.favourite_votes);
        if (best_votes > 0)
        {
            AudienceAward aw;
            aw.id = "crowd_favourite";
            aw.title = "Crowd Favourite";
            aw.detail =
                std::to_string(best_votes) + " audience vote" + (best_votes == 1 ? "" : "s");
            for (const auto &cp : celebrated)
            {
                if (cp.favourite_votes == best_votes)
                {
                    if (!aw.subject_label.empty())
                        aw.subject_label += " & ";
                    aw.subject_label += cp.title;
                    for (Id sid : cp.singers)
                        if (std::find(aw.recipients.begin(), aw.recipients.end(), sid) ==
                            aw.recipients.end())
                            aw.recipients.push_back(sid);
                }
            }
            out.push_back(std::move(aw));
        }
    }

    // 2. Most Entertaining Performance (highest distinct-reactor count, tie-broken by reactions).
    {
        int best_unique = 0;
        int best_total = 0;
        for (const auto &cp : celebrated)
        {
            const int u = int(cp.unique_reactors.size());
            if (u > best_unique || (u == best_unique && cp.reaction_count > best_total))
            {
                best_unique = u;
                best_total = cp.reaction_count;
            }
        }
        if (best_unique > 0 && best_total > 0)
        {
            AudienceAward aw;
            aw.id = "most_entertaining";
            aw.title = "Most Entertaining Performance";
            aw.detail = std::to_string(best_total) + " live reactions from " +
                        std::to_string(best_unique) + " guest" + (best_unique == 1 ? "" : "s");
            for (const auto &cp : celebrated)
            {
                if (int(cp.unique_reactors.size()) == best_unique &&
                    cp.reaction_count == best_total)
                {
                    if (!aw.subject_label.empty())
                        aw.subject_label += " & ";
                    aw.subject_label += cp.title;
                    for (Id sid : cp.singers)
                        if (std::find(aw.recipients.begin(), aw.recipients.end(), sid) ==
                            aw.recipients.end())
                            aw.recipients.push_back(sid);
                }
            }
            out.push_back(std::move(aw));
        }
    }

    // 3. Best Duet (most celebrated duet performance).
    {
        int best_duet_score = 0;
        for (const auto &cp : celebrated)
            if (cp.duet)
                best_duet_score = std::max(best_duet_score, cp.favourite_votes * 10 +
                                                                int(cp.unique_reactors.size()));
        if (best_duet_score > 0)
        {
            AudienceAward aw;
            aw.id = "best_duet";
            aw.title = "Best Duet";
            aw.detail = "Audience's favourite duet of the night";
            for (const auto &cp : celebrated)
            {
                const int sc = cp.favourite_votes * 10 + int(cp.unique_reactors.size());
                if (cp.duet && sc == best_duet_score)
                {
                    if (!aw.subject_label.empty())
                        aw.subject_label += " & ";
                    aw.subject_label += cp.title;
                    for (Id sid : cp.singers)
                        if (std::find(aw.recipients.begin(), aw.recipients.end(), sid) ==
                            aw.recipients.end())
                            aw.recipients.push_back(sid);
                }
            }
            out.push_back(std::move(aw));
        }
    }

    // 4. Audience MVP (top prediction score, or top non-muted reactor if no predictions settled).
    {
        int best_pts = 0;
        for (const auto &sc : spectator_scores)
            if (!is_muted(sc.voter))
                best_pts = std::max(best_pts, sc.points);
        if (best_pts > 0)
        {
            AudienceAward aw;
            aw.id = "audience_mvp";
            aw.title = "Audience MVP";
            aw.detail = std::to_string(best_pts) + " prediction point" + (best_pts == 1 ? "" : "s");
            for (const auto &sc : spectator_scores)
                if (!is_muted(sc.voter) && sc.points == best_pts)
                    aw.recipients.push_back(sc.voter);
            if (!aw.recipients.empty())
            {
                for (std::size_t i = 0; i < aw.recipients.size(); ++i)
                    aw.subject_label += string(i ? " & " : "") + party.name(aw.recipients[i]);
                out.push_back(std::move(aw));
            }
        }
    }

    return out;
}

Highlights State::build_highlights(const party::State &party, bool championship_scope) const
{
    Highlights h;
    h.is_championship_scope = championship_scope;
    h.scope_name = championship_scope ? party.championship.config.name : party.options.name;
    h.songs_performed = championship_scope ? int(party.championship.completed_rounds.size())
                                           : int(party.history.size());
    std::set<Id> singer_ids;
    if (championship_scope)
    {
        for (const auto &m : party.championship.members)
            singer_ids.insert(m.id);
    }
    else
    {
        for (const auto &e : party.history)
            for (const auto &sl : e.slots)
                if (sl.id)
                    singer_ids.insert(sl.id);
    }
    h.distinct_singers = int(singer_ids.size());

    std::set<Id> aud_ids;
    for (const auto &sc : spectator_scores)
        if (sc.reactions_sent > 0 || sc.total_picks > 0)
            aud_ids.insert(sc.voter);
    for (const auto &b : last_settled_poll.ballots)
        aud_ids.insert(b.voter);
    h.audience_participants = int(aud_ids.size());
    h.total_reactions = total_accepted_reactions;
    h.total_poll_votes = total_accepted_votes;
    h.total_predictions = total_accepted_predictions;

    // Top 3 celebrated performances
    h.top_celebrated = celebrated;
    std::sort(h.top_celebrated.begin(), h.top_celebrated.end(),
              [](const CelebratedPerformance &a, const CelebratedPerformance &b)
              {
                  const int sa = a.favourite_votes * 10 + a.reaction_count;
                  const int sb = b.favourite_votes * 10 + b.reaction_count;
                  return sa != sb ? sa > sb : a.perf_id < b.perf_id;
              });
    if (h.top_celebrated.size() > 3)
        h.top_celebrated.resize(3);

    h.awards = settled_awards.empty() ? compute_awards(party) : settled_awards;

    // Top 5 prediction leaders
    for (const auto &sc : spectator_scores)
        if (sc.total_picks > 0 && !is_muted(sc.voter))
            h.prediction_leaders.push_back(sc);
    std::sort(h.prediction_leaders.begin(), h.prediction_leaders.end(),
              [](const SpectatorScore &a, const SpectatorScore &b)
              { return a.points != b.points ? a.points > b.points : a.voter < b.voter; });
    if (h.prediction_leaders.size() > 5)
        h.prediction_leaders.resize(5);

    return h;
}

bool State::has_persisted_data() const
{
    return settings.enabled || !spectator_scores.empty() || !celebrated.empty() ||
           !settled_awards.empty() || active_poll.poll_id > 0 ||
           active_prediction.prediction_id > 0 || !pending_song_id.empty() ||
           pending_challenge_poll_id > 0;
}

bool State::has_v8_data() const
{
    return has_persisted_data() || applied_challenge_mask != 0;
}

string State::phone_json(const party::State &party, Id me, bool hide_mystery) const
{
    string out = "{\"enabled\":" + string(settings.enabled ? "true" : "false") + ",\"reactions\":" +
                 string(settings.reactions && !is_muted(me) ? "true" : "false") +
                 ",\"quiet\":" + string(settings.quiet_mode ? "true" : "false") +
                 ",\"muted\":" + string(is_muted(me) ? "true" : "false") +
                 ",\"energy\":" + std::to_string(crowd_energy_pm / 10) +
                 ",\"reactors\":" + std::to_string(recent_reactor_count);

    // Coalesced active reaction bursts (bounded <= 12).
    if (!bursts.empty() && !settings.quiet_mode)
    {
        out += ",\"bursts\":[";
        for (std::size_t i = 0; i < bursts.size() && i < std::size_t(kMaxBursts); ++i)
        {
            const auto &b = bursts[i];
            out += string(i ? "," : "") + "[" + json_quote(reaction_def(b.kind).id) + "," +
                   std::to_string(b.count) + "]";
        }
        out += "]";
    }

    // Active or recently settled poll (privacy: NEVER expose other guests' ballots!).
    const Poll *show_poll = active_poll.poll_id > 0 ? &active_poll : nullptr;
    if (show_poll && show_poll->state != PollState::idle)
    {
        const int rem_s = (show_poll->state == PollState::open && show_poll->closes_ms > clock_ms)
                              ? int((show_poll->closes_ms - clock_ms + 999) / 1000)
                              : 0;
        out += ",\"poll\":{\"id\":" + std::to_string(show_poll->poll_id) +
               ",\"kind\":" + json_quote(poll_kind_name(show_poll->kind)) +
               ",\"state\":" + json_quote(poll_state_name(show_poll->state)) +
               ",\"question\":" + json_quote(show_poll->question) +
               ",\"left\":" + std::to_string(rem_s) +
               ",\"myVote\":" + std::to_string(show_poll->vote_of(me)) +
               ",\"total\":" + std::to_string(show_poll->total_votes()) +
               ",\"winner\":" + std::to_string(show_poll->winner_option_id);
        if (!show_poll->explanation.empty())
            out += ",\"note\":" + json_quote(show_poll->explanation);
        out += ",\"options\":[";
        for (std::size_t i = 0; i < show_poll->options.size(); ++i)
        {
            const auto &o = show_poll->options[i];
            const bool blocked = std::find(o.blocked_voters.begin(), o.blocked_voters.end(), me) !=
                                 o.blocked_voters.end();
            const bool redact = hide_mystery && show_poll->kind == PollKind::song_choice;
            out += string(i ? "," : "") + "{\"id\":" + std::to_string(o.id) +
                   ",\"label\":" + json_quote(redact ? "Mystery Option" : o.label) +
                   ",\"detail\":" + json_quote(redact ? "???" : o.detail) + ",\"votes\":" +
                   std::to_string(show_poll->state == PollState::settled ? o.votes : 0) +
                   ",\"blocked\":" + string(blocked ? "true" : "false") + "}";
        }
        out += "]}";
    }

    // Active prediction (privacy: only send guest's own pick!).
    if (active_prediction.prediction_id > 0 && active_prediction.state != PredictionState::idle)
    {
        static constexpr const char *kPredStates[] = {"idle", "open", "locked", "settled",
                                                      "voided"};
        out += ",\"prediction\":{\"id\":" + std::to_string(active_prediction.prediction_id) +
               ",\"label\":" + json_quote(active_prediction.label) +
               ",\"state\":" + json_quote(kPredStates[int(active_prediction.state)]) +
               ",\"myPick\":" + std::to_string(active_prediction.pick_of(me));
        if (!active_prediction.note.empty())
            out += ",\"note\":" + json_quote(active_prediction.note);
        out += ",\"options\":[";
        for (std::size_t i = 0; i < active_prediction.options.size(); ++i)
        {
            const auto &o = active_prediction.options[i];
            out += string(i ? "," : "") + "{\"id\":" + std::to_string(o.id) +
                   ",\"label\":" + json_quote(o.label) + "}";
        }
        out += "]}";
    }

    // Compact spectator prediction leaderboard (top 8, shared ties).
    vector<const SpectatorScore *> leaders;
    for (const auto &sc : spectator_scores)
        if (sc.total_picks > 0 && !is_muted(sc.voter))
            leaders.push_back(&sc);
    if (!leaders.empty())
    {
        std::sort(leaders.begin(), leaders.end(),
                  [](const SpectatorScore *a, const SpectatorScore *b)
                  { return a->points != b->points ? a->points > b->points : a->voter < b->voter; });
        out += ",\"leaders\":[";
        int rank = 0;
        int prev_pts = -1;
        for (std::size_t i = 0; i < leaders.size() && i < 8; ++i)
        {
            if (leaders[i]->points != prev_pts)
            {
                rank = int(i) + 1;
                prev_pts = leaders[i]->points;
            }
            out += string(i ? "," : "") + "[" + std::to_string(rank) + "," +
                   json_quote(party.name(leaders[i]->voter)) + "," +
                   std::to_string(leaders[i]->points) + "," +
                   string(leaders[i]->voter == me ? "1" : "0") + "]";
        }
        out += "]";
    }

    // Audience awards (clearly separated from skill awards).
    const auto aw_list = settled_awards.empty() ? compute_awards(party) : settled_awards;
    if (!aw_list.empty())
    {
        out += ",\"awards\":[";
        for (std::size_t i = 0; i < aw_list.size() && i < std::size_t(kMaxAwards); ++i)
        {
            out += string(i ? "," : "") + "{\"title\":" + json_quote(aw_list[i].title) +
                   ",\"who\":" + json_quote(aw_list[i].subject_label) +
                   ",\"detail\":" + json_quote(aw_list[i].detail) + "}";
        }
        out += "]";
    }

    if (!recovery_note.empty())
        out += ",\"note\":" + json_quote(recovery_note);

    out += "}";
    return out;
}

} // namespace hui::app::audience
