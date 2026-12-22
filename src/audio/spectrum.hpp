// GoldenNote - Short, gain-independent frequency profiles for local playback and microphones.
// Copyright (C) 2026 GoldenNote contributors
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once
#include <array>
#include <cstddef>
#include <cstdint>

namespace hui::audio
{
// Unit-length magnitudes, rounded to bytes. All zeros means no usable comparison.
struct Spectrum
{
    std::array<std::uint8_t, 64> bins{};
    bool matches(const Spectrum &other) const;
};

// One per stream. All storage and coefficients are ready before the audio callback.
class SpectrumWindow
{
  public:
    SpectrumWindow();
    void reset();
    void push(float sample);
    Spectrum profile() const;

  private:
    // 32 ms at 6 kHz. One bin every 31.25 Hz through 2 kHz.
    std::array<float, 192> samples_{}, hann_{};
    std::array<float, 64> coeff_{};
    std::size_t written_ = 0;
    unsigned phase_ = 0;
    float sum_ = 0;
};
} // namespace hui::audio
