// youtube-tv - The app's one theme: GoldenNote's Disco palette as plain data.
// Copyright (C) 2026 BlackBearReloaded
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

#include "gfx/draw_list.hpp"
#include "ui/fonts.hpp"
#include "ui/theme.hpp"

#include <string_view>

namespace hui::app
{

// The palette's named roles (docs/UI.md, "Disco"). Screens
// read colours from here or from karaoke_theme(), never as loose hex values.
struct KaraokePalette
{
    gfx::Color background_top;    // #310832
    gfx::Color background_bottom; // #210523
    gfx::Color panel;             // #48154b at ~85 %
    gfx::Color panel_solid;       // the same without transparency (wells, plates)
    gfx::Color text;              // #ffebc9
    gfx::Color text_muted;        // #e1bbd6
    gfx::Color text_quiet;        // hints, the version line
    gfx::Color accent;            // gold: focus, primary actions
    gfx::Color accent2;           // turquoise: highlights, links
    gfx::Color gold;              // golden notes, stars
    gfx::Color coral;             // raised controls and cover art
    gfx::Color singer1;           // electric blue (the blue SingStar mic)
    gfx::Color singer2;           // hot red (the red SingStar mic)
    gfx::Color error;
    gfx::Color warning;
    gfx::Color on_accent; // text on a filled accent plate
};

const KaraokePalette &karaoke_palette();

// Singer 1 through 4 (1-based); anything else gets Singer 1's colour.
gfx::Color singer_color(int singer);

const ui::Theme &karaoke_theme();

// Full colour on Home, dimmed behind the other menus.
void draw_stage(gfx::DrawList &list, std::uint32_t stage, bool home);

// The shared pill menu button used across Home, Song setup, Results,
// Microphones, Calibration, Settings actions, Online and Pause.
void draw_menu_button(gfx::DrawList &list, const ui::Fonts &fonts, const gfx::Rect &r,
                      std::string_view label, float focus, float text_size = 36.0f,
                      bool scale_on_focus = true);

} // namespace hui::app
