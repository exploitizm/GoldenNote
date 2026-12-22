// GoldenNote - Simulated acoustic path from the game mixer to a jittery controller mic.
// Copyright (C) 2026 GoldenNote contributors
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once
#include "audio/mixer.hpp"
#include "audio/mic_source.hpp"
#include <algorithm>
#include <cmath>
#include <vector>
namespace hui::host
{
class FakeRoom final : public audio::MicSource
{
  public:
    audio::Mixer mixer;
    int delay = 287, silent = 0, clicks = 0;
    bool output = true, talking = false, tv = true, variable = false, slam = false,
         vanished = false;
    float echo = .8f;
    // 16 ms of output per frame. Delay the frame polling independently of submission.
    void advance()
    {
        for (int g = 0; g < 3; ++g)
        {
            std::int16_t out[512];
            mixer.render(out, 256);
            if (output)
                mixer.submitted(time());
            if (out[0])
            {
                ++clicks;
                int d = variable ? delay + (clicks % 4) * 55 : delay;
                for (int i = 0; i < 256; ++i)
                {
                    auto at = (frame_ + d * 48 + i) % room_.size();
                    if (tv)
                    {
                        room_[at] += out[2 * i] * .2f;
                        room_[(at + 48 * 37) % room_.size()] += out[2 * i] * .2f * echo;
                    }
                }
                if (slam && (clicks == 4 || clicks == 8))
                    for (int i = 0; i < 2400; ++i)
                        room_[(frame_ + d * 48 + i) % room_.size()] += 25000 * std::sin(i * .042);
            }
            audio::MicGrain &grain = grains_[g];
            grain.serial = ++serial_;
            grain.frames = 256;
            grain.silent = silent;
            for (auto &v : grain.samples)
            {
                auto &sample = room_[frame_ % room_.size()];
                rng_ = rng_ * 1664525u + 1013904223u;
                // Uniform noise RMS 990 vs ~3900 for the received tone (12 dB).
                double x = sample + 1715 * (double(rng_) / 2147483648. - 1);
                if (talking)
                    x += 14000 * std::sin(.028 * frame_ + 12 * std::sin(.0005 * frame_)) +
                         6000 * std::sin(.054 * frame_);
                v = silent ? 0 : static_cast<std::int16_t>(std::clamp(x, -32768., 32767.));
                sample = 0;
                ++frame_;
            }
            grain.arrived_us = time() + (serial_ % 3 == 1 ? 666 : 0);
        }
        next_ = 0;
    }
    bool read(audio::MicGrain &out) override
    {
        if (vanished || next_ == 3)
            return false;
        out = grains_[next_++];
        return true;
    }
    std::int64_t now_us() const override
    {
        return time() + 700;
    }

  private:
    std::int64_t time() const
    {
        return 1000000 + frame_ * 1000000 / 48000;
    }
    std::vector<double> room_ = std::vector<double>(48000);
    std::int64_t frame_ = 0;
    unsigned rng_ = 42, serial_ = 0;
    audio::MicGrain grains_[3];
    int next_ = 3;
};
} // namespace hui::host
