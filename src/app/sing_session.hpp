// GoldenNote - Performance state for independent singers.
// Copyright (C) 2026 GoldenNote contributors
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once
#include "app/song_clock.hpp"
#include "audio/voice_input.hpp"
#include "audio/bleed_gate.hpp"
#include "karaoke/scoring.hpp"
#include "karaoke/timing_fit.hpp"
#include <cstdint>
#include <optional>
#include <vector>

namespace hui::app
{
struct Part
{
    bool on = false;
    std::size_t track = 0;
    ::karaoke::Difficulty difficulty = ::karaoke::Difficulty::Normal;
};
using Parts = std::array<Part, kMaxSingers>;
struct VoiceBatch
{
    audio::VoiceState state = audio::VoiceState::none;
    std::span<const audio::VoiceFrame> frames{};
    int source = audio::VoiceInput::controller;
    unsigned generation = 0;
    int delay_ms = -1;
};
struct BleedInputs
{
    audio::OutputHistory output;
    std::array<audio::BleedGate, kMaxSingers> gates;
    std::array<int, kMaxSingers> sources{};
    std::array<unsigned, kMaxSingers> generations{};
};
// What a singer sang every 50 ms of song time, for the others in an online room (`pitch` in
// server/PROTOCOL.md): a slot holds the last pitch the gate let through within 25 ms of its time,
// or nothing. Slots up to `sealed` get no more frames. Fixed size: nothing is allocated.
struct PitchGrid
{
    static constexpr int kStepMs = 50;
    static constexpr std::size_t kSlots = 64;
    static constexpr std::int16_t kNone = INT16_MIN;
    static constexpr std::int64_t kNoSlot = INT64_MIN;
    std::array<std::int16_t, kSlots> tenths{};
    std::int64_t open = kNoSlot;   // the newest slot with a frame or known to be silent
    std::int64_t sealed = kNoSlot; // the newest slot that can't change any more

    static std::int64_t slot_at(double song_s);
    // One frame at song time `t`; `chart_pitch` counts only when `valid`.
    void add(double t, double chart_pitch, bool valid);
    // No frame earlier than `t` comes any more.
    void seal(double t);
    // Up to `most` slots, the last one `last` (at most `sealed`), oldest first; slots it no
    // longer holds or never had are nothing.
    void recent(std::int64_t last, std::size_t most, std::vector<std::optional<int>> &out) const;

  private:
    void open_to(std::int64_t slot);
};
struct Singer
{
    audio::BleedStats bleed;
    std::optional<::karaoke::Scorer> scorer;
    std::array<::karaoke::LivePitch, 320> trail{};
    PitchGrid grid;
    size_t used = 0, dropped = 0, late = 0;
    std::int64_t round_trip_us = 0;
    double advanced = -1e20;
    double framed = -1e20; // song time of the newest frame that really came
    bool heard = false, closed = false;
    double word_until = 0;
    std::string_view word;
    // What was sung, for the log's line on timing after the song. Only in memory, and only
    // as long as that takes.
    std::vector<::karaoke::SungMoment> sung;
};
class SingSession
{
  public:
    explicit SingSession(::karaoke::Chart song, Parts parts = {Part{true}, Part{}},
                         std::int64_t round_trip_us = 280000);
    void restart();
    void update(std::int64_t now, double raw, bool playing, bool ended,
                const std::array<VoiceBatch, kMaxSingers> &voices, BleedInputs *bleed = nullptr);
    double seek_s() const;
    // Draws the song this much earlier (minus) or later (plus) than its sound. Only `picture`
    // follows; scoring and the end of the song go by `position`.
    void set_lyrics_ms(int ms)
    {
        lyrics_s_ = ms * .001;
        picture = position - lyrics_s_;
    }
    const ::karaoke::Chart chart;
    const Parts parts;
    const std::int64_t fallback_us;
    std::array<Singer, kMaxSingers> singers;
    double position = 0; // where the song's sound is
    double picture = 0;  // what is drawn
    double end = 0;
    bool draining = false, finished = false;

  private:
    double chart_time(double media) const;
    SongClock clock_;
    double lyrics_s_ = 0;
    std::int64_t deadline_ = 0;
};
} // namespace hui::app
