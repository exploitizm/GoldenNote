// GoldenNote - How long and how often a console tries to get back to its seat (PROTOCOL.md).
// Copyright (C) 2026 GoldenNote contributors
// SPDX-License-Identifier: GPL-3.0-or-later

#include "online/returning.hpp"

#include "online/clock.hpp"

#include <algorithm>
#include <chrono>
#include <iterator>
#include <thread>

namespace hui::online
{

namespace
{

constexpr std::int64_t kPausesMs[] = {1000, 2000, 4000, 8000, 10000};

} // namespace

ReturnTimer ReturnTimer::real()
{
    return {steady_now_ms, [](std::int64_t ms, const std::atomic<bool> &stop)
            {
                const std::int64_t end = steady_now_ms() + ms;
                while (!stop.load(std::memory_order_relaxed))
                {
                    const std::int64_t left = end - steady_now_ms();
                    if (left <= 0)
                        break;
                    std::this_thread::sleep_for(
                        std::chrono::milliseconds(std::min<std::int64_t>(left, 25)));
                }
            }};
}

void ReturnPlan::connected(std::int64_t now_ms)
{
    away_ = false;
    connected_ms_ = now_ms;
}

void ReturnPlan::heard_room(const RoomSnapshot &room, int seat,
                            std::optional<std::int64_t> clock_offset_ms, std::int64_t now_ms)
{
    song_end_ms_.reset();
    if (!room.round)
        return;
    const bool sings = std::any_of(room.round->singers.begin(), room.round->singers.end(),
                                   [&](const RoundSinger &s) { return s.seat == seat; });
    if (!sings)
        return;
    if (room.phase == RoomPhase::singing && room.round->at && clock_offset_ms)
        song_end_ms_ = *room.round->at - *clock_offset_ms + kSongLimitMs;
    else if (room.phase == RoomPhase::singing)
        song_end_ms_ = now_ms + kSongLimitMs;
    else if (room.phase == RoomPhase::preparing)
        song_end_ms_ = now_ms + kSeatMs + kSongLimitMs; // the host may start it without us
}

void ReturnPlan::lost(std::int64_t now_ms)
{
    if (away_)
        return;
    away_ = true;
    if (now_ms - connected_ms_ >= kStableMs)
        attempt_ = 0;
    kept_until_ms_ = std::max(now_ms + kSeatMs, song_end_ms_.value_or(0));
}

void ReturnPlan::seat_gone(std::int64_t now_ms)
{
    song_end_ms_.reset();
    kept_until_ms_ = now_ms + kSeatMs;
}

void ReturnPlan::only_kept_shortly(std::int64_t now_ms)
{
    kept_until_ms_ = std::min(kept_until_ms_, now_ms + kSeatMs);
}

std::optional<std::int64_t> ReturnPlan::next_wait_ms(std::int64_t now_ms, int asked_s)
{
    if (now_ms >= kept_until_ms_)
        return std::nullopt;
    const int last = static_cast<int>(std::size(kPausesMs)) - 1;
    const std::int64_t base =
        asked_s > 0 ? std::int64_t{asked_s} * 1000 : kPausesMs[std::min(attempt_, last)];
    attempt_ = std::min(attempt_ + 1, last);
    if (now_ms + base > kept_until_ms_ + kOneMoreTryMs)
        return std::nullopt;
    // Only ever later than allowed, never sooner.
    const std::int64_t spread = std::clamp<std::int64_t>(base / 2, 1000, 15000);
    return base + static_cast<std::int64_t>(random() % static_cast<std::uint64_t>(spread + 1));
}

std::uint64_t ReturnPlan::random()
{
    // splitmix64: seeds that are close to each other still give numbers far apart.
    rng_ += 0x9e3779b97f4a7c15ull;
    std::uint64_t z = rng_;
    z = (z ^ (z >> 30)) * 0xbf58476d1ce4e5b9ull;
    z = (z ^ (z >> 27)) * 0x94d049bb133111ebull;
    return z ^ (z >> 31);
}

} // namespace hui::online
