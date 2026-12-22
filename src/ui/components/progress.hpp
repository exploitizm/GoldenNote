// ps5-homebrew-ui - Components: ProgressBar.
// Copyright (C) 2026 BlackBearReloaded
// SPDX-License-Identifier: GPL-3.0-or-later
//
// The bar shows state and takes no input: it has a style, a value
// you set, update(dt) where the value eases with the theme's spring, and
// draw(). It never jumps: a bar told "0.8" travels there.

#pragma once

#include "ui/components/component.hpp"

#include <cstdint>
#include <string>

namespace hui::ui
{

// What a value means, for components that colour themselves by outcome.
enum class Status : std::uint8_t
{
    neutral, // the muted text colour
    primary, // the theme's main action colour
    accent,  // the theme's "on" colour: slider fills, selections
    success,
    warning,
    danger,
};

// The theme's colour for a status, and the text colour that reads on it.
gfx::Color status_color(const Theme &theme, Status status);
gfx::Color status_ink(const Theme &theme, Status status);
// A band of light (clear, colour, clear) centred on cx and cut to [lo, hi]:
// a sheen crossing a bar, a shimmer crossing a placeholder. It is cut by
// arithmetic instead of a clip rectangle, so it costs no draw call.
void draw_sweep(gfx::DrawList &list, float cx, float half_width, float lo, float hi, float y,
                float height, gfx::Color color);

enum class ProgressMode : std::uint8_t
{
    determinate,   // one value, 0..1
    indeterminate, // "working": a segment that travels
    buffered,      // two values: played and loaded
    segmented,     // N steps that fill one after the other
};

enum class TrackStyle : std::uint8_t
{
    well, // the theme's sunken surface
    flat, // a faint plain fill
    none, // the fill alone
};

enum class RadiusSource : std::uint8_t
{
    theme,  // the theme's control radius
    pill,   // half the height
    square, // none
    custom, // style.radius
};

enum class LabelPlacement : std::uint8_t
{
    above,  // label left and percentage right, on a line over the bar
    right,  // after the bar, on its centre line
    inside, // centred in the bar, recoloured where the fill is under it
    none,
};

// ---- ProgressBar -----------------------------------------------------------

struct ProgressBarStyle : ComponentStyle
{
    ProgressMode mode = ProgressMode::determinate;
    // ---- geometry ----
    float height = 14.0f; // of the bar itself; the bounds also hold the text
    RadiusSource radius_source = RadiusSource::theme;
    float radius = 6.0f;      // used by RadiusSource::custom
    int segments = 5;         // ProgressMode::segmented
    float segment_gap = 6.0f; // between segments
    float text_size = 24.0f;  // label and percentage
    float text_gap = 10.0f;   // between the text and the bar
    // ---- look ----
    TrackStyle track = TrackStyle::well;
    Status status = Status::accent;           // the fill's colour
    gfx::Color color{0.0f, 0.0f, 0.0f, 0.0f}; // alpha > 0 overrides status
    float buffer_alpha = 0.35f;               // how strong the loaded part is
    bool sheen = false;                       // a band of light crossing the fill
    float sheen_period = 2.2f;                // seconds per crossing
    bool finish_flash = true;                 // a glow when the value reaches 1
    LabelPlacement placement = LabelPlacement::above;
    bool percent = true; // show the value as "64%"
    // ---- behaviour ----
    float travel_period = 1.6f; // indeterminate: seconds per crossing
    float travel_width = 0.32f; // ... and the segment's share of the track
};

// A horizontal bar.
//
//   ui::ProgressBar bar;
//   bar.style.theme = theme;
//   bar.label = "Downloading";
//   bar.set_bounds({96, 400, 480, 44});
//   bar.set_value(0.64f);     // eases there
//   bar.update(dt);
//   bar.draw(canvas);
class ProgressBar
{
  public:
    ProgressBarStyle style;
    std::string label;

    void set_bounds(const gfx::Rect &bounds)
    {
        bounds_ = bounds;
    }
    const gfx::Rect &bounds() const
    {
        return bounds_;
    }
    // 0..1. snap skips the easing (use it when the bar appears).
    void set_value(float value, bool snap = false);
    void set_buffer(float value, bool snap = false);
    float value() const
    {
        return value_.target;
    }
    // The eased value: what is drawn right now.
    float shown() const;

    void update(float dt);
    void draw(Canvas &canvas) const;

  private:
    gfx::Rect bounds_{0.0f, 0.0f, 400.0f, 44.0f};
    tween::Bounce value_;
    tween::Bounce buffer_;
    Pulse flash_;
    float phase_ = 0.0f;
};

} // namespace hui::ui
