// GoldenNote - Split variable recording batches into timestamped mic grains.
// Copyright (C) 2026 GoldenNote contributors
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once
#include "audio/mic_source.hpp"
#include <algorithm>
#include <span>

namespace hui::pc
{
class Capture : public audio::MicSource
{
  public:
    // Producer only. Never join samples across an unplug or a failed read.
    void gap()
    {
        ++serial_;
        partial_.frames = 0;
    }
    // end_us is the time of the last sample in this batch. Backdate earlier
    // grain boundaries, including one that straddles two callbacks.
    void receive(std::span<const std::int16_t> samples, std::int64_t end_us)
    {
        while (!samples.empty())
        {
            auto n = std::min(samples.size(), partial_.samples.size() - partial_.frames);
            std::copy_n(samples.begin(), n, partial_.samples.begin() + partial_.frames);
            samples = samples.subspan(n);
            partial_.frames += n;
            if (partial_.frames == audio::kMicGrainFrames)
            {
                partial_.arrived_us = end_us - static_cast<std::int64_t>(samples.size()) * 1000000 /
                                                   audio::kMicSampleRate;
                partial_.serial = ++serial_; // count even when the ring overflows
                ring_.push_with([&](audio::MicGrain &g) { g = partial_; });
                partial_.frames = 0;
            }
        }
    }
    bool read(audio::MicGrain &out) override
    {
        return ring_.pop(out);
    }

  private:
    audio::MicRing ring_;
    audio::MicGrain partial_;
    std::uint64_t serial_ = 0;
};
// A device with one microphone on the left channel and another on the right. Either may be null.
inline void receive_pair(std::span<const std::int16_t> samples, std::int64_t end_us, Capture *left,
                         Capture *right)
{
    std::int16_t one[audio::kMicGrainFrames];
    while (samples.size() >= 2)
    {
        const std::size_t frames = std::min(samples.size() / 2, std::size(one));
        const auto rest = static_cast<std::int64_t>(samples.size() / 2 - frames);
        const std::int64_t end = end_us - rest * 1000000 / audio::kMicSampleRate;
        for (std::size_t channel = 0; channel < 2; ++channel)
        {
            Capture *const to = channel == 0 ? left : right;
            if (to == nullptr)
                continue;
            for (std::size_t i = 0; i < frames; ++i)
                one[i] = samples[2 * i + channel];
            to->receive({one, frames}, end);
        }
        samples = samples.subspan(2 * frames);
    }
}
} // namespace hui::pc
