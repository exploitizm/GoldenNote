// GoldenNote - Tests: the microphone's lock-free ring, also between two threads.
// Copyright (C) 2026 GoldenNote contributors
// SPDX-License-Identifier: GPL-3.0-or-later

#include "audio/mic_source.hpp"

#include <gtest/gtest.h>

#include <atomic>
#include <cstdint>
#include <memory>
#include <thread>

namespace
{

using hui::audio::MicGrain;
using hui::audio::SpscRing;

TEST(MicRing, KeepsOrderAndRefusesWhenFull)
{
    SpscRing<int, 4> ring;
    int value = 0;
    EXPECT_FALSE(ring.pop(value));
    for (int round = 0; round < 3; ++round) // past the wrap
    {
        for (int i = 0; i < 4; ++i)
            EXPECT_TRUE(ring.push_with([&](int &slot) { slot = round * 10 + i; }));
        EXPECT_FALSE(ring.push_with([](int &slot) { slot = -1; }));
        for (int i = 0; i < 4; ++i)
        {
            ASSERT_TRUE(ring.pop(value));
            EXPECT_EQ(value, round * 10 + i);
        }
        EXPECT_FALSE(ring.pop(value));
    }
}

// A producer that never waits and a consumer that checks every byte: a torn or
// repeated grain shows as a sample that does not match its serial.
TEST(MicRing, TwoThreadsNeverSeeATornGrain)
{
    constexpr std::uint64_t kGrains = 60000;
    auto ring = std::make_unique<SpscRing<MicGrain, 64>>();
    std::atomic<bool> done{false};
    std::uint64_t pushed = 0;
    std::thread producer(
        [&]
        {
            for (std::uint64_t serial = 1; serial <= kGrains; ++serial)
            {
                const bool fitted = ring->push_with(
                    [&](MicGrain &grain)
                    {
                        grain.serial = serial;
                        grain.arrived_us = static_cast<std::int64_t>(serial * 7);
                        grain.samples.fill(static_cast<std::int16_t>(serial & 0x7fff));
                    });
                pushed += fitted ? 1 : 0;
                if (!fitted)
                    std::this_thread::yield();
            }
            done.store(true, std::memory_order_release);
        });

    std::uint64_t popped = 0;
    std::uint64_t last = 0;
    std::uint64_t bad = 0;
    MicGrain grain;
    for (;;)
    {
        const bool finished = done.load(std::memory_order_acquire);
        if (!ring->pop(grain))
        {
            if (finished)
                break;
            std::this_thread::yield();
            continue;
        }
        ++popped;
        bad += grain.serial <= last ? 1 : 0;
        last = grain.serial;
        bad += grain.arrived_us != static_cast<std::int64_t>(grain.serial * 7) ? 1 : 0;
        for (const std::int16_t sample : grain.samples)
            bad += sample != static_cast<std::int16_t>(grain.serial & 0x7fff) ? 1 : 0;
    }
    producer.join();
    EXPECT_EQ(bad, 0u);
    EXPECT_EQ(popped, pushed);
    EXPECT_GT(popped, 64u);
}

} // namespace
