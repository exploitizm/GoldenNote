// GoldenNote - PC capture, loss and mixer loopback without an audio device.
// Copyright (C) 2026 GoldenNote contributors
// SPDX-License-Identifier: GPL-3.0-or-later

#include "../../pc/capture.hpp"
#include "../../host/fake_room.hpp"
#include "audio/round_trip.hpp"
#include <gtest/gtest.h>
#include <numeric>

namespace
{
using namespace hui;
struct Source : pc::Capture
{
    std::int64_t now = 0;
    std::int64_t now_us() const override
    {
        return now;
    }
};

TEST(PcCapture, BatchTimingAndUnplug)
{
    Source mic;
    std::array<std::int16_t, 768> signal;
    std::iota(signal.begin(), signal.end(), 0);
    mic.receive(std::span(signal).first(96), 2000);
    audio::MicGrain g;
    EXPECT_FALSE(mic.read(g));
    mic.receive(std::span(signal).subspan(96), 16000);
    for (int i = 1; i <= 3; ++i)
    {
        ASSERT_TRUE(mic.read(g));
        EXPECT_EQ(g.serial, unsigned(i));
        EXPECT_EQ(g.frames, 256u);
        EXPECT_EQ(g.channels, 1u);
        EXPECT_EQ(g.samples.back(), 256 * i - 1);
        EXPECT_NEAR(g.arrived_us, i * 16000. / 3, 1);
    }
    mic.receive(std::span(signal).first(96), 18000);
    mic.gap();
    EXPECT_FALSE(mic.read(g));
    mic.receive(std::span(signal).first(256), 1000000);
    ASSERT_TRUE(mic.read(g));
    EXPECT_EQ(g.serial, 5u);
    EXPECT_EQ(g.arrived_us, 1000000);
    EXPECT_EQ(g.samples.back(), 255);
}

TEST(PcCapture, OverflowLeavesASerialGap)
{
    Source mic;
    audio::MicGrain g;
    for (size_t i = 0; i <= audio::kMicRingGrains; ++i)
        mic.receive(g.samples, i * 5333);
    while (mic.read(g))
    {
    }
    auto last = g.serial;
    mic.receive(g.samples, 3000000);
    ASSERT_TRUE(mic.read(g));
    EXPECT_EQ(g.serial, last + 2);
}

TEST(PcCapture, CalibrateBatchedLoopback)
{
    Source mic;
    host::FakeRoom room;
    audio::VoiceInput voice;
    voice.set_source(&mic);
    audio::RoundTrip test;
    auto tick = [&]
    {
        room.advance();
        audio::MicGrain g;
        std::array<std::int16_t, 768> batch;
        for (int i = 0; i < 3; ++i)
        {
            ASSERT_TRUE(room.read(g));
            std::copy(g.samples.begin(), g.samples.end(), batch.begin() + i * 256);
        }
        mic.now = room.now_us();
        mic.receive(batch, g.arrived_us);
        voice.poll();
        test.update();
    };
    tick();
    test.start(voice, &room.mixer);
    for (int i = 0; i < 700 && test.running(); ++i)
        tick();
    ASSERT_EQ(test.results()[0].state, audio::RoundTrip::State::success);
    EXPECT_NEAR(test.results()[0].delay_ms, room.delay, 10);
}
} // namespace
