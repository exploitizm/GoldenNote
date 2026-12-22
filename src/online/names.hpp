// GoldenNote - Generated singer names from two word lists plus a number (docs/ONLINE.md).
// Copyright (C) 2026 GoldenNote contributors
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>

namespace hui::online
{

// Wire limits from server/PROTOCOL.md: lists may only ever grow at the end, up to 1024 entries.
inline constexpr int kMaxWordIndex = 1023;
inline constexpr int kMaxNameNumber = 99;

struct SingerName
{
    int first = 0;
    int second = 0;
    int number = 0;

    bool operator==(const SingerName &) const = default;
};

// Word lists (128 friendly English words each; only ever append at the end).
std::size_t first_word_count();
std::size_t second_word_count();
std::string_view first_word(int index);
std::string_view second_word(int index);

// Formats a name as "First Second NN". If either word index is unknown (from a newer game
// version) or out of range, returns "Singer <fallback_place>" (PROTOCOL.md).
std::string format_name(const SingerName &name, int fallback_place = 1);

// Deterministic PRNG helper for choosing a new name; avoids repeating `avoid`.
SingerName make_random_name(std::uint64_t *rng_state, const SingerName *avoid = nullptr);

// Seeds a PRNG state from a steady clock / entropy source.
std::uint64_t seed_name_rng();

} // namespace hui::online
