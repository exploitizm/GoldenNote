// GoldenNote - Audio grain smoothing and capture history.
// Copyright (C) 2026 GoldenNote contributors
// SPDX-License-Identifier: GPL-3.0-or-later

#include "app/song_clock.hpp"
#include <gtest/gtest.h>
using hui::app::SongClock;
TEST(SongClock, Grains)
{
    SongClock c;
    double prev = 0;
    int us = 0;
    for (int i = 0; i < 2000; ++i)
    {
        int dt = i % 2 ? 11700 : 21400;
        us += dt;
        double raw = (us / 10667) * .010667;
        double pos = c.sample(us, raw, true);
        EXPECT_NEAR(pos, raw, .010);
        if (i)
            EXPECT_NEAR(pos - prev, dt * 1e-6, .002);
        prev = pos;
    }
    EXPECT_NEAR(*c.position_at(us - 2000000), prev - 2, .003);
    EXPECT_FALSE(c.position_at(0));
}
TEST(SongClock, PauseBufferSeekAndRestart)
{
    SongClock c;
    for (double start : {0., 30., 0.})
    {
        c.reset();
        EXPECT_FALSE(c.position_at(10000));
        c.sample(0, start, true);
        c.sample(20000, start + .02, true);
        EXPECT_DOUBLE_EQ(c.sample(30000, start + .02, false), start + .02);
        EXPECT_DOUBLE_EQ(c.sample(500000, start + .025, false), start + .02);
        c.sample(510000, start + .02, true);
        c.sample(530000, start + .04, true);
        EXPECT_NEAR(*c.position_at(10000), start + .01, 1e-6);
        EXPECT_FALSE(c.position_at(30000));
        EXPECT_FALSE(c.position_at(505000));
        EXPECT_NEAR(*c.position_at(520000), start + .03, 1e-6);
    }
}
