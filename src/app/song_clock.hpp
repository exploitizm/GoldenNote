// GoldenNote - Smooth audio position and bounded history on the capture clock.
// Copyright (C) 2026 GoldenNote contributors
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once
#include <array>
#include <optional>
#include <cstdint>
#include <algorithm>

namespace hui::app
{
class SongClock
{
    struct Sample
    {
        std::int64_t us;
        double pos;
        bool playing;
    };
    std::array<Sample, 1024> history_{};
    size_t count_ = 0;
    const Sample &at(size_t i) const
    {
        return history_[i % history_.size()];
    }

  public:
    void reset()
    {
        count_ = 0;
    }
    double sample(std::int64_t us, double raw, bool playing)
    {
        double pos = raw;
        if (count_)
        {
            auto prev = at(count_ - 1);
            if (us <= prev.us)
                --count_;
            else if (!playing)
                pos = prev.pos;
            else if (prev.playing)
            {
                // Predict at real time, gently correct phase and bound drift against audio.
                double predicted = prev.pos + (us - prev.us) * 1e-6;
                pos = std::max(prev.pos, std::clamp(predicted + .08 * (raw - predicted), raw - .009,
                                                    raw + .009));
            }
        }
        history_[count_++ % history_.size()] = {us, pos, playing};
        return pos;
    }
    std::optional<double> position_at(std::int64_t us) const
    {
        if (!count_ || us > at(count_ - 1).us)
            return {};
        size_t lo = count_ - std::min(count_, history_.size()), hi = count_;
        if (us < at(lo).us)
            return {};
        while (hi - lo > 1)
        {
            size_t mid = lo + (hi - lo) / 2;
            if (at(mid).us <= us)
                lo = mid;
            else
                hi = mid;
        }
        auto a = at(lo);
        if (!a.playing)
            return {};
        if (hi == count_)
            return a.pos;
        auto b = at(hi);
        return a.pos + (b.pos - a.pos) * double(us - a.us) / double(b.us - a.us);
    }
};
} // namespace hui::app
