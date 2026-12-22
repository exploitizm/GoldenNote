// GoldenNote - GoldenNote Cup knockout tournament bracket engine.
// Copyright (C) 2026 GoldenNote contributors
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

#include "app/championship.hpp"

namespace hui::app::champ
{

// Generate a complete knockout bracket for 2..16 participants with fair first-round byes,
// deterministic or seeded-shuffled seeding, configurable match lengths, and optional
// third-place playoff.
bool generate_cup_bracket(Session &s, int available_mics);

// Return the next playable uncompleted match (or nullptr if bracket is complete).
BracketMatch *next_cup_match(Session &s);
const BracketMatch *next_cup_match(const Session &s);

// Record one song result for the active cup match. Respects game::kTieMargin (10 pts),
// handles deterministic tiebreaks up to kMaxTiebreaks, and advances winners to the next round.
// Returns true if the match itself finished; false if another song / tiebreak is needed.
bool record_cup_song(Session &s, BracketMatch &m, int score_a, int score_b, bool &is_tiebreak);

// Handle participant withdrawal in GoldenNote Cup (opponent wins by walkover).
bool cup_withdraw(Session &s, Id participant_id);

// Human-readable stage label for a bracket round (e.g. "Round of 16", "Quarterfinal",
// "Semifinal", "3rd Place Playoff", "Grand Final").
string cup_round_label(int round_index, int bracket_rounds, bool is_third_place = false);

// Return runner-up and third-place IDs (0 if none).
Id cup_runner_up(const Session &s);
Id cup_third_place(const Session &s);

} // namespace hui::app::champ
