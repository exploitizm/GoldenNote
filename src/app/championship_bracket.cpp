// GoldenNote - GoldenNote Cup knockout tournament bracket engine.
// Copyright (C) 2026 GoldenNote contributors
// SPDX-License-Identifier: GPL-3.0-or-later

#include "app/championship_bracket.hpp"

#include <algorithm>
#include <cmath>

namespace hui::app::champ
{
namespace
{
// Standard tournament seeding bracket order for power-of-two sizes 2, 4, 8, 16.
// Guarantees top seeds meet as late as possible and top seeds receive first-round byes.
vector<int> standard_seed_order(int size)
{
    vector<int> order = {1, 2};
    while (int(order.size()) < size)
    {
        const int next_size = int(order.size()) * 2;
        vector<int> next;
        next.reserve(std::size_t(next_size));
        for (int seed : order)
        {
            next.push_back(seed);
            next.push_back(next_size + 1 - seed);
        }
        order = std::move(next);
    }
    return order;
}

int match_best_of(CupMatchFormat fmt, int round_index, int total_rounds, bool is_third_place)
{
    switch (fmt)
    {
    case CupMatchFormat::single:
        return 1;
    case CupMatchFormat::best_of_3:
        return 3;
    case CupMatchFormat::best_of_5:
        return 5;
    case CupMatchFormat::escalating:
        if (is_third_place)
            return 1;
        if (round_index >= total_rounds - 1)
            return 5; // Grand Final
        if (round_index == total_rounds - 2 && total_rounds >= 2)
            return 3; // Semifinals
        return 1;     // Earlier rounds
    }
    return 1;
}

int seed_of(const Session &s, Id id)
{
    const auto *m = s.member(id);
    return m ? m->seed : 999;
}

int avg_of(const Session &s, Id id)
{
    const auto *m = s.member(id);
    return m ? m->avg_accuracy() : 0;
}

// Propagate a completed match's winner (and loser for semifinal -> 3rd place playoff) forward.
void propagate_winner(Session &s, const BracketMatch &done)
{
    if (!done.completed || done.winner == 0 || done.is_third_place)
        return;

    const Id loser = (done.winner == done.player_a) ? done.player_b : done.player_a;
    if (loser != 0)
    {
        if (auto *lm = s.member(loser))
        {
            lm->eliminated = true;
            lm->eliminated_round = done.round_index + 1;
        }
    }

    // Semifinal losers feed into the optional 3rd-place playoff.
    if (s.config.third_place_playoff && s.bracket_rounds >= 2 &&
        done.round_index == s.bracket_rounds - 2 && loser != 0)
    {
        for (auto &m : s.matches)
        {
            if (m.is_third_place)
            {
                if (done.slot_index == 0)
                    m.player_a = loser;
                else
                    m.player_b = loser;
                break;
            }
        }
    }

    // Advance winner into the next round's parent match.
    const int next_r = done.round_index + 1;
    if (next_r >= s.bracket_rounds)
        return;
    const int parent_slot = done.slot_index / 2;
    const bool is_top = (done.slot_index % 2 == 0);
    for (auto &m : s.matches)
    {
        if (!m.is_third_place && m.round_index == next_r && m.slot_index == parent_slot)
        {
            if (is_top)
                m.player_a = done.winner;
            else
                m.player_b = done.winner;
            break;
        }
    }
}

void finalize_cup_standings(Session &s)
{
    const BracketMatch *final_m = nullptr;
    const BracketMatch *third_m = nullptr;
    for (const auto &m : s.matches)
    {
        if (m.is_third_place)
            third_m = &m;
        else if (m.round_index == s.bracket_rounds - 1)
            final_m = &m;
    }

    const Id champ_id = (final_m && final_m->completed) ? final_m->winner : 0;
    const Id runner_id =
        (final_m && final_m->completed)
            ? (final_m->winner == final_m->player_a ? final_m->player_b : final_m->player_a)
            : 0;
    const Id third_id = (third_m && third_m->completed) ? third_m->winner : 0;
    const Id fourth_id =
        (third_m && third_m->completed)
            ? (third_m->winner == third_m->player_a ? third_m->player_b : third_m->player_a)
            : 0;

    // Sort members: Champion (1), Runner-up (2), 3rd (3), 4th (4), then furthest round reached,
    // then average accuracy, then seed.
    vector<std::size_t> order(s.members.size());
    for (std::size_t i = 0; i < order.size(); ++i)
        order[i] = i;

    auto tier = [&](const Member &m) -> int
    {
        if (m.id == champ_id && champ_id != 0)
            return 1000;
        if (m.id == runner_id && runner_id != 0)
            return 900;
        if (m.id == third_id && third_id != 0)
            return 800;
        if (m.id == fourth_id && fourth_id != 0)
            return 750;
        if (!m.eliminated)
            return 700;
        return m.eliminated_round * 100;
    };

    std::sort(order.begin(), order.end(),
              [&](std::size_t a, std::size_t b)
              {
                  const auto &ma = s.members[a];
                  const auto &mb = s.members[b];
                  const int ta = tier(ma);
                  const int tb = tier(mb);
                  if (ta != tb)
                      return ta > tb;
                  if (ma.avg_accuracy() != mb.avg_accuracy())
                      return ma.avg_accuracy() > mb.avg_accuracy();
                  return ma.seed < mb.seed;
              });

    for (std::size_t i = 0; i < order.size(); ++i)
    {
        auto &m = s.members[order[i]];
        m.prev_rank = m.rank;
        m.rank = int(i) + 1;
        if (m.peak_rank == 0 || m.rank < m.peak_rank)
            m.peak_rank = m.rank;
        if (m.rank > m.low_rank)
            m.low_rank = m.rank;
    }

    s.winners.clear();
    if (champ_id != 0)
    {
        s.winners.push_back(champ_id);
        s.winner_explanation = "Won the GoldenNote Cup Grand Final";
    }
}

} // namespace

string cup_round_label(int round_index, int bracket_rounds, bool is_third_place)
{
    if (is_third_place)
        return "3rd Place Playoff";
    const int from_end = bracket_rounds - 1 - round_index;
    if (from_end <= 0)
        return "Grand Final";
    if (from_end == 1)
        return "Semifinals";
    if (from_end == 2)
        return "Quarterfinals";
    return "Round of 16";
}

bool generate_cup_bracket(Session &s, int available_mics)
{
    const int n = int(s.members.size());
    if (n < 2 || n > kMaxParticipants)
        return false;

    int bsize = 2;
    int rounds = 1;
    while (bsize < n)
    {
        bsize *= 2;
        ++rounds;
    }
    s.bracket_size = bsize;
    s.bracket_rounds = rounds;
    s.matches.clear();

    // Assign deterministic seeds (optionally shuffled using the persisted championship seed).
    vector<std::size_t> idx(static_cast<std::size_t>(n));
    for (int i = 0; i < n; ++i)
        idx[std::size_t(i)] = std::size_t(i);
    if (s.config.shuffled_seeding)
    {
        for (int i = n - 1; i > 0; --i)
        {
            const std::size_t j = s.random(std::uint32_t(i + 1));
            std::swap(idx[std::size_t(i)], idx[j]);
        }
    }
    vector<Id> seeded_ids(std::size_t(n), 0);
    for (int i = 0; i < n; ++i)
    {
        s.members[idx[std::size_t(i)]].seed = i + 1;
        s.members[idx[std::size_t(i)]].eliminated = false;
        s.members[idx[std::size_t(i)]].eliminated_round = 0;
        seeded_ids[std::size_t(i)] = s.members[idx[std::size_t(i)]].id;
    }

    const vector<int> slots = standard_seed_order(bsize);
    int next_id = 1;
    const bool seq_one_mic = (available_mics < 2);

    // Round 0 matches (with fair first-round byes for top seeds when n < bsize).
    const int r0_matches = bsize / 2;
    for (int i = 0; i < r0_matches; ++i)
    {
        BracketMatch m;
        m.id = next_id++;
        m.round_index = 0;
        m.slot_index = i;
        m.best_of = match_best_of(s.config.cup_format, 0, rounds, false);
        m.sequential_one_mic = seq_one_mic;
        const int sa = slots[std::size_t(i * 2)];
        const int sb = slots[std::size_t(i * 2 + 1)];
        m.player_a = (sa <= n) ? seeded_ids[std::size_t(sa - 1)] : 0;
        m.player_b = (sb <= n) ? seeded_ids[std::size_t(sb - 1)] : 0;
        if (m.player_a != 0 && m.player_b == 0)
        {
            m.is_bye = true;
            m.completed = true;
            m.winner = m.player_a;
            m.resolution_note = "First-round bye";
        }
        else if (m.player_b != 0 && m.player_a == 0)
        {
            m.is_bye = true;
            m.completed = true;
            m.winner = m.player_b;
            m.resolution_note = "First-round bye";
        }
        s.matches.push_back(std::move(m));
    }

    // Subsequent rounds up to the Grand Final.
    int count = r0_matches / 2;
    for (int r = 1; r < rounds; ++r)
    {
        for (int i = 0; i < count; ++i)
        {
            BracketMatch m;
            m.id = next_id++;
            m.round_index = r;
            m.slot_index = i;
            m.best_of = match_best_of(s.config.cup_format, r, rounds, false);
            m.sequential_one_mic = seq_one_mic;
            s.matches.push_back(std::move(m));
        }
        count /= 2;
    }

    // Optional 3rd-place playoff (only meaningful with >= 4 players, i.e., >= 2 rounds).
    if (s.config.third_place_playoff && n >= 4 && rounds >= 2)
    {
        BracketMatch third;
        third.id = next_id++;
        third.round_index = rounds - 1;
        third.slot_index = 1;
        third.is_third_place = true;
        third.best_of = match_best_of(s.config.cup_format, rounds - 1, rounds, true);
        third.sequential_one_mic = seq_one_mic;
        s.matches.push_back(std::move(third));
    }

    // Propagate all first-round byes into round 1 immediately.
    for (std::size_t i = 0; i < s.matches.size(); ++i)
    {
        if (s.matches[i].is_bye && s.matches[i].completed)
            propagate_winner(s, s.matches[i]);
    }

    if (auto *first = next_cup_match(s))
        s.current_match_id = first->id;
    else
        s.current_match_id = -1;

    finalize_cup_standings(s);
    return true;
}

BracketMatch *next_cup_match(Session &s)
{
    // Play normal rounds in order, then 3rd-place playoff before Grand Final for dramatic pacing.
    BracketMatch *grand_final = nullptr;
    BracketMatch *third_place = nullptr;
    for (auto &m : s.matches)
    {
        if (m.completed || m.player_a == 0 || m.player_b == 0)
            continue;
        if (m.is_third_place)
        {
            third_place = &m;
            continue;
        }
        if (m.round_index == s.bracket_rounds - 1)
        {
            grand_final = &m;
            continue;
        }
        return &m;
    }
    if (third_place)
        return third_place;
    return grand_final;
}

const BracketMatch *next_cup_match(const Session &s)
{
    const BracketMatch *grand_final = nullptr;
    const BracketMatch *third_place = nullptr;
    for (const auto &m : s.matches)
    {
        if (m.completed || m.player_a == 0 || m.player_b == 0)
            continue;
        if (m.is_third_place)
        {
            third_place = &m;
            continue;
        }
        if (m.round_index == s.bracket_rounds - 1)
        {
            grand_final = &m;
            continue;
        }
        return &m;
    }
    if (third_place)
        return third_place;
    return grand_final;
}

bool record_cup_song(Session &s, BracketMatch &m, int score_a, int score_b, bool &is_tiebreak)
{
    is_tiebreak = false;
    if (m.completed)
        return true;

    ++m.songs_played;
    m.score_sum_a += std::clamp(score_a, 0, 10000);
    m.score_sum_b += std::clamp(score_b, 0, 10000);

    const int diff = score_a - score_b;
    if (std::abs(diff) <= game::kTieMargin)
    {
        // Draw on this song: play a tiebreak up to kMaxTiebreaks, then deterministic fallback!
        if (m.tiebreaks_played < kMaxTiebreaks && s.config.tiebreak_rule == TiebreakRule::sing_off)
        {
            ++m.tiebreaks_played;
            is_tiebreak = true;
            m.resolution_note = "Tiebreak song #" + std::to_string(m.tiebreaks_played);
            return false;
        }
        // Deterministic fair fallback (NEVER random):
        // 1. Cumulative match score sum -> 2. Tournament average accuracy -> 3. Higher seed.
        if (m.score_sum_a != m.score_sum_b)
        {
            if (m.score_sum_a > m.score_sum_b)
                ++m.wins_a;
            else
                ++m.wins_b;
            m.resolution_note = "Resolved by cumulative match accuracy";
        }
        else if (avg_of(s, m.player_a) != avg_of(s, m.player_b))
        {
            if (avg_of(s, m.player_a) > avg_of(s, m.player_b))
                ++m.wins_a;
            else
                ++m.wins_b;
            m.resolution_note = "Resolved by tournament average accuracy";
        }
        else
        {
            if (seed_of(s, m.player_a) <= seed_of(s, m.player_b))
                ++m.wins_a;
            else
                ++m.wins_b;
            m.resolution_note = "Resolved by higher tournament seed";
        }
    }
    else if (diff > 0)
    {
        ++m.wins_a;
    }
    else
    {
        ++m.wins_b;
    }

    const int need = m.wins_needed();
    if (m.wins_a >= need || m.wins_b >= need)
    {
        m.completed = true;
        m.winner = (m.wins_a >= need) ? m.player_a : m.player_b;
        if (m.resolution_note.empty())
            m.resolution_note = std::to_string(m.wins_a) + " - " + std::to_string(m.wins_b);
        if (auto *wm = s.member(m.winner))
            ++wm->round_wins;
        propagate_winner(s, m);
        finalize_cup_standings(s);
        if (auto *nxt = next_cup_match(s))
            s.current_match_id = nxt->id;
        else
            s.current_match_id = -1;
        return true;
    }
    return false;
}

bool cup_withdraw(Session &s, Id participant_id)
{
    bool changed = false;
    if (auto *mem = s.member(participant_id))
    {
        mem->away = true;
        mem->eliminated = true;
    }
    // Award walkover in any active or upcoming match involving the withdrawn player.
    bool progress = true;
    while (progress)
    {
        progress = false;
        for (auto &m : s.matches)
        {
            if (m.completed)
                continue;
            if (m.player_a == participant_id && m.player_b != 0)
            {
                m.completed = true;
                m.winner = m.player_b;
                m.resolution_note = "Walkover (opponent withdrew)";
                propagate_winner(s, m);
                changed = true;
                progress = true;
            }
            else if (m.player_b == participant_id && m.player_a != 0)
            {
                m.completed = true;
                m.winner = m.player_a;
                m.resolution_note = "Walkover (opponent withdrew)";
                propagate_winner(s, m);
                changed = true;
                progress = true;
            }
        }
    }
    if (changed)
    {
        finalize_cup_standings(s);
        if (auto *nxt = next_cup_match(s))
            s.current_match_id = nxt->id;
        else
            s.current_match_id = -1;
    }
    return changed;
}

Id cup_runner_up(const Session &s)
{
    for (const auto &m : s.matches)
    {
        if (!m.is_third_place && m.round_index == s.bracket_rounds - 1 && m.completed)
            return m.winner == m.player_a ? m.player_b : m.player_a;
    }
    return 0;
}

Id cup_third_place(const Session &s)
{
    for (const auto &m : s.matches)
    {
        if (m.is_third_place && m.completed)
            return m.winner;
    }
    return 0;
}

} // namespace hui::app::champ
