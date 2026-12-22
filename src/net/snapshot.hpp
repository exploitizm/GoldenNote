// GoldenNote - Phone Host: hands the newest value from one thread to another without locks.
// Copyright (C) 2026 GoldenNote contributors
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

#include <array>
#include <atomic>

namespace hui::net
{
// Three copies: one being written, one waiting, one being read. The server thread
// publishes its status, the frame thread reads the newest; neither can wait for the
// other, and a half-written status is never seen.
template <typename T> class Snapshot
{
  public:
    // Writer: fill in back(), then publish().
    T &back() noexcept
    {
        return slots_[write_];
    }
    void publish() noexcept
    {
        write_ = waiting_.exchange(write_ | kFresh, std::memory_order_acq_rel) & kIndex;
    }

    // Reader: the newest published value; it stays valid until the next read().
    const T &read() noexcept
    {
        if ((waiting_.load(std::memory_order_relaxed) & kFresh) != 0)
            read_ = waiting_.exchange(read_, std::memory_order_acq_rel) & kIndex;
        return slots_[read_];
    }

  private:
    static constexpr unsigned kFresh = 4;
    static constexpr unsigned kIndex = 3;
    std::array<T, 3> slots_{};
    std::atomic<unsigned> waiting_{1};
    unsigned write_ = 0;
    unsigned read_ = 2;
};
} // namespace hui::net
