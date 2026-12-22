// GoldenNote - Desktop input and song discovery.
// Copyright (C) 2026 GoldenNote contributors
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

#include "core/input.hpp"
#include "gfx/draw_list.hpp"
#include <algorithm>
#include <vector>
namespace hui::app
{
// The last presented geometry owns a click. Later targets cover earlier ones.
struct Targets
{
    struct Hit
    {
        gfx::Rect r;
        int id;
        Action action;
        bool drag;
    };
    std::vector<Hit> items;
    int captured = -1;
    gfx::Rect add(gfx::Rect r, int id, Action a = Action::confirm, bool drag = false)
    {
        items.push_back({r, id, a, drag});
        return r;
    }
    void route(InputFrame &in)
    {
        auto &p = in.pointer;
        if ((!p.drag && p.moved) || p.click || p.wheel)
            captured = -1;
        if (p.wheel)
        {
            in.nav = p.wheel > 0 ? Direction::up : Direction::down;
            return;
        }
        if (!p.click && !p.moved)
            return;
        for (auto it = items.rbegin(); it != items.rend(); ++it)
        {
            auto r = it->r;
            if (p.drag && !p.click
                    ? !it->drag || captured != it->id
                    : (p.x < r.x || p.y < r.y || p.x >= r.x + r.w || p.y >= r.y + r.h))
                continue;
            in.target = it->id;
            if (it->drag)
            {
                if (p.click)
                    captured = it->id;
                in.fraction =
                    std::clamp((r.h > r.w ? (p.y - r.y) / r.h : (p.x - r.x) / r.w), 0.f, 1.f);
            }
            if (p.click && it->action == Action::left)
                in.nav = Direction::left;
            else if (p.click && it->action == Action::right)
                in.nav = Direction::right;
            else if (p.click && it->action != Action::count)
                in.pressed |= action_bit(it->action);
            return;
        }
    }
};
} // namespace hui::app
