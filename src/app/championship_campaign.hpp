// GoldenNote - World Tour cooperative 5-venue campaign engine.
// Copyright (C) 2026 GoldenNote contributors
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

#include "app/championship.hpp"

namespace hui::app::champ
{

struct VenueDefinition
{
    int index;
    const char *id;
    const char *name;
    const char *subtitle;
    const char *theme;
    const char *intro_text;
    const char *primary_objective;
    const char *bonus_objective;
    int song_count;
    std::uint32_t accent;
    std::uint32_t accent2;
};

const std::array<VenueDefinition, kWorldTourVenues> &world_tour_venues();
const VenueDefinition &venue_def(int index);

// Initialize World Tour venues and plan all venue song challenges (adapting to singer & mic
// counts so World Tour remains playable even with 1 microphone).
bool init_world_tour(Session &s, int available_mics);

// Record a completed song inside the active World Tour venue. Updates venue stars, completion,
// and unlocks the next venue when the headline performance succeeds.
void record_world_tour_song(Session &s, const PlannedRound &plan, coop::Rating rating,
                            int coop_score, bool primary_passed, bool bonus_done);

// Retry the current failed venue (records retry count transparently).
bool retry_world_tour_venue(Session &s);

// Assisted progression for Casual/Normal parties so they are never permanently blocked.
// Clearly marks the venue as assisted in campaign results.
bool assist_world_tour_venue(Session &s);

// Change World Tour difficulty mid-tour (flags difficulty_changed in campaign results).
bool set_world_tour_difficulty(Session &s, int new_difficulty);

// Compute overall World Tour rating from completed venues and stars.
coop::Rating compute_world_tour_rating(const Session &s);

} // namespace hui::app::champ
