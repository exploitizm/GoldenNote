// GoldenNote - Reusable visual components for gameplay modifiers and Chaos Mode.
// Copyright (C) 2026 GoldenNote contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// Shape-drawn icons, active modifier badges, Chaos/Disappearing warnings, Golden Fever banner,
// Combo Rush meter, Sudden Death lives, Perfect counter, Memory Lane preview and Mystery reveal.
// Respects reduced-motion preferences and never obscures active lyrics unnecessarily.

#pragma once

#include "app/modifier_session.hpp"
#include "gfx/draw_list.hpp"
#include "ui/fonts.hpp"

#include <span>
#include <string>
#include <vector>

namespace hui::app::mods::hud
{
using gfx::Color;
using gfx::DrawList;
using gfx::Rect;

// Authoritative active singer mapping for the runtime modifier HUD.
// Decouples participant index (0..15) from physical microphone slot (0..3).
struct ActiveHudSlot
{
    std::size_t participant_index = 0;
    std::size_t mic_slot = 0;
    string name;
    Color ink = Color::rgb(0x3d8bff);
    int badge_number = 0;
};

Color accent_color(ModifierId id);
Color accent2_color(ModifierId id);

// Original shape-drawn icon for each modifier (no external textures).
void draw_icon(DrawList &list, ModifierId id, float cx, float cy, float size, Color ink, Color bg,
               float t = 0.0f, bool reduced = false);

// Compact badge strip of enabled modifiers.
void draw_badge_strip(DrawList &list, const ui::Fonts &fonts, const ModifierConfig &cfg, float cx,
                      float y, float max_w, bool reduced = false);

// Active challenge indicator / countdown pill (e.g., Golden Fever, Disappearing Notes, Chaos).
void draw_active_banner(DrawList &list, const ui::Fonts &fonts, const ScheduleWindow &win,
                        double song_t, float cx, float y, float t, bool reduced);

// Advance warning banner (e.g. "CHALLENGE INCOMING / BLIND KARAOKE / 3").
void draw_warning_banner(DrawList &list, const ui::Fonts &fonts, const ScheduleWindow &win,
                         double song_t, float cx, float y, bool reduced);

// Combo Rush meter for one singer (compact).
void draw_combo_meter(DrawList &list, const ui::Fonts &fonts, const PlayerModifierState &p, float x,
                      float y, bool reduced);

// Sudden Death lives row for one singer.
void draw_lives_row(DrawList &list, const ui::Fonts &fonts, const PlayerModifierState &p, float x,
                    float y, Color ink, bool reduced);

// Perfect or Nothing precision counter.
void draw_precision_badge(DrawList &list, const ui::Fonts &fonts, const PlayerModifierState &p,
                          float x, float y);

// Memory Lane preview card ("REMEMBER THIS LINE").
void draw_memory_preview(DrawList &list, const ui::Fonts &fonts, const string &line_text, float cx,
                         float y, float max_w, float progress);

// Overlay that draws all active runtime modifier HUD elements cleanly without overlap.
void draw_runtime_overlay(DrawList &list, const ui::Fonts &fonts, const ModifierSession &session,
                          std::span<const ActiveHudSlot> active_slots, double song_t, float anim_t,
                          bool reduced);
void draw_runtime_overlay(DrawList &list, const ui::Fonts &fonts, const ModifierSession &session,
                          double song_t, float anim_t, bool reduced);

// Mystery Song clue reveal overlay panel.
void draw_mystery_reveal(DrawList &list, const ui::Fonts &fonts,
                         const std::vector<MysteryClue> &clues, int revealed_count, int countdown_s,
                         const string &revealed_title, const string &revealed_artist, bool revealed,
                         float t, bool reduced);

} // namespace hui::app::mods::hud
