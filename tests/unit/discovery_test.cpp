// GoldenNote - Text editing, pointer capture and vocal timing.
// Copyright (C) 2026 GoldenNote contributors
// SPDX-License-Identifier: GPL-3.0-or-later

#include "app/search_edit.hpp"
#include "app/pointer.hpp"
#include "app/vocal_breaks.hpp"
#include "app/sing_session.hpp"
#include <gtest/gtest.h>

namespace hui::app
{
TEST(Discovery, Edits)
{
    SearchEdit editor;
    EXPECT_EQ(editor.apply("", "éΛ東\b"), "éΛ");
    EXPECT_EQ(editor.apply("café été ", "\x17"), "café ");
    EXPECT_EQ(editor.apply("x", "\1"), "x");
    EXPECT_TRUE(editor.selected);
    EXPECT_EQ(editor.apply("x", "Вдох"), "Вдох");
    EXPECT_EQ(editor.apply("", "\b\x17"), "");
    EXPECT_EQ(editor.apply(std::string(255, 'a'), "é").size(), 255u);
    EXPECT_EQ(editor.apply("", "\1" + std::string(10000, 't')).size(), 256u);
}
TEST(Discovery, Pointer)
{
    InputFrame in;
    auto &p = in.pointer;
    for (auto [w, h] : {std::pair{1280, 720},
                        {1920, 1080},
                        {2560, 1440},
                        {3840, 2160},
                        {3440, 1440},
                        {1024, 768}})
    {
        p.locate(w / 4, h / 4, w, h, w / 2, h / 2);
        EXPECT_NEAR(p.x, 960, 1);
        EXPECT_NEAR(p.y, 540, 1);
    }
    p.locate(0, 0, 3440, 1440, 3440, 1440);
    EXPECT_LT(p.x, 0);
    p.locate(0, 0, 1024, 768, 1024, 768);
    EXPECT_LT(p.y, 0);
    Targets t;
    t.add({0, 0, 1920, 1080}, 0);
    t.add({10, 10, 100, 30}, 1, Action::count, true);
    p.x = 60;
    p.y = 11;
    t.route(in);
    EXPECT_EQ(in.target, -1);
    p.moved = true;
    t.route(in);
    EXPECT_EQ(in.target, 1);
    EXPECT_EQ(in.pressed, 0u);
    p.click = true;
    t.route(in);
    EXPECT_FLOAT_EQ(in.fraction, .5f);
    EXPECT_EQ(in.pressed, 0u);
    p.click = false;
    p.drag = true;
    p.x = 200;
    t.route(in);
    EXPECT_EQ(in.target, 1);
    EXPECT_EQ(in.fraction, 1);
    p.drag = false;
    p.wheel = -1;
    t.route(in);
    EXPECT_EQ(in.nav, Direction::down);
    t.items.clear();
    in = {};
    p.click = true;
    p.x = 50;
    p.y = 50;
    t.route(in);
    EXPECT_EQ(in.target, -1);
}
TEST(Discovery, Vocals)
{
    auto chart =
        ::karaoke::parse_chart("#BPM:120\n#GAP:10000\n#VIDEOGAP:1\n#END:50000\nP1\n: 0 8 3 a\nB 8 "
                               "60,0\n: 12 4 4 b\n- 16\n: 56 4 4 c\nP2\n: 8 24 4 d\nE\n");
    ASSERT_EQ(chart.tracks.size(), 2u);
    ASSERT_EQ(chart.tempos.size(), 1u);
    EXPECT_DOUBLE_EQ(::karaoke::beat_to_seconds(chart, 56), 23);
    EXPECT_DOUBLE_EQ(::karaoke::seconds_to_beat(chart, 23), 56);
    VocalBreaks gaps;
    gaps.build(chart, {true, false}, -1);
    ASSERT_TRUE(gaps.at(0));
    EXPECT_EQ(gaps.at(0)->kind, VocalBreaks::intro);
    EXPECT_FALSE(gaps.at(10));
    EXPECT_FALSE(gaps.at(11.5));
    ASSERT_TRUE(gaps.at(13));
    EXPECT_EQ(gaps.at(13)->kind, VocalBreaks::instrumental);
    ASSERT_TRUE(gaps.at(24));
    EXPECT_EQ(gaps.at(24)->kind, VocalBreaks::outro);
    chart.end_ms.reset();
    gaps.build(chart, {true, true}, -1);
    EXPECT_FALSE(gaps.at(14));
    EXPECT_FALSE(gaps.at(19));
    EXPECT_FALSE(gaps.at(24));
    SingSession session(std::move(chart));
    session.set_lyrics_ms(100);
    session.update(1000000, 7, true, false, {});
    EXPECT_NEAR(session.picture, 5.9, .001);
    session.update(2000000, 8, false, false, {});
    EXPECT_NEAR(session.picture, 5.9, .001);
    session.update(3000000, 11.2, true, false, {});
    EXPECT_FALSE(gaps.at(session.picture));
    session.restart();
    EXPECT_TRUE(gaps.at(session.picture + .1));
}
} // namespace hui::app
