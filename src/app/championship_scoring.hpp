// GoldenNote - Championship scoring normalization adapters and award computation.
// Copyright (C) 2026 GoldenNote contributors
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

#include "app/championship.hpp"

namespace hui::app::champ
{

// Convert mode-specific performances into fair, comparable championship points_x10 for a
// planned round (League, Decathlon, Custom). Accounts for cooperative bonus rounds,
// modifier difficulty, finale weighting, and equal participation fairness.
void normalize_round_scoring(const Session &s, const PlannedRound &plan,
                             vector<RoundPerformance> &perfs, coop::Rating coop_rating,
                             bool coop_primary_passed);

// Compute positive, statistics-backed championship awards for a completed session.
vector<Award> compute_championship_awards(const Session &s);

} // namespace hui::app::champ
