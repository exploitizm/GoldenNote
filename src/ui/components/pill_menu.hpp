// GoldenNote - Component: PillMenu, a column of big pill buttons with a neon focus.
// Copyright (C) 2026 GoldenNote contributors
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

#include "ui/components/component.hpp"
#include "ui/components/neon_glow.hpp"

#include <string>
#include <vector>

namespace hui::ui
{

struct PillMenuStyle : ComponentStyle
{
    // ---- geometry ----
    float item_height = 104.0f;
    float gap = 30.0f;
    float focus_scale = 1.05f; // the focused pill grows by this much
    // ---- type ----
    float text_size = 46.0f;
    // ---- look ----
    NeonGlowStyle glow;
    float rest_outline = 0.35f; // opacity of an unfocused pill's thin outline
    // ---- behaviour ----
    bool wrap = false; // down from the last item goes to the first
};

// A vertical menu of large pill buttons, the focused one filled in the theme's
// primary colour and glowing. Up/down move, confirm activates (the index is
// in activated()), back returns cancelled.
//
//   ui::PillMenu menu;
//   menu.style.theme = theme;
//   menu.set_items({"Sing", "Settings", "Quit"});
//   menu.set_bounds({660, 420, 600, 0});   // the height follows the items
//   if (menu.handle(input, feedback) == ui::Event::activated) open(menu.activated());
//   menu.update(dt);
//   menu.draw(canvas);
class PillMenu
{
  public:
    PillMenuStyle style;

    void set_items(std::vector<std::string> items);
    const std::vector<std::string> &items() const
    {
        return items_;
    }
    void set_bounds(const gfx::Rect &bounds)
    {
        bounds_ = bounds;
    }
    // The height the items need at this style.
    float preferred_height() const;
    gfx::Rect item_rect(int index) const;

    int focus() const
    {
        return focus_;
    }
    void set_focus(int index, bool snap = true);
    // The item confirm was last pressed on (-1 before any).
    int activated() const
    {
        return activated_;
    }

    Event handle(const InputFrame &input, Feedback &feedback);
    void update(float dt);
    void draw(Canvas &canvas) const;

  private:
    std::vector<std::string> items_;
    std::vector<tween::Spring> focus_amount_;
    gfx::Rect bounds_{0.0f, 0.0f, 600.0f, 0.0f};
    int focus_ = 0;
    int activated_ = -1;
    Pulse press_;
    Pulse refusal_;
};

} // namespace hui::ui
