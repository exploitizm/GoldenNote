// GoldenNote - Superstar League scoring, tie sharing, and standings engine.
// Copyright (C) 2026 GoldenNote contributors
// SPDX-License-Identifier: GPL-3.0-or-later

#include "app/championship_league.hpp"

#include <algorithm>
#include <cmath>

namespace hui::app::champ
{

int league_placement_points_x10(int rank_1based)
{
    static constexpr int kTable[8] = {120, 100, 80, 70, 60, 50, 40, 30};
    if (rank_1based <= 0)
        return 0;
    if (rank_1based <= 8)
        return kTable[rank_1based - 1];
    return 10; // 9th onward = 1.0 pt
}

void score_league_round(vector<RoundPerformance> &perfs, LeagueScoring scoring, int weight_pct)
{
    if (perfs.empty())
        return;

    const int clamped_weight = std::clamp(weight_pct, 50, 300);

    // Collect indices of valid performances and sort descending by raw_accuracy.
    vector<std::size_t> order;
    order.reserve(perfs.size());
    for (std::size_t i = 0; i < perfs.size(); ++i)
    {
        perfs[i].placement = 0;
        perfs[i].points_awarded_x10 = 0;
        if (perfs[i].valid)
            order.push_back(i);
    }
    if (order.empty())
        return;

    std::stable_sort(order.begin(), order.end(), [&](std::size_t a, std::size_t b)
                     { return perfs[a].raw_accuracy > perfs[b].raw_accuracy; });

    // Group tied performances (within game::kTieMargin = 10 accuracy points).
    std::size_t i = 0;
    while (i < order.size())
    {
        std::size_t j = i + 1;
        const int anchor = perfs[order[i]].raw_accuracy;
        while (j < order.size() && (anchor - perfs[order[j]].raw_accuracy) <= game::kTieMargin)
            ++j;

        const int start_rank = int(i) + 1;
        const int tied_count = int(j - i);

        if (scoring == LeagueScoring::placement)
        {
            // Sum placement points for occupied ranks [start_rank .. start_rank + tied_count - 1]
            // and divide evenly using deterministic rounded integer arithmetic (in tenths).
            int sum_x10 = 0;
            for (int r = start_rank; r < start_rank + tied_count; ++r)
                sum_x10 += league_placement_points_x10(r);
            const int shared_x10 = (sum_x10 + tied_count / 2) / tied_count;
            const int weighted_x10 = (shared_x10 * clamped_weight + 50) / 100;
            for (std::size_t k = i; k < j; ++k)
            {
                perfs[order[k]].placement = start_rank;
                perfs[order[k]].points_awarded_x10 = weighted_x10;
            }
        }
        else
        {
            // Accuracy-based scoring: 0..10000 -> 0..100.0 points (0..1000 x10), scaled by weight.
            for (std::size_t k = i; k < j; ++k)
            {
                const int acc = std::clamp(perfs[order[k]].raw_accuracy, 0, 10000);
                const int base_x10 = (acc + 5) / 10; // 10000 -> 1000 (100.0 pts)
                const int weighted_x10 = (base_x10 * clamped_weight + 50) / 100;
                perfs[order[k]].placement = start_rank;
                perfs[order[k]].points_awarded_x10 = weighted_x10;
            }
        }
        i = j;
    }
}

void recompute_standings(Session &s)
{
    if (s.members.empty())
        return;

    // Recompute team totals from member totals if in team mode.
    if (s.config.team_mode && !s.teams.empty())
    {
        for (auto &t : s.teams)
            t.points_x10 = 0;
        for (const auto &m : s.members)
        {
            if (m.team >= 0 && std::size_t(m.team) < s.teams.size())
                s.teams[std::size_t(m.team)].points_x10 += m.points_x10;
        }
    }

    // Rank members by points_x10 desc, then round_wins desc, then avg_accuracy desc, then id asc.
    vector<std::size_t> order(s.members.size());
    for (std::size_t i = 0; i < order.size(); ++i)
        order[i] = i;

    std::sort(order.begin(), order.end(),
              [&](std::size_t a, std::size_t b)
              {
                  const auto &ma = s.members[a];
                  const auto &mb = s.members[b];
                  if (ma.points_x10 != mb.points_x10)
                      return ma.points_x10 > mb.points_x10;
                  if (ma.round_wins != mb.round_wins)
                      return ma.round_wins > mb.round_wins;
                  if (ma.avg_accuracy() != mb.avg_accuracy())
                      return ma.avg_accuracy() > mb.avg_accuracy();
                  return ma.id < mb.id;
              });

    for (std::size_t i = 0; i < order.size(); ++i)
    {
        auto &m = s.members[order[i]];
        m.prev_rank = m.rank;
        // Equal points + wins + avg accuracy share a rank.
        if (i > 0)
        {
            const auto &prev = s.members[order[i - 1]];
            if (m.points_x10 == prev.points_x10 && m.round_wins == prev.round_wins &&
                m.avg_accuracy() == prev.avg_accuracy())
            {
                m.rank = prev.rank;
            }
            else
            {
                m.rank = int(i) + 1;
            }
        }
        else
        {
            m.rank = 1;
        }
        if (m.peak_rank == 0 || m.rank < m.peak_rank)
            m.peak_rank = m.rank;
        if (m.rank > m.low_rank)
            m.low_rank = m.rank;
    }
}

int remaining_points_available_x10(const Session &s)
{
    int total_x10 = 0;
    const int base_top =
        (s.config.format == Format::league && s.config.league_scoring == LeagueScoring::accuracy)
            ? 1000
            : league_placement_points_x10(1);
    for (std::size_t i = std::size_t(std::max(0, s.current_round)); i < s.plan.size(); ++i)
    {
        const int w = std::clamp(s.plan[i].weight_pct, 50, 300);
        total_x10 += (base_top * w + 50) / 100;
    }
    return total_x10;
}

void determine_points_winners(Session &s)
{
    recompute_standings(s);
    s.winners.clear();
    s.winning_team = -1;

    if (s.config.team_mode && !s.teams.empty())
    {
        int best_pts = -1;
        int best_wins = -1;
        vector<int> top_teams;
        for (std::size_t ti = 0; ti < s.teams.size(); ++ti)
        {
            const auto &t = s.teams[ti];
            if (t.points_x10 > best_pts || (t.points_x10 == best_pts && t.round_wins > best_wins))
            {
                best_pts = t.points_x10;
                best_wins = t.round_wins;
                top_teams = {int(ti)};
            }
            else if (t.points_x10 == best_pts && t.round_wins == best_wins)
            {
                top_teams.push_back(int(ti));
            }
        }
        if (top_teams.size() == 1)
        {
            s.winning_team = top_teams.front();
            for (const auto &m : s.members)
                if (m.team == s.winning_team)
                    s.winners.push_back(m.id);
            s.winner_explanation = s.teams[std::size_t(s.winning_team)].name + " won with " +
                                   std::to_string(best_pts / 10) + "." +
                                   std::to_string(best_pts % 10) + " championship points";
        }
        else
        {
            for (int ti : top_teams)
                for (const auto &m : s.members)
                    if (m.team == ti)
                        s.winners.push_back(m.id);
            s.winner_explanation = "Teams finished tied on points and round victories";
        }
        return;
    }

    if (s.members.empty())
        return;

    int top_pts = -1;
    for (const auto &m : s.members)
        if (!m.away)
            top_pts = std::max(top_pts, m.points_x10);

    vector<const Member *> top;
    for (const auto &m : s.members)
        if (!m.away && m.points_x10 == top_pts)
            top.push_back(&m);

    if (top.size() == 1)
    {
        s.winners.push_back(top.front()->id);
        s.winner_explanation = "Finished 1st with " + std::to_string(top_pts / 10) + "." +
                               std::to_string(top_pts % 10) + " points";
        return;
    }

    if (s.config.tiebreak_rule == TiebreakRule::shared_title)
    {
        for (const auto *m : top)
            s.winners.push_back(m->id);
        s.winner_explanation = "Shared championship title on " + std::to_string(top_pts / 10) +
                               "." + std::to_string(top_pts % 10) + " points";
        return;
    }

    // Deterministic tiebreak: round wins -> average accuracy -> shared if identical.
    int best_wins = -1;
    for (const auto *m : top)
        best_wins = std::max(best_wins, m->round_wins);
    vector<const Member *> by_wins;
    for (const auto *m : top)
        if (m->round_wins == best_wins)
            by_wins.push_back(m);

    if (by_wins.size() == 1)
    {
        s.winners.push_back(by_wins.front()->id);
        s.winner_explanation =
            "Tied on points; won tiebreak on round victories (" + std::to_string(best_wins) + ")";
        return;
    }

    int best_avg = -1;
    for (const auto *m : by_wins)
        best_avg = std::max(best_avg, m->avg_accuracy());
    for (const auto *m : by_wins)
        if (m->avg_accuracy() == best_avg)
            s.winners.push_back(m->id);

    if (s.winners.size() == 1)
    {
        s.winner_explanation = "Tied on points and wins; won tiebreak on average accuracy (" +
                               std::to_string(best_avg / 100) + "%)";
    }
    else
    {
        s.winner_explanation =
            "Shared championship title after identical points, wins, and accuracy";
    }
}

} // namespace hui::app::champ
