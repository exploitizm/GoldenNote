// GoldenNote - A made-up singer for the host snapshots: a steady tone, no audio hardware.
// Copyright (C) 2026 GoldenNote contributors
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

#include <algorithm>
#include "audio/mic_source.hpp"

#include <cmath>
#include <cstdint>

namespace hui::host
{

// Three grains per poll (16 ms of audio), on a clock of its own, so every run
// draws the same pictures.
class FakeMic final : public audio::MicSource
{
  public:
    // `silent` is the console's silent state: 0 = sound, 1 = no mic, 4 = muted.
    explicit FakeMic(std::int32_t silent, double frequency = 221.53)
        : silent_(silent), frequency_(frequency)
    {
    }
    void set_silent(std::int32_t state)
    {
        silent_ = state;
    }
    // A voice that changes as it sings; 0 or less is a breath (the mic stays on, quiet).
    void set_frequency(double frequency)
    {
        frequency_ = frequency;
    }
    bool read(audio::MicGrain &out) override
    {
        if (left_ == 0)
        {
            left_ = 3;
            return false;
        }
        --left_;
        ++serial_;
        out.serial = serial_;
        out.arrived_us = now_us();
        out.silent = silent_;
        out.frames = audio::kMicGrainFrames;
        out.channels = 1;
        for (std::int16_t &sample : out.samples)
        {
            // A3 and 12 cents, with a second harmonic, at about -18 dBFS.
            phase_ += 2.0 * 3.14159265358979 * std::max(0.0, frequency_) / audio::kMicSampleRate;
            const double v =
                frequency_ > 0 ? 0.16 * std::sin(phase_) + 0.08 * std::sin(2.0 * phase_) : 0.0;
            sample = silent_ == 0 ? static_cast<std::int16_t>(v * 32767.0) : std::int16_t{0};
        }
        return true;
    }
    std::int64_t now_us() const override
    {
        return static_cast<std::int64_t>(serial_ * audio::kMicGrainFrames * 1000000 /
                                         audio::kMicSampleRate);
    }

  private:
    std::int32_t silent_;
    double frequency_;
    std::uint64_t serial_ = 0;
    int left_ = 3;
    double phase_ = 0.0;
};

} // namespace hui::host
