// GoldenNote - Compare microphone levels with the game's recent output.
// Copyright (C) 2026 GoldenNote contributors
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once
#include "audio/mic_ring.hpp"
#include "audio/spectrum.hpp"
#include <cstdint>
#include <span>

namespace hui::audio
{
struct BleedConfig
{
    static constexpr std::int64_t radius_us = 80000; // calibration error and early reflections
    static constexpr float output_floor = -44; // below this, even a hot TV is near detector silence
    static constexpr float learn_floor = -32;  // avoid fitting room noise during quiet passages
    static constexpr float initial_db = -10;   // assume the loudest simulated TV until measured
    static constexpr size_t window = 800;      // four seconds of eligible 5 ms frames
    static constexpr size_t warmup = 100;      // half a second before trusting the estimate
    static constexpr unsigned percentile = 15; // allow singing over most of the window
    static constexpr unsigned step_frames = 30;   // 150 ms of a stable, louder leak
    static constexpr float step_tolerance = 1.5f; // reject fluctuating offsets during singing
    static constexpr unsigned near_ceiling_frames = 200; // one second of stronger evidence
    static constexpr float near_ceiling_tolerance = .5f;
    static constexpr float silence_db = -50;       // detector floor, no useful gating below it
    static constexpr float margin_db = 9;          // headroom above expected bleed
    static constexpr float ceiling = -22;          // level gate lets strong voices through
    static constexpr float hysteresis_db = 3;      // smaller margin within a note
    static constexpr std::int64_t hold_us = 45000; // bridge brief dips
};

struct OutputLevel
{
    std::int64_t us;
    float db;
    Spectrum spectrum{};
};
OutputLevel output_level(SpectrumWindow &window, std::int64_t us,
                         std::span<const std::int16_t> stereo);
using LevelRing = SpscRing<OutputLevel, 1024>;
float output_db(std::span<const std::int16_t> stereo);

class OutputHistory
{
  public:
    void poll(LevelRing &ring);
    struct Comparison
    {
        float peak = -120;
        bool match = false;
    };
    Comparison compare(std::int64_t us, const Spectrum *mic = nullptr) const;

  private:
    // More than the mic backlog plus round trip.
    std::array<OutputLevel, 1024> levels_{};
    size_t written_ = 0;
};

// Whole dB bins for both mic levels and mic minus output.
class LevelHistogram
{
  public:
    int add(float db);
    void remove(int bin);
    int percentile(unsigned percent) const;
    unsigned count() const
    {
        return count_;
    }

  private:
    std::array<unsigned, 161> bins_{};
    unsigned count_ = 0;
};

// Song-local state. A restart clears the hold and diagnostics, preserving the room estimate.
struct BleedStats
{
    LevelHistogram accepted, rejected;
    float low = -120, high = -120; // both at the floor when always bypassed
    std::int64_t last_above = -BleedConfig::hold_us - 1;
    unsigned elevated = 0, quiet = 0;
    unsigned matches = 0, suppressed = 0;
    std::int64_t last_match = 0;
    float candidate = 0;
    float leak = BleedConfig::initial_db;
    bool learned = false;
};

class BleedGate
{
  public:
    bool accept(std::int64_t us, float mic, float reference, BleedStats &song, bool phone = false,
                bool match = false);

  private:
    LevelHistogram offsets_;
    std::array<std::uint8_t, BleedConfig::window> recent_{};
    size_t next_ = 0;
};
} // namespace hui::audio
