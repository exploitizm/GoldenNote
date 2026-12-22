// GoldenNote - Lock-free single-producer single-consumer ring for microphone grains.
// Copyright (C) 2026 GoldenNote contributors
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

#include <array>
#include <atomic>
#include <cstddef>

namespace hui::audio
{

// The capture thread pushes, the frame thread pops; neither ever waits for the
// other. A full ring drops the new element, so the capture thread never blocks
// on a slow frame. The elements live inside the object: nothing is allocated.
template <typename T, std::size_t Capacity> class SpscRing
{
    static_assert(Capacity >= 2 && (Capacity & (Capacity - 1)) == 0,
                  "capacity must be a power of two");

  public:
    // Producer side: `fill` writes the slot in place. False when the ring is full.
    template <typename Fill> bool push_with(Fill &&fill)
    {
        const std::size_t head = head_.load(std::memory_order_relaxed);
        if (head - tail_.load(std::memory_order_acquire) >= Capacity)
            return false;
        fill(slots_[head & (Capacity - 1)]);
        head_.store(head + 1, std::memory_order_release);
        return true;
    }

    // Consumer side: takes the oldest element. False when the ring is empty.
    bool pop(T &out)
    {
        const std::size_t tail = tail_.load(std::memory_order_relaxed);
        if (head_.load(std::memory_order_acquire) == tail)
            return false;
        out = slots_[tail & (Capacity - 1)];
        tail_.store(tail + 1, std::memory_order_release);
        return true;
    }

  private:
    std::array<T, Capacity> slots_{};
    // Each index has its own cache line: the two threads write one each.
    alignas(64) std::atomic<std::size_t> head_{0}; // pushed, ever (producer only)
    alignas(64) std::atomic<std::size_t> tail_{0}; // popped, ever (consumer only)
};

} // namespace hui::audio
