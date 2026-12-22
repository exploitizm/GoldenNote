// GoldenNote - Where microphone audio comes from: the grains a capture thread hands over.
// Copyright (C) 2026 GoldenNote contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// Privacy: grains live in memory only. Nothing may write them to a file or a
// log, or send them anywhere.

#pragma once

#include "audio/mic_ring.hpp"

#include <array>
#include <cstddef>
#include <cstdint>

namespace hui::audio
{

constexpr int kMicSampleRate = 48000;
constexpr std::uint32_t kMicGrainFrames = 256;
// One channel, always: a device with a microphone on each channel is taken apart where it is
// read, into two sources (pc/audio.hpp), so that nothing of one reaches the other's singer.
constexpr std::uint32_t kMicMaxChannels = 1;

// One block of microphone audio.
struct MicGrain
{
    // When the capture call returned, on the source's clock. This is the END
    // of the grain, late by the scheduler's jitter.
    std::int64_t arrived_us = 0;
    // Counts every grain the source should have delivered. A step of more than
    // one means audio was lost in between: the ring was full, a read failed or
    // the port was reopened.
    std::uint64_t serial = 0;
    std::int32_t silent = 0;  // sceAudioInGetSilentState's value; see voice_state()
    std::uint32_t frames = 0; // valid frames, up to kMicGrainFrames
    std::uint32_t channels = 1;
    std::array<std::int16_t, static_cast<std::size_t>(kMicGrainFrames) * kMicMaxChannels> samples{};
};

// 2.7 s of grains: enough to outlast a long frame stall.
constexpr std::size_t kMicRingGrains = 512;
using MicRing = SpscRing<MicGrain, kMicRingGrains>;

class MicSet; // audio/mic_set.hpp

// Implemented by the console's capture class (platform/ps5/mic_in.hpp) and by
// fakes on the PC. Both calls are made on the frame thread and never block.
class MicSource
{
  public:
    virtual ~MicSource() = default;
    // Takes the oldest grain. False when none waits.
    virtual bool read(MicGrain &out) = 0;
    // Now, on the clock that stamps the grains (on the console the one behind
    // sys::monotonic_us()).
    virtual std::int64_t now_us() const = 0;
    // A computer has several microphones: then they are read through this, not through read().
    virtual MicSet *set()
    {
        return nullptr;
    }
};

} // namespace hui::audio
