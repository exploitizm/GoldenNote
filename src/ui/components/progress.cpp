// ps5-homebrew-ui - Components: ProgressBar.
// Copyright (C) 2026 BlackBearReloaded
// SPDX-License-Identifier: GPL-3.0-or-later

#include "ui/components/progress.hpp"

#include <algorithm>
#include <cmath>
#include <cstdio>

namespace hui::ui
{

using gfx::Color;
using gfx::Rect;

namespace
{

const Color kWhite{1.0f, 1.0f, 1.0f, 1.0f};

// A value should arrive a little slower than a focus ring does, and a level
// that overshoots its target would be a lie: both are bounded here.
void ease(tween::Bounce &value, float dt, const ComponentStyle &style)
{
    value.update(dt, std::min(style.omega() * 0.7f, 60.0f), std::max(style.damping(), 0.85f));
}

float fract(float value)
{
    return value - std::floor(value);
}

Color lighten(Color c, float amount)
{
    return gfx::mix(c, Color{1.0f, 1.0f, 1.0f, c.a}, amount);
}

Color darken(Color c, float amount)
{
    return gfx::mix(c, Color{0.0f, 0.0f, 0.0f, c.a}, amount);
}

// Themes whose wells have a thick frame: the fill sits inside it.
bool framed(const Theme &theme)
{
    return theme.style == SurfaceStyle::hard || theme.style == SurfaceStyle::bevel ||
           theme.style == SurfaceStyle::pixel;
}

float bar_radius(const Theme &theme, RadiusSource source, float custom, float height)
{
    // A bevelled well is always square; a round fill would not sit in it.
    if (theme.style == SurfaceStyle::bevel)
        return 0.0f;
    switch (source)
    {
    case RadiusSource::pill:
        return height * 0.5f;
    case RadiusSource::square:
        return 0.0f;
    case RadiusSource::custom:
        return std::min(custom, height * 0.5f);
    case RadiusSource::theme:
        break;
    }
    return std::min(theme.radius, height * 0.5f);
}

void draw_track(Painter &paint, TrackStyle track, const Rect &r, float radius)
{
    if (track == TrackStyle::well)
        paint.well(r, radius, paint.theme().surface_high);
    else if (track == TrackStyle::flat)
        paint.fill(r, radius, paint.theme().text_muted.with_alpha(0.2f));
}

float fill_inset(const Theme &theme, TrackStyle track)
{
    return track == TrackStyle::well && framed(theme) ? theme.border : 0.0f;
}

// The filled part of a bar, in the theme's material.
void draw_fill(Canvas &canvas, Painter &paint, const Rect &r, float radius, Color color)
{
    if (r.w < 1.0f || r.h < 1.0f)
        return;
    const Theme &theme = paint.theme();
    // A short fill keeps round ends by shrinking its radius with its width.
    const float corner = std::min(radius, std::min(r.w, r.h) * 0.5f);
    if (theme.style == SurfaceStyle::gloss)
    {
        canvas.list.gradient_rect(r, corner, lighten(color, 0.25f), darken(color, 0.15f));
        canvas.list.gradient_rect({r.x + 1.0f, r.y + 1.0f, r.w - 2.0f, r.h * 0.45f}, corner,
                                  theme.light.with_alpha(color.a),
                                  theme.light.with_alpha(0.1f * color.a));
        return;
    }
    if (theme.style == SurfaceStyle::glow)
        canvas.list.glow(r, corner, 12.0f, color.with_alpha(0.5f));
    paint.fill(r, corner, color);
}

float snap_or_set(tween::Bounce &spring, float value, bool snap)
{
    value = tween::clamp01(value);
    if (snap)
        spring.snap(value);
    else
        spring.target = value;
    return value;
}

} // namespace

Color status_color(const Theme &theme, Status status)
{
    switch (status)
    {
    case Status::primary:
        return theme.primary;
    case Status::accent:
        return theme.accent;
    case Status::success:
        return theme.success;
    case Status::warning:
        return theme.warning;
    case Status::danger:
        return theme.danger;
    case Status::neutral:
        break;
    }
    return theme.text_muted;
}

Color status_ink(const Theme &theme, Status status)
{
    if (status == Status::primary)
        return theme.on_primary;
    return Painter::on(status_color(theme, status));
}

void draw_sweep(gfx::DrawList &list, float cx, float half_width, float lo, float hi, float y,
                float height, Color color)
{
    if (half_width <= 0.0f)
        return;
    // Each half is a gradient; where the track cuts it, the alpha at the cut
    // is the one the uncut gradient would have had there.
    const auto piece = [&](float x0, float x1, float a0, float a1)
    {
        const float from = std::max(x0, lo);
        const float to = std::min(x1, hi);
        if (to - from < 0.5f)
            return;
        const float t0 = (from - x0) / (x1 - x0);
        const float t1 = (to - x0) / (x1 - x0);
        list.gradient_rect_h({from, y, to - from, height}, 0.0f,
                             color.with_alpha(tween::lerp(a0, a1, t0)),
                             color.with_alpha(tween::lerp(a0, a1, t1)));
    };
    piece(cx - half_width, cx, 0.0f, 1.0f);
    piece(cx, cx + half_width, 1.0f, 0.0f);
}

// ---- ProgressBar -----------------------------------------------------------

void ProgressBar::set_value(float value, bool snap)
{
    const float before = value_.target;
    const float now = snap_or_set(value_, value, snap);
    if (!snap && now >= 1.0f && before < 1.0f)
        flash_.trigger();
}

void ProgressBar::set_buffer(float value, bool snap)
{
    snap_or_set(buffer_, value, snap);
}

float ProgressBar::shown() const
{
    return tween::clamp01(value_.value);
}

void ProgressBar::update(float dt)
{
    ease(value_, dt, style);
    ease(buffer_, dt, style);
    flash_.update(dt, 2.6f);
    // Wrapped where every period divides it, so the travel never jumps.
    phase_ = std::fmod(phase_ + dt, 3600.0f);
}

void ProgressBar::draw(Canvas &canvas) const
{
    const Theme &theme = style.theme;
    gfx::DrawList &list = canvas.list;
    Painter paint(list, canvas.fonts, theme, canvas.glass);
    const float value = shown();
    const bool busy = style.mode == ProgressMode::indeterminate;
    const Color ink = style.color.a > 0.0f ? style.color : status_color(theme, style.status);
    const Color on_ink =
        style.color.a > 0.0f ? Painter::on(style.color) : status_ink(theme, style.status);

    char number[8] = "";
    if (style.percent && !busy)
        std::snprintf(number, sizeof(number), "%d%%", static_cast<int>(std::lround(value * 100)));

    const float size = style.text_size;
    Rect bar{bounds_.x, bounds_.cy() - style.height * 0.5f, bounds_.w, style.height};
    if (style.placement == LabelPlacement::above)
    {
        bar.y = bounds_.y + bounds_.h - style.height;
        const float baseline = bar.y - style.text_gap;
        float room = bounds_.w;
        if (number[0] != '\0')
            room -= paint.label(number, bounds_.x + bounds_.w, baseline, size, theme.text,
                                gfx::Align::right) +
                    16.0f;
        if (!label.empty())
            paint.label(fit_label(paint, label, size, std::max(room, 40.0f)), bounds_.x, baseline,
                        size, theme.text_muted);
    }
    else if (style.placement == LabelPlacement::right)
    {
        // The room is measured with the widest number, so the bar does not
        // change length as the digits do.
        const float baseline = bounds_.cy() + size * 0.35f;
        float right = bounds_.x + bounds_.w;
        float reserve = 0.0f;
        if (number[0] != '\0')
        {
            paint.label(number, right, baseline, size, theme.text, gfx::Align::right);
            reserve = paint.label_width("100%", size);
            right -= reserve + 12.0f;
        }
        if (!label.empty())
        {
            const float width =
                paint.label(label, right, baseline, size, theme.text_muted, gfx::Align::right);
            reserve += width + (reserve > 0.0f ? 12.0f : 0.0f);
        }
        if (reserve > 0.0f)
            bar.w = std::max(bounds_.w - reserve - style.text_gap, 8.0f);
    }

    const float radius = bar_radius(theme, style.radius_source, style.radius, bar.h);
    const float inset = fill_inset(theme, style.track);
    const float inner_radius = std::max(radius - inset, 0.0f);
    if (style.finish_flash && flash_.value > 0.01f)
        list.glow(bar, radius, 16.0f, ink.with_alpha(0.55f * flash_.value));

    float split = bar.x; // where the fill ends, for the text inside the bar
    if (style.mode == ProgressMode::segmented)
    {
        const int count = std::max(style.segments, 1);
        const float width =
            (bar.w - style.segment_gap * static_cast<float>(count - 1)) / static_cast<float>(count);
        for (int i = 0; i < count; ++i)
        {
            const Rect cell{bar.x + static_cast<float>(i) * (width + style.segment_gap), bar.y,
                            width, bar.h};
            draw_track(paint, style.track, cell, radius);
            const float part =
                tween::clamp01(value * static_cast<float>(count) - static_cast<float>(i));
            Rect filled = cell.inset(inset);
            filled.w *= part;
            draw_fill(canvas, paint, filled, inner_radius, ink);
            if (part > 0.0f)
                split = filled.x + filled.w;
        }
    }
    else
    {
        draw_track(paint, style.track, bar, radius);
        const Rect in = bar.inset(inset);
        if (busy && style.reduced_motion)
        {
            // No travel: the whole track breathes instead.
            draw_fill(canvas, paint, in, inner_radius,
                      ink.with_alpha(0.3f + 0.45f * breathe(phase_)));
        }
        else if (busy)
        {
            const float period = std::max(style.travel_period, 0.1f);
            const float half = style.travel_width * 0.5f;
            // Half eased, half linear: a fully eased segment would spend
            // most of its time out of sight at the two ends.
            const float t = fract(phase_ / period);
            const float centre =
                tween::lerp(-half, 1.0f + half, 0.5f * (t + tween::cubic_in_out(t)));
            const float from = tween::clamp01(centre - half);
            const float to = tween::clamp01(centre + half);
            draw_fill(canvas, paint, {in.x + in.w * from, in.y, in.w * (to - from), in.h},
                      inner_radius, ink);
        }
        else
        {
            if (style.mode == ProgressMode::buffered)
            {
                const Rect loaded{in.x, in.y, in.w * tween::clamp01(buffer_.value), in.h};
                if (loaded.w >= 1.0f)
                    paint.fill(loaded, std::min(inner_radius, loaded.w * 0.5f),
                               ink.with_alpha(style.buffer_alpha));
            }
            const Rect filled{in.x, in.y, in.w * value, in.h};
            draw_fill(canvas, paint, filled, inner_radius, ink);
            split = filled.x + filled.w;
            if (style.sheen && !style.reduced_motion && filled.w > 24.0f)
            {
                const float half = std::max(36.0f, bar.w * 0.12f);
                const float t = fract(phase_ / std::max(style.sheen_period, 0.1f));
                const float centre = tween::lerp(filled.x - half, filled.x + filled.w + half, t);
                // Stay clear of the round ends: a band has square corners.
                const float edge = std::min(inner_radius, filled.w * 0.5f) * 0.6f;
                draw_sweep(list, centre, half, filled.x + edge, filled.x + filled.w - edge,
                           filled.y, filled.h, kWhite.with_alpha(0.34f));
            }
        }
    }

    if (style.placement == LabelPlacement::inside && bar.h >= 18.0f)
    {
        std::string text = label;
        if (number[0] != '\0')
            text += (text.empty() ? "" : "  ") + std::string(number);
        const float fitted = std::min(size, bar.h - 6.0f);
        const float baseline = bar.cy() + fitted * 0.35f;
        split = std::clamp(split, bar.x, bar.x + bar.w);
        // The same text twice, each copy cut to its side of the fill's edge,
        // so every letter reads on what is under it.
        if (split - bar.x > 0.5f)
        {
            list.push_clip({bar.x, bar.y - 4.0f, split - bar.x, bar.h + 8.0f});
            paint.label(text, bar.cx(), baseline, fitted, on_ink, gfx::Align::center);
            list.pop_clip();
        }
        if (bar.x + bar.w - split > 0.5f)
        {
            list.push_clip({split, bar.y - 4.0f, bar.x + bar.w - split, bar.h + 8.0f});
            paint.label(text, bar.cx(), baseline, fitted, theme.text, gfx::Align::center);
            list.pop_clip();
        }
    }
}

} // namespace hui::ui
