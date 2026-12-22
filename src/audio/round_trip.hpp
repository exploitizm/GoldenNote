// GoldenNote - Measure speaker-to-microphone delay on the frame thread.
// Copyright (C) 2026 GoldenNote contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// One series of clicks, and every microphone judges it by itself: one that is away, muted
// or too noisy fails alone.

#pragma once
#include "audio/mixer.hpp"
#include "audio/voice_input.hpp"

namespace hui::audio
{
class RoundTrip final : private MicListener
{
  public:
    enum class State
    {
        idle,
        running,
        success,
        noisy,
        silent,
        inconsistent,
        muted,
        missing,
        unheard, // the phone is there, but its microphone was never started
        output
    };
    static constexpr int clicks = 12;
    static constexpr std::size_t kInputs = VoiceInput::kInputs;
    // The delays a click can be found at, and so the only ones that can be measured.
    static constexpr int kMinMs = 30, kMaxMs = 800;

    // What one microphone heard.
    struct Result
    {
        State state = State::idle;
        int source = VoiceInput::none;
        int good = 0, spread_ms = 0, delay_ms = 0;
        std::array<int, clicks> heard_ms{};
    };

    // Both endpoints must outlive the measurement. A source given twice counts once.
    void start(VoiceInput &voice, Mixer *mixer, std::span<const int> sources);
    void start(VoiceInput &voice, Mixer *mixer, int source = VoiceInput::controller)
    {
        start(voice, mixer, {&source, 1});
    }
    void update();
    void update(std::span<const net::Reading> tones);
    void cancel();

    bool running() const
    {
        return mic_ != nullptr;
    }
    // Clicks heard out so far, the same for all.
    int completed() const
    {
        return completed_;
    }
    std::span<const Result> results() const
    {
        return {results_.data(), count_};
    }
    const Result *result(int source) const;

    ~RoundTrip()
    {
        cancel();
    }
    RoundTrip() = default;
    RoundTrip(const RoundTrip &) = delete;
    RoundTrip &operator=(const RoundTrip &) = delete;

  private:
    // One quadrature measurement per cycle of the probe tone.
    struct Cycle
    {
        float energy = 0, sine = 0, cosine = 0, purity = 0;
    };
    static constexpr int window_ms = 820;
    struct Track
    {
        unsigned generation = 0;
        int noisy = 0;
        bool heard = false; // anything at all
        std::array<Cycle, window_ms> cycles{};
    };

    void samples(int source, std::span<const float>, std::int64_t, VoiceState) override;
    void stop(State rest);
    void request();
    void listen();
    bool check(std::size_t i, VoiceState status);
    void analyse(Result &result, Track &track) const;
    static void summarize(Result &result, const Track &track);

    Mixer *out_ = nullptr;
    VoiceInput *mic_ = nullptr;
    unsigned id_ = 0;
    std::int64_t requested_ = 0, start_ = 0;
    bool stamped_ = false;
    int completed_ = 0;
    std::size_t count_ = 0;
    std::array<Result, kInputs> results_{};
    std::array<Track, kInputs> tracks_{};
    std::array<float, 48> sine_{};
};

// All microphones hear the same TV, so their delays can't lie far apart. True for each
// delay that is far from the others, or that hardly any TV has. Only a warning.
std::array<bool, RoundTrip::kInputs> far_off(std::span<const int> delays);
} // namespace hui::audio
