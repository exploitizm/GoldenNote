// GoldenNote - The song browser: a grid of song tiles under a search / language / sort bar.
// Copyright (C) 2026 GoldenNote contributors
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

#include "app/context.hpp"
#include "app/search_edit.hpp"
#include "app/screen.hpp"
#include "app/song_browser_model.hpp"
#include "app/karaoke_layout.hpp"
#include "ui/components/cover_tile.hpp"
#include "ui/components/grid_focus.hpp"
#include "ui/components/keyboard.hpp"

#include <array>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <span>
#include <string>

namespace hui::app
{

class SongBrowserScreen final : public Screen
{
  public:
    explicit SongBrowserScreen(Context &context);

    const char *id() const override
    {
        return "songs";
    }
    const char *title() const override
    {
        return "Songs";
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

    // The song the player last chose with Cross (its SongInfo::id); song setup (T-015) opens
    // with it. Empty until a song is chosen.
    const std::string &chosen_song() const
    {
        return chosen_song_;
    }

  private:
    // Where the focus is: the grid, the bar above it, or the keyboard.
    enum class Zone : std::uint8_t
    {
        grid,
        bar,
        keyboard,
    };
    enum : int
    {
        kBarSearch = 0,
        kBarFilters = 1,
        kBarSort = 2,
        kBarRandom = 3,
        kBarCount = 4,
    };
    // Tiles exist for the rows on screen only, not one per song: a slot is reused by the
    // position that maps to it (position % kTilePool). Up to five rows are ever in view
    // (the clip area plus the scroll's overshoot), so neighbours never share a slot.
    static constexpr int kTilePool = karaoke::kGridColumns * 6;

    // Takes a new Library or new played times from the context's SongLibrary.
    void sync_library();
    void open_keyboard(ui::Feedback &feedback);
    void close_keyboard();
    void update_grid(const InputFrame &input, ui::Feedback &feedback);
    void update_bar(const InputFrame &input, ui::Feedback &feedback);
    void update_keyboard(const InputFrame &input, ui::Feedback &feedback);
    void update_tiles(float dt);
    BrowserState state() const;
    enum Filter
    {
        Language,
        Hearts,
        Voices,
        Decade,
        Year,
        Genre,
        Duration,
        Added,
        Played,
        Source,
        Clear,
        Done
    };
    struct Row
    {
        Filter key;
        const char *label;
        std::vector<std::string> values;
        int index = 0;
    };
    std::vector<Row> filters_;
    void rebuild_filters();
    void apply_filters();
    void update_filters(const InputFrame &in);
    void draw_filters(ui::Canvas &canvas) const;
    void surprise();
    bool filtering_ = false, desktop_ = false;
    int row_ = 0, hover_ = -1;
    std::string summary_;
    SearchEdit editor_;
    float flash_ = 0, saved_flash_ = 0;

    void update_hint();

    gfx::Rect tile_rect(int position) const; // before scrolling
    void draw_bar(ui::Canvas &canvas, const Context &context) const;
    void draw_grid(ui::Canvas &canvas, const Context &context) const;
    void draw_status(ui::Canvas &canvas, const Context &context) const;

    Context &context_;
    SongBrowserModel model_;
    std::uint64_t played_revision_ = 0;
    std::uint64_t tiles_revision_ = 0; // model_.revision() the slots were filled for
    std::array<ui::CoverTile, kTilePool> tiles_;
    std::array<int, kTilePool> slot_position_{}; // the position each slot shows; -1: none
    int first_visible_ = 0; // positions [first_visible_, end_visible_) are on screen
    int end_visible_ = 0;
    ui::Keyboard keyboard_;
    Zone zone_ = Zone::grid;
    int bar_focus_ = kBarSearch;
    tween::Spring scroll_;
    tween::Spring bar_glow_[kBarCount];
    ui::Pulse refusal_;
    float clock_ = 0.0f;
    std::string hint_;
    std::array<ui::Hint, 6> hints_{};
    std::size_t hint_count_ = 0;
    std::string chosen_song_;
};

} // namespace hui::app
