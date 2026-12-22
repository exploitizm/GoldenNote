// GoldenNote - Phone Host: the four singers' places, their notes and how well those arrive.
// Copyright (C) 2026 GoldenNote contributors
// SPDX-License-Identifier: GPL-3.0-or-later

#include "net/phones.hpp"

namespace hui::net
{
namespace
{
constexpr std::int64_t kMs = 1'000'000;
constexpr double kClockJumpMs = 50;
// A batch may have waited in a bad network for a while, but a minute-old note is no use and a
// note from the future means a wrong clock. Offsets are good to a few ms.
constexpr std::int64_t kOldestNs = 60'000 * kMs;
constexpr std::int64_t kFutureNs = 250 * kMs;
// Largest phone time or offset that still converts exactly: about 30 years in ms.
constexpr double kLargestMs = 1e12;

std::uint32_t percentile(const std::array<std::uint32_t, 1000> &buckets, std::uint32_t percent)
{
    std::uint64_t total = 0;
    for (const std::uint32_t count : buckets)
        total += count;
    if (total == 0)
        return 0;
    const std::uint64_t wanted = (total * percent + 99) / 100;
    std::uint64_t seen = 0;
    for (std::size_t i = 0; i < buckets.size(); ++i)
    {
        seen += buckets[i];
        if (seen >= wanted)
            return static_cast<std::uint32_t>(i);
    }
    return 0;
}
} // namespace

int midi_note(float hz) noexcept
{
    constexpr double kSemitone = 1.0594630943592953;
    constexpr double kHalf = 1.0293022366434921;
    double upper = 440.0 / 32 * kHalf; // just above A-1, number 9
    if (!(hz > 0) || hz > 20000 || static_cast<double>(hz) < upper / kSemitone)
        return -1;
    int note = 9;
    for (; static_cast<double>(hz) > upper; ++note)
        upper *= kSemitone;
    return note;
}

int Phones::find(std::uint64_t id) const noexcept
{
    for (std::size_t i = 0; i < places_.size(); ++i)
    {
        if (places_[i].stats.used && places_[i].id == id)
            return static_cast<int>(i);
    }
    return -1;
}

int Phones::join(std::uint64_t id, std::uint32_t seq, std::uint8_t address_end, bool by_post,
                 std::int64_t now_ns, int saved, bool hold) noexcept
{
    int at = find(id);
    for (std::size_t i = 0; at < 0 && i < places_.size(); ++i)
    {
        if (!places_[i].stats.used)
            at = static_cast<int>(i);
    }
    if (at < 0 && hold)
        return -1;
    if (at < 0)
    {
        // All places have an owner: the one gone longest, if it has been gone long enough.
        std::int64_t oldest = now_ns - kKeepPlaceNs;
        for (std::size_t i = 0; i < places_.size(); ++i)
        {
            const PhoneStats &stats = places_[i].stats;
            if (!stats.connected && stats.last_seen_ns <= oldest)
            {
                oldest = stats.last_seen_ns;
                at = static_cast<int>(i);
            }
        }
        if (at < 0)
            return -1;
    }

    Place &place = places_[static_cast<std::size_t>(at)];
    if (!place.stats.used || place.id != id)
    {
        // Times already handed out for this place must not run backwards.
        const std::int64_t last_frame_ns = place.last_frame_ns;
        auto generation = place.stats.generation + 1;
        place = {};
        place.stats.generation = generation;
        place.stats.saved_ms = saved;
        place.last_frame_ns = last_frame_ns;
        place.id = id;
        place.stats.used = true;
        place.next_seq = seq;
    }
    if (seq == 0)
        place.next_seq = 0;
    place.stats.connected = true;
    place.stats.by_post = by_post;
    place.stats.address_end = address_end;
    place.stats.last_seen_ns = now_ns;
    ++place.stats.joins;
    return at;
}

void Phones::disconnected(int phone, std::int64_t now_ns) noexcept
{
    if (phone < 0 || static_cast<std::size_t>(phone) >= places_.size())
        return;
    PhoneStats &stats = places_[static_cast<std::size_t>(phone)].stats;
    stats.connected = false;
    stats.hz = 0;
    stats.db = -120;
    stats.last_seen_ns = now_ns;
}

void Phones::follow_clock(Place &place, const Message &message) const noexcept
{
    const double offset = message.offset_ms;
    PhoneStats &stats = place.stats;
    stats.round_trip_us =
        message.rtt_ms < 1e6 ? static_cast<std::uint32_t>(message.rtt_ms * 1000) : 0;
    if (stats.syncs != 0 && offset == place.offset_ms)
        return;
    const double moved = offset - place.offset_ms;
    if (stats.syncs == 0 || moved > kClockJumpMs || moved < -kClockJumpMs)
    {
        if (stats.syncs != 0)
            ++stats.clock_jumps;
        place.offset_low_ms = place.offset_high_ms = offset;
    }
    ++stats.syncs;
    place.offset_ms = offset;
    place.offset_low_ms = offset < place.offset_low_ms ? offset : place.offset_low_ms;
    place.offset_high_ms = offset > place.offset_high_ms ? offset : place.offset_high_ms;
    const double spread = (place.offset_high_ms - place.offset_low_ms) * 1000;
    stats.clock_spread_us = spread < 4e9 ? static_cast<std::uint32_t>(spread) : UINT32_MAX;
}

void Phones::count_delay(Place &place, std::int64_t delay_ns, std::int64_t now_ns) noexcept
{
    const std::int64_t ms = delay_ns < 0 ? 0 : delay_ns / kMs;
    const std::size_t bucket = ms < static_cast<std::int64_t>(kDelayBuckets)
                                   ? static_cast<std::size_t>(ms)
                                   : kDelayBuckets - 1;
    ++place.delays[bucket];
    if (now_ns - place.second_start_ns >= 1000 * kMs)
    {
        if (place.second_count != 0)
            place.stats.delay_ms =
                static_cast<std::uint32_t>(place.second_sum_ns / place.second_count / kMs);
        place.second_start_ns = now_ns;
        place.second_sum_ns = 0;
        place.second_count = 0;
    }
    place.second_sum_ns += ms * kMs;
    ++place.second_count;
}

BatchResult Phones::batch(int phone, const Message &message, std::int64_t now_ns) noexcept
{
    Place &place = places_[static_cast<std::size_t>(phone)];
    PhoneStats &stats = place.stats;
    stats.last_seen_ns = now_ns;
    if (message.seq < place.next_seq)
    {
        ++stats.late;
        return BatchResult::late;
    }
    stats.lost += message.seq - place.next_seq;
    place.next_seq = message.seq + 1;
    ++stats.batches;

    // All or nothing: one impossible time means the clock offset is wrong for the batch.
    std::array<std::int64_t, kMaxNotes> times{};
    for (std::size_t i = 0; i < message.note_count; ++i)
    {
        const double ms = message.notes[i].time_ms + message.offset_ms;
        const bool sane = ms > 0 && ms < kLargestMs;
        times[i] = sane ? static_cast<std::int64_t>(ms * 1e6) : 0;
        if (!sane || times[i] < now_ns - kOldestNs || times[i] > now_ns + kFutureNs)
        {
            ++stats.wrong_time;
            return BatchResult::wrong_time;
        }
    }
    follow_clock(place, message);
    for (std::size_t i = 0; i < message.note_count; ++i)
    {
        if (times[i] <= place.last_frame_ns)
        {
            ++stats.backwards;
            continue;
        }
        const std::int64_t gap = times[i] - place.last_frame_ns;
        if (stats.frames != 0 && gap > 25 * kMs)
        {
            ++stats.gaps;
            const auto gap_ms =
                static_cast<std::uint32_t>(gap / kMs < UINT32_MAX ? gap / kMs : UINT32_MAX);
            stats.max_gap_ms = gap_ms > stats.max_gap_ms ? gap_ms : stats.max_gap_ms;
        }
        place.last_frame_ns = times[i];
        ++stats.frames;
        stats.hz = message.notes[i].hz;
        stats.db = message.notes[i].db;
        count_delay(place, now_ns - times[i], now_ns);
        // A full ring counts what it drops; the numbers here stay true for the network.
        (void)ring_.push(
            {phone, times[i], message.notes[i].hz, message.notes[i].db, stats.generation});
    }
    return BatchResult::ok;
}

PhoneStats Phones::stats(int phone) const noexcept
{
    const Place &place = places_[static_cast<std::size_t>(phone)];
    PhoneStats stats = place.stats;
    stats.delay50_ms = percentile(place.delays, 50);
    stats.delay95_ms = percentile(place.delays, 95);
    return stats;
}
} // namespace hui::net
