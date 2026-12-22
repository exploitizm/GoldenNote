// GoldenNote - Server clock offset estimator (7-sample shortest-RTT, server/PROTOCOL.md).
// Copyright (C) 2026 GoldenNote contributors
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

#include <cstdint>
#include <optional>

namespace hui::online
{

// Steady monotonic time in milliseconds.
std::int64_t steady_now_ms();

class ClockSync
{
  public:
    static constexpr int kTargetSamples = 7;
    static constexpr std::int64_t kRequestTimeoutMs = 3000;

    // Starts a fresh 7-sample sync (keeps any previous best offset until better arrives
    // if `keep_existing` is true).
    void begin(std::int64_t now_ms, bool keep_existing = false);
    void reset();

    // If a `clock` message should be sent now, returns the `c` value to send.
    std::optional<std::int64_t> poll_send(std::int64_t now_ms);

    // Feeds a server `clock` reply `{c, s}` received at `now_ms`.
    void on_reply(std::int64_t c, std::int64_t server_s_ms, std::int64_t now_ms);

    bool has_offset() const
    {
        return has_offset_;
    }
    bool done() const
    {
        return !active_;
    }
    std::int64_t offset_ms() const
    {
        return best_offset_ms_;
    }
    std::int64_t best_rtt_ms() const
    {
        return best_rtt_ms_;
    }
    int samples_received() const
    {
        return received_;
    }

    // Converts a server timestamp `at` (ms since epoch) to local steady_now_ms().
    std::int64_t local_time_for_server(std::int64_t server_ms) const
    {
        return server_ms - best_offset_ms_;
    }

    // Converts a local steady_now_ms() to estimated server time (ms since epoch).
    std::int64_t server_time_for_local(std::int64_t local_ms) const
    {
        return local_ms + best_offset_ms_;
    }

  private:
    bool active_ = false;
    bool in_flight_ = false;
    std::int64_t next_c_ = 1;
    std::int64_t pending_c_ = 0;
    std::int64_t asked_ms_ = 0;
    int received_ = 0;
    int retries_ = 0;
    bool has_offset_ = false;
    std::int64_t best_rtt_ms_ = 0;
    std::int64_t best_offset_ms_ = 0;
};

} // namespace hui::online
