// GoldenNote - Phone Host: the four singers' places, their notes and how well those arrive.
// Copyright (C) 2026 GoldenNote contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// No sockets and no clock of its own: the server passes the time in. Only the server's
// thread uses it; the frame thread gets notes through the ring and numbers through a copy.

#pragma once

#include "net/parse.hpp"
#include "audio/singers.hpp"
#include "net/spsc_ring.hpp"

#include <array>
#include <cstddef>
#include <cstdint>

namespace hui::net
{
constexpr std::size_t kMaxPhones = app::kMaxSingers; // kMaxSingers in the game (D-027)

// What the game's VoiceFrame holds, plus the singer. 100 a second per phone.
struct NoteFrame
{
    std::int32_t phone = 0;   // 0 to 3
    std::int64_t time_ns = 0; // when it was sung, on the console's monotonic clock
    float hz = 0;             // 0: no pitch
    float db = 0;
    unsigned generation = 0;
};
constexpr std::size_t kNoteRing = 1024;
using NoteRing = SpscRing<NoteFrame, kNoteRing>; // 2.5 s of four phones

// Numbers for one phone; a plain copy of this goes to the frame thread.
struct PhoneStats
{
    unsigned generation = 0;
    int saved_ms = -1;
    bool used = false;
    bool connected = false;
    bool by_post = false;
    std::uint8_t address_end = 0; // the last number of its address, for telling phones apart
    float hz = 0;
    float db = -120;
    std::uint32_t delay_ms = 0; // from sung to received, mean of the last second
    std::uint32_t delay50_ms = 0;
    std::uint32_t delay95_ms = 0;
    std::uint32_t batches = 0;
    std::uint32_t lost = 0;       // batches that never came (gaps in the numbering)
    std::uint32_t late = 0;       // came twice or after a newer one; dropped
    std::uint32_t wrong_time = 0; // batches dropped because their times can't be right
    std::uint32_t frames = 0;
    std::uint32_t backwards = 0; // frames not newer than the one before; dropped
    std::uint32_t gaps = 0;      // more than 25 ms between two frames
    std::uint32_t max_gap_ms = 0;
    std::uint32_t joins = 0;
    std::uint32_t syncs = 0;           // different clock offsets seen
    std::uint32_t clock_spread_us = 0; // largest minus smallest offset since the clock jumped
    std::uint32_t clock_jumps = 0;     // offset moved by more than 50 ms: the phone slept
    std::uint32_t round_trip_us = 0;   // of the newest clock measurement
    std::int64_t last_seen_ns = 0;     // console clock; 0 never
};

// The nearest note as a MIDI number (A4 is 69), or -1 without a pitch. No libm.
int midi_note(float hz) noexcept;

enum class BatchResult
{
    ok,
    late,
    wrong_time, // the phone should measure the clock again
};

class Phones
{
  public:
    // A place is given to somebody else only when its phone has been away this long, so a
    // singer whose phone locked keeps number, colour and score.
    static constexpr std::int64_t kKeepPlaceNs = 60'000'000'000;

    explicit Phones(NoteRing &ring) noexcept : ring_{ring}
    {
    }

    // The singer's place (0 to 3), or -1 when all four are taken. `seq` is the number of the
    // next batch; 0 means the page was loaded again and counts from the start. With `hold`
    // (a song is running) nobody's place is given away, however long the phone is gone.
    int join(std::uint64_t id, std::uint32_t seq, std::uint8_t address_end, bool by_post,
             std::int64_t now_ns, int saved = -1, bool hold = false) noexcept;
    // The place already held by this phone, or -1.
    [[nodiscard]] int find(std::uint64_t id) const noexcept;
    void disconnected(int phone, std::int64_t now_ns) noexcept;
    BatchResult batch(int phone, const Message &message, std::int64_t now_ns) noexcept;

    [[nodiscard]] PhoneStats stats(int phone) const noexcept;

  private:
    static constexpr std::size_t kDelayBuckets = 1000; // 1 ms each; the last holds the rest

    struct Place
    {
        std::uint64_t id = 0;
        std::uint32_t next_seq = 0;
        std::int64_t last_frame_ns = 0;
        std::int64_t second_start_ns = 0;
        std::int64_t second_sum_ns = 0;
        std::uint32_t second_count = 0;
        double offset_ms = 0;
        double offset_low_ms = 0;
        double offset_high_ms = 0;
        PhoneStats stats{};
        std::array<std::uint32_t, kDelayBuckets> delays{};
    };

    void follow_clock(Place &place, const Message &message) const noexcept;
    static void count_delay(Place &place, std::int64_t delay_ns, std::int64_t now_ns) noexcept;

    NoteRing &ring_;
    std::array<Place, kMaxPhones> places_{};
};
} // namespace hui::net
