// youtube-tv - Playback speed: the speed list, the atempo chain and the clock
// that maps played audio frames back to media time.
// Copyright (C) 2026 BlackBearReloaded
// SPDX-License-Identifier: GPL-3.0-or-later
//
// Pure and header-only so the host unit tests cover what the console player
// (src/platform/ps5/player_ffmpeg.cpp) relies on.
//
// At a speed other than 1.0 the audio sink plays time-stretched samples: one
// second of output holds `rate` seconds of media. The sink counts output
// frames, so the player keeps a list of segments, each one a run of output
// frames written at one rate. A speed change does not throw away the audio
// already buffered at the old speed; it plays out at the old rate and the
// clock follows it exactly, then the new segment starts. Picture and sound
// stay in sync through the change, and the clock never moves backwards.

#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <string>

namespace yt
{

// The speeds the player offers, slowest first, as the official TV app lists
// them; kNormalRateIndex is 1.0.
inline constexpr std::array<double, 8> kPlaybackRates = {0.25, 0.5, 0.75, 1.0,
                                                         1.25, 1.5, 1.75, 2.0};
inline constexpr std::size_t kNormalRateIndex = 3;

// The list's label for a speed: "Normal" for 1.0, else "1.25x" style (the
// caller adds nothing; the screen draws the text as it comes).
inline std::string playback_rate_label(double rate)
{
    if (rate > 0.999 && rate < 1.001)
        return "Normal";
    char text[16];
    // Two decimals, trailing zeros dropped: 0.25 0.5 0.75 1.25 1.5 1.75 2.
    std::snprintf(text, sizeof(text), "%.2f", rate);
    std::string label(text);
    while (!label.empty() && label.back() == '0')
        label.pop_back();
    if (!label.empty() && label.back() == '.')
        label.pop_back();
    return label + "x";
}

// The index in kPlaybackRates nearest to `rate` (Normal for nonsense).
inline std::size_t playback_rate_index(double rate)
{
    std::size_t best = kNormalRateIndex;
    double best_distance = 1.0e9;
    for (std::size_t index = 0; index < kPlaybackRates.size(); ++index)
    {
        const double distance = rate > kPlaybackRates[index] ? rate - kPlaybackRates[index]
                                                             : kPlaybackRates[index] - rate;
        if (distance < best_distance)
        {
            best_distance = distance;
            best = index;
        }
    }
    return best_distance < 0.01 ? best : kNormalRateIndex;
}

// Clamps a requested speed to what the player supports.
inline double clamp_playback_rate(double rate)
{
    if (!(rate >= 0.25)) // also catches NaN
        return rate < 0.25 ? 0.25 : 1.0;
    return rate > 2.0 ? 2.0 : rate;
}

// libavfilter's atempo takes 0.5..100 per instance (ffmpeg 7), so slower
// speeds chain 0.5 instances: 0.25 = 0.5 * 0.5. Fills `factors` (at most
// `capacity`) and returns how many instances the chain has; 1.0 needs none.
inline std::size_t atempo_chain(double rate, double *factors, std::size_t capacity)
{
    if (rate > 0.999 && rate < 1.001)
        return 0;
    std::size_t count = 0;
    while (rate < 0.5 - 1e-9 && count + 1 < capacity)
    {
        factors[count++] = 0.5;
        rate /= 0.5;
    }
    while (rate > 100.0 && count + 1 < capacity)
    {
        factors[count++] = 100.0;
        rate /= 100.0;
    }
    if (count < capacity)
        factors[count++] = rate;
    return count;
}

// The filtergraph text for the chain: "atempo=0.5,atempo=0.5". Empty at 1.0.
inline std::string atempo_filter_spec(double rate)
{
    double factors[4];
    const std::size_t count = atempo_chain(rate, factors, 4);
    std::string spec;
    for (std::size_t index = 0; index < count; ++index)
    {
        char text[32];
        std::snprintf(text, sizeof(text), "%satempo=%.6g", index == 0 ? "" : ",", factors[index]);
        spec += text;
    }
    return spec;
}

// Maps output frames played by the sink to media seconds. Frame indices count
// from the last reset() (a seek or a new video), like the player's written
// counter. Not thread-safe: the player keeps it on the frame thread.
class SegmentClock
{
  public:
    explicit SegmentClock(int output_rate = 48000) : output_rate_(output_rate)
    {
    }

