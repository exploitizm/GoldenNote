// GoldenNote - How large the window opens on a Windows desktop with display scaling.
// Copyright (C) 2026 GoldenNote contributors
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once
#include <algorithm>

namespace hui::windows
{
struct Size
{
    int width, height;
};

// Windows counts window sizes in real pixels, so 1280 x 720 would look small at 150 %. Never
// larger than nine tenths of the desktop, always 16:9.
constexpr Size window_size(float scale, int desktop_width, int desktop_height)
{
    float width = 1280 * std::clamp(scale, 1.0f, 4.0f);
    if (desktop_width > 0 && desktop_height > 0)
        width = std::min({width, desktop_width * .9f, desktop_height * .9f * 16 / 9});
    const int units = std::max(40, static_cast<int>(width) / 16);
    return {units * 16, units * 9};
}
} // namespace hui::windows
