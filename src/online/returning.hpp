// GoldenNote - How long and how often a console tries to get back to its seat (PROTOCOL.md).
// Copyright (C) 2026 GoldenNote contributors
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

#include "online/protocol.hpp"

#include <atomic>
#include <cstdint>
#include <functional>
#include <optional>

namespace hui::online
{

// The time that returning goes by. Tests put in one that doesn't really wait.
struct ReturnTimer
{
    std::function<std::int64_t()> now_ms;
    std::function<void(std::int64_t ms, const std::atomic<bool> &stop)> wait;

    static ReturnTimer real();
};

class ReturnPlan
{
  public:
    // How long the server keeps a seat, from PROTOCOL.md ("Returning", "A song from start to end").
    static constexpr std::int64_t kSeatMs = 90'000;
    static constexpr std::int64_t kSongLimitMs = 21 * 60'000;
    // The seat's end is only our estimate; the server's answer counts. So a wait that the server
    // asked for may go beyond it by this much, and one more try is made then.
    static constexpr std::int64_t kOneMoreTryMs = 60'000;
    // A connection that held for less doesn't start the pauses anew, or a room that lets us in and
    // breaks at once would be asked every second.
    static constexpr std::int64_t kStableMs = 10'000;

    // Consoles need different seeds: those that lost the same server shall not all come back in
    // the same moment.
    explicit ReturnPlan(std::uint64_t seed) : rng_(seed | 1u)
    {
    }

    void connected(std::int64_t now_ms);
    // What the last `room` says about how long our seat will be kept.
    void heard_room(const RoomSnapshot &room, int seat, std::optional<std::int64_t> clock_offset_ms,
                    std::int64_t now_ms);
    // The connection is gone, or the first try to return failed. Again while away: no effect.
    void lost(std::int64_t now_ms);
    // The seat is gone; what follows is joining the same room anew.
    void seat_gone(std::int64_t now_ms);
    // Used up for today: no song keeps the seat any longer.
    void only_kept_shortly(std::int64_t now_ms);

    // How long to wait before the next try; nothing: there is no seat to return to any more.
    // `asked_s` is what the server wants, 0 if it named nothing.
    std::optional<std::int64_t> next_wait_ms(std::int64_t now_ms, int asked_s);

  private:
    std::uint64_t random();

    std::uint64_t rng_;
    int attempt_ = 0;
    bool away_ = false;
    std::int64_t connected_ms_ = 0;
    std::int64_t kept_until_ms_ = 0;
    // While our singers are in a song: the latest end of it.
    std::optional<std::int64_t> song_end_ms_;
};

} // namespace hui::online
