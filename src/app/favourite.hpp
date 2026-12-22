// GoldenNote - Desktop input and song discovery.
// Copyright (C) 2026 GoldenNote contributors
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

#include "app/context.hpp"
#include "app/song_library.hpp"
#include "app/theme.hpp"
#include "ui/components/toast.hpp"
namespace hui::app
{
inline bool toggle_heart(Context &c, const std::string &id)
{
    if (!c.songs)
        return false;
    if (!c.songs->toggle_favourite(id))
    {
        c.toasts.push(ui::StatusKind::warning, "Could not save favourites");
        return false;
    }
    return true;
}
inline gfx::Rect heart(gfx::DrawList &list, const gfx::Rect &r, bool saved, bool hover)
{
    const auto &p = karaoke_palette();
    float x = r.x + 39, y = r.y + 38;
    list.circle(x, y, hover ? 30 : 26, p.background_top.with_alpha(.9f));
    auto ink = saved ? p.coral : p.text_muted;
    if (hover)
        list.ring(x, y, 28, 3, p.accent2);
    auto shape = [&](float s, gfx::Color color)
    {
        list.circle(x - 7 * s, y - 5 * s, 9 * s, color);
        list.circle(x + 7 * s, y - 5 * s, 9 * s, color);
        float pts[] = {x - 15 * s, y - s, x + 15 * s, y - s, x, y + 16 * s};
        list.polygon(pts, 3, color);
    };
    shape(1, ink);
    if (!saved)
        shape(.69f, p.background_top);
    return {x - 30, y - 30, 60, 60};
}
} // namespace hui::app
