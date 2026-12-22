// GoldenNote - Championship round planner (League, Party Decathlon, Custom, substitutions).
// Copyright (C) 2026 GoldenNote contributors
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

#include "app/championship.hpp"

namespace hui::app::champ
{

// Populate s.plan deterministically for League, Decathlon, or Custom formats.
bool plan_championship_rounds(Session &s, int available_mics);

// Validate an existing planned round against current participant & mic counts; if unavailable
// (e.g., mic disconnected before Perfect Harmony or Golden Duel), substitute a compatible round
// and record a human-readable explanation in round.substitution_note.
bool validate_or_substitute_round(PlannedRound &round, int participant_count, int available_mics,
                                  bool team_mode);

// Preview label for an upcoming round (never reveals Mystery Song title or artist).
string preview_round_label(const PlannedRound &round);

// Map a RoundType to its underlying game::Mode.
game::Mode game_mode_for_round(RoundType type);

} // namespace hui::app::champ
