// GoldenNote - Neon glow.
// Copyright (C) 2026 GoldenNote contributors
// SPDX-License-Identifier: GPL-3.0-or-later

#include "ui/components/neon_glow.hpp"

#include <algorithm>

namespace hui::ui
{

void neon_glow(gfx::DrawList &list, const gfx::Rect &r, float radius, gfx::Color color,
               float amount, const NeonGlowStyle &style)
{
    const float a = std::clamp(amount, 0.0f, 1.0f);
    if (a <= 0.001f)
        return;
    // Two layers of light: a wide faint one and a tight bright one, which is
    // what makes a tube read as lit rather than as a blurred border.
    if (style.spread > 0.0f && style.intensity > 0.0f)
    {
        list.glow(r, radius, style.spread, color.with_alpha(color.a * style.intensity * 0.6f * a));
        list.glow(r, radius, style.spread * 0.4f, color.with_alpha(color.a * style.intensity * a));
    }
    if (style.outline > 0.0f && style.core > 0.0f)
    {
        const float reach = style.outline * 0.5f;
        list.bordered_rect(r.inset(-reach), radius + reach, gfx::Color{0.0f, 0.0f, 0.0f, 0.0f},
                           style.outline, color.with_alpha(color.a * style.core * a));
    }
}

void neon_outline(gfx::DrawList &list, const gfx::Rect &r, float radius, gfx::Color color,
                  float alpha, float width)
{
    if (alpha <= 0.001f)
        return;
    list.glow(r, radius, 10.0f, color.with_alpha(color.a * alpha * 0.25f));
    list.bordered_rect(r, radius, gfx::Color{0.0f, 0.0f, 0.0f, 0.0f}, width,
                       color.with_alpha(color.a * alpha));
}

} // namespace hui::ui
