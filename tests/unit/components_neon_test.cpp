// GoldenNote - Tests: the neon components (glow, cover tile, pill menu, level strip, grid focus).
// Copyright (C) 2026 GoldenNote contributors
// SPDX-License-Identifier: GPL-3.0-or-later

#include "component_fixture.hpp"
#include "ui/components/cover_tile.hpp"
#include "ui/components/grid_focus.hpp"
#include "ui/components/level_strip.hpp"
#include "ui/components/neon_glow.hpp"
#include "ui/components/pill_menu.hpp"

#include <gtest/gtest.h>

#include <array>
#include <string>
#include <vector>

namespace
{

using hui::Action;
using hui::Direction;
using hui::audio::Cue;
using hui::ui::Event;
namespace gfx = hui::gfx;
namespace ui = hui::ui;

class ComponentsNeon : public hui::testing::ComponentFixture
{
  protected:
    template <typename Component> static void run(Component &component, float seconds)
    {
        const int frames = static_cast<int>(seconds / kFrame);
        for (int i = 0; i < frames; ++i)
            component.update(kFrame);
    }
};

// ---- neon glow ----

TEST_F(ComponentsNeon, GlowDrawsNothingWithoutFocus)
{
    ui::Canvas c = canvas();
    ui::neon_glow(c.list, {100.0f, 100.0f, 200.0f, 80.0f}, 40.0f, gfx::Color::rgb(0xff2fb3), 0.0f);
    EXPECT_TRUE(list_.instances().empty());
}

TEST_F(ComponentsNeon, GlowFadesWithTheAmount)
{
    const gfx::Rect r{100.0f, 100.0f, 200.0f, 80.0f};
    ui::Canvas c = canvas();
    ui::neon_glow(c.list, r, 40.0f, gfx::Color::rgb(0xff2fb3), 1.0f);
    expect_drawn("full glow");
    ASSERT_FALSE(list_.instances().empty());
    const float full = list_.instances().back().color_top[3];

    ui::Canvas half = canvas();
    ui::neon_glow(half.list, r, 40.0f, gfx::Color::rgb(0xff2fb3), 0.5f);
    ASSERT_FALSE(list_.instances().empty());
    EXPECT_NEAR(list_.instances().back().color_top[3], full * 0.5f, 1e-4f);

    // Out-of-range amounts are clamped, not extrapolated.
    ui::Canvas over = canvas();
    ui::neon_glow(over.list, r, 40.0f, gfx::Color::rgb(0xff2fb3), 3.0f);
    EXPECT_NEAR(list_.instances().back().color_top[3], full, 1e-4f);
}

// ---- cover tile ----

TEST_F(ComponentsNeon, InitialsTakeTheFirstLetterOfTwoWords)
{
    EXPECT_EQ(ui::cover_initials("neon nights"), "NN");
    EXPECT_EQ(ui::cover_initials("Gold"), "G");
    EXPECT_EQ(ui::cover_initials("  Paper   Moon Parade "), "PM");
    EXPECT_EQ(ui::cover_initials(""), "");
    EXPECT_EQ(ui::cover_initials("99 Lights"), "9L");
    // A multi-byte first character is kept whole.
    EXPECT_EQ(ui::cover_initials("\xC3\x89t\xC3\xA9 Indien"), "\xC3\x89I");
}

TEST_F(ComponentsNeon, InitialsAreWholeUtf8LettersInCapitals)
{
    // Greek and Cyrillic capitals, two bytes each.
    EXPECT_EQ(ui::cover_initials("Νύχτα Ηλέκτρα"), "ΝΗ");
    EXPECT_EQ(ui::cover_initials("ночной город"), "НГ");
    EXPECT_EQ(ui::cover_initials("ґанок їжака"), "ҐЇ");
    EXPECT_EQ(ui::cover_initials("єдиний шлях"), "ЄШ");
    EXPECT_EQ(ui::cover_initials("ёлка ўлада"), "ЁЎ");
    EXPECT_EQ(ui::cover_initials("қала әні"), "ҚӘ");
    // Greek capitals drop the tonos and keep the dialytika; final sigma is Σ.
    EXPECT_EQ(ui::cover_initials("άλμπουμ ώρα"), "ΑΩ");
    EXPECT_EQ(ui::cover_initials("ϊ ς"), "ΪΣ");
    // Accented Latin letters become their own capitals, not '?'.
    EXPECT_EQ(ui::cover_initials("süß"), "S");
    EXPECT_EQ(ui::cover_initials("élan ñandú"), "ÉÑ");
    EXPECT_EQ(ui::cover_initials("łódź ÿ"), "ŁŸ");
    EXPECT_EQ(ui::cover_initials("ștefan ľubica"), "ȘĽ");
    // Mixed scripts, and characters without a capital kept as they are.
    EXPECT_EQ(ui::cover_initials("Ночь in Athens"), "НI");
    EXPECT_EQ(ui::cover_initials("日本 ß"), "日ß");
    // A broken sequence keeps its bytes; the next word still counts.
    EXPECT_EQ(ui::cover_initials(std::string_view("\xD0 x", 3)), std::string("\xD0X"));
}

TEST_F(ComponentsNeon, PlaceholderIsStableAndUsesTwoColours)
{
    const std::array<gfx::Color, 4> palette = {gfx::Color::rgb(0xff2fb3), gfx::Color::rgb(0x2de2ff),
                                               gfx::Color::rgb(0xffc83d),
                                               gfx::Color::rgb(0x3d8bff)};
    for (const char *title : {"Neon Heartbeat", "Midnight Arcade", "Kaleidoskop", "A", ""})
    {
        const ui::CoverPlaceholder a = ui::cover_placeholder(title, palette);
        const ui::CoverPlaceholder b = ui::cover_placeholder(title, palette);
        EXPECT_EQ(a.from.r, b.from.r) << title;
        EXPECT_EQ(a.to.g, b.to.g) << title;
        const bool same = a.from.r == a.to.r && a.from.g == a.to.g && a.from.b == a.to.b;
        EXPECT_FALSE(same) << title << ": both ends the same colour";
    }
    // Different titles spread over the palette instead of all picking one pair.
    int distinct = 0;
    gfx::Color first = ui::cover_placeholder("t0", palette).from;
    for (int i = 1; i < 16; ++i)
    {
        const gfx::Color c = ui::cover_placeholder("t" + std::to_string(i), palette).from;
        if (c.r != first.r || c.g != first.g || c.b != first.b)
            ++distinct;
    }
    EXPECT_GT(distinct, 0);

    const std::array<gfx::Color, 1> one = {gfx::Color::rgb(0x123456)};
    const ui::CoverPlaceholder single = ui::cover_placeholder("x", one);
    EXPECT_EQ(single.from.b, single.to.b);
    EXPECT_EQ(ui::cover_placeholder("x", std::span<const gfx::Color>{}).from.a, 1.0f);
}

TEST_F(ComponentsNeon, TileGlowsAndGrowsOnlyWhenFocused)
{
    ui::CoverTile tile;
    tile.set_bounds({100.0f, 100.0f, 400.0f, ui::CoverTile::height_for(400.0f, tile.style)});
    EXPECT_FLOAT_EQ(tile.cover_rect().h, 225.0f); // 16:9

    ui::Canvas c = canvas();
    tile.draw(c, {"Neon Heartbeat", "The Velvet Static", "EN", 0});
    expect_drawn("resting tile");
    const std::size_t resting = list_.instances().size();

    tile.set_focused(true);
    EXPECT_FLOAT_EQ(tile.focus(), 0.0f); // it eases in
    run(tile, 1.0f);
    EXPECT_NEAR(tile.focus(), 1.0f, 1e-3f);
    ui::Canvas f = canvas();
    tile.draw(f, {"Neon Heartbeat", "The Velvet Static", "EN", 0});
    expect_drawn("focused tile");
    EXPECT_GT(list_.instances().size(), resting); // the glow layers

    tile.set_focused(false, true);
    EXPECT_FLOAT_EQ(tile.focus(), 0.0f);
}

TEST_F(ComponentsNeon, TileWithTextureSkipsThePlaceholder)
{
    ui::CoverTile tile;
    ui::Canvas c = canvas();
    tile.draw(c, {"Neon Heartbeat", "The Velvet Static", "", 0});
    const std::size_t placeholder = list_.instances().size();
    ui::Canvas t = canvas();
    tile.draw(t, {"Neon Heartbeat", "The Velvet Static", "", 7});
    expect_drawn("textured tile");
    // No gradient plates and no initials: fewer shapes than the placeholder.
    EXPECT_LT(list_.instances().size(), placeholder);
}

// ---- pill menu ----

TEST_F(ComponentsNeon, MenuWalksAndActivates)
{
    ui::PillMenu menu;
    menu.set_items({"Sing", "Settings", "Quit"});
    menu.set_bounds({660.0f, 400.0f, 600.0f, menu.preferred_height()});
    EXPECT_FLOAT_EQ(menu.preferred_height(), 3.0f * 104.0f + 2.0f * 30.0f);
    EXPECT_EQ(menu.focus(), 0);

    feedback_.clear();
    EXPECT_EQ(menu.handle(press(Action::confirm), feedback_), Event::activated);
    EXPECT_EQ(menu.activated(), 0);
    EXPECT_TRUE(asked(Cue::select));

    EXPECT_EQ(menu.handle(nav(Direction::down), feedback_), Event::moved);
    EXPECT_EQ(menu.handle(nav(Direction::down), feedback_), Event::moved);
    EXPECT_EQ(menu.focus(), 2);
    feedback_.clear();
    EXPECT_EQ(menu.handle(nav(Direction::down), feedback_), Event::refused);
    EXPECT_TRUE(asked(Cue::error));
    feedback_.clear();
    EXPECT_EQ(menu.handle(repeat(Direction::down), feedback_), Event::refused);
    EXPECT_FALSE(asked(Cue::error)); // a held direction does not machine-gun the cue
    EXPECT_EQ(menu.handle(press(Action::confirm), feedback_), Event::activated);
    EXPECT_EQ(menu.activated(), 2);
    EXPECT_EQ(menu.handle(press(Action::back), feedback_), Event::cancelled);

    menu.style.wrap = true;
    EXPECT_EQ(menu.handle(nav(Direction::down), feedback_), Event::moved);
    EXPECT_EQ(menu.focus(), 0);

    run(menu, 0.5f);
    ui::Canvas c = canvas();
    menu.draw(c);
    expect_drawn("menu");
}

TEST_F(ComponentsNeon, EmptyMenuIgnoresInput)
{
    ui::PillMenu menu;
    EXPECT_EQ(menu.handle(press(Action::confirm), feedback_), Event::none);
    EXPECT_EQ(menu.handle(nav(Direction::down), feedback_), Event::none);
    EXPECT_FLOAT_EQ(menu.preferred_height(), 0.0f);
}

// ---- level strip ----

TEST_F(ComponentsNeon, StripLabelsEveryState)
{
    EXPECT_STREQ(ui::mic_state_label(ui::MicState::none), "No mic");
    EXPECT_STREQ(ui::mic_state_label(ui::MicState::muted), "Muted");
    EXPECT_STREQ(ui::mic_state_label(ui::MicState::connected), "Connected");
}

TEST_F(ComponentsNeon, StripCentresItsPillsAndShowsLevelsOnlyWhenListening)
{
    ui::LevelStrip strip;
    strip.set_entries({{"Singer 1", gfx::Color::rgb(0x3d8bff), ui::MicState::none, 0.7f},
                       {"Singer 2", gfx::Color::rgb(0xff3d5a), ui::MicState::none, 0.0f}});
    strip.set_bounds({0.0f, 960.0f, 1920.0f, 72.0f});
    EXPECT_FLOAT_EQ(strip.shown_level(0), 0.0f); // no mic: no level, whatever was passed

    const gfx::Rect a = strip.pill_rect(fonts_, 0);
    const gfx::Rect b = strip.pill_rect(fonts_, 1);
    EXPECT_LT(a.x + a.w, b.x);
    EXPECT_NEAR((a.x + b.x + b.w) * 0.5f, 960.0f, 0.5f); // centred as a row

    ui::Canvas c = canvas();
    strip.draw(c);
    expect_drawn("strip without mics");
    const std::size_t idle = list_.instances().size();

    strip.set_state(0, ui::MicState::connected, 1.5f); // clamped to 1
    run(strip, 1.0f);
    EXPECT_NEAR(strip.shown_level(0), 1.0f, 1e-3f);
    EXPECT_GT(strip.pill_rect(fonts_, 0).w, a.w); // the meter takes room
    ui::Canvas d = canvas();
    strip.draw(d);
    EXPECT_GT(list_.instances().size(), idle);

    strip.set_state(0, ui::MicState::muted, 0.9f);
    run(strip, 1.0f);
    EXPECT_NEAR(strip.shown_level(0), 0.0f, 1e-3f);
    strip.set_state(5, ui::MicState::connected, 1.0f); // out of range: ignored
    EXPECT_FLOAT_EQ(strip.shown_level(5), 0.0f);
}

TEST_F(ComponentsNeon, StackedStripHasRoomForFour)
{
    ui::LevelStrip strip;
    strip.style.stacked = true;
    strip.style.gap = 24.0f;
    const gfx::Color color = gfx::Color::rgb(0x3ddc84);
    strip.set_entries({{"Singer 1  /  Controller", color, ui::MicState::none},
                       {"Singer 2  /  Phone 2", color, ui::MicState::none, 0.0f, "Phone away"},
                       {"Singer 3  /  Phone 3", color, ui::MicState::none},
                       {"Singer 4  /  Phone 4", color, ui::MicState::none}});
    strip.set_bounds({0.0f, 960.0f, 1920.0f, 84.0f});
    const gfx::Rect first = strip.pill_rect(fonts_, 0);
    const gfx::Rect last = strip.pill_rect(fonts_, 3);
    EXPECT_GE(first.x, 96.0f);
    EXPECT_LE(last.x + last.w, 1824.0f);
    for (std::size_t i = 0; i < 4; ++i)
        strip.set_state(i, ui::MicState::connected, 0.5f);
    EXPECT_FLOAT_EQ(strip.pill_rect(fonts_, 3).x, last.x); // a state moves nothing
    run(strip, 1.0f);
    ui::Canvas c = canvas();
    strip.draw(c);
    expect_drawn("stacked strip");
}

// ---- grid focus ----

TEST(GridFocus, MovesInsideRowsAndReportsEdges)
{
    ui::GridFocus grid;
    grid.set_layout(10, 4, 2); // rows: 0-3, 4-7, 8-9
    EXPECT_EQ(grid.rows(), 3);
    EXPECT_EQ(grid.move(Direction::left), ui::GridStep::edge);
    EXPECT_EQ(grid.move(Direction::up), ui::GridStep::exit_up);
    EXPECT_EQ(grid.move(Direction::right), ui::GridStep::moved);
    EXPECT_EQ(grid.focus(), 1);
    grid.set_focus(3);
    EXPECT_EQ(grid.move(Direction::right), ui::GridStep::edge); // rows do not wrap
    EXPECT_EQ(grid.move(Direction::down), ui::GridStep::moved);
    EXPECT_EQ(grid.focus(), 7);
    // The last row is short: down lands on its last item.
    EXPECT_EQ(grid.move(Direction::down), ui::GridStep::moved);
    EXPECT_EQ(grid.focus(), 9);
    EXPECT_EQ(grid.move(Direction::down), ui::GridStep::edge);
    EXPECT_EQ(grid.move(Direction::right), ui::GridStep::edge);
    EXPECT_EQ(grid.move(Direction::up), ui::GridStep::moved);
    EXPECT_EQ(grid.focus(), 5);
    EXPECT_EQ(grid.move(Direction::none), ui::GridStep::none);
}

TEST(GridFocus, PagesByRowsAndKeepsTheColumn)
{
    ui::GridFocus grid;
    grid.set_layout(14, 4, 2); // rows: 0-3, 4-7, 8-11, 12-13
    grid.set_focus(1);
    EXPECT_EQ(grid.page(1), ui::GridStep::moved);
    EXPECT_EQ(grid.focus(), 9);
    EXPECT_EQ(grid.page(1), ui::GridStep::moved); // clamped to the last row, same column
    EXPECT_EQ(grid.focus(), 13);
    EXPECT_EQ(grid.page(1), ui::GridStep::edge);
    EXPECT_EQ(grid.page(-1), ui::GridStep::moved);
    EXPECT_EQ(grid.focus(), 5);
    EXPECT_EQ(grid.page(-1), ui::GridStep::moved); // clamped to the first row
    EXPECT_EQ(grid.focus(), 1);
    EXPECT_EQ(grid.page(-1), ui::GridStep::moved); // on the first row: to the very first item
    EXPECT_EQ(grid.focus(), 0);
    EXPECT_EQ(grid.page(-1), ui::GridStep::edge);

    grid.set_focus(6); // column 2
    EXPECT_EQ(grid.page(1), ui::GridStep::moved);
    EXPECT_EQ(grid.focus(), 13); // row 3 is short: its last item
}

TEST(GridFocus, ClampsWhenTheListShrinks)
{
    ui::GridFocus grid;
    grid.set_layout(14, 4, 2);
    grid.set_focus(13);
    grid.set_layout(3, 4, 2);
    EXPECT_EQ(grid.focus(), 2);
    grid.set_layout(0, 4, 2);
    EXPECT_EQ(grid.focus(), 0);
    EXPECT_EQ(grid.rows(), 0);
    EXPECT_EQ(grid.move(Direction::up), ui::GridStep::exit_up); // an empty grid still lets go
    EXPECT_EQ(grid.move(Direction::down), ui::GridStep::none);
    EXPECT_EQ(grid.page(1), ui::GridStep::none);
}

} // namespace
