// GoldenNote - Where the PS4 version's heap came from, for the log and the test screen.
// Copyright (C) 2026 GoldenNote contributors
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

#include <cstddef>
#include <cstdint>

namespace hui::ps4
{

enum class HeapKind
{
    none,
    system,   // the system's flexible memory: Piglet does not need it
    direct,   // Piglet's buffers come from here as well
    flexible, // Piglet's textures come from here as well
};

struct HeapReport
{
    static constexpr int kMaxTries = 6;
    struct Try
    {
        HeapKind kind = HeapKind::none;
        std::size_t size = 0;
        std::int32_t error = 0;
    };
    HeapKind kind = HeapKind::none;
    std::size_t capacity = 0;
    Try tries[kMaxTries];
    int count = 0;
};

const HeapReport &heap_report();
const char *heap_kind_name(HeapKind kind);
std::size_t heap_capacity_bytes();
std::uint64_t heap_oom_count();
void *heap_space(); // for sceLibcMspace calls; null without a heap

} // namespace hui::ps4
