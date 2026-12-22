// GoldenNote - Chart fingerprint: the same song on every console, whatever its file is called.
// Copyright (C) 2026 GoldenNote contributors
// SPDX-License-Identifier: GPL-3.0-or-later

#include "karaoke/fingerprint.hpp"

// Plain C without any console or app code, already part of every build.
#include "update/self_update_sha256.h"

#include <algorithm>
#include <cmath>
#include <cstddef>

namespace karaoke
{

namespace
{

constexpr std::size_t kDigits = 32;
constexpr std::size_t kVideoId = 11;
constexpr std::size_t kNoteBytes = 10;

void u8(std::string &out, unsigned v)
{
    out.push_back(static_cast<char>(v & 0xffu));
}

void u32(std::string &out, std::uint32_t v)
{
    const char bytes[4] = {static_cast<char>(v & 0xffu), static_cast<char>((v >> 8) & 0xffu),
                           static_cast<char>((v >> 16) & 0xffu), static_cast<char>(v >> 24)};
    out.append(bytes, sizeof(bytes));
}

void i64(std::string &out, std::int64_t v)
{
    const auto bits = static_cast<std::uint64_t>(v);
    u32(out, static_cast<std::uint32_t>(bits));
    u32(out, static_cast<std::uint32_t>(bits >> 32));
}

// See the header: the border between two steps lies beside the written halves.
std::int64_t grid(double value, double scale)
{
    constexpr double kLimit = 9e15;
    const double steps = std::floor(value * scale + (0.5 + 1.0 / 1024.0));
    if (std::isnan(steps))
    {
        return 0;
    }
    return static_cast<std::int64_t>(std::clamp(steps, -kLimit, kLimit));
}

bool counts(const Note &note)
{
    return note.type != NoteType::Freestyle && note.length > 0;
}

void add_note(std::string &out, const Note &note)
{
    unsigned type = 0;
    bool pitched = true;
    switch (note.type)
    {
    case NoteType::Normal:
    case NoteType::Freestyle: // never gets here, see counts()
        break;
    case NoteType::Golden:
        type = 1;
        break;
    case NoteType::Rap:
        type = 2;
        pitched = false;
        break;
    case NoteType::RapGolden:
        type = 3;
        pitched = false;
        break;
    }
    u8(out, type);
    u32(out, static_cast<std::uint32_t>(note.start_beat));
    u32(out, static_cast<std::uint32_t>(note.length));
    u8(out, pitched ? static_cast<unsigned>((note.pitch % 12 + 12) % 12) : 255u);
}

} // namespace

std::string fingerprint_bytes(const Chart &chart)
{
    std::string out;
    out.reserve(128 + chart.note_count() * (kNoteBytes + 4)); // a phrase has a note at least
    out += "PKFP";
    u32(out, kFingerprintVersion);
    std::string video = chart.youtube_id;
    video.resize(kVideoId, '\0');
    out += video;

    const std::int64_t videogap = grid(chart.videogap_s, 1000.0);
    i64(out, grid(chart.bpm.value_or(0.0), 10000.0));
    i64(out, grid(chart.gap_ms, 1.0));
    i64(out, videogap);
    i64(out, chart.start_s ? std::max<std::int64_t>(0, grid(*chart.start_s, 1000.0) + videogap)
                           : std::int64_t{0});
    u8(out, chart.end_ms ? 1 : 0);
    i64(out, grid(chart.end_ms.value_or(0.0), 1.0));

    // A variable-tempo chart cannot share an online round with its constant-tempo version.
    if (!chart.tempos.empty())
    {
        u32(out, 0xffffffffu);
        u32(out, static_cast<std::uint32_t>(chart.tempos.size()));
        for (auto &t : chart.tempos)
        {
            u32(out, t.beat);
            i64(out, grid(t.bpm, 10000.));
        }
    }
    u32(out, static_cast<std::uint32_t>(chart.tracks.size()));
    for (const Track &track : chart.tracks)
    {
        const auto phrases =
            std::count_if(track.lines.begin(), track.lines.end(), [](const Line &line)
                          { return std::any_of(line.notes.begin(), line.notes.end(), counts); });
        u32(out, static_cast<std::uint32_t>(phrases));
        for (const Line &line : track.lines)
        {
            const auto notes = std::count_if(line.notes.begin(), line.notes.end(), counts);
            if (notes == 0)
            {
                continue;
            }
            u32(out, static_cast<std::uint32_t>(notes));
            for (const Note &note : line.notes)
            {
                if (counts(note))
                {
                    add_note(out, note);
                }
            }
        }
    }
    return out;
}

std::string chart_fingerprint(const Chart &chart)
{
    const std::string bytes = fingerprint_bytes(chart);
    self_update_sha256 hash;
    unsigned char digest[32];
    char text[65];
    self_update_sha256_start(&hash);
    self_update_sha256_add(&hash, bytes.data(), bytes.size());
    self_update_sha256_finish(&hash, digest);
    self_update_sha256_hex(digest, text);
    return std::string(text, kDigits);
}

bool is_fingerprint(std::string_view text)
{
    return text.size() == kDigits &&
           text.find_first_not_of("0123456789abcdef") == std::string_view::npos;
}

} // namespace karaoke
