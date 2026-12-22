// youtube-tv - Settings: the way to the microphones, the codec switches, the resolution
// cap, the controller, menu sounds and the YouTube account, as one scrolling list.
// Copyright (C) 2026 BlackBearReloaded
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

#include "app/context.hpp"
#include "app/screen.hpp"

#include "ui/components.hpp"

#include <algorithm>
#include <array>
#include <cstdint>
#include <memory>
#include <string>
#include <vector>

namespace hui::app
{

// Scroll target and edge fade strengths for a clipped vertical list so no
// sliced row pieces appear at the top or bottom edge, at rest or mid-scroll.
struct ScrollEdge
{
    float target = 0.0f;
    float max_scroll = 0.0f;
    float top_fade = 0.0f;    // 0..1 opacity of the top fade mask
    float bottom_fade = 0.0f; // 0..1 opacity of the bottom fade mask
};

inline ScrollEdge settings_scroll_edge(float focus_top, float focus_bottom, float total_height,
                                       float view_height, float prev_target, float current_scroll,
                                       float fade_height)
{
    ScrollEdge out;
    out.max_scroll = std::max(0.0f, total_height - view_height);
    const float margin = std::min(fade_height, view_height * 0.25f);
    float target = std::clamp(prev_target, 0.0f, out.max_scroll);
    if (focus_bottom > target + view_height - margin)
        target = focus_bottom - (view_height - margin);
    if (focus_top < target + margin)
        target = focus_top - margin;
    out.target = std::clamp(target, 0.0f, out.max_scroll);
    const float scroll = std::clamp(current_scroll, 0.0f, out.max_scroll);
    out.top_fade = std::clamp(scroll / 8.0f, 0.0f, 1.0f);
    out.bottom_fade = std::clamp((out.max_scroll - scroll) / 8.0f, 0.0f, 1.0f);
    return out;
}

class SettingsScreen final : public Screen
{
  public:
    explicit SettingsScreen(Context &context);

    const char *id() const override
    {
        return "settings";
    }
    const char *title() const override
    {
        return "Settings";
    }
    const char *hint() const override
    {
        return hint_.c_str();
    }
    std::span<const ui::Hint> hints() const override
    {
        return {hints_.data(), hint_count_};
    }
    void enter() override;
    void leave() override;
    void update(const InputFrame &input, float dt, ui::Feedback &feedback) override;
    void draw(const Context &context, Frame &frame) const override;
    std::span<const TourStep> tour() const override;

  private:
    // One row of the list: a heading, or a setting with its options.
    struct Entry
    {
        int id;
        const char *section; // a heading starts here (nullptr: none)
        const char *title;
    };

    int option_count(int id) const;
    std::string option_label(int id, int index) const;
    bool option_checked(int id, int index) const;
    std::string description(int id) const;
    std::string note(int id) const;
    // Applies option `index` of `id` (a choice, a switch or an action).
    void choose(int id, int index, ui::Feedback &feedback);
    float row_top(int index) const;
    float list_total_height() const;
    bool is_action(int id) const;
    int step_list(int from, int direction) const;
    int first_checked(int id) const;
    // The charts the library could not read, as a list over the detail pane.
    void update_skipped(const InputFrame &input, ui::Feedback &feedback);
    void draw_skipped(ui::Canvas &canvas, const Context &context) const;
    // Lyrics timing: a click, and a mark that shall meet the line with it.
    void start_timing();
    void stop_timing();
    void update_timing(const InputFrame &input, float dt, ui::Feedback &feedback);
    void draw_timing(gfx::DrawList &list, const Context &context) const;

    Context &context_;
    std::vector<Entry> entries_;
    int list_focus_ = 0;   // index into entries_
    int option_focus_ = 0; // within the focused entry's options
    int about_first_ = 0;
    bool in_options_ = false;
    std::string hint_;
    std::array<ui::Hint, 4> hints_{};
    std::size_t hint_count_ = 0;
    tween::Spring list_scroll_;
    float clock_ = 0.0f;
    // The "Check for updates" action waits for the background check to settle
    // before it reports the result.
    bool update_watching_ = false;
    std::uint64_t update_watch_revision_ = 0;
    // "Show charts that could not be read": open, and the highlighted row.
    bool skipped_open_ = false;
    int skipped_focus_ = 0;
    tween::Spring skipped_scroll_;
    // The lyrics timing's test: open, its click, and how long nothing has clicked.
    bool timing_open_ = false;
    PulseClock pulse_;
    double mark_ = 0;
    float unheard_ = 0;
};

} // namespace hui::app
