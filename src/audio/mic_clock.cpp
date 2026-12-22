// GoldenNote - Turns microphone sample positions into capture times.
// Copyright (C) 2026 GoldenNote contributors
// SPDX-License-Identifier: GPL-3.0-or-later

#include "audio/mic_clock.hpp"

#include "audio/mic_source.hpp"

#include <algorithm>

namespace hui::audio
{
namespace
{

constexpr double kMicrosPerSample = 1e6 / kMicSampleRate;
constexpr std::uint32_t kBucketFrames = kMicSampleRate / 4;
// While the mapping settles it jumps to every better value; afterwards it eases
// there, a fiftieth of the way per grain (about 0.3 s).
constexpr std::uint64_t kSettleFrames = kMicSampleRate / 2;
constexpr double kEase = 0.02;
// A quarter second in which not one grain was less than this late means the
// count is short. One lost grain is 5.33 ms; clock drift stays far below.
constexpr double kLostUs = 4000.0;
// This late at once means the capture stood still (the title was suspended).
constexpr double kStoppedUs = 100000.0;

} // namespace

void MicClock::reset()
{
    *this = MicClock{};
}

double MicClock::time_us(double position) const
{
    return offset_us_ + position * kMicrosPerSample;
}

bool MicClock::add(std::int64_t arrived_us, std::uint32_t frames)
{
    const bool first = samples_ == 0;
    samples_ += frames;
    const double offset =
        static_cast<double>(arrived_us) - static_cast<double>(samples_) * kMicrosPerSample;
    if (first)
        offset_us_ = offset;
    else if (offset - offset_us_ > kStoppedUs)
        return false;

    lowest_[bucket_] = bucket_frames_ == 0 ? offset : std::min(lowest_[bucket_], offset);
    bucket_frames_ += frames;

    double target = lowest_[bucket_];
    for (std::size_t age = 1; age <= filled_; ++age)
        target = std::min(target, lowest_[(bucket_ + kBuckets - age) % kBuckets]);
    if (samples_ <= kSettleFrames)
        offset_us_ = target;
    else
        offset_us_ += (target - offset_us_) * kEase;

    if (bucket_frames_ >= kBucketFrames)
    {
        if (lowest_[bucket_] - offset_us_ > kLostUs)
            return false;
        bucket_ = (bucket_ + 1) % kBuckets;
        bucket_frames_ = 0;
        filled_ = std::min(filled_ + 1, kBuckets - 1);
    }
    return true;
}

} // namespace hui::audio
