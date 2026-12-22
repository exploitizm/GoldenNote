// GoldenNote - Component: LevelStrip, one pill per singer with its mic state and input level.
// Copyright (C) 2026 GoldenNote contributors
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

#include "ui/components/component.hpp"

#include <string>
#include <vector>

namespace hui::ui
{

enum class MicState : std::uint8_t
{
    none,      // no microphone for this singer
    muted,     // a microphone, switched off
    connected, // a microphone, listening
};

// "No mic", "Muted", "Connected".
const char *mic_state_label(MicState state);

struct LevelStripEntry
{
    std::string name; // "Singer 1"
    gfx::Color color; // the singer's colour
    MicState state = MicState::none;
    float level = 0.0f; // 0..1, input loudness; shown only while connected
    std::string note{}; // shown instead of mic_state_label() when set
};

struct LevelStripStyle : ComponentStyle
{
    float height = 72.0f;
    float gap = 32.0f;
    float text_size = 28.0f;
    float state_size = 24.0f;
    float meter_width = 140.0f; // the level bar at a connected pill's end
    // The state, or the level while connected, under the name instead of after it: room for
    // four. Such a pill is as wide as its name, whatever the state.
    bool stacked = false;
};

// A row of pills centred in its bounds, one per singer: a dot and the name in
// the singer's colour, the mic state after it, and a level bar while the mic
// listens. A singer without a mic is drawn dimmed. Display only: it takes no
// input.
//
//   ui::LevelStrip strip;
//   strip.style.theme = theme;
//   strip.set_entries({{"Singer 1", blue, ui::MicState::none}, {"Singer 2", red}});
//   strip.set_bounds({0, 960, 1920, 72});
//   strip.update(dt);
//   strip.draw(canvas);
class LevelStrip
{
  public:
    LevelStripStyle style;

    void set_entries(std::vector<LevelStripEntry> entries);
    const std::vector<LevelStripEntry> &entries() const
    {
        return entries_;
    }
    // Updates one singer's state and level without restarting the animation.
    void set_state(std::size_t index, MicState state, float level);
    void set_bounds(const gfx::Rect &bounds)
    {
        bounds_ = bounds;
    }
    // The pill of entry `index`, laid out with the fonts that will draw it.
    gfx::Rect pill_rect(const Fonts &fonts, std::size_t index) const;
    // The level bar as drawn, eased (0..1).
    float shown_level(std::size_t index) const;

    void update(float dt);
    void draw(Canvas &canvas) const;

  private:
    void draw_stacked(Canvas &canvas, std::size_t index) const;
    float pill_width(const Fonts &fonts, const LevelStripEntry &entry) const;

    std::vector<LevelStripEntry> entries_;
    std::vector<tween::Spring> levels_;
    gfx::Rect bounds_{0.0f, 0.0f, 1920.0f, 72.0f};
};

} // namespace hui::ui
