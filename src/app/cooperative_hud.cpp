// GoldenNote - Visual HUD and lightweight concert/harmony/relay effects for cooperative modes.
// Copyright (C) 2026 GoldenNote contributors
// SPDX-License-Identifier: GPL-3.0-or-later

#include "app/cooperative_hud.hpp"
#include "app/theme.hpp"
#include "ui/widgets.hpp"

#include <algorithm>
#include <cmath>

namespace hui::app::coop::hud
{
namespace
{
Color crowd_color(CrowdState st)
{
    switch (st)
    {
    case CrowdState::show_over:
    case CrowdState::critical:
        return Color::rgb(0xff406c);
    case CrowdState::losing:
        return Color::rgb(0xff8c42);
    case CrowdState::warming_up:
        return Color::rgb(0xd470ff);
    case CrowdState::loving_it:
        return Color::rgb(0xff4da6);
    case CrowdState::going_wild:
        return Color::rgb(0xffb830);
    case CrowdState::standing_ovation:
        return Color::rgb(0xffd00a);
    }
    return Color::rgb(0xff4da6);
}

Color rating_color(Rating r)
{
    switch (r)
    {
    case Rating::bronze:
        return Color::rgb(0xd48b54);
    case Rating::silver:
        return Color::rgb(0xd8e0ec);
    case Rating::gold:
        return Color::rgb(0xffd00a);
    case Rating::platinum:
        return Color::rgb(0x64f0ff);
    case Rating::goldennote:
        return Color::rgb(0xffe14d);
    case Rating::none:
        break;
    }
    return Color::rgb(0x9a82a6);
}

void draw_crowd_silhouettes(DrawList &list, float energy_pct, std::span<const Color> inks,
                            float anim_t, bool reduced)
{
    const auto &pal = karaoke_palette();
    const float excit = std::clamp(energy_pct / 100.0f, 0.0f, 1.0f);
    const Color sil = pal.background_bottom.with_alpha(0.32f + excit * 0.22f);
    // 16 lightweight silhouettes along the very bottom edge (below lyrics band, y ~ 1030..1080).
    for (int i = 0; i < 16; ++i)
    {
        const float cx = 90.0f + float(i) * 116.0f;
        const float phase = float(i) * 0.73f;
        const float bob =
            reduced ? 0.0f
                    : std::sin(anim_t * (2.5f + excit * 3.5f) + phase) * (4.0f + excit * 8.0f);
        const float base_y = 1074.0f - std::max(0.0f, bob);
        // Shoulders + head
        list.rounded_rect({cx - 26.0f, base_y - 26.0f, 52.0f, 34.0f}, 18.0f, sil);
        list.circle(cx, base_y - 38.0f, 14.0f, sil);
        // Glow sticks in singer colours when energy >= 50%
        if (energy_pct >= 50.0f && (i % 2 == 0))
        {
            const Color glow =
                inks.empty() ? Color::rgb(0xffd00a) : inks[std::size_t(i) % inks.size()];
            const float sway = reduced ? 0.0f : std::sin(anim_t * 4.0f + phase) * 10.0f;
            list.line(cx + 18.0f, base_y - 24.0f, cx + 22.0f + sway, base_y - 54.0f, 4.5f,
                      glow.with_alpha(0.65f));
        }
    }
    // Subtle gold celebration sparkles at standing ovation (bounded, zero allocations).
    if (energy_pct >= 99.0f && !reduced)
    {
        for (int i = 0; i < 8; ++i)
        {
            const float sx = 240.0f + float(i) * 205.0f;
            const float sy = 1015.0f - std::fabs(std::sin(anim_t * 3.0f + float(i))) * 32.0f;
            list.circle(sx, sy, 4.0f, Color::rgb(0xffd00a).with_alpha(0.75f));
        }
    }
}

} // namespace

void draw_runtime_overlay(DrawList &list, const ui::Fonts &fonts, const RuntimeSession &session,
                          std::span<const Color> singer_inks, double song_t, float anim_t,
                          bool reduced, bool show_crowd_effects)
{
    (void)song_t;
    if (!session.active())
        return;

    const auto &pal = karaoke_palette();
    const game::Mode mode = session.mode();

    if (mode == game::Mode::save_show)
    {
        const float energy = session.crowd_energy();
        const CrowdState st = session.crowd_state();
        const Color col = crowd_color(st);

        // Decorative concert crowd silhouettes along bottom edge (lowest priority,
        // non-obstructive).
        if (show_crowd_effects)
            draw_crowd_silhouettes(list, energy, singer_inks, anim_t, reduced);

        // Compact Crowd Energy meter at top center (below progress bar, clear of note track).
        const Rect bar_box{650.0f, 36.0f, 620.0f, 82.0f};
        list.bordered_rect(bar_box, 20.0f, pal.background_top.with_alpha(0.86f), 2.5f, col);

        ui::text(list, fonts.semibold, "CROWD ENERGY", bar_box.x + 22.0f, bar_box.y + 28.0f, 20.0f,
                 pal.text_muted, gfx::Align::left);
        ui::text(list, fonts.display, crowd_state_name(st), bar_box.cx(), bar_box.y + 28.0f, 20.0f,
                 col, gfx::Align::center);
        ui::text(list, fonts.display, std::to_string(int(std::lround(energy))) + "%",
                 bar_box.x + bar_box.w - 22.0f, bar_box.y + 30.0f, 24.0f, pal.text,
                 gfx::Align::right);

        // Energy progress bar.
        const Rect track{bar_box.x + 22.0f, bar_box.y + 48.0f, bar_box.w - 44.0f, 18.0f};
        list.rounded_rect(track, 9.0f, pal.panel_solid.with_alpha(0.70f));
        const float fill_w = track.w * std::clamp(energy / 100.0f, 0.0f, 1.0f);
        if (fill_w > 2.0f)
            list.gradient_rect({track.x, track.y, fill_w, track.h}, 9.0f, Color::rgb(0xff4da6),
                               col);

        // Song count + encore pill at top-right (compact).
        const string song_lbl = session.song_total() > 0
                                    ? ("Song " + std::to_string(session.song_number()) + " of " +
                                       std::to_string(session.song_total()))
                                    : ("Song " + std::to_string(session.song_number()));
        const string encore_lbl = session.encores_left() > 0
                                      ? ("Encore x" + std::to_string(session.encores_left()))
                                      : "No Encore";
        const Rect info_pill{1520.0f, 36.0f, 344.0f, 44.0f};
        list.bordered_rect(info_pill, 16.0f, pal.background_top.with_alpha(0.84f), 2.0f,
                           pal.gold.with_alpha(0.7f));
        ui::text(list, fonts.semibold, song_lbl + "  ·  " + encore_lbl, info_pill.cx(),
                 info_pill.y + 29.0f, 20.0f, pal.text, gfx::Align::center);
    }
    else if (mode == game::Mode::harmony)
    {
        const int pct = session.harmony_pct();
        const Color c1 = singer_inks.size() >= 1 ? singer_inks[0] : Color::rgb(0x18d1c9);
        const Color c2 = singer_inks.size() >= 2 ? singer_inks[1] : Color::rgb(0xb07bff);
        const Color accent = session.all_on_pitch() ? Color::rgb(0xffd00a) : Color::rgb(0x18d1c9);

        const Rect box{660.0f, 36.0f, 600.0f, 84.0f};
        list.bordered_rect(box, 20.0f, pal.background_top.with_alpha(0.86f), 2.5f, accent);
        ui::text(list, fonts.semibold, "PERFECT HARMONY", box.cx(), box.y + 26.0f, 20.0f,
                 pal.text_muted, gfx::Align::center);

        // Connected glowing singer nodes + alignment line.
        const float left_x = box.x + 48.0f;
        const float right_x = box.x + box.w - 48.0f;
        const float mid_y = box.y + 56.0f;
        const float align = std::clamp(float(pct) / 100.0f, 0.0f, 1.0f);
        const float amp = reduced ? 0.0f : (1.0f - align) * 8.0f;
        const float prev_x = left_x;
        (void)prev_x;
        // Draw wave segments from left_x to right_x.
        const int segs = 12;
        for (int i = 0; i < segs; ++i)
        {
            const float f0 = float(i) / float(segs);
            const float f1 = float(i + 1) / float(segs);
            const float x0 = left_x + (right_x - left_x) * f0;
            const float x1 = left_x + (right_x - left_x) * f1;
            const float y0 = mid_y + std::sin(f0 * 6.283f + anim_t * 3.0f) * amp;
            const float y1 = mid_y + std::sin(f1 * 6.283f + anim_t * 3.0f) * amp;
            list.line(x0, y0, x1, y1, 3.5f, accent.with_alpha(0.85f));
        }
        list.circle(left_x, mid_y, 12.0f, c1);
        list.circle(right_x, mid_y, 12.0f, c2);

        // Center percentage pill.
        const Rect pct_pill{box.cx() - 56.0f, mid_y - 18.0f, 112.0f, 36.0f};
        list.bordered_rect(pct_pill, 14.0f, pal.background_top.with_alpha(0.95f), 2.0f, accent);
        ui::text(list, fonts.display, std::to_string(pct) + "%", pct_pill.cx(), pct_pill.y + 26.0f,
                 24.0f, pal.text, gfx::Align::center);

        // Harmony streak badge on the right.
        if (session.harmony_streak() > 0)
        {
            const char *ms = session.harmony_milestone_label();
            const string lbl = std::to_string(session.harmony_streak()) + " IN SYNC" +
                               (ms[0] ? string(" · ") + ms : "");
            const Rect sp{1480.0f, 36.0f, 384.0f, 44.0f};
            list.bordered_rect(sp, 16.0f, pal.background_top.with_alpha(0.86f), 2.0f,
                               Color::rgb(0xffd00a));
            ui::text(list, fonts.display, lbl, sp.cx(), sp.y + 29.0f, 20.0f, Color::rgb(0xffd00a),
                     gfx::Align::center);
        }
    }
    else if (mode == game::Mode::relay)
    {
        const Color green = Color::rgb(0x3ddc84);
        const Rect box{650.0f, 36.0f, 620.0f, 82.0f};
        list.bordered_rect(box, 20.0f, pal.background_top.with_alpha(0.86f), 2.5f, green);
        ui::text(list, fonts.semibold, "RELAY TEAM SCORE", box.x + 22.0f, box.y + 28.0f, 20.0f,
                 pal.text_muted, gfx::Align::left);
        ui::text(list, fonts.display,
                 std::to_string(session.relay_score()) + " / " +
                     std::to_string(session.relay_target()),
                 box.x + box.w - 22.0f, box.y + 30.0f, 22.0f, pal.gold, gfx::Align::right);

        const Rect track{box.x + 22.0f, box.y + 48.0f, box.w - 44.0f, 16.0f};
        list.rounded_rect(track, 8.0f, pal.panel_solid.with_alpha(0.70f));
        const float ratio =
            session.relay_target() > 0
                ? std::clamp(float(session.relay_score()) / float(session.relay_target()), 0.0f,
                             1.0f)
                : 0.0f;
        if (track.w * ratio > 2.0f)
            list.gradient_rect({track.x, track.y, track.w * ratio, track.h}, 8.0f, green, pal.gold);

        // Streak & sections pill at top-right.
        const string sec_lbl = std::to_string(session.completed_sections()) + "/" +
                               std::to_string(session.total_sections()) + " sections";
        const string str_lbl = session.relay_streak() > 0
                                   ? (std::to_string(session.relay_streak()) + " streak")
                                   : "Relay";
        const Rect rp{1520.0f, 36.0f, 344.0f, 44.0f};
        list.bordered_rect(rp, 16.0f, pal.background_top.with_alpha(0.84f), 2.0f, green);
        ui::text(list, fonts.semibold, sec_lbl + "  ·  " + str_lbl, rp.cx(), rp.y + 29.0f, 20.0f,
                 pal.text, gfx::Align::center);
    }

    // Concise feedback banner (Comeback / Encore / Standing Ovation / Team Recovery).
    if (!session.feedback_banner().empty() && session.feedback_timer() > 0.0f)
    {
        const Rect b{680.0f, 128.0f, 560.0f, 52.0f};
        list.bordered_rect(b, 20.0f, pal.background_top.with_alpha(0.92f), 2.5f, pal.gold);
        ui::text(list, fonts.display, session.feedback_banner(), b.cx(), b.y + 35.0f, 26.0f,
                 pal.gold, gfx::Align::center);
    }
}

void draw_performance_graph(DrawList &list, const ui::Fonts &fonts, std::span<const int> curve,
                            Rect bounds, Color line_color, const string &title)
{
    const auto &pal = karaoke_palette();
    list.bordered_rect(bounds, 20.0f, pal.panel_solid.with_alpha(0.75f), 2.0f,
                       line_color.with_alpha(0.55f));
    ui::text(list, fonts.semibold, title, bounds.x + 22.0f, bounds.y + 32.0f, 22.0f, pal.text_muted,
             gfx::Align::left);

    const Rect plot{bounds.x + 24.0f, bounds.y + 46.0f, bounds.w - 48.0f, bounds.h - 64.0f};
    // Subtle 50% guide line.
    list.line(plot.x, plot.cy(), plot.x + plot.w, plot.cy(), 1.5f,
              pal.text_muted.with_alpha(0.22f));
    if (curve.size() < 2)
        return;

    const float step = plot.w / float(curve.size() - 1);
    for (std::size_t i = 0; i + 1 < curve.size(); ++i)
    {
        const float x0 = plot.x + float(i) * step;
        const float x1 = plot.x + float(i + 1) * step;
        const float v0 = std::clamp(float(curve[i]) / 100.0f, 0.0f, 1.0f);
        const float v1 = std::clamp(float(curve[i + 1]) / 100.0f, 0.0f, 1.0f);
        const float y0 = plot.y + plot.h * (1.0f - v0);
        const float y1 = plot.y + plot.h * (1.0f - v1);
        list.line(x0, y0, x1, y1, 4.0f, line_color);
    }
}

void draw_rating_badge(DrawList &list, const ui::Fonts &fonts, Rating rating, float cx, float cy,
                       float anim_t, bool reduced)
{
    const auto &pal = karaoke_palette();
    const Color col = rating_color(rating);
    const float pulse = reduced ? 1.0f : (1.0f + 0.03f * std::sin(anim_t * 3.0f));
    const Rect pill{cx - 160.0f * pulse, cy - 34.0f, 320.0f * pulse, 68.0f};
    list.bordered_rect(pill, 34.0f, pal.background_top.with_alpha(0.92f), 3.0f, col);
    ui::text(list, fonts.display, ui::upper(rating_name(rating)), cx, cy + 12.0f, 34.0f, col,
             gfx::Align::center);
}

} // namespace hui::app::coop::hud
