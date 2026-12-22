// GoldenNote - Component: PillMenu.
// Copyright (C) 2026 GoldenNote contributors
// SPDX-License-Identifier: GPL-3.0-or-later

#include "ui/components/pill_menu.hpp"

#include <algorithm>
#include <utility>

namespace hui::ui
{

void PillMenu::set_items(std::vector<std::string> items)
{
    items_ = std::move(items);
    focus_amount_.assign(items_.size(), tween::Spring{});
    focus_ = std::clamp(focus_, 0, std::max(0, static_cast<int>(items_.size()) - 1));
    activated_ = -1;
    set_focus(focus_, true);
}

float PillMenu::preferred_height() const
{
    const float n = static_cast<float>(items_.size());
    return n <= 0.0f ? 0.0f : n * style.item_height + (n - 1.0f) * style.gap;
}

gfx::Rect PillMenu::item_rect(int index) const
{
    return {bounds_.x, bounds_.y + static_cast<float>(index) * (style.item_height + style.gap),
            bounds_.w, style.item_height};
}

void PillMenu::set_focus(int index, bool snap)
{
    if (items_.empty())
    {
        focus_ = 0;
        return;
    }
    focus_ = std::clamp(index, 0, static_cast<int>(items_.size()) - 1);
    for (std::size_t i = 0; i < focus_amount_.size(); ++i)
    {
        focus_amount_[i].target = static_cast<int>(i) == focus_ ? 1.0f : 0.0f;
        if (snap)
            focus_amount_[i].snap(focus_amount_[i].target);
    }
}

Event PillMenu::handle(const InputFrame &input, Feedback &feedback)
{
    if (items_.empty())
        return Event::none;
    const float x = bounds_.cx();
    if (input.is_pressed(Action::confirm))
    {
        activated_ = focus_;
        press_.trigger();
        play_cue(feedback, style, style.sounds.activate, x);
        return Event::activated;
    }
    if (input.is_pressed(Action::back))
    {
        play_cue(feedback, style, style.sounds.cancel, x);
        return Event::cancelled;
    }
    if (input.nav != Direction::up && input.nav != Direction::down)
        return Event::none;
    const int count = static_cast<int>(items_.size());
    int next = focus_ + (input.nav == Direction::down ? 1 : -1);
    if (next < 0 || next >= count)
    {
        if (!style.wrap || input.nav_repeat)
            return refuse(feedback, style, input, refusal_, x);
        next = (next + count) % count;
    }
    set_focus(next, false);
    play_cue(feedback, style, style.sounds.move, x,
             1.0f + 0.04f * static_cast<float>(count - 1 - next));
    return Event::moved;
}

void PillMenu::update(float dt)
{
    for (tween::Spring &spring : focus_amount_)
        spring.update(dt, style.omega());
    press_.update(dt, 10.0f);
    refusal_.update(dt, 7.0f);
}

void PillMenu::draw(Canvas &canvas) const
{
    gfx::DrawList &list = canvas.list;
    const Theme &theme = style.theme;
    const float wobble = shake(refusal_.value, canvas.time, 10.0f);
    for (std::size_t i = 0; i < items_.size(); ++i)
    {
        const float focus = std::clamp(focus_amount_[i].value, 0.0f, 1.0f);
        gfx::Rect r = item_rect(static_cast<int>(i));
        const bool focused = static_cast<int>(i) == focus_;
        if (focused)
            r.x += wobble;
        // The focused pill grows (and dips briefly when pressed).
        const float dip = focused ? press_.value * 0.04f : 0.0f;
        const float scale = 1.0f + (style.focus_scale - 1.0f) * focus - dip;
        const bool hard = theme.style == SurfaceStyle::hard;
        list.push_transform(scale, r.cx(), r.cy(), 0.0f, hard ? -6.0f * focus : 0.0f);
        const float radius = r.h * 0.5f;
        if (!hard)
            neon_glow(list, r, radius, theme.focus, focus, style.glow);
        else
            hard_shadow(list, r, radius, theme, focus);
        // Body: the panel colour at rest, blending into the primary colour.
        list.rounded_rect(r, radius,
                          gfx::mix(theme.surface.with_alpha(0.85f), theme.primary, focus));
        if (focus < 0.99f)
            list.bordered_rect(
                r, radius, gfx::Color{0.0f, 0.0f, 0.0f, 0.0f}, 2.0f,
                theme.outline.with_alpha(style.rest_outline + 0.4f * (1.0f - focus)));
        const gfx::Color ink = gfx::mix(theme.text, theme.on_primary, focus);
        if (canvas.fonts.display.font != nullptr)
            text(list, canvas.fonts.display, items_[i], r.cx(), r.cy() + style.text_size * 0.36f,
                 style.text_size, ink, gfx::Align::center);
        list.pop_transform();
    }
}

} // namespace hui::ui
