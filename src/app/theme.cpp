// youtube-tv - The app's theme.
// Copyright (C) 2026 BlackBearReloaded
// SPDX-License-Identifier: GPL-3.0-or-later

#include "app/theme.hpp"

#include "ui/components/component.hpp"

#include <algorithm>

namespace hui::app
{

const KaraokePalette &karaoke_palette()
{
    static const KaraokePalette value{
        gfx::Color::rgb(0x310832),        // background_top
        gfx::Color::rgb(0x210523),        // background_bottom
        gfx::Color::rgb(0x48154b, 0.85f), // panel
        gfx::Color::rgb(0x48154b),        // panel_solid
        gfx::Color::rgb(0xffebc9),        // text
        gfx::Color::rgb(0xe1bbd6),        // text_muted
        gfx::Color::rgb(0xf4d5dc),        // text_quiet
        gfx::Color::rgb(0xffd00a),        // accent
        gfx::Color::rgb(0x18d1c9),        // accent2
        gfx::Color::rgb(0xffd00a),        // gold
        gfx::Color::rgb(0xff406c),        // coral
        gfx::Color::rgb(0x3d8bff),        // singer1
        gfx::Color::rgb(0xff3d5a),        // singer2
        gfx::Color::rgb(0xff5c5c),        // error
        gfx::Color::rgb(0xffb547),        // warning
        gfx::Color::rgb(0x310832),        // on_accent: plum ink on gold
    };
    return value;
}

gfx::Color singer_color(int singer)
{
    if (singer == 3)
        return gfx::Color::rgb(0x3ddc84);
    if (singer == 4)
        return gfx::Color::rgb(0xb07bff);
    return singer == 2 ? karaoke_palette().singer2 : karaoke_palette().singer1;
}

// The Disco palette, as plain data over the kit's theme shape.
const ui::Theme &karaoke_theme()
{
    static const ui::Theme value = []
    {
        const KaraokePalette &p = karaoke_palette();
        ui::Theme theme = ui::default_theme();
        theme.id = "disco";
        theme.name = "Disco";
        theme.family = "dark";
        theme.summary = "GoldenNote Disco with gold, cream and turquoise on plum";
        theme.dark = true;
        theme.page = p.background_top;
        theme.page_text = p.text;
        theme.page_text_muted = p.text_muted;
        theme.surface = p.panel_solid;
        theme.surface_high = gfx::Color::rgb(0x602052);
        theme.text = p.text;
        theme.text_muted = p.text_muted;
        theme.primary = p.accent;
        theme.on_primary = p.on_accent;
        theme.secondary = gfx::Color::rgb(0x602052);
        theme.on_secondary = p.text;
        theme.accent = p.accent;
        theme.outline = gfx::Color::rgb(0xa95379);
        theme.focus = p.accent;
        theme.shadow = p.coral;
        theme.shadow_offset = 10.0f;
        theme.light = gfx::Color::rgb(0xffffff, 0.08f);
        theme.danger = p.error;
        theme.success = gfx::Color::rgb(0x3ddc97);
        theme.warning = p.warning;
        theme.backdrop = {};
        theme.backdrop.mode = gfx::BackdropMode::none;
        theme.radius = 120.0f; // controls are pills
        theme.radius_card = 24.0f;
        theme.border = 2.0f;
        theme.style = ui::SurfaceStyle::hard;
        theme.corner = ui::Corner::round;
        theme.pill_chips = true;
        theme.omega = 16.0f;
        theme.damping = 1.0f;
        theme.sounds = audio::SoundSet::glass;
        return theme;
    }();
    return value;
}

void draw_stage(gfx::DrawList &list, std::uint32_t stage, bool home)
{
    const auto &p = karaoke_palette();
    const gfx::Rect page{0, 0, gfx::kVirtualWidth, gfx::kVirtualHeight};
    if (!stage)
    {
        list.gradient_rect(page, 0, p.background_top, p.background_bottom);
        return;
    }
    list.image(stage, page, gfx::kFullUv, gfx::Color::rgb(0xffffff));
    if (home)
        list.gradient_rect({0, 880, page.w, 200}, 0, p.background_bottom.with_alpha(0),
                           p.background_bottom);
    else
        list.rounded_rect(page, 0, p.background_top.with_alpha(.84f));
}

void draw_menu_button(gfx::DrawList &list, const ui::Fonts &fonts, const gfx::Rect &r,
                      std::string_view label, float focus, float text_size, bool scale_on_focus)
{
    const KaraokePalette &p = karaoke_palette();
    const ui::Theme &theme = karaoke_theme();
    const float a = std::clamp(focus, 0.0f, 1.0f);
    const float radius = r.h * 0.5f;
    if (scale_on_focus && a > 0.001f)
        list.push_transform(1.0f + 0.02f * a, r.cx(), r.cy(), 0.0f, -6.0f * a);
    ui::hard_shadow(list, r, radius, theme, a);
    list.rounded_rect(r, radius, gfx::mix(p.panel_solid.with_alpha(0.90f), p.accent, a));
    if (a < 0.99f)
        list.bordered_rect(r, radius, gfx::Color{0.0f, 0.0f, 0.0f, 0.0f}, 2.0f,
                           theme.outline.with_alpha(0.85f * (1.0f - a)));
    const gfx::Color ink = gfx::mix(p.text, p.on_accent, a);
    if (fonts.display.font != nullptr)
    {
        const std::string fitted =
            fonts.display.font->fit(label, text_size, std::max(40.0f, r.w - 48.0f));
        ui::text(list, fonts.display, fitted, r.cx(), r.cy() + text_size * 0.36f, text_size, ink,
                 gfx::Align::center);
    }
    if (scale_on_focus && a > 0.001f)
        list.pop_transform();
}

} // namespace hui::app
