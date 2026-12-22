// GoldenNote - Chart-time gaps in the union of active voices.
// Copyright (C) 2026 GoldenNote contributors
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

#include "karaoke/timing.hpp"
#include <algorithm>
#include <vector>
namespace hui::app
{
struct VocalBreaks
{
    enum Kind
    {
        intro,
        instrumental,
        outro
    };
    struct Gap
    {
        double from, to;
        Kind kind;
    };
    std::vector<Gap> gaps;
    void build(const ::karaoke::Chart &chart, const std::vector<bool> &tracks, double start)
    {
        gaps.clear();
        std::vector<std::pair<double, double>> notes;
        for (size_t i = 0; i < std::min(tracks.size(), chart.tracks.size()); ++i)
            if (tracks[i])
                for (auto &line : chart.tracks[i].lines)
                    for (auto &n : line.notes)
                        notes.emplace_back(::karaoke::note_start_s(chart, n),
                                           ::karaoke::note_end_s(chart, n));
        std::sort(notes.begin(), notes.end());
        double last = start;
        bool first = true;
        for (auto [from, to] : notes)
        {
            if (to <= start)
                continue;
            if (from - last >= (first ? 4. : 8.))
                gaps.push_back({last, from, first ? intro : instrumental});
            last = std::max(last, to);
            first = false;
        }
        const double end =
            ::karaoke::song_end_s(chart).value_or(chart.allkaraoke_duration_s.value_or(0));
        if (!first && end - last >= 8)
            gaps.push_back({last, end, outro});
    }
    const Gap *at(double picture) const
    {
        auto it = std::upper_bound(gaps.begin(), gaps.end(), picture,
                                   [](double t, const Gap &g) { return t < g.to; });
        return it != gaps.end() && it->from <= picture ? &*it : nullptr;
    }
};
} // namespace hui::app
