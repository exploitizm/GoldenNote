// GoldenNote - Song setup.
// Copyright (C) 2026 GoldenNote contributors
// SPDX-License-Identifier: GPL-3.0-or-later

#include "app/song_setup_model.hpp"
#include <algorithm>

namespace hui::app
{
void SongSetupModel::begin(const ::karaoke::SongInfo &song, ::karaoke::Difficulty difficulty,
                           const MicStatus &mics)
{
    duet_ = song.duet;
    parts_.fill({false, 0, difficulty});
    settled_.fill(false);
    if (duet_)
        for (size_t i = 0; i < slots; ++i)
            parts_[i].track = i % 2;
    for (size_t i = 0; i < names_.size(); ++i)
        names_[i] = i < song.singers.size() && !song.singers[i].empty()
                        ? song.singers[i]
                        : "Part " + std::to_string(i + 1);
    sync(mics);
}

void SongSetupModel::sync(const MicStatus &mics)
{
    for (size_t i = 0; i < slots; ++i)
        available_[i] = roster_ ? (*roster_)[i] : mics.singer[i] != ui::MicState::none;
    reconcile();
}

void SongSetupModel::reconcile()
{
    size_t joining = slots;
    for (size_t i = 0; i < slots; ++i)
    {
        const bool on = wanted_[i] && available_[i];
        if (on && !settled_[i])
            joining = i;
        settled_[i] |= on;
        parts_[i].on = on;
    }
    const auto active = std::count_if(parts_.begin(), parts_.end(), [](auto &p) { return p.on; });
    // Never opt a disabled mic back in. Keep the first singer for sing-along.
    if (!active)
        parts_[0].on = true;
    // The first time, who joins a duet takes the part nobody sings. A phone that was away for
    // a moment comes back to the part it had.
    if (joining == slots || !duet_ || active < 2)
        return;
    const size_t track = parts_[joining].track;
    if (std::all_of(parts_.begin(), parts_.end(),
                    [&](auto &p) { return !p.on || p.track == track; }))
        parts_[joining].track ^= 1;
}

bool SongSetupModel::can_toggle(size_t i) const
{
    if (i >= slots || !available_[i])
        return false;
    for (size_t other = 0; other < slots; ++other)
        if (other != i && parts_[other].on)
            return true;
    return !parts_[i].on;
}

bool SongSetupModel::toggle(size_t i)
{
    if (!can_toggle(i))
        return false;
    wanted_[i] = !parts_[i].on;
    reconcile();
    return true;
}

bool SongSetupModel::change_part(size_t i)
{
    if (!duet_ || i >= slots || !parts_[i].on)
        return false;
    parts_[i].track ^= 1;
    return true;
}

bool SongSetupModel::adjust(int step)
{
    int next = int(difficulty()) + step;
    if (next < 0 || next > int(::karaoke::Difficulty::Hard))
        return false;
    for (auto &p : parts_)
        p.difficulty = ::karaoke::Difficulty(next);
    return true;
}
} // namespace hui::app
