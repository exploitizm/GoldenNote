// GoldenNote - Party games: the pictures they share, drawn from shapes.
// Copyright (C) 2026 GoldenNote contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// No textures and nothing kept between frames: each call draws into the list it gets. Colour
// is never the only sign: singers have an icon, sides a place, the champion a crown.

#pragma once

#include "app/game.hpp"
#include "app/party.hpp"
#include "app/theme.hpp"
#include "gfx/draw_list.hpp"
#include "ui/fonts.hpp"

namespace hui::app::game::art
{
using gfx::Color;
using gfx::DrawList;
using gfx::Rect;

inline constexpr int kTeamColors = 6;
Color team_color(int color);
const char *team_color_name(int color);

// The colour for a singer among those on stage: their own, or a spare one when somebody before
// them has the same.
Color tint(const party::State &state, const vector<Id> &stage, Id id);
Color cast_tint(const party::State &state, const vector<Cast> &cast, Id id);
// A side of a duel, a team's colour in a battle.
Color side_tint(const party::State &state, const vector<Cast> &cast, int side);

// The icons singers choose in their profile.
void icon(DrawList &list, int kind, float cx, float cy, float size, Color ink, Color back);
void avatar(DrawList &list, const party::Player *player, float cx, float cy, float radius,
            Color ink, bool dim = false);
void crown(DrawList &list, float cx, float cy, float width, Color ink);
void microphone(DrawList &list, float cx, float cy, float height, Color ink, float angle = 0);
void heart(DrawList &list, float cx, float cy, float size, Color ink, bool full);
void lives(DrawList &list, float x, float cy, int left, int all, Color ink);
// The card's picture for each mode. `t` runs on; hold it still for reduced motion.
void mode(DrawList &list, Mode mode, const Rect &r, float t);
// Text that fits its width, on one line.
float label(DrawList &list, const ui::FontRef &font, const string &text, float x, float y,
            float size, float width, Color ink, gfx::Align align = gfx::Align::left);
// The rope between two sides: 1 is the left side pulling all the way.
void meter(DrawList &list, const Rect &r, float value, Color left, Color right, float glow);
// The advantage through a song, the left side above the middle.
void curve(DrawList &list, const Rect &r, const vector<int> &samples, Color left, Color right,
           float shown);
// At most 70 pieces, falling once. Nothing for reduced motion.
void confetti(DrawList &list, float seconds, Color accent, bool reduced);
// Slow light from behind a winner; still for reduced motion.
void rays(DrawList &list, float cx, float cy, float radius, float t, Color ink);
} // namespace hui::app::game::art
