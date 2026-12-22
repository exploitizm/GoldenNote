// GoldenNote - Server clock offset estimator (7-sample shortest-RTT, server/PROTOCOL.md).
// Copyright (C) 2026 GoldenNote contributors
// SPDX-License-Identifier: GPL-3.0-or-later

#include "online/clock.hpp"

#include <ctime>

namespace hui::online
{

std::int64_t steady_now_ms()
{
    timespec ts{};
    if (clock_gettime(CLOCK_MONOTONIC, &ts) != 0)
        return 0;
    return static_cast<std::int64_t>(ts.tv_sec) * 1000 + ts.tv_nsec / 1000000;
}

void ClockSync::begin(std::int64_t now_ms, bool keep_existing)
{
    (void)now_ms;
    active_ = true;
    in_flight_ = false;
    received_ = 0;
    retries_ = 0;
    if (!keep_existing)
    {
        has_offset_ = false;
        best_rtt_ms_ = 0;
        best_offset_ms_ = 0;
    }
}

void ClockSync::reset()
{
    active_ = false;
    in_flight_ = false;
    received_ = 0;
    retries_ = 0;
    has_offset_ = false;
    best_rtt_ms_ = 0;
    best_offset_ms_ = 0;
}

std::optional<std::int64_t> ClockSync::poll_send(std::int64_t now_ms)
{
    if (!active_)
        return std::nullopt;
    if (in_flight_)
    {
        if (now_ms - asked_ms_ < kRequestTimeoutMs)
            return std::nullopt;
        // Timed out waiting for a reply. If we already have at least one sample, finish;
        // otherwise ask again (PROTOCOL.md: "Use what came, at least one; none within 3 s: ask
        // again").
        in_flight_ = false;
        if (received_ > 0)
        {
            active_ = false;
            return std::nullopt;
        }
        ++retries_;
        if (retries_ > 3)
            retries_ = 3;
    }
    if (received_ >= kTargetSamples)
    {
        active_ = false;
        return std::nullopt;
    }
    pending_c_ = next_c_++;
    asked_ms_ = now_ms;
    in_flight_ = true;
    return pending_c_;
}

void ClockSync::on_reply(std::int64_t c, std::int64_t server_s_ms, std::int64_t now_ms)
{
    if (!in_flight_ || c != pending_c_)
        return;
    in_flight_ = false;
    const std::int64_t rtt = now_ms >= asked_ms_ ? (now_ms - asked_ms_) : 0;
    const std::int64_t mid = asked_ms_ + rtt / 2;
    const std::int64_t offset = server_s_ms - mid;
    if (!has_offset_ || rtt < best_rtt_ms_)
    {
        has_offset_ = true;
        best_rtt_ms_ = rtt;
        best_offset_ms_ = offset;
    }
    ++received_;
    if (received_ >= kTargetSamples)
        active_ = false;
}

} // namespace hui::online
