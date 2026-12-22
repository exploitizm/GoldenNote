// GoldenNote - How well the singing fitted the chart in time, for the log.
// Copyright (C) 2026 GoldenNote contributors
// SPDX-License-Identifier: GPL-3.0-or-later

#include "karaoke/timing_fit.hpp"

#include <algorithm>
#include <utility>

namespace karaoke
{

std::size_t sung_moments(double length_s, double frame_s)
{
    constexpr double kLongest = 20 * 60;
    return static_cast<std::size_t>(std::clamp(length_s, 0.0, kLongest) / frame_s) + 1;
}

TimingFit::TimingFit(const PreparedSong &song, std::vector<SungMoment> sung)
    : sung_(std::move(sung)), tolerance_(song.config.tolerance_for(song.difficulty))
{
    notes_.reserve(song.notes.size());
    for (const ScoredNote &note : song.notes)
        notes_.push_back({note.start_s, note.end_s, note.target_midi, note.scored && note.pitched});
    // Rap and free notes have no pitch to hit, so their words would count as missed everywhere.
    std::size_t n = 0;
    std::erase_if(sung_,
                  [&](const SungMoment &m)
                  {
                      while (n < notes_.size() && notes_[n].end_s <= m.song_s)
                          ++n;
                      return n < notes_.size() && notes_[n].start_s <= m.song_s &&
                             !notes_[n].pitched;
                  });
    std::erase_if(notes_, [](const Target &note) { return !note.pitched; });
}

bool TimingFit::step(std::size_t most)
{
    if (sung_.size() < kFewest || notes_.empty())
        return true;
    while (shift_ < kShifts)
    {
        const double late_s = (shift_ * kStepMs - kMostMs) * 0.001;
        for (; at_ < sung_.size(); ++at_)
        {
            if (most == 0)
                return false;
            --most;
            const double song_s = static_cast<double>(sung_[at_].song_s) - late_s;
            while (note_ < notes_.size() && notes_[note_].end_s <= song_s)
                ++note_;
            if (note_ == notes_.size())
                break; // nothing more to hit
            const Target &note = notes_[note_];
            if (song_s >= note.start_s)
                hits_[static_cast<std::size_t>(shift_)] += pitch_credit(
                    folded_distance(static_cast<double>(sung_[at_].midi), note.midi), tolerance_);
        }
        at_ = note_ = 0;
        ++shift_;
    }
    return true;
}

double TimingFit::share(int index) const
{
    return sung_.empty()
               ? 0.0
               : hits_[static_cast<std::size_t>(index)] / static_cast<double>(sung_.size());
}

TimingFit::Result TimingFit::result() const
{
    Result out;
    out.moments = sung_.size();
    out.enough = shift_ == kShifts;
    if (!out.enough)
        return out;
    const int middle = kShifts / 2;
    const auto best = std::max_element(hits_.begin(), hits_.end());
    out.best = share(static_cast<int>(best - hits_.begin()));
    out.unshifted = share(middle);
    out.enough = out.best > 0.0; // not one note was hit: no time is better than another
    // Short notes held shorter still fit at several shifts. Unmoved is the answer if it is one
    // of them, else the middle of those around the best.
    constexpr double kAsGood = 0.02;
    const auto as_good = [&](int i) { return share(i) >= out.best - kAsGood; };
    int first = as_good(middle) ? middle : static_cast<int>(best - hits_.begin()), last = first;
    while (first > 0 && as_good(first - 1))
        --first;
    while (last + 1 < kShifts && as_good(last + 1))
        ++last;
    const auto ms = [](int i) { return i * kStepMs - kMostMs; };
    out.from_ms = ms(first);
    out.to_ms = ms(last);
    out.best_ms = as_good(middle) ? 0 : ms((first + last) / 2);
    return out;
}

} // namespace karaoke
