// GoldenNote - Superstar League scoring, tie sharing, and standings engine.
// Copyright (C) 2026 GoldenNote contributors
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

#include "app/championship.hpp"

namespace hui::app::champ
{

// Placement points * 10 for 1-based rank (1st=120, 2nd=100, 3rd=80, 4th=70, 5th=60,
// 6th=50, 7th=40, 8th=30, 9th+=10).
int league_placement_points_x10(int rank_1based);

// Compute points_awarded_x10 and placements for a round's performances using either
// placement-based scoring (with fair tie sharing) or accuracy-based scoring, scaled by
// weight_pct (100 = 1.0x, 200 = double-points finale).
void score_league_round(vector<RoundPerformance> &perfs, LeagueScoring scoring, int weight_pct);

// Update standings, ranks, previous ranks, movement deltas, and team totals.
void recompute_standings(Session &s);

// Maximum points available in remaining rounds (including finale multiplier).
int remaining_points_available_x10(const Session &s);

// Determine final championship winners and clear explanation string.
void determine_points_winners(Session &s);

} // namespace hui::app::champ
