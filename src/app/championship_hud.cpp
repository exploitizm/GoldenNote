// GoldenNote - Compact in-song Championship HUD and procedural championship emblems.
// Copyright (C) 2026 GoldenNote contributors
// SPDX-License-Identifier: GPL-3.0-or-later

#include "app/championship_hud.hpp"
#include "app/championship_bracket.hpp"
#include "app/championship_campaign.hpp"
#include "app/championship_planner.hpp"
#include "app/party.hpp"
#include "app/theme.hpp"
#include "ui/widgets.hpp"

#include <algorithm>
#include <cmath>

namespace hui::app::champ::hud
{
namespace
{
Color argb_color(std::uint32_t c, float alpha = 1.0f)
{
    return Color::rgb(c & 0xFFFFFFu, alpha);
}
} // namespace

void draw_runtime_overlay(DrawList &list, const ui::Fonts &fonts, const party::State &party,
                          float anim_t, bool reduced)
{
    const auto &c = party.championship;
    if (!c.active())
        return;

    const auto &def = format_def(c.config.format);
    const Color accent = argb_color(def.accent);
    const Color bg = Color::rgb(0x0c0a18u, 0.84f);

    string title = c.config.name;
    string sub;
    if (c.config.format == Format::cup)
    {
        if (const auto *m = c.active_match())
        {
            title = cup_round_label(m->round_index, c.bracket_rounds, m->is_third_place);
            sub = party.name(m->player_a) + " " + std::to_string(m->wins_a) + " - " +
                  std::to_string(m->wins_b) + " " + party.name(m->player_b) + "  (Bo" +
                  std::to_string(m->best_of) + ")";
        }
    }
    else if (c.config.format == Format::world_tour)
    {
        const auto &vd = venue_def(c.active_venue);
        title = string("World Tour  ·  ") + vd.name;
        if (const auto *pr = c.active_plan())
            sub = pr->label;
    }
    else
    {
        const int total = std::max(1, int(c.plan.size()));
        title = c.config.name + "  ·  Round " + std::to_string(c.current_round + 1) + "/" +
                std::to_string(total);
        if (const auto *pr = c.active_plan())
            sub = preview_round_label(*pr);
    }

    // Compact top-center pill at y = 14..68 (safely above singer tracks, pitch lanes, and lyrics).
    const float pill_w = 560.0f;
    const float pill_h = 54.0f;
    const float pill_x = (1920.0f - pill_w) * 0.5f;
    const float pill_y = 14.0f;
    const Rect pill{pill_x, pill_y, pill_w, pill_h};

    const float pulse = reduced ? 0.85f : (0.72f + 0.25f * std::sin(anim_t * 3.0f));
    list.bordered_rect(pill, 16.0f, bg, 2.0f, accent.with_alpha(pulse));

    draw_format_emblem(list, c.config.format, pill_x + 28.0f, pill_y + pill_h * 0.5f, 15.0f, accent,
                       argb_color(def.accent2), anim_t, reduced);

    ui::text(list, fonts.semibold, title, pill_x + 54.0f, pill_y + 24.0f, 18.0f,
             Color::rgb(0xFFFFFFu));
    if (!sub.empty())
    {
        ui::text(list, fonts.regular, sub, pill_x + 54.0f, pill_y + 44.0f, 15.0f,
                 accent.with_alpha(0.95f));
    }
}

void draw_format_emblem(DrawList &list, Format format, float cx, float cy, float radius,
                        Color accent, Color accent2, float anim_t, bool reduced)
{
    const float bob = reduced ? 0.0f : std::sin(anim_t * 2.2f) * (radius * 0.06f);
    cy += bob;
    list.circle(cx, cy, radius, accent.with_alpha(0.18f));

    switch (format)
    {
    case Format::cup:
    {
        const float w = radius * 0.92f;
        const float h = radius * 0.80f;
        list.bordered_rect({cx - w * 0.78f, cy - h * 0.52f, w * 1.56f, h * 0.42f}, radius * 0.22f,
                           Color::rgb(0, 0.0f), std::max(2.0f, radius * 0.12f), accent2);
        list.rounded_rect({cx - w * 0.5f, cy - h * 0.65f, w, h * 0.72f}, radius * 0.28f, accent);
        list.rounded_rect({cx - radius * 0.14f, cy + h * 0.05f, radius * 0.28f, h * 0.45f}, 2.0f,
                          accent);
        list.rounded_rect({cx - w * 0.46f, cy + h * 0.45f, w * 0.92f, h * 0.22f}, 4.0f, accent2);
        break;
    }
    case Format::league:
    {
        list.bordered_rect(
            {cx - radius * 0.66f, cy - radius * 0.68f, radius * 1.32f, radius * 1.36f},
            radius * 0.35f, accent.with_alpha(0.28f), std::max(2.0f, radius * 0.11f), accent);
        list.rounded_rect(
            {cx - radius * 0.42f, cy + radius * 0.05f, radius * 0.24f, radius * 0.38f}, 3.0f,
            accent2);
        list.rounded_rect(
            {cx - radius * 0.12f, cy - radius * 0.28f, radius * 0.24f, radius * 0.71f}, 3.0f,
            accent);
        list.rounded_rect(
            {cx + radius * 0.18f, cy - radius * 0.05f, radius * 0.24f, radius * 0.48f}, 3.0f,
            accent2);
        break;
    }
    case Format::decathlon:
    {
        list.circle(cx, cy, radius * 0.76f, accent2.with_alpha(0.28f));
        list.star(cx, cy, radius * 0.76f, accent);
        list.circle(cx, cy, radius * 0.22f, Color::rgb(0xFFFFFFu));
        break;
    }
    case Format::world_tour:
    {
        list.circle(cx, cy, radius * 0.70f, accent.with_alpha(0.26f));
        list.ring(cx, cy, radius * 0.70f, std::max(2.0f, radius * 0.11f), accent);
        list.line(cx - radius * 0.66f, cy, cx + radius * 0.66f, cy, std::max(1.8f, radius * 0.09f),
                  accent2);
        list.line(cx, cy - radius * 0.66f, cx, cy + radius * 0.66f, std::max(1.8f, radius * 0.09f),
                  accent2);
        list.circle(cx + radius * 0.45f, cy - radius * 0.42f, radius * 0.18f,
                    Color::rgb(0xFFD700u));
        break;
    }
    case Format::custom:
    {
        for (int i = -1; i <= 1; ++i)
        {
            const float y = cy + float(i) * radius * 0.40f;
            list.line(cx - radius * 0.56f, y, cx + radius * 0.56f, y,
                      std::max(2.0f, radius * 0.12f), accent2);
            const float kx = cx + float(i == 0 ? 0.24f : (i < 0 ? -0.22f : -0.05f)) * radius;
            list.circle(kx, y, radius * 0.19f, accent);
        }
        break;
    }
    }
}

void draw_venue_art(DrawList &list, int venue_index, Rect bounds, bool unlocked, bool completed,
                    float anim_t, bool reduced)
{
    const auto &vd = venue_def(venue_index);
    const Color c1 = unlocked ? argb_color(vd.accent) : Color::rgb(0x4c485eu);
    const Color c2 = unlocked ? argb_color(vd.accent2) : Color::rgb(0x363244u);

    list.rounded_rect(bounds, 14.0f, Color::rgb(0x141126u, 0.94f));
    const Rect floor{bounds.x + 8.0f, bounds.y + bounds.h * 0.68f, bounds.w - 16.0f,
                     bounds.h * 0.26f};
    list.rounded_rect(floor, 8.0f, c1.with_alpha(unlocked ? 0.28f : 0.12f));

    const float sway = reduced ? 0.0f : std::sin(anim_t * 1.8f + float(venue_index)) * 14.0f;
    list.line(bounds.x + bounds.w * 0.22f, bounds.y + 8.0f, bounds.x + bounds.w * 0.42f + sway,
              floor.y + 8.0f, 10.0f, c1.with_alpha(0.24f));
    list.line(bounds.x + bounds.w * 0.78f, bounds.y + 8.0f, bounds.x + bounds.w * 0.58f - sway,
              floor.y + 8.0f, 10.0f, c2.with_alpha(0.24f));

    const float cx = bounds.x + bounds.w * 0.5f;
    const float stage_y = floor.y;
    if (venue_index == 0)
    {
        list.line(cx, stage_y + 6.0f, cx, stage_y - 34.0f, 3.5f, c2);
        list.circle(cx, stage_y - 38.0f, 7.0f, c1);
    }
    else if (venue_index == 1)
    {
        list.bordered_rect({cx - 38.0f, stage_y - 44.0f, 76.0f, 44.0f}, 22.0f, Color::rgb(0, 0.0f),
                           3.0f, c1);
        list.bordered_rect({cx - 24.0f, stage_y - 32.0f, 48.0f, 32.0f}, 16.0f, Color::rgb(0, 0.0f),
                           2.5f, c2);
    }
    else if (venue_index == 2)
    {
        list.rounded_rect({bounds.x + 18.0f, bounds.y + 16.0f, 12.0f, stage_y - bounds.y - 14.0f},
                          3.0f, c1);
        list.rounded_rect(
            {bounds.x + bounds.w - 30.0f, bounds.y + 16.0f, 12.0f, stage_y - bounds.y - 14.0f},
            3.0f, c1);
        list.rounded_rect({bounds.x + 16.0f, bounds.y + 12.0f, bounds.w - 32.0f, 14.0f}, 6.0f, c2);
    }
    else if (venue_index == 3)
    {
        list.circle(cx, stage_y - 26.0f, 22.0f, c1.with_alpha(0.55f));
        list.line(bounds.x + 24.0f, stage_y, bounds.x + 36.0f, bounds.y + 14.0f, 4.0f, c2);
        list.line(bounds.x + bounds.w - 24.0f, stage_y, bounds.x + bounds.w - 36.0f,
                  bounds.y + 14.0f, 4.0f, c2);
    }
    else
    {
        list.bordered_rect(
            {bounds.x + 14.0f, bounds.y + 14.0f, bounds.w - 28.0f, stage_y - bounds.y - 8.0f},
            20.0f, Color::rgb(0, 0.0f), 3.0f, c1);
        list.star(cx, stage_y - 28.0f, 18.0f, c1);
    }

    if (completed)
    {
        list.circle(bounds.x + bounds.w - 20.0f, bounds.y + 20.0f, 11.0f, Color::rgb(0x2EE68Au));
    }
}

} // namespace hui::app::champ::hud