    // Starts over: frame 0 is media time `media_s`, played at `rate`.
    void reset(double media_s, double rate)
    {
        base_s_ = media_s;
        base_frame_ = 0;
        rate_ = rate;
        pending_count_ = 0;
    }

    // From output frame `frame` on (everything written before it keeps its
    // old rate), the sink holds audio at `rate`. Boundaries must not go
    // backwards; a boundary at or before the last one replaces that one's rate.
    void set_rate(double rate, std::uint64_t frame)
    {
        if (frame < last_boundary())
            frame = last_boundary();
        if (pending_count_ > 0 && pending_[pending_count_ - 1].frame == frame)
        {
            pending_[pending_count_ - 1].rate = rate;
            return;
        }
        if (pending_count_ == 0 && frame == base_frame_)
        {
            rate_ = rate;
            return;
        }
        if (pending_count_ == pending_.size())
        {
            // Speed changes faster than the sink plays them out: merge the
            // newest two (the frames between them take the newer rate). Off by
            // at most one short segment, and only under button mashing.
            pending_[pending_count_ - 1].rate = rate;
            return;
        }
        pending_[pending_count_++] = Boundary{frame, rate};
    }

    // Media seconds at `played` output frames. Folds segments the sink has
    // finished into the base, so call it with a non-decreasing count.
    double media_at(std::uint64_t played)
    {
        while (pending_count_ > 0 && played >= pending_[0].frame)
        {
            base_s_ += span_s(pending_[0].frame - base_frame_, rate_);
            base_frame_ = pending_[0].frame;
            rate_ = pending_[0].rate;
            for (std::size_t index = 1; index < pending_count_; ++index)
                pending_[index - 1] = pending_[index];
            --pending_count_;
        }
        if (played < base_frame_)
            played = base_frame_;
        return base_s_ + span_s(played - base_frame_, rate_);
    }

    // Shifts the timeline so that `played` frames map to `media_s` (resume
    // after a pause keeps the clock where it stopped).
    void rebase(double media_s, std::uint64_t played)
    {
        base_s_ += media_s - media_at(played);
    }

    // The rate of the newest segment (what freshly written audio plays at).
    double newest_rate() const
    {
        return pending_count_ > 0 ? pending_[pending_count_ - 1].rate : rate_;
    }
    std::size_t pending() const
    {
        return pending_count_;
    }

  private:
    struct Boundary
    {
        std::uint64_t frame = 0;
        double rate = 1.0;
    };

    double span_s(std::uint64_t frames, double rate) const
    {
        return static_cast<double>(frames) * rate / static_cast<double>(output_rate_);
    }
    std::uint64_t last_boundary() const
    {
        return pending_count_ > 0 ? pending_[pending_count_ - 1].frame : base_frame_;
    }

    int output_rate_;
    double base_s_ = 0.0;
    std::uint64_t base_frame_ = 0;
    double rate_ = 1.0;
    std::array<Boundary, 8> pending_{};
    std::size_t pending_count_ = 0;
};

// Video-only playback runs on the wall clock: `elapsed_s` of wall time is
// `elapsed_s * rate` of media. A hitch longer than `cap_s` (wall) does not
// fast-forward the timeline.
inline double wall_clock_advance(double elapsed_s, double rate, double cap_s = 0.5)
{
    if (!(elapsed_s > 0.0))
        return 0.0;
    if (elapsed_s > cap_s)
        elapsed_s = cap_s;
    return elapsed_s * rate;
}

// Video at a speed above 1.0 produces pictures faster than the screen shows
// them. Of the queued pictures whose time has come, only the newest is worth
// showing; returns how many leading pictures (pts sorted ascending) to skip
// so the one shown is the last due picture. Normal speed never skips.
inline std::size_t superseded_pictures(const double *pts, std::size_t count, double clock,
                                       double rate)
{
    if (rate <= 1.0 || count < 2)
        return 0;
    std::size_t due = 0;
    while (due < count && pts[due] <= clock)
        ++due;
    return due > 1 ? due - 1 : 0;
}

} // namespace yt
