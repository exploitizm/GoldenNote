// GoldenNote - Turns microphone sample positions into capture times.
// Copyright (C) 2026 GoldenNote contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// Grains arrive 4.6-6.0 ms apart although each holds exactly 5.33 ms of audio,
// so a grain's own stamp is not a usable time for the sound in it. What is
// steady is the difference between the stamps and the sample count: a grain can
// arrive late but never before its last sample was captured, so the smallest
// difference over the last two seconds is the true one. Looking back only two
// seconds lets the mapping follow a capture clock that runs slightly fast or
// slow (100 ppm moves it 0.2 ms in that time); easing towards it keeps the
// times smooth.

#pragma once

#include <array>
#include <cstddef>
#include <cstdint>

namespace hui::audio
{

class MicClock
{
  public:
    // Forgets the mapping; sample positions start at 0 again.
    void reset();

    // Counts a grain of `frames` samples that arrived at `arrived_us`. False
    // when the stamps show that audio went missing before it without the
    // source noticing (the count fell behind the clock): the mapping is wrong
    // from then on and the caller starts over.
    [[nodiscard]] bool add(std::int64_t arrived_us, std::uint32_t frames);

    // Samples counted since reset().
    std::uint64_t samples() const
    {
        return samples_;
    }
    // When the sample at `position` (fractions allowed) was captured.
    double time_us(double position) const;

  private:
    // Eight buckets of a quarter second, each with its smallest difference.
    static constexpr std::size_t kBuckets = 8;

    std::uint64_t samples_ = 0;
    double offset_us_ = 0.0; // the time of sample 0
    std::array<double, kBuckets> lowest_{};
    std::size_t bucket_ = 0;          // the one being filled
    std::size_t filled_ = 0;          // complete buckets, up to kBuckets - 1
    std::uint32_t bucket_frames_ = 0; // samples in the one being filled
};

} // namespace hui::audio
