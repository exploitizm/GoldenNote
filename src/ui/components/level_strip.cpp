// GoldenNote - Component: LevelStrip.
// Copyright (C) 2026 GoldenNote contributors
// SPDX-License-Identifier: GPL-3.0-or-later

#include "ui/components/level_strip.hpp"

#include <algorithm>
#include <string_view>
#include <utility>

namespace hui::ui
{
namespace
{

constexpr float kPadding = 28.0f; // inside a pill, at each end
constexpr float kDot = 9.0f;      // the singer's dot radius
constexpr float kSpace = 18.0f;   // between the parts of a pill

std::string_view state_text(const LevelStripEntry &entry)
{
    return entry.note.empty() ? mic_state_label(entry.state) : std::string_view(entry.note);
}

} // namespace

const char *mic_state_label(MicState state)
{
    switch (state)
    {
    case MicState::muted:
        return "Muted";
    case MicState::connected:
        return "Connected";
    case MicState::none:
    default:
        return "No mic";
    }
}

void LevelStrip::set_entries(std::vector<LevelStripEntry> entries)
{
    entries_ = std::move(entries);
    levels_.assign(entries_.size(), tween::Spring{});
    for (std::size_t i = 0; i < entries_.size(); ++i)
    {
        entries_[i].level = std::clamp(entries_[i].level, 0.0f, 1.0f);
        levels_[i].snap(entries_[i].state == MicState::connected ? entries_[i].level : 0.0f);
    }
}

void LevelStrip::set_state(std::size_t index, MicState state, float level)
{
    if (index >= entries_.size())
        return;
    entries_[index].state = state;
    entries_[index].level = std::clamp(level, 0.0f, 1.0f);
    levels_[index].target = state == MicState::connected ? entries_[index].level : 0.0f;
}

float LevelStrip::shown_level(std::size_t index) const
{
    return index < levels_.size() ? std::clamp(levels_[index].value, 0.0f, 1.0f) : 0.0f;
}

float LevelStrip::pill_width(const Fonts &fonts, const LevelStripEntry &entry) const
{
    float w = kPadding * 2.0f + kDot * 2.0f + kSpace;
    if (fonts.semibold.font != nullptr)
        w += fonts.semibold.font->measure(entry.name, style.text_size);
    if (style.stacked)
        return w;
    if (fonts.regular.font != nullptr)
        w += kSpace + fonts.regular.font->measure(state_text(entry), style.state_size);
    if (entry.state == MicState::connected)
        w += kSpace + style.meter_width;
    return w;
}

gfx::Rect LevelStrip::pill_rect(const Fonts &fonts, std::size_t index) const
{
    float total = 0.0f;
    for (const LevelStripEntry &entry : entries_)
        total += pill_width(fonts, entry);
    if (!entries_.empty())
        total += style.gap * static_cast<float>(entries_.size() - 1);
    float x = bounds_.cx() - total * 0.5f;
    for (std::size_t i = 0; i < entries_.size() && i < index; ++i)
        x += pill_width(fonts, entries_[i]) + style.gap;
    const float w = index < entries_.size() ? pill_width(fonts, entries_[index]) : 0.0f;
    return {x, bounds_.cy() - style.height * 0.5f, w, style.height};
}

void LevelStrip::update(float dt)
{
    // Quick enough to follow a voice, smooth enough not to flicker.
    for (tween::Spring &level : levels_)
        level.update(dt, 22.0f);
}

void LevelStrip::draw_stacked(Canvas &canvas, std::size_t index) const
{
    gfx::DrawList &list = canvas.list;
    const Theme &theme = style.theme;
    const LevelStripEntry &entry = entries_[index];
    const gfx::Rect pill = pill_rect(canvas.fonts, index);
    const bool present = entry.state != MicState::none;
    const float radius = pill.h * 0.5f;
    list.rounded_rect(pill, radius, theme.surface.with_alpha(0.85f));
    list.bordered_rect(pill, radius, gfx::Color{0.0f, 0.0f, 0.0f, 0.0f}, 2.0f,
                       entry.color.with_alpha(present ? 0.9f : 0.45f));
    const float dot = pill.x + kPadding + kDot;
    const float x = dot + kDot + kSpace;
    const float baseline = pill.cy() - 2.0f;
    if (present)
        list.circle(dot, baseline - style.text_size * 0.36f, kDot, entry.color);
    else
        list.ring(dot, baseline - style.text_size * 0.36f, kDot - 1.0f, 2.5f,
                  entry.color.with_alpha(0.7f));
    text(list, canvas.fonts.semibold, entry.name, x, baseline, style.text_size,
         present ? gfx::mix(entry.color, theme.text, .48f) : theme.text_muted);
    if (entry.state != MicState::connected)
    {
        text(list, canvas.fonts.regular, state_text(entry), x, pill.cy() + style.state_size + 2.0f,
             style.state_size, theme.text_muted);
        return;
    }
    const gfx::Rect track{x, pill.cy() + 13.0f, pill.x + pill.w - kPadding - x, 10.0f};
    list.rounded_rect(track, 5.0f, theme.surface_high);
    const float level = shown_level(index);
    if (level > 0.001f)
        list.rounded_rect({track.x, track.y, std::max(track.h, track.w * level), track.h}, 5.0f,
                          entry.color);
}

void LevelStrip::draw(Canvas &canvas) const
{
    gfx::DrawList &list = canvas.list;
    const Theme &theme = style.theme;
    for (std::size_t i = 0; i < entries_.size(); ++i)
    {
        if (style.stacked)
        {
            draw_stacked(canvas, i);
            continue;
        }
        const LevelStripEntry &entry = entries_[i];
        const gfx::Rect pill = pill_rect(canvas.fonts, i);
        const bool present = entry.state != MicState::none;
        const float radius = pill.h * 0.5f;
        // The panel with a thin outline in the singer's colour, faint while
        // no microphone is there.
        list.rounded_rect(pill, radius, theme.surface.with_alpha(0.85f));
        list.bordered_rect(pill, radius, gfx::Color{0.0f, 0.0f, 0.0f, 0.0f}, 2.0f,
                           entry.color.with_alpha(present ? 0.9f : 0.45f));
        float x = pill.x + kPadding + kDot;
        const float cy = pill.cy();
        if (present)
            list.circle(x, cy, kDot, entry.color);
        else
            list.ring(x, cy, kDot - 1.0f, 2.5f, entry.color.with_alpha(0.7f));
        x += kDot + kSpace;
        if (canvas.fonts.semibold.font != nullptr)
            x += text(list, canvas.fonts.semibold, entry.name, x, cy + style.text_size * 0.36f,
                      style.text_size,
                      present ? gfx::mix(entry.color, theme.text, .48f) : theme.text_muted);
        x += kSpace;
        if (canvas.fonts.regular.font != nullptr)
            x += text(list, canvas.fonts.regular, state_text(entry), x,
                      cy + style.state_size * 0.36f, style.state_size, theme.text_muted);
        if (entry.state == MicState::connected)
        {
            x += kSpace;
            const gfx::Rect track{x, cy - 6.0f, style.meter_width, 12.0f};
            list.rounded_rect(track, 6.0f, theme.surface_high);
            const float level = shown_level(i);
            if (level > 0.001f)
                list.rounded_rect({track.x, track.y, std::max(track.h, track.w * level), track.h},
                                  6.0f, entry.color);
        }
    }
}

} // namespace hui::ui
