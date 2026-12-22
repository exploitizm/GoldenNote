// ps5-homebrew-ui - Components: button faces, the body and focus ring of a button.
// Copyright (C) 2026 BlackBearReloaded
// SPDX-License-Identifier: GPL-3.0-or-later
//
// What a component builds its buttons from: the theme's own button body (a
// hard shadow it presses into, a bevel that swaps, a pen outline) with the
// content placed by the caller, so one button can hold an icon, a label and a
// controller glyph.

#pragma once

#include "ui/components/component.hpp"
#include "ui/glyphs.hpp"

#include <cstdint>

namespace hui::ui
{

// What a button is for. The first three are the painter's kinds; danger is
// the primary construction in the theme's danger colour.
enum class ButtonRole : std::uint8_t
{
    primary,
    secondary,
    ghost,
    danger,
};

// What draw_button_face leaves for the caller to fill in.
struct ButtonFace
{
    gfx::Rect content; // where the content sits (some themes move it when pressed)
    gfx::Color ink;    // the colour of text and icons on it
    gfx::Color fill;   // what is under them, made opaque (for picking a glyph style)
    float radius = 0.0f;
};

// The body of a button as the theme builds it, without a label, and the focus
// ring at look.focus. radius < 0 uses the theme's control radius. on_page
// says a ghost button sits on the page and not on a panel.
ButtonFace draw_button_face(Canvas &canvas, const Theme &theme, const gfx::Rect &r, ButtonRole role,
                            const Look &look, float radius = -1.0f, bool on_page = true);
// Only the focus ring of a button of that role, for components that draw one
// ring for several buttons. It differs from Painter::focus_ring in two
// places: a ghost button in a hard-shadow theme has no shadow to wrap, and
// the dotted ring of a bevel theme takes the label's colour on a filled button.
void draw_button_ring(Canvas &canvas, const Theme &theme, const gfx::Rect &r, ButtonRole role,
                      float amount, float radius = -1.0f, bool on_page = true);
// A controller glyph style that reads on a button face: the DualSense colours
// on a dark cap, or one colour (the ink) when tinted is false.
GlyphStyle glyph_style_on(const ButtonFace &face, bool tinted);

} // namespace hui::ui
