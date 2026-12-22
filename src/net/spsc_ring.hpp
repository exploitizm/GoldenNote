// GoldenNote - Phone Host: lock-free single-producer single-consumer ring (from the Mic Probe).
// Copyright (C) 2026 GoldenNote contributors
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

#include <array>
#include <atomic>
#include <cstddef>
#include <cstdint>

namespace hui::net
{
// The server thread pushes, the frame thread pops; neither ever waits for the
// other. A full ring drops the new element and counts it, so the server thread
// never blocks on a slow frame.
template <typename T, std::size_t Capacity> class SpscRing
{
    static_assert(Capacity >= 2 && (Capacity & (Capacity - 1)) == 0,
                  "capacity must be a power of two");

  public:
    // Producer side. `fill` writes the slot in place, so large elements are
    // not copied twice.
    template <typename Fill> bool push_with(Fill &&fill) noexcept
    {
        const std::size_t head = head_.load(std::memory_order_relaxed);
        const std::size_t tail = tail_.load(std::memory_order_acquire);
        if (head - tail >= Capacity)
        {
            dropped_.fetch_add(1, std::memory_order_relaxed);
            return false;
        }
        fill(slots_[head & (Capacity - 1)]);
        head_.store(head + 1, std::memory_order_release);
        return true;
    }

    bool push(const T &value) noexcept
    {
        return push_with([&value](T &slot) { slot = value; });
    }

    // Consumer side: the oldest element, or nullptr. Call release() when done.
    [[nodiscard]] const T *peek() const noexcept
    {
        const std::size_t tail = tail_.load(std::memory_order_relaxed);
        const std::size_t head = head_.load(std::memory_order_acquire);
        return head == tail ? nullptr : &slots_[tail & (Capacity - 1)];
    }

    void release() noexcept
    {
        tail_.store(tail_.load(std::memory_order_relaxed) + 1, std::memory_order_release);
    }

    bool pop(T &out) noexcept
    {
        const T *slot = peek();
        if (slot == nullptr)
            return false;
        out = *slot;
        release();
        return true;
    }

    // Consumer side, only while the producer is parked.
    void clear() noexcept
    {
        tail_.store(head_.load(std::memory_order_acquire), std::memory_order_release);
    }

    [[nodiscard]] std::uint64_t dropped() const noexcept
    {
        return dropped_.load(std::memory_order_relaxed);
    }

  private:
    std::array<T, Capacity> slots_{};
    alignas(64) std::atomic<std::size_t> head_{0};
    alignas(64) std::atomic<std::size_t> tail_{0};
    std::atomic<std::uint64_t> dropped_{0};
};
} // namespace hui::net
