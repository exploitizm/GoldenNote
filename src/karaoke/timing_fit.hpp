// GoldenNote - How well the singing fitted the chart in time, for the log (docs/ARCHITECTURE.md).
// Copyright (C) 2026 GoldenNote contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// Few points can come from a wrong delay, from lyrics that are drawn too late or from the
// singing. After a song, this moves what was sung against the chart and looks where most of it
// hits: at 0 the times are right, at +100 ms the singer was 100 ms late all the time. It knows
// the scores' rules but gives no points.

#pragma once

#include "karaoke/scoring.hpp"

#include <array>
#include <cstddef>
#include <vector>

namespace karaoke
{

// A pitch frame of a voice that was taken for the singer's own, on the song's time.
struct SungMoment
{
    float song_s = 0.0f;
    float midi = 0.0f;
};

// Room for a song of that length, and never for more than 20 minutes (2 MB).
std::size_t sung_moments(double length_s, double frame_s);

class TimingFit
{
  public:
    static constexpr int kMostMs = 300;
    static constexpr int kStepMs = 20;
    static constexpr int kShifts = 2 * kMostMs / kStepMs + 1;
    // Less than two seconds of singing says nothing.
    static constexpr std::size_t kFewest = 400;

    // `sung` in time order.
    TimingFit(const PreparedSong &song, std::vector<SungMoment> sung);

    // Looks at up to `most` moments, so that a frame can do a piece. True when done.
    bool step(std::size_t most);

    struct Result
    {
        bool enough = false;
        std::size_t moments = 0;
        int best_ms = 0; // plus: the singer was late
        // Every shift in this range hits as much: who holds notes longer or shorter than the
        // chart fits at several. best_ms is its middle, or 0 if that lies in it.
        int from_ms = 0, to_ms = 0;
        double best = 0.0;      // share of the singing that hits the chart there, 0..1
        double unshifted = 0.0; // and as it was sung
    };
    Result result() const; // once step() said true
    // The share at a shift of (index * kStepMs - kMostMs) ms.
    double share(int index) const;

  private:
    struct Target
    {
        double start_s, end_s, midi;
        bool pitched;
    };
    std::vector<Target> notes_;
    std::vector<SungMoment> sung_;
    Tolerance tolerance_;
    std::array<double, kShifts> hits_{};
    int shift_ = 0;
    std::size_t at_ = 0, note_ = 0;
};

} // namespace karaoke
