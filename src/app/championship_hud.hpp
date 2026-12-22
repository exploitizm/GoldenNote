// GoldenNote - Compact in-song Championship HUD and procedural championship emblems.
// Copyright (C) 2026 GoldenNote contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// Obeys GoldenNote HUD priority order:
//   1. Lyrics  2. Pitch & notes  3. Active singer  4. Game HUD  5. Modifier HUD  6. Championship
// Never obscures lyrics or pitch bars; respects reduced-motion settings.

#pragma once

#include "app/championship.hpp"
#include "gfx/draw_list.hpp"
#include "ui/fonts.hpp"

#include <string>

namespace hui::app::party
{
struct State;
}

namespace hui::app::champ::hud
{
using gfx::Color;
using gfx::DrawList;
using gfx::Rect;

// Compact top-bar championship context pill rendered during active championship performances.
void draw_runtime_overlay(DrawList &list, const ui::Fonts &fonts, const party::State &party,
                          float anim_t, bool reduced);

// Original shape-drawn emblem for each championship format (Cup, League, Decathlon, World Tour,
// Custom) used on hub cards and headers.
void draw_format_emblem(DrawList &list, Format format, float cx, float cy, float radius,
                        Color accent, Color accent2, float anim_t, bool reduced);

// Original procedural stage illustration for each of the 5 World Tour venues.
void draw_venue_art(DrawList &list, int venue_index, Rect bounds, bool unlocked, bool completed,
                    float anim_t, bool reduced);

} // namespace hui::app::champ::hud
