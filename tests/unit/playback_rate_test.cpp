// youtube-tv - Unit tests for the playback speed helpers.
// Copyright (C) 2026 BlackBearReloaded
// SPDX-License-Identifier: GPL-3.0-or-later

#include "yt/playback_rate.hpp"

#include <gtest/gtest.h>

namespace
{

constexpr int kRate = 48000;

TEST(PlaybackRate, ListMatchesTheTvApp)
{
    ASSERT_EQ(yt::kPlaybackRates.size(), 8u);
    EXPECT_DOUBLE_EQ(yt::kPlaybackRates.front(), 0.25);
    EXPECT_DOUBLE_EQ(yt::kPlaybackRates.back(), 2.0);
    EXPECT_DOUBLE_EQ(yt::kPlaybackRates[yt::kNormalRateIndex], 1.0);
}

TEST(PlaybackRate, Labels)
{
    EXPECT_EQ(yt::playback_rate_label(1.0), "Normal");
    EXPECT_EQ(yt::playback_rate_label(0.25), "0.25x");
    EXPECT_EQ(yt::playback_rate_label(0.5), "0.5x");
    EXPECT_EQ(yt::playback_rate_label(1.75), "1.75x");
    EXPECT_EQ(yt::playback_rate_label(2.0), "2x");
}

TEST(PlaybackRate, IndexAndClamp)
{
    EXPECT_EQ(yt::playback_rate_index(1.5), 5u);
    EXPECT_EQ(yt::playback_rate_index(0.25), 0u);
    EXPECT_EQ(yt::playback_rate_index(3.3), yt::kNormalRateIndex);
    EXPECT_DOUBLE_EQ(yt::clamp_playback_rate(0.1), 0.25);
    EXPECT_DOUBLE_EQ(yt::clamp_playback_rate(9.0), 2.0);
    EXPECT_DOUBLE_EQ(yt::clamp_playback_rate(1.25), 1.25);
}

TEST(PlaybackRate, AtempoChainSplitsBelowHalf)
{
    double factors[4];
    EXPECT_EQ(yt::atempo_chain(1.0, factors, 4), 0u);
    ASSERT_EQ(yt::atempo_chain(0.25, factors, 4), 2u);
    EXPECT_DOUBLE_EQ(factors[0], 0.5);
    EXPECT_DOUBLE_EQ(factors[1], 0.5);
    ASSERT_EQ(yt::atempo_chain(0.5, factors, 4), 1u);
    EXPECT_DOUBLE_EQ(factors[0], 0.5);
    ASSERT_EQ(yt::atempo_chain(2.0, factors, 4), 1u);
    EXPECT_DOUBLE_EQ(factors[0], 2.0);
    EXPECT_EQ(yt::atempo_filter_spec(0.25), "atempo=0.5,atempo=0.5");
    EXPECT_EQ(yt::atempo_filter_spec(0.75), "atempo=0.75");
    EXPECT_EQ(yt::atempo_filter_spec(1.0), "");
    for (double rate : yt::kPlaybackRates)
    {
        const std::size_t count = yt::atempo_chain(rate, factors, 4);
        double product = 1.0;
        for (std::size_t index = 0; index < count; ++index)
        {
            EXPECT_GE(factors[index], 0.5);
            EXPECT_LE(factors[index], 100.0);
            product *= factors[index];
        }
        EXPECT_NEAR(product, rate, 1e-9);
    }
}

TEST(SegmentClock, NormalSpeedIsFramesOverRate)
{
    yt::SegmentClock clock(kRate);
    clock.reset(10.0, 1.0);
    EXPECT_DOUBLE_EQ(clock.media_at(0), 10.0);
    EXPECT_DOUBLE_EQ(clock.media_at(kRate), 11.0);
}

TEST(SegmentClock, BufferedAudioPlaysOutAtTheOldRate)
{
    yt::SegmentClock clock(kRate);
    clock.reset(0.0, 1.0);
    EXPECT_DOUBLE_EQ(clock.media_at(kRate), 1.0);
    // 1.5 s were written at 1.0 when the speed went to 2.0.
    clock.set_rate(2.0, kRate * 3 / 2);
    EXPECT_DOUBLE_EQ(clock.media_at(kRate * 3 / 2), 1.5);
    // One more second of output at 2x is two seconds of media.
    EXPECT_DOUBLE_EQ(clock.media_at(kRate * 5 / 2), 3.5);
    EXPECT_EQ(clock.pending(), 0u);
}

TEST(SegmentClock, NeverRunsBackwardsAcrossChanges)
{
    yt::SegmentClock clock(kRate);
    clock.reset(5.0, 1.0);
    clock.set_rate(0.25, 24000);
    clock.set_rate(2.0, 36000);
    clock.set_rate(0.5, 48000);
    double last = -1.0;
    for (std::uint64_t played = 0; played <= 96000; played += 1000)
    {
        const double media = clock.media_at(played);
        EXPECT_GE(media, last);
        last = media;
    }
    // 0.5 s at 1x + 0.25 s at 0.25x + 0.25 s at 2x + 1 s at 0.5x.
    EXPECT_DOUBLE_EQ(last, 5.0 + 0.5 + 0.0625 + 0.5 + 0.5);
}

TEST(SegmentClock, RebaseKeepsTheClockWhereItStopped)
{
    yt::SegmentClock clock(kRate);
    clock.reset(0.0, 1.5);
    const double at = clock.media_at(kRate);
    EXPECT_DOUBLE_EQ(at, 1.5);
    clock.rebase(at, kRate / 2); // the sink dropped half a second while paused
    EXPECT_DOUBLE_EQ(clock.media_at(kRate / 2), 1.5);
    EXPECT_DOUBLE_EQ(clock.media_at(kRate), 1.5 + 0.75);
}

TEST(SegmentClock, ChangeAtTheSegmentStartReplacesTheRate)
{
    yt::SegmentClock clock(kRate);
    clock.reset(2.0, 1.0);
    clock.set_rate(1.75, 0);
    EXPECT_EQ(clock.pending(), 0u);
    EXPECT_DOUBLE_EQ(clock.newest_rate(), 1.75);
    EXPECT_DOUBLE_EQ(clock.media_at(kRate), 3.75);
}

TEST(SegmentClock, ManyChangesMergeInsteadOfGrowing)
{
    yt::SegmentClock clock(kRate);
    clock.reset(0.0, 1.0);
    for (int step = 1; step <= 20; ++step)
        clock.set_rate(step % 2 ? 2.0 : 0.5, static_cast<std::uint64_t>(step) * 100);
    EXPECT_LE(clock.pending(), 8u);
    EXPECT_DOUBLE_EQ(clock.newest_rate(), 0.5);
    double last = -1.0;
    for (std::uint64_t played = 0; played <= 4000; played += 50)
    {
        const double media = clock.media_at(played);
        EXPECT_GE(media, last);
        last = media;
    }
}

TEST(WallClock, ScalesAndCaps)
{
    EXPECT_DOUBLE_EQ(yt::wall_clock_advance(0.1, 2.0), 0.2);
    EXPECT_DOUBLE_EQ(yt::wall_clock_advance(0.1, 0.25), 0.025);
    EXPECT_DOUBLE_EQ(yt::wall_clock_advance(3.0, 1.0), 0.5);
    EXPECT_DOUBLE_EQ(yt::wall_clock_advance(-1.0, 1.0), 0.0);
}

TEST(SupersededPictures, OnlyAboveNormalSpeed)
{
    const double pts[] = {1.00, 1.0167, 1.0333, 1.05};
    EXPECT_EQ(yt::superseded_pictures(pts, 4, 1.04, 1.0), 0u);
    EXPECT_EQ(yt::superseded_pictures(pts, 4, 1.04, 2.0), 2u);
    EXPECT_EQ(yt::superseded_pictures(pts, 4, 0.9, 2.0), 0u);
    EXPECT_EQ(yt::superseded_pictures(pts, 4, 2.0, 2.0), 3u);
}

} // namespace
