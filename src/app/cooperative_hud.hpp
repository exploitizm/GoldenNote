// GoldenNote - Visual HUD and lightweight concert/harmony/relay effects for cooperative modes.
// Copyright (C) 2026 GoldenNote contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// Obeys HUD priority order: never obscures lyrics, pitch bars, handover warnings, or errors.
// Respects reduced-motion preferences and avoids heavy particle allocations.

#pragma once

#include "app/cooperative.hpp"
#include "gfx/draw_list.hpp"
#include "ui/fonts.hpp"

#include <array>
#include <span>

namespace hui::app::coop::hud
{
using gfx::Color;
using gfx::DrawList;
using gfx::Rect;

// Draw the active cooperative gameplay HUD overlay.
void draw_runtime_overlay(DrawList &list, const ui::Fonts &fonts, const RuntimeSession &session,
                          std::span<const Color> singer_inks, double song_t, float anim_t,
                          bool reduced, bool show_crowd_effects = true);

// Draw a bounded performance curve graph (energy / harmony / relay progress 0..100) for results.
void draw_performance_graph(DrawList &list, const ui::Fonts &fonts, std::span<const int> curve,
                            Rect bounds, Color line_color, const string &title);

// Draw cooperative rating badge (Bronze / Silver / Gold / Platinum / GoldenNote).
void draw_rating_badge(DrawList &list, const ui::Fonts &fonts, Rating rating, float cx, float cy,
                       float anim_t, bool reduced);

} // namespace hui::app::coop::hud
