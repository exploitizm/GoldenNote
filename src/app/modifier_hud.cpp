// GoldenNote - Reusable visual components for gameplay modifiers and Chaos Mode.
// Copyright (C) 2026 GoldenNote contributors
// SPDX-License-Identifier: GPL-3.0-or-later

#include "app/modifier_hud.hpp"
#include "app/theme.hpp"
#include "ui/widgets.hpp"

#include <algorithm>
#include <cmath>

namespace hui::app::mods::hud
{
namespace
{
Color from_rgba(std::uint32_t rgba)
{
    return Color::rgb(rgba >> 8, float(rgba & 0xffu) / 255.0f);
}

void draw_heart_shape(DrawList &list, float cx, float cy, float size, Color ink, bool full)
{
    const float r = size * 0.28f;
    const Color c = full ? ink : ink.with_alpha(0.28f);
    list.circle(cx - r * 0.85f, cy - r * 0.35f, r, c);
    list.circle(cx + r * 0.85f, cy - r * 0.35f, r, c);
    list.triangle({cx - size * 0.48f, cy - r * 0.1f, size * 0.96f, size * 0.62f}, c, 0.0f,
                  3.14159f);
}

string format_mult(int tenths)
{
    if (tenths % 10 == 0)
        return "x" + std::to_string(tenths / 10);
    return "x" + std::to_string(tenths / 10) + "." + std::to_string(tenths % 10);
}
} // namespace

Color accent_color(ModifierId id)
{
    return from_rgba(definition(id).accent);
}

Color accent2_color(ModifierId id)
{
    return from_rgba(definition(id).accent2);
}

void draw_icon(DrawList &list, ModifierId id, float cx, float cy, float size, Color ink, Color bg,
               float t, bool reduced)
{
    const float r = size * 0.48f;
    const float pulse = reduced ? 0.0f : std::sin(t * 2.5f) * 0.04f;
    const float s = r * (1.0f + pulse);
    list.circle(cx, cy, r, bg.with_alpha(0.85f));
    list.circle(cx, cy, r - 2.0f, ink.with_alpha(0.16f));

    switch (id)
    {
    case ModifierId::blind:
        // Three fading horizontal lyric bars
        for (int i = 0; i < 3; ++i)
        {
            const float alpha = 1.0f - float(i) * 0.32f;
            const float w = s * (1.15f - float(i) * 0.25f);
            list.rounded_rect({cx - w * 0.5f, cy - s * 0.38f + float(i) * s * 0.34f, w, s * 0.16f},
                              4.0f, ink.with_alpha(alpha));
        }
        break;
    case ModifierId::disappearing:
        // Fragmented note blocks
        list.rounded_rect({cx - s * 0.58f, cy - s * 0.28f, s * 0.42f, s * 0.22f}, 4.0f, ink);
        list.rounded_rect({cx - s * 0.04f, cy + s * 0.05f, s * 0.28f, s * 0.22f}, 4.0f,
                          ink.with_alpha(0.55f));
        list.rounded_rect({cx + s * 0.34f, cy - s * 0.18f, s * 0.22f, s * 0.22f}, 4.0f,
                          ink.with_alpha(0.28f));
        break;
    case ModifierId::sudden_death:
        // Heart with pulse line
        draw_heart_shape(list, cx, cy, s * 1.65f, ink, true);
        list.line(cx - s * 0.55f, cy, cx - s * 0.18f, cy, 2.5f, bg);
        list.line(cx - s * 0.18f, cy, cx - s * 0.04f, cy - s * 0.32f, 2.5f, bg);
        list.line(cx - s * 0.04f, cy - s * 0.32f, cx + s * 0.14f, cy + s * 0.26f, 2.5f, bg);
        list.line(cx + s * 0.14f, cy + s * 0.26f, cx + s * 0.26f, cy, 2.5f, bg);
        list.line(cx + s * 0.26f, cy, cx + s * 0.55f, cy, 2.5f, bg);
        break;
    case ModifierId::combo_rush:
        // Lightning bolt
        list.triangle({cx - s * 0.32f, cy - s * 0.62f, s * 0.68f, s * 0.68f}, ink, 0.0f, 0.2f);
        list.triangle({cx - s * 0.36f, cy - s * 0.06f, s * 0.68f, s * 0.68f}, ink, 0.0f, 3.34f);
        break;
    case ModifierId::mystery:
        // Question badge
        list.circle(cx, cy - s * 0.12f, s * 0.36f, ink.with_alpha(0.25f));
        list.rounded_rect({cx - s * 0.1f, cy - s * 0.5f, s * 0.2f, s * 0.56f}, 5.0f, ink);
        list.circle(cx, cy + s * 0.38f, s * 0.13f, ink);
        break;
    case ModifierId::golden_fever:
        // Glowing golden star/note cluster
        list.circle(cx, cy, s * 0.56f, ink.with_alpha(0.25f));
        list.circle(cx - s * 0.24f, cy + s * 0.22f, s * 0.24f, ink);
        list.rounded_rect({cx - s * 0.08f, cy - s * 0.5f, s * 0.14f, s * 0.72f}, 4.0f, ink);
        list.rounded_rect({cx - s * 0.08f, cy - s * 0.5f, s * 0.44f, s * 0.16f}, 4.0f, ink);
        break;
    case ModifierId::memory_lane:
        // Clock circle + hands
        list.bordered_rect({cx - s * 0.58f, cy - s * 0.58f, s * 1.16f, s * 1.16f}, s * 0.58f,
                           ink.with_alpha(0.14f), 3.0f, ink);
        list.line(cx, cy, cx, cy - s * 0.36f, 3.0f, ink);
        list.line(cx, cy, cx + s * 0.28f, cy + s * 0.16f, 3.0f, ink);
        break;
    case ModifierId::perfect:
        // Precision target rings
        list.bordered_rect({cx - s * 0.6f, cy - s * 0.6f, s * 1.2f, s * 1.2f}, s * 0.6f,
                           ink.with_alpha(0.08f), 2.5f, ink);
        list.bordered_rect({cx - s * 0.34f, cy - s * 0.34f, s * 0.68f, s * 0.68f}, s * 0.34f,
                           ink.with_alpha(0.12f), 2.5f, Color::rgb(0xffffff));
        list.circle(cx, cy, s * 0.14f, ink);
        break;
    case ModifierId::chaos:
        // Die with neon pips
        list.bordered_rect({cx - s * 0.54f, cy - s * 0.54f, s * 1.08f, s * 1.08f}, 10.0f,
                           bg.with_alpha(0.9f), 3.0f, ink);
        list.circle(cx - s * 0.24f, cy - s * 0.24f, s * 0.1f, ink);
        list.circle(cx + s * 0.24f, cy - s * 0.24f, s * 0.1f, accent2_color(id));
        list.circle(cx, cy, s * 0.1f, Color::rgb(0xffffff));
        list.circle(cx - s * 0.24f, cy + s * 0.24f, s * 0.1f, accent2_color(id));
        list.circle(cx + s * 0.24f, cy + s * 0.24f, s * 0.1f, ink);
        break;
    }
}

void draw_badge_strip(DrawList &list, const ui::Fonts &fonts, const ModifierConfig &cfg, float cx,
                      float y, float max_w, bool reduced)
{
    if (!cfg.any())
        return;
    const auto ids = cfg.active_ids();
    const float h = 42.0f;
    const float gap = 10.0f;
    std::vector<float> widths;
    float total_w = 0.0f;
    for (auto id : ids)
    {
        const float w =
            std::max(108.0f, fonts.semibold.measure(definition(id).short_name, 22) + 52.0f);
        widths.push_back(w);
        total_w += w + gap;
    }
    if (!widths.empty())
        total_w -= gap;
    const float scale = total_w > max_w ? max_w / total_w : 1.0f;
    float x = cx - (total_w * scale) * 0.5f;
    const auto &p = karaoke_palette();
    for (std::size_t i = 0; i < ids.size(); ++i)
    {
        const auto id = ids[i];
        const float w = widths[i] * scale;
        const Color acc = accent_color(id);
        list.bordered_rect({x, y, w, h}, h * 0.5f, p.background_top.with_alpha(0.86f), 2.0f, acc);
        draw_icon(list, id, x + 22.0f * scale, y + h * 0.5f, 28.0f * scale, acc,
                  p.background_bottom, 0.0f, reduced);
        ui::text(list, fonts.semibold, definition(id).short_name, x + 40.0f * scale, y + 29.0f,
                 22.0f * scale, p.text, gfx::Align::left);
        x += w + gap * scale;
    }
}

void draw_active_banner(DrawList &list, const ui::Fonts &fonts, const ScheduleWindow &win,
                        double song_t, float cx, float y, float t, bool reduced)
{
    const auto &p = karaoke_palette();
    const Color acc = accent_color(win.id);
    const int rem = std::max(0, int(std::ceil(win.end_s - song_t)));
    const float span = std::max(0.1f, float(win.end_s - win.start_s));
    const float prog = std::clamp(float((win.end_s - song_t) / span), 0.0f, 1.0f);
    const float pulse = reduced ? 0.0f : (0.04f * std::sin(t * 5.0f));
    const Rect box{cx - 210.0f, y, 420.0f, 54.0f};
    list.bordered_rect(box, 27.0f, p.background_top.with_alpha(0.88f), 2.5f + pulse * 10.0f, acc);
    // Remaining duration bar along the bottom inside the pill.
    list.rounded_rect({box.x + 24.0f, box.y + box.h - 9.0f, (box.w - 48.0f) * prog, 4.0f}, 2.0f,
                      acc);
    draw_icon(list, win.id, box.x + 34.0f, box.cy() - 2.0f, 34.0f, acc, p.background_bottom, t,
              reduced);
    const string label = (win.is_final ? "FINAL · " : "") + ui::upper(definition(win.id).name);
    ui::text(list, fonts.display, label, box.x + 62.0f, box.y + 33.0f, 24.0f, acc,
             gfx::Align::left);
    ui::text(list, fonts.display, std::to_string(rem) + "s", box.x + box.w - 22.0f, box.y + 33.0f,
             24.0f, p.text, gfx::Align::right);
}

void draw_warning_banner(DrawList &list, const ui::Fonts &fonts, const ScheduleWindow &win,
                         double song_t, float cx, float y, bool reduced)
{
    const auto &p = karaoke_palette();
    const Color acc = accent_color(win.id);
    const int countdown = std::max(1, int(std::ceil(win.start_s - song_t)));
    const Rect box{cx - 280.0f, y, 560.0f, 118.0f};
    const float border = reduced ? 3.0f : 4.0f;
    list.bordered_rect(box, 28.0f, p.background_top.with_alpha(0.94f), border, acc);
    const string top_line =
        win.id == ModifierId::disappearing ? "WATCH THE MELODY" : "CHALLENGE INCOMING";
    ui::text(list, fonts.semibold, top_line, cx, box.y + 34.0f, 22.0f, p.text_muted,
             gfx::Align::center);
    ui::text(list, fonts.display, ui::upper(definition(win.id).name), cx, box.y + 74.0f, 38.0f, acc,
             gfx::Align::center);
    const string sub = win.id == ModifierId::disappearing
                           ? "Notes disappear in " + std::to_string(countdown) + "..."
                           : "Starting in " + std::to_string(countdown) + "...";
    ui::text(list, fonts.semibold, sub, cx, box.y + 104.0f, 22.0f, p.text, gfx::Align::center);
}

void draw_combo_meter(DrawList &list, const ui::Fonts &fonts, const PlayerModifierState &p, float x,
                      float y, bool reduced)
{
    const auto &pal = karaoke_palette();
    const Color acc = accent_color(ModifierId::combo_rush);
    const Rect box{x, y, 220.0f, 76.0f};
    list.bordered_rect(box, 18.0f, pal.background_top.with_alpha(0.84f), 2.0f,
                       p.milestone_timer > 0.0f && !reduced ? pal.gold : acc.with_alpha(0.75f));
    ui::text(list, fonts.display, std::to_string(p.combo) + " COMBO", box.x + 16.0f, box.y + 30.0f,
             24.0f, pal.text, gfx::Align::left);
    ui::text(list, fonts.display, format_mult(p.multiplier_tenths()), box.x + box.w - 16.0f,
             box.y + 32.0f, 28.0f, acc, gfx::Align::right);
    const float bar_w = box.w - 32.0f;
    list.rounded_rect({box.x + 16.0f, box.y + 50.0f, bar_w, 10.0f}, 5.0f,
                      pal.text_muted.with_alpha(0.28f));
    list.rounded_rect({box.x + 16.0f, box.y + 50.0f, bar_w * p.next_tier_progress(), 10.0f}, 5.0f,
                      acc);
}

void draw_lives_row(DrawList &list, const ui::Fonts &fonts, const PlayerModifierState &p, float x,
                    float y, Color ink, bool reduced)
{
    const auto &pal = karaoke_palette();
    const Color red = accent_color(ModifierId::sudden_death);
    const float step = 30.0f;
    const float w = std::max(140.0f, float(p.max_lives) * step + 28.0f);
    const Rect box{x, y, w, 46.0f};
    const bool last_life = !p.eliminated && p.lives == 1;
    const Color border = p.eliminated ? pal.text_muted : (last_life && !reduced ? red : ink);
    list.bordered_rect(box, 16.0f, pal.background_top.with_alpha(0.84f), last_life ? 3.0f : 2.0f,
                       border.with_alpha(0.8f));
    if (p.eliminated)
    {
        ui::text(list, fonts.semibold, "OUT", box.cx(), box.y + 30.0f, 22.0f, red,
                 gfx::Align::center);
        return;
    }
    for (int i = 0; i < p.max_lives; ++i)
        draw_heart_shape(list, box.x + 24.0f + float(i) * step, box.cy() + 2.0f, 26.0f, red,
                         i < p.lives);
}

void draw_precision_badge(DrawList &list, const ui::Fonts &fonts, const PlayerModifierState &p,
                          float x, float y)
{
    const auto &pal = karaoke_palette();
    const Color pink = accent_color(ModifierId::perfect);
    const Rect box{x, y, 220.0f, 52.0f};
    list.bordered_rect(box, 16.0f, pal.background_top.with_alpha(0.84f), 2.0f, pink);
    const string s = "PERFECT " + std::to_string(p.perfect_notes) + "/" +
                     std::to_string(p.total_eligible_notes) + " · " +
                     std::to_string(p.perfect_pct()) + "%";
    ui::text(list, fonts.semibold, s, box.cx(), box.y + 34.0f, 20.0f, pal.text, gfx::Align::center);
}

void draw_memory_preview(DrawList &list, const ui::Fonts &fonts, const string &line_text, float cx,
                         float y, float max_w, float progress)
{
    const auto &pal = karaoke_palette();
    const Color blue = accent_color(ModifierId::memory_lane);
    const float w =
        std::min(max_w, std::max(440.0f, fonts.semibold.measure(line_text, 34) + 84.0f));
    const Rect box{cx - w * 0.5f, y, w, 92.0f};
    list.bordered_rect(box, 22.0f, pal.background_top.with_alpha(0.92f), 2.5f, blue);
    ui::text(list, fonts.semibold, "REMEMBER THIS LINE", cx, box.y + 28.0f, 20.0f, blue,
             gfx::Align::center);
    ui::text(list, fonts.semibold, line_text, cx, box.y + 68.0f, 32.0f, pal.text,
             gfx::Align::center);
    const float bar = box.w - 48.0f;
    list.rounded_rect(
        {box.x + 24.0f, box.y + box.h - 10.0f, bar * std::clamp(progress, 0.0f, 1.0f), 4.0f}, 2.0f,
        blue);
}

void draw_runtime_overlay(DrawList &list, const ui::Fonts &fonts, const ModifierSession &session,
                          std::span<const ActiveHudSlot> active_slots, double song_t, float anim_t,
                          bool reduced)
{
    if (!session.active())
        return;

    const auto &cfg = session.config();
    const auto &sched = session.schedule();
    const auto &pal = karaoke_palette();

    // Top-center warning takes priority over active banner.
    if (const auto *warn = sched.warning_window(song_t))
        draw_warning_banner(list, fonts, *warn, song_t, 960.0f, 150.0f, reduced);
    else if (const auto *act = sched.any_active_window(song_t))
        draw_active_banner(list, fonts, *act, song_t, 960.0f, 148.0f, anim_t, reduced);

    // Collect up to kMaxPlayers (4) currently performing participants, never 16 panels.
    std::vector<ActiveHudSlot> visible;
    visible.reserve(kMaxPlayers);
    for (const auto &entry : active_slots)
    {
        if (visible.size() >= kMaxPlayers)
            break;
        if (entry.participant_index >= session.participant_count())
            continue;
        if (!session.player(entry.participant_index).active)
            continue;
        visible.push_back(entry);
    }

    const bool show_sd = cfg.has(ModifierId::sudden_death);
    const bool show_combo =
        cfg.has(ModifierId::combo_rush) || sched.is_active(ModifierId::combo_rush, song_t);
    const bool show_perf =
        cfg.has(ModifierId::perfect) || sched.is_active(ModifierId::perfect, song_t);
    if (!show_sd && !show_combo && !show_perf)
        return;

    const float base_y = visible.size() > 2 ? 276.0f : 220.0f;
    for (std::size_t idx = 0; idx < visible.size(); ++idx)
    {
        const auto &entry = visible[idx];
        const auto &p = session.player(entry.participant_index);
        const float x = (idx % 2 == 0) ? 48.0f : 1652.0f;
        float y = base_y + float(idx / 2) * 184.0f;
        if (!entry.name.empty())
        {
            const Rect tag{x, y, 220.0f, 34.0f};
            list.bordered_rect(tag, 12.0f, pal.background_top.with_alpha(0.86f), 2.0f, entry.ink);
            list.circle(tag.x + 16.0f, tag.cy(), 6.0f, entry.ink);
            const string fitted = fonts.semibold.font
                                      ? fonts.semibold.font->fit(entry.name, 20.0f, tag.w - 36.0f)
                                      : entry.name;
            ui::text(list, fonts.semibold, fitted, tag.x + 28.0f, tag.y + 24.0f, 20.0f, pal.text,
                     gfx::Align::left);
            y += 40.0f;
        }
        if (show_sd)
        {
            draw_lives_row(list, fonts, p, x, y, entry.ink, reduced);
            y += 54.0f;
        }
        if (show_combo)
        {
            draw_combo_meter(list, fonts, p, x, y, reduced);
            y += 84.0f;
        }
        if (show_perf)
        {
            draw_precision_badge(list, fonts, p, x, y);
        }
    }
}

void draw_runtime_overlay(DrawList &list, const ui::Fonts &fonts, const ModifierSession &session,
                          double song_t, float anim_t, bool reduced)
{
    std::vector<ActiveHudSlot> fallback;
    const std::size_t n = std::min(session.participant_count(), kMaxPlayers);
    fallback.reserve(n);
    for (std::size_t i = 0; i < n; ++i)
        if (session.player(i).active)
            fallback.push_back(
                {i, session.participant_slot(i), "", singer_color(int(i) + 1), int(i) + 1});
    draw_runtime_overlay(list, fonts, session, fallback, song_t, anim_t, reduced);
}

void draw_mystery_reveal(DrawList &list, const ui::Fonts &fonts,
                         const std::vector<MysteryClue> &clues, int revealed_count, int countdown_s,
                         const string &revealed_title, const string &revealed_artist, bool revealed,
                         float t, bool reduced)
{
    const auto &pal = karaoke_palette();
    const Color violet = accent_color(ModifierId::mystery);
    const Rect box{480.0f, 180.0f, 960.0f, 700.0f};
    list.bordered_rect(box, 36.0f, pal.background_top.with_alpha(0.96f), 3.0f, violet);
    ui::text(list, fonts.display, "MYSTERY SONG", 960.0f, box.y + 72.0f, 46.0f, violet,
             gfx::Align::center);

    if (!revealed)
    {
        const float pulse = reduced ? 1.0f : (1.0f + 0.05f * std::sin(t * 3.0f));
        list.circle(960.0f, box.y + 180.0f, 64.0f * pulse, violet.with_alpha(0.22f));
        ui::text(list, fonts.display, "?", 960.0f, box.y + 212.0f, 96.0f, violet,
                 gfx::Align::center);

        float cy = box.y + 300.0f;
        const int shown = std::min<int>(int(clues.size()), std::max(0, revealed_count));
        for (int i = 0; i < shown; ++i)
        {
            const Rect row{600.0f, cy, 720.0f, 52.0f};
            list.rounded_rect(row, 14.0f, pal.panel_solid.with_alpha(0.65f));
            ui::text(list, fonts.semibold, clues[std::size_t(i)].label, row.x + 28.0f,
                     row.y + 34.0f, 26.0f, pal.text_muted, gfx::Align::left);
            ui::text(list, fonts.display, clues[std::size_t(i)].value, row.x + row.w - 28.0f,
                     row.y + 34.0f, 26.0f, pal.text, gfx::Align::right);
            cy += 62.0f;
        }

        const string cd =
            countdown_s > 0 ? "Reveal in " + std::to_string(countdown_s) + "..." : "Get ready!";
        ui::text(list, fonts.display, cd, 960.0f, box.y + box.h - 46.0f, 34.0f, pal.gold,
                 gfx::Align::center);
    }
    else
    {
        list.circle(960.0f, box.y + 220.0f, 78.0f, pal.gold.with_alpha(0.22f));
        draw_icon(list, ModifierId::mystery, 960.0f, box.y + 220.0f, 110.0f, pal.gold,
                  pal.background_bottom, t, reduced);
        ui::text(list, fonts.display, revealed_title, 960.0f, box.y + 390.0f, 52.0f, pal.text,
                 gfx::Align::center);
        ui::text(list, fonts.semibold, revealed_artist, 960.0f, box.y + 455.0f, 34.0f,
                 pal.text_muted, gfx::Align::center);
        ui::text(list, fonts.display, "LET'S SING!", 960.0f, box.y + box.h - 60.0f, 38.0f, violet,
                 gfx::Align::center);
    }
}

} // namespace hui::app::mods::hud
