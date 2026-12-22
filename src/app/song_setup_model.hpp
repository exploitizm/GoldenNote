// GoldenNote - Song setup.
// Copyright (C) 2026 GoldenNote contributors
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once
#include "app/context.hpp"
#include "karaoke/library.hpp"
#include <optional>

namespace hui::app
{
class SongSetupModel
{
  public:
    static constexpr size_t slots = kMaxSingers;
    void begin(const ::karaoke::SongInfo &song, ::karaoke::Difficulty difficulty,
               const MicStatus &mics);
    void sync(const MicStatus &mics);
    void enable(size_t i)
    {
        wanted_[i] = true;
    }
    // In an online room it isn't the microphone that counts but the place in the room: whoever has
    // one sings until turned off, also while their phone is away, and whoever came later sings the
    // next song. nullopt: not online. Takes effect with the next begin() or sync().
    using Roster = std::array<bool, kMaxSingers>;
    void set_roster(const std::optional<Roster> &roster)
    {
        roster_ = roster;
    }
    // At least one singer stays on.
    bool can_toggle(size_t i) const;
    bool toggle(size_t i);
    // Everybody chooses freely; a duet with one part left over is a solo of the other.
    bool change_part(size_t i);
    bool adjust(int step);
    const Parts &parts() const
    {
        return parts_;
    }
    bool sing_along() const
    {
        return parts_[0].on && !available_[0];
    }
    bool duet() const
    {
        return duet_;
    }
    std::string_view name(size_t i) const
    {
        return names_[parts_[i].track];
    }
    ::karaoke::Difficulty difficulty() const
    {
        return parts_[0].difficulty;
    }

  private:
    // Only these preferences survive begin(). A disconnected mic never erases a choice.
    std::array<bool, kMaxSingers> wanted_{true, true, true, true};
    std::array<bool, kMaxSingers> available_{};
    std::optional<Roster> roster_;
    std::array<bool, kMaxSingers> settled_{}; // who has sung along in this song's setup
    Parts parts_{};
    bool duet_ = false;
    std::array<std::string, 2> names_;
    void reconcile();
};
} // namespace hui::app
