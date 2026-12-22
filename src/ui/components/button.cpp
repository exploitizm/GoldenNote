// ps5-homebrew-ui - Components: button faces.
// Copyright (C) 2026 BlackBearReloaded
// SPDX-License-Identifier: GPL-3.0-or-later

#include "ui/components/button.hpp"

#include "ui/components/overlay.hpp"

#include <algorithm>
#include <cmath>

namespace hui::ui
{

using gfx::Color;
using gfx::Rect;

namespace
{

ButtonKind kind_of(ButtonRole role)
{
    if (role == ButtonRole::secondary)
        return ButtonKind::secondary;
    return role == ButtonRole::ghost ? ButtonKind::ghost : ButtonKind::primary;
}

// The theme a role is drawn with: danger is the primary construction in the
// danger colour, so every surface style keeps working; a radius override
// becomes the theme's control radius.
Theme themed(const Theme &theme, ButtonRole role, float radius)
{
    Theme out = theme;
    if (role == ButtonRole::danger && theme.style == SurfaceStyle::sketch)
    {
        // On paper the main button is a pale wash under a coloured pen; a
        // destructive one is the same in red, or its pen would be white.
        const Color paper{theme.surface.r, theme.surface.g, theme.surface.b, 1.0f};
        out.primary = gfx::mix(paper, theme.danger, 0.2f);
        out.on_primary = gfx::mix(theme.danger, theme.text, 0.25f);
    }
    else if (role == ButtonRole::danger)
    {
        out.primary = theme.danger;
        out.on_primary = Painter::on(theme.danger);
    }
    if (radius >= 0.0f)
        out.radius = radius;
    return out;
}

// Mirrors Painter::button: where the content sits and what colour it has.
ButtonFace face_of(const Theme &theme, const Rect &r, ButtonRole role, const Look &look,
                   bool on_page)
{
    ButtonFace face;
    face.content = r;
    face.radius = std::min(theme.radius, std::min(r.w, r.h) * 0.5f);
    const float press = tween::clamp01(look.press);
    const Color page{theme.page.r, theme.page.g, theme.page.b, 1.0f};
    if (role == ButtonRole::ghost)
    {
        const bool plain = theme.style == SurfaceStyle::bevel || theme.style == SurfaceStyle::pixel;
        Color ink = theme.style == SurfaceStyle::sketch ? theme.on_primary : theme.primary;
        if (plain)
            ink = on_page && theme.page_text.a > 0.0f ? theme.page_text : theme.text;
        face.ink = ink.with_alpha(1.0f - 0.35f * press);
        face.fill = on_page ? page : opaque_over(page, theme.surface);
        return face;
    }
    switch (theme.style)
    {
    case SurfaceStyle::hard:
        face.content.x += theme.shadow_offset * press;
        face.content.y += theme.shadow_offset * press;
        break;
    case SurfaceStyle::bevel:
        if (press > 0.5f)
        {
            face.content.x += 2.0f;
            face.content.y += 2.0f;
        }
        break;
    case SurfaceStyle::sketch:
        face.content.y += 2.0f * press;
        break;
    default:
        break;
    }
    if (role == ButtonRole::secondary)
    {
        face.ink = theme.on_secondary;
        face.fill = opaque_over(page, theme.secondary);
    }
    else if (theme.style == SurfaceStyle::glow)
    {
        face.ink = theme.primary;
        face.fill = opaque_over(page, theme.surface);
    }
    else
    {
        face.ink = theme.on_primary;
        face.fill = opaque_over(page, theme.primary);
    }
    return face;
}

} // namespace

void draw_button_ring(Canvas &canvas, const Theme &theme, const Rect &r, ButtonRole role,
                      float amount, float radius, bool on_page)
{
    if (amount <= 0.01f)
        return;
    Theme local = themed(theme, role, radius);
    const ButtonFace face = face_of(local, r, role, Look{}, on_page);
    // A bevel's focus is a dotted line inside the control, in the theme's
    // focus colour. On a filled button it takes the label's colour instead,
    // or dark dots would sit on a dark fill.
    if (local.style == SurfaceStyle::bevel &&
        (role == ButtonRole::primary || role == ButtonRole::danger))
        local.focus = Color{face.ink.r, face.ink.g, face.ink.b, 1.0f};
    Painter paint(canvas.list, canvas.fonts, local, 0);
    if (role == ButtonRole::ghost && local.style == SurfaceStyle::hard)
    {
        // The hard ring also wraps a shadow, and a ghost has none.
        canvas.list.push_opacity(tween::clamp01(amount));
        paint.stroke(r.inset(-(local.border + 3.0f)), face.radius, local.border, local.focus);
        canvas.list.pop_opacity();
        return;
    }
    paint.focus_ring(r, face.radius, amount);
}

ButtonFace draw_button_face(Canvas &canvas, const Theme &theme, const Rect &r, ButtonRole role,
                            const Look &look, float radius, bool on_page)
{
    const Theme local = themed(theme, role, radius);
    // A ghost has no body, so there is nothing for glass to show through.
    Painter paint(canvas.list, canvas.fonts, local, role == ButtonRole::ghost ? 0 : canvas.glass);
    Look body = look;
    body.focus = 0.0f;
    paint.button(r, "", kind_of(role), body);
    draw_button_ring(canvas, theme, r, role, look.focus, radius, on_page);
    return face_of(local, r, role, look, on_page);
}

GlyphStyle glyph_style_on(const ButtonFace &face, bool tinted)
{
    if (!tinted)
        return GlyphStyle::mono(face.ink, face.ink.with_alpha(0.16f));
    // Painter::on is black for a light fill: that is a "light page".
    GlyphStyle style = Painter::on(face.fill).r < 0.5f ? GlyphStyle::light() : GlyphStyle::dark();
    style.label = face.ink;
    return style;
}

} // namespace hui::ui
