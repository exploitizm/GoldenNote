// GoldenNote - World Tour cooperative 5-venue campaign engine.
// Copyright (C) 2026 GoldenNote contributors
// SPDX-License-Identifier: GPL-3.0-or-later

#include "app/championship_campaign.hpp"
#include "app/championship_planner.hpp"

#include <algorithm>

namespace hui::app::champ
{

const std::array<VenueDefinition, kWorldTourVenues> &world_tour_venues()
{
    static const std::array<VenueDefinition, kWorldTourVenues> kVenues = {{
        {0, "open_mic", "The Open Mic", "Small local venue", "Warm acoustic coffeehouse",
         "Kick off your tour in front of a friendly local crowd. Warm up your voices and earn your "
         "first headline encore!",
         "Complete both introductory performances with Crowd Energy above 0%",
         "Finish the headline song with at least a Gold cooperative rating", 2, 0xFF9E3DF5u,
         0xFFF5B73Du},
        {1, "neon_lounge", "Neon Lounge", "Vibrant nightclub", "Electric synth & laser lights",
         "The late-night crowd expects tight vocal synchronisation and steady pitch under the neon "
         "lights.",
         "Hit the venue's harmony and accuracy targets across both sets",
         "Achieve a Platinum rating or 75%+ simultaneous coverage", 2, 0xFF00D4FFu, 0xFFE040FBu},
        {2, "skyline_theatre", "Skyline Theatre", "Large theatre", "Grand velvet & gold stage",
         "A packed theatre demands seamless handovers and shared spotlight energy across every "
         "singer.",
         "Deliver clean microphone relays and keep the theatre roaring",
         "Complete every relay section without missing a handover", 3, 0xFF2EE68Au, 0xFFFFD166u},
        {3, "festival_grounds", "Festival Grounds", "Outdoor festival", "Sunset mainstage",
         "Wind, flashing lights, and surprise modifiers test your endurance in front of thousands "
         "of festival fans.",
         "Survive the modifier showcase and headline festival set",
         "Complete the Golden Fever & Chaos headline without an encore", 3, 0xFFFF6B35u,
         0xFF00E5FFu},
        {4, "goldennote_arena", "GoldenNote Arena", "Stadium finale", "Sold-out world stadium",
         "This is it — the sold-out stadium finale. Bring everything you've learned together for "
         "an unforgettable cooperative show!",
         "Conquer the three-song stadium encore finale together",
         "Earn a GoldenNote rating in the final stadium headline", 3, 0xFFFFD700u, 0xFFFF2E93u},
    }};
    return kVenues;
}

const VenueDefinition &venue_def(int index)
{
    const auto &v = world_tour_venues();
    return v[std::size_t(std::clamp(index, 0, kWorldTourVenues - 1))];
}

bool init_world_tour(Session &s, int available_mics)
{
    const int n = int(s.members.size());
    if (n < 1 || n > kMaxParticipants)
        return false;

    s.config.cooperative = true;
    s.venues.clear();
    s.plan.clear();
    s.active_venue = 0;

    const int base_diff = std::clamp(s.config.difficulty, 0, 3);
    const auto bit = [](mods::ModifierId id) -> std::uint32_t { return 1u << int(id); };

    int round_idx = 0;
    for (int vi = 0; vi < kWorldTourVenues; ++vi)
    {
        const auto &vd = venue_def(vi);
        VenueProgress vp;
        vp.venue_index = vi;
        vp.unlocked = (vi == 0);
        vp.songs_total = vd.song_count;
        s.venues.push_back(vp);

        const int venue_diff = std::clamp(base_diff + (vi >= 3 ? 1 : 0), 0, 3);
        for (int si = 0; si < vd.song_count; ++si)
        {
            PlannedRound pr;
            pr.index = round_idx++;
            pr.venue_index = vi;
            pr.difficulty = venue_diff;
            pr.is_headline = (si == vd.song_count - 1);
            pr.is_finale = (vi == kWorldTourVenues - 1 && pr.is_headline);
            pr.is_coop_bonus = true;
            pr.weight_pct = pr.is_finale ? 200 : (pr.is_headline ? 125 : 100);

            // Tailor each venue's song challenges to its theme.
            if (vi == 0)
            {
                // The Open Mic: introductory Save the Show + Relay (if 2+ singers)
                pr.type = (si == 0 || n < 2) ? RoundType::save_show : RoundType::relay_karaoke;
            }
            else if (vi == 1)
            {
                // Neon Lounge: Perfect Harmony (falls back cleanly on 1 mic!) + Save the Show
                pr.type = (si == 0) ? RoundType::perfect_harmony : RoundType::save_show;
                if (pr.is_headline)
                    pr.modifier_mask = bit(mods::ModifierId::combo_rush);
            }
            else if (vi == 2)
            {
                // Skyline Theatre: shared mic Relay Karaoke + Save the Show + Relay Headline
                pr.type = (si == 1) ? RoundType::save_show : RoundType::relay_karaoke;
                if (pr.is_headline)
                    pr.modifier_mask = bit(mods::ModifierId::golden_fever);
            }
            else if (vi == 3)
            {
                // Festival Grounds: Modifiers & endurance
                if (si == 0)
                {
                    pr.type = RoundType::save_show;
                    pr.modifier_mask = bit(mods::ModifierId::blind);
                }
                else if (si == 1)
                {
                    pr.type = RoundType::relay_karaoke;
                    pr.modifier_mask = bit(mods::ModifierId::golden_fever);
                }
                else
                {
                    pr.type = RoundType::save_show;
                    pr.modifier_mask = bit(mods::ModifierId::chaos);
                }
            }
            else
            {
                // GoldenNote Arena: Stadium finale
                if (si == 0)
                {
                    pr.type = RoundType::perfect_harmony;
                    pr.modifier_mask = bit(mods::ModifierId::golden_fever);
                }
                else if (si == 1)
                {
                    pr.type = RoundType::relay_karaoke;
                    pr.modifier_mask = bit(mods::ModifierId::combo_rush);
                }
                else
                {
                    pr.type = RoundType::save_show;
                    pr.modifier_mask = bit(mods::ModifierId::golden_fever);
                }
            }

            pr.game_mode = game_mode_for_round(pr.type);
            validate_or_substitute_round(pr, n, available_mics, false);
            pr.label = string(vd.name) + " — " +
                       (pr.is_headline ? "Headline Set" : ("Set " + std::to_string(si + 1)));
            s.plan.push_back(std::move(pr));
        }
    }
    return true;
}

void record_world_tour_song(Session &s, const PlannedRound &plan, coop::Rating rating,
                            int coop_score, bool primary_passed, bool bonus_done)
{
    if (plan.venue_index < 0 || std::size_t(plan.venue_index) >= s.venues.size())
        return;

    auto &vp = s.venues[std::size_t(plan.venue_index)];
    s.active_venue = plan.venue_index;

    if (coop_score > vp.best_score)
        vp.best_score = coop_score;
    if (int(rating) > int(vp.best_rating))
        vp.best_rating = rating;
    if (bonus_done)
        vp.bonus_objective_done = true;

    if (primary_passed)
    {
        vp.songs_done = std::min(vp.songs_total, vp.songs_done + 1);
        if (plan.is_headline || vp.songs_done >= vp.songs_total)
        {
            vp.completed = true;
            // Award 1..3 venue stars based on rating and bonus objective.
            int earned = 1;
            if (int(vp.best_rating) >= int(coop::Rating::gold) || vp.best_score >= 7000)
                earned = 2;
            if ((int(vp.best_rating) >= int(coop::Rating::platinum) || vp.best_score >= 8500) &&
                vp.bonus_objective_done)
                earned = 3;
            vp.stars = std::max(vp.stars, earned);
            // Unlock next venue.
            if (std::size_t(plan.venue_index + 1) < s.venues.size())
            {
                s.venues[std::size_t(plan.venue_index + 1)].unlocked = true;
                s.active_venue = plan.venue_index + 1;
            }
        }
    }
    else
    {
        ++vp.retries;
        ++s.total_retries;
    }

    s.tour_rating = compute_world_tour_rating(s);
}

bool retry_world_tour_venue(Session &s)
{
    if (s.config.format != Format::world_tour || s.active_venue < 0 ||
        std::size_t(s.active_venue) >= s.venues.size())
        return false;

    auto &vp = s.venues[std::size_t(s.active_venue)];
    vp.songs_done = 0;
    ++vp.retries;
    ++s.total_retries;
    s.heat_remaining.clear();
    s.heat_accumulated.clear();
    s.heat_duration_s = 0;
    s.heat_coop.reset();

    // Rewind current_round to the first song of active_venue.
    for (std::size_t i = 0; i < s.plan.size(); ++i)
    {
        if (s.plan[i].venue_index == s.active_venue)
        {
            s.current_round = int(i);
            break;
        }
    }
    return true;
}

bool assist_world_tour_venue(Session &s)
{
    if (s.config.format != Format::world_tour || s.active_venue < 0 ||
        std::size_t(s.active_venue) >= s.venues.size())
        return false;

    // Assisted progression is offered to prevent permanently blocking casual parties.
    auto &vp = s.venues[std::size_t(s.active_venue)];
    vp.completed = true;
    vp.assisted = true;
    vp.songs_done = vp.songs_total;
    vp.stars = std::max(vp.stars, 1);
    s.heat_remaining.clear();
    s.heat_accumulated.clear();
    s.heat_duration_s = 0;
    s.heat_coop.reset();

    if (std::size_t(s.active_venue + 1) < s.venues.size())
    {
        ++s.active_venue;
        s.venues[std::size_t(s.active_venue)].unlocked = true;
        for (std::size_t i = 0; i < s.plan.size(); ++i)
        {
            if (s.plan[i].venue_index == s.active_venue)
            {
                s.current_round = int(i);
                break;
            }
        }
    }
    else
    {
        s.current_round = int(s.plan.size());
    }
    s.tour_rating = compute_world_tour_rating(s);
    return true;
}

bool set_world_tour_difficulty(Session &s, int new_difficulty)
{
    if (s.config.format != Format::world_tour)
        return false;
    const int clamped = std::clamp(new_difficulty, 0, 3);
    if (clamped == s.config.difficulty)
        return false;
    s.config.difficulty = clamped;
    s.difficulty_changed = true;
    for (std::size_t i = std::size_t(std::max(0, s.current_round)); i < s.plan.size(); ++i)
    {
        const int vi = s.plan[i].venue_index;
        s.plan[i].difficulty = std::clamp(clamped + (vi >= 3 ? 1 : 0), 0, 3);
    }
    return true;
}

coop::Rating compute_world_tour_rating(const Session &s)
{
    int completed = 0;
    int stars = 0;
    int assisted = 0;
    for (const auto &v : s.venues)
    {
        if (v.completed)
            ++completed;
        stars += v.stars;
        if (v.assisted)
            ++assisted;
    }
    if (completed == 0)
        return coop::Rating::none;
    if (completed < kWorldTourVenues)
        return coop::Rating::bronze;
    if (stars >= 14 && assisted == 0)
        return coop::Rating::goldennote;
    if (stars >= 11 && assisted == 0)
        return coop::Rating::platinum;
    if (stars >= 8)
        return coop::Rating::gold;
    if (stars >= 6)
        return coop::Rating::silver;
    return coop::Rating::bronze;
}

} // namespace hui::app::champ
