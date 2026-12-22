// GoldenNote - Neon glow: the soft light and the bright outline of a focused element.
// Copyright (C) 2026 GoldenNote contributors
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

#include "gfx/draw_list.hpp"

namespace hui::ui
{

struct NeonGlowStyle
{
    float spread = 26.0f;    // how far the light reaches past the edge
    float intensity = 0.55f; // the light's opacity at full focus
    float outline = 3.0f;    // the tube along the edge; 0 for none
    float core = 0.9f;       // the tube's opacity at full focus
};

// Draws a neon outline around `r` with light spilling outward, faded by
// `amount` (0..1, usually an element's eased focus). Nothing is drawn at 0,
// so unfocused items carry no glow (docs/UI.md). The inside stays clear: draw
// it before or after the element's own body as the look needs.
void neon_glow(gfx::DrawList &list, const gfx::Rect &r, float radius, gfx::Color color,
               float amount, const NeonGlowStyle &style = {});

// A thin, always-on neon line around a panel (the "thin neon outlines on
// panels" of the design): an outline at `alpha` with a faint halo.
void neon_outline(gfx::DrawList &list, const gfx::Rect &r, float radius, gfx::Color color,
                  float alpha = 0.55f, float width = 2.0f);

} // namespace hui::ui
