// GoldenNote - Championship scoring normalization adapters and award computation.
// Copyright (C) 2026 GoldenNote contributors
// SPDX-License-Identifier: GPL-3.0-or-later

#include "app/championship_scoring.hpp"
#include "app/championship_league.hpp"

#include <algorithm>
#include <cmath>

namespace hui::app::champ
{

void normalize_round_scoring(const Session &s, const PlannedRound &plan,
                             vector<RoundPerformance> &perfs, coop::Rating coop_rating,
                             bool coop_primary_passed)
{
    if (perfs.empty())
        return;

    // Cooperative bonus rounds in Decathlon / Custom award a transparent shared bonus to all
    // participating singers without distorting competitive rankings.
    if (plan.is_coop_bonus || plan.type == RoundType::save_show ||
        plan.type == RoundType::perfect_harmony || plan.type == RoundType::relay_karaoke)
    {
        int shared_bonus_x10 = 0;
        if (coop_primary_passed)
        {
            switch (coop_rating)
            {
            case coop::Rating::goldennote:
                shared_bonus_x10 = 60; // +6.0 shared pts
                break;
            case coop::Rating::platinum:
                shared_bonus_x10 = 50; // +5.0 shared pts
                break;
            case coop::Rating::gold:
                shared_bonus_x10 = 40; // +4.0 shared pts
                break;
            case coop::Rating::silver:
                shared_bonus_x10 = 30; // +3.0 shared pts
                break;
            case coop::Rating::bronze:
                shared_bonus_x10 = 20; // +2.0 shared pts
                break;
            case coop::Rating::none:
                shared_bonus_x10 = 10; // +1.0 participation bonus
                break;
            }
        }
        const int weighted = (shared_bonus_x10 * std::clamp(plan.weight_pct, 50, 200) + 50) / 100;
        for (auto &p : perfs)
        {
            p.placement = 1;
            p.points_awarded_x10 = p.valid ? weighted : 0;
        }
        return;
    }

    // Competitive rounds: convert normalized 0..10000 accuracy into fair championship points.
    // Accounts for finale weight (bounded) and modifier difficulty bonus (transparent +10% on
    // Chaos / multi-modifier rounds while preserving relative placement order).
    int effective_weight = std::clamp(plan.weight_pct, 50, 250);
    if (plan.type == RoundType::chaos_challenge && !plan.is_finale)
        effective_weight = std::min(250, effective_weight + 10);

    const LeagueScoring mode =
        (s.config.format == Format::league) ? s.config.league_scoring : LeagueScoring::placement;
    score_league_round(perfs, mode, effective_weight);
}

vector<Award> compute_championship_awards(const Session &s)
{
    vector<Award> out;
    if (s.members.empty())
        return out;

    // 1. GoldenNote Champion (competitive winner or team)
    if (!s.config.cooperative && !s.winners.empty())
    {
        if (s.config.team_mode && s.winning_team >= 0 &&
            std::size_t(s.winning_team) < s.teams.size())
        {
            out.push_back({"champion", "GoldenNote Champions",
                           s.teams[std::size_t(s.winning_team)].name + " won the championship!", 0,
                           s.winning_team});
        }
        else
        {
            out.push_back({"champion", "GoldenNote Champion",
                           s.winners.size() == 1 ? "Crowned champion of the event!"
                                                 : "Shared the championship crown!",
                           s.winners.front(), -1});
        }
    }

    // 2. Unbeaten Champion (won every round/match played, >= 2 rounds)
    if (!s.config.cooperative && s.winners.size() == 1)
    {
        if (const auto *w = s.member(s.winners.front());
            w && w->rounds_played >= 2 && w->round_wins >= w->rounds_played)
        {
            out.push_back({"unbeaten", "Unbeaten Champion",
                           "Won every round played (" + std::to_string(w->round_wins) + "/" +
                               std::to_string(w->rounds_played) + ")!",
                           w->id, -1});
        }
    }

    // 3. Most Consistent (smallest spread between best and worst score, >= 2 rounds, avg >= 50%)
    {
        Id best_id = 0;
        int best_spread = 10001;
        for (const auto &m : s.members)
        {
            if (m.accuracy_count < 2 || m.avg_accuracy() < 5000)
                continue;
            const int spread = std::max(0, m.best_score - m.worst_score);
            if (spread < best_spread)
            {
                best_spread = spread;
                best_id = m.id;
            }
        }
        if (best_id != 0)
        {
            out.push_back(
                {"consistent", "Most Consistent",
                 "Steady vocals within a " + std::to_string(best_spread / 100) + "% range!",
                 best_id, -1});
        }
    }

    // 4. Comeback Star (largest climb from lowest rank to final rank, >= 2 places gained)
    {
        Id best_id = 0;
        int best_climb = 1;
        for (const auto &m : s.members)
        {
            if (m.low_rank > 0 && m.rank > 0)
            {
                const int climb = m.low_rank - m.rank;
                if (climb > best_climb)
                {
                    best_climb = climb;
                    best_id = m.id;
                }
            }
        }
        if (best_id != 0)
        {
            out.push_back({"comeback", "Comeback Star",
                           "Climbed " + std::to_string(best_climb) + " places in the standings!",
                           best_id, -1});
        }
    }

    // 5. Golden Note Collector (most golden notes hit, >= 3)
    {
        Id best_id = 0;
        int best_gold = 2;
        for (const auto &m : s.members)
        {
            if (m.golden_hits > best_gold)
            {
                best_gold = m.golden_hits;
                best_id = m.id;
            }
        }
        if (best_id != 0)
        {
            out.push_back({"golden_collector", "Golden Note Collector",
                           "Nailed " + std::to_string(best_gold) + " golden notes!", best_id, -1});
        }
    }

    // 6. Harmony Hero (most synchronized harmony intervals, >= 5)
    {
        Id best_id = 0;
        int best_sync = 4;
        for (const auto &m : s.members)
        {
            if (m.harmony_syncs > best_sync)
            {
                best_sync = m.harmony_syncs;
                best_id = m.id;
            }
        }
        if (best_id != 0)
        {
            out.push_back({"harmony_hero", "Harmony Hero",
                           "Synced " + std::to_string(best_sync) + " harmony passages!", best_id,
                           -1});
        }
    }

    // 7. Relay Specialist (most relay handovers, >= 2)
    {
        Id best_id = 0;
        int best_rel = 1;
        for (const auto &m : s.members)
        {
            if (m.relay_handovers > best_rel)
            {
                best_rel = m.relay_handovers;
                best_id = m.id;
            }
        }
        if (best_id != 0)
        {
            out.push_back({"relay_specialist", "Relay Specialist",
                           "Delivered " + std::to_string(best_rel) + " clean relay handovers!",
                           best_id, -1});
        }
    }

    // 8. Chaos Survivor (survived >= 1 Chaos challenge)
    {
        Id best_id = 0;
        int best_chaos = 0;
        for (const auto &m : s.members)
        {
            if (m.chaos_survived > best_chaos)
            {
                best_chaos = m.chaos_survived;
                best_id = m.id;
            }
        }
        if (best_id != 0)
        {
            out.push_back({"chaos_survivor", "Chaos Survivor",
                           "Thrived through " + std::to_string(best_chaos) + " Chaos round" +
                               (best_chaos > 1 ? "s" : "") + "!",
                           best_id, -1});
        }
    }

    // 9. Perfect Finish (scored >= 90% in the Grand Finale)
    if (!s.completed_rounds.empty())
    {
        const auto &last = s.completed_rounds.back();
        Id best_id = 0;
        int best_acc = 8999;
        for (const auto &p : last.performances)
        {
            if (p.valid && p.raw_accuracy > best_acc)
            {
                best_acc = p.raw_accuracy;
                best_id = p.id;
            }
        }
        if (best_id != 0)
        {
            out.push_back(
                {"perfect_finish", "Perfect Finish",
                 "Closed the finale with " + std::to_string(best_acc / 100) + "% accuracy!",
                 best_id, -1});
        }
    }

    // 10. Crowd Favourite (highest recorded applause, >= 2)
    {
        Id best_id = 0;
        int best_app = 1;
        for (const auto &m : s.members)
        {
            if (m.crowd_applause > best_app)
            {
                best_app = m.crowd_applause;
                best_id = m.id;
            }
        }
        if (best_id != 0)
        {
            out.push_back({"crowd_fav", "Crowd Favourite",
                           "Earned " + std::to_string(best_app) + " cheers from the room!", best_id,
                           -1});
        }
    }

    // 11. Team Player (cooperative campaign or team championship where everyone participated)
    if (s.config.cooperative || s.config.team_mode)
    {
        bool all_played = !s.members.empty();
        for (const auto &m : s.members)
            if (!m.away && m.rounds_played == 0)
                all_played = false;
        if (all_played && s.members.size() >= 2)
        {
            out.push_back({"team_player", "Team Player",
                           "Every member of the party contributed to the show!", 0, -1});
        }
    }

    return out;
}

} // namespace hui::app::champ
