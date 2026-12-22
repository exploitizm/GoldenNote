// GoldenNote - Host tests and benchmark for the YIN pitch detector.
// Copyright (C) 2026 GoldenNote contributors
// SPDX-License-Identifier: GPL-3.0-or-later

#include "karaoke/pitch.hpp"

#include <gtest/gtest.h>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <functional>
#include <vector>

namespace
{

using karaoke::cents_between;
using karaoke::PitchConfig;
using karaoke::PitchDetector;
using karaoke::PitchFrame;

constexpr double kPi = 3.14159265358979323846;
constexpr int kRate = 48000;

// Frequency (Hz) at time t (s) -> samples, phase-continuous across frequency changes.
std::vector<float> synth(double seconds, const std::function<double(double)> &freq,
                         const std::vector<double> &harmonics, double amplitude = 0.5)
{
    const auto count = static_cast<std::size_t>(seconds * kRate);
    std::vector<float> out(count);
    double total = 0.0;
    for (double a : harmonics)
    {
        total += a;
    }
    double phase = 0.0;
    for (std::size_t i = 0; i < count; ++i)
    {
        const double f = freq(static_cast<double>(i) / kRate);
        double v = 0.0;
        for (std::size_t k = 0; k < harmonics.size(); ++k)
        {
            const double order = static_cast<double>(k + 1);
            if (order * f < 20000.0) // band-limited: nothing aliases at 48 kHz
            {
                v += harmonics[k] * std::sin(order * phase);
            }
        }
        out[i] = static_cast<float>(amplitude * v / total);
        phase += 2.0 * kPi * f / kRate;
        if (phase > 2.0 * kPi)
        {
            phase -= 2.0 * kPi;
        }
    }
    return out;
}

std::vector<float> sine(double hz, double seconds, double amplitude = 0.5)
{
    return synth(seconds, [hz](double) { return hz; }, {1.0}, amplitude);
}

std::vector<double> sawtooth_harmonics()
{
    std::vector<double> h;
    for (int k = 1; k <= 200; ++k)
    {
        h.push_back(1.0 / k);
    }
    return h;
}

// A weak fundamental (-16 dB below the 2nd harmonic) with a strong 3rd: the shape that
// tempts naive detectors to report an octave up.
std::vector<double> voice_harmonics()
{
    return {0.15, 1.0, 0.8, 0.5, 0.35, 0.2, 0.1};
}

std::vector<PitchFrame> run(PitchDetector &detector, const std::vector<float> &samples,
                            std::size_t chunk = 256)
{
    std::vector<PitchFrame> frames;
    for (std::size_t at = 0; at < samples.size(); at += chunk)
    {
        detector.push(samples.data() + at, std::min(chunk, samples.size() - at));
        PitchFrame frame;
        while (detector.pop(frame))
        {
            frames.push_back(frame);
        }
    }
    return frames;
}

std::vector<PitchFrame> run(const PitchConfig &config, const std::vector<float> &samples,
                            std::size_t chunk = 256)
{
    PitchDetector detector(config);
    return run(detector, samples, chunk);
}

// Deterministic white noise in [-amplitude, amplitude] (own LCG: std distributions differ
// between standard libraries).
std::vector<float> noise(double seconds, float amplitude)
{
    std::vector<float> out(static_cast<std::size_t>(seconds * kRate));
    std::uint32_t state = 12345u;
    for (float &v : out)
    {
        state = state * 1664525u + 1013904223u;
        v = amplitude * (static_cast<float>(state >> 8) / 8388608.0f - 1.0f);
    }
    return out;
}

// Max |cents| error of voiced frames against a constant pitch; fails if any is unvoiced.
// The first frames are skipped: the decimation filter starts from zeros.
float max_error(const std::vector<PitchFrame> &frames, double hz)
{
    float worst = 0.0f;
    for (std::size_t i = 2; i < frames.size(); ++i)
    {
        EXPECT_TRUE(frames[i].voiced) << "frame " << i << " at " << frames[i].t_s << " s";
        worst = std::max(worst, std::fabs(cents_between(static_cast<float>(hz), frames[i].hz)));
    }
    return worst;
}

TEST(KaraokePitchHelpers, MidiAndCents)
{
    EXPECT_NEAR(karaoke::hz_to_midi(440.0f), 69.0f, 1e-4f);
    EXPECT_NEAR(karaoke::midi_to_hz(69.0f), 440.0f, 1e-3f);
    EXPECT_NEAR(karaoke::midi_to_hz(60.0f), 261.6256f, 1e-3f);
    EXPECT_NEAR(karaoke::hz_to_midi(karaoke::midi_to_hz(47.3f)), 47.3f, 1e-4f);
    EXPECT_NEAR(cents_between(440.0f, 880.0f), 1200.0f, 1e-3f);
    EXPECT_NEAR(cents_between(880.0f, 440.0f), -1200.0f, 1e-3f);
    EXPECT_NEAR(cents_between(440.0f, karaoke::midi_to_hz(70.0f)), 100.0f, 1e-2f);
}

class KaraokePitchSine : public ::testing::TestWithParam<int>
{
};

TEST_P(KaraokePitchSine, PureSinesWithinTenCents)
{
    PitchConfig config;
    config.decimation = GetParam();
    for (double hz : {80.0, 100.0, 150.0, 220.0, 330.0, 440.0, 600.0, 800.0, 1000.0})
    {
        const auto frames = run(config, sine(hz, 0.4));
        ASSERT_GT(frames.size(), 20u);
        EXPECT_LE(max_error(frames, hz), 10.0f) << hz << " Hz, decimation " << GetParam();
    }
}

INSTANTIATE_TEST_SUITE_P(Decimation, KaraokePitchSine, ::testing::Values(1, 2, 3));

TEST(KaraokePitch, SawtoothNoOctaveErrors)
{
    for (double hz : {82.0, 110.0, 196.0, 330.0, 523.0, 880.0})
    {
        const auto frames =
            run(PitchConfig{}, synth(0.5, [hz](double) { return hz; }, sawtooth_harmonics()));
        EXPECT_LE(max_error(frames, hz), 20.0f) << hz << " Hz";
    }
}

TEST(KaraokePitch, WeakFundamentalNoOctaveErrors)
{
    for (double hz : {90.0, 150.0, 220.0, 300.0, 440.0, 660.0})
    {
        const auto frames =
            run(PitchConfig{}, synth(0.5, [hz](double) { return hz; }, voice_harmonics()));
        EXPECT_LE(max_error(frames, hz), 20.0f) << hz << " Hz";
    }
}

TEST(KaraokePitch, VibratoIsFollowed)
{
    // +-50 cents at 5.5 Hz around 300 Hz.
    const auto vibrato = [](double t)
    { return 300.0 * std::exp2(0.5 / 12.0 * std::sin(2.0 * kPi * 5.5 * t)); };
    const auto frames = run(PitchConfig{}, synth(2.0, vibrato, voice_harmonics()));
    float low = 1e9f;
    float high = -1e9f;
    float worst = 0.0f;
    for (std::size_t i = 2; i < frames.size(); ++i)
    {
        ASSERT_TRUE(frames[i].voiced);
        const float cents = cents_between(300.0f, frames[i].hz);
        const float expected = static_cast<float>(50.0 * std::sin(2.0 * kPi * 5.5 * frames[i].t_s));
        worst = std::max(worst, std::fabs(cents - expected));
        low = std::min(low, cents);
        high = std::max(high, cents);
    }
    EXPECT_LE(worst, 15.0f);
    EXPECT_LT(low, -40.0f);
    EXPECT_GT(high, 40.0f);
}

TEST(KaraokePitch, NoiseAndSilenceAreUnvoiced)
{
    for (const auto &samples :
         {noise(1.0, 0.5f), noise(1.0, 0.05f), std::vector<float>(kRate, 0.0f),
          sine(220.0, 1.0, 0.0002)}) // -77 dBFS: below the silence gate
    {
        const auto frames = run(PitchConfig{}, samples);
        ASSERT_GT(frames.size(), 100u);
        for (const auto &frame : frames)
        {
            EXPECT_FALSE(frame.voiced)
                << "at " << frame.t_s << " s, " << frame.hz << " Hz, rms " << frame.rms_db;
        }
    }
}

TEST(KaraokePitch, NoteChangeAppearsWithinWindowPlusHop)
{
    const double change_s = 1.0;
    const auto samples = synth(
        2.0, [change_s](double t) { return t < change_s ? 220.0 : 330.0; }, voice_harmonics());
    PitchDetector detector{PitchConfig{}};
    const auto frames = run(detector, samples);
    const double window_s = static_cast<double>(detector.config().window) / kRate;
    const double hop_s = static_cast<double>(detector.config().hop) / kRate;
    const double latency = detector.latency_s();
    bool seen = false;
    for (const auto &frame : frames)
    {
        const double produced_s = frame.t_s + latency;
        if (produced_s < change_s)
        {
            EXPECT_LE(std::fabs(cents_between(220.0f, frame.hz)), 20.0f) << frame.t_s;
            continue;
        }
        const bool on_new = frame.voiced && std::fabs(cents_between(330.0f, frame.hz)) <= 20.0f;
        if (on_new && !seen)
        {
            seen = true;
            EXPECT_LE(produced_s - change_s, window_s + hop_s);
        }
        if (produced_s >= change_s + window_s)
        {
            EXPECT_TRUE(on_new) << "at " << frame.t_s << " s: " << frame.hz << " Hz";
        }
    }
    EXPECT_TRUE(seen);
}

TEST(KaraokePitch, ChunkSizeDoesNotChangeFrames)
{
    const auto vibrato = [](double t)
    { return 200.0 * std::exp2(0.5 / 12.0 * std::sin(2.0 * kPi * 5.5 * t)); };
    auto samples = synth(1.5, vibrato, voice_harmonics());
    // Silence in the middle exercises the gate path too.
    std::fill(samples.begin() + 30000, samples.begin() + 40000, 0.0f);
    const auto reference = run(PitchConfig{}, samples, 256);
    ASSERT_GT(reference.size(), 250u);
    for (std::size_t chunk : {std::size_t{1}, std::size_t{7}, std::size_t{4096}})
    {
        const auto frames = run(PitchConfig{}, samples, chunk);
        ASSERT_EQ(frames.size(), reference.size()) << chunk;
        for (std::size_t i = 0; i < frames.size(); ++i)
        {
            EXPECT_EQ(frames[i].t_s, reference[i].t_s) << chunk << " #" << i;
            EXPECT_EQ(frames[i].hz, reference[i].hz) << chunk << " #" << i;
            EXPECT_EQ(frames[i].confidence, reference[i].confidence) << chunk << " #" << i;
            EXPECT_EQ(frames[i].rms_db, reference[i].rms_db) << chunk << " #" << i;
            EXPECT_EQ(frames[i].voiced, reference[i].voiced) << chunk << " #" << i;
        }
    }
}

TEST(KaraokePitch, FrameTimesAndLatency)
{
    PitchDetector detector{PitchConfig{}};
    EXPECT_EQ(detector.config().window, 1536u);
    EXPECT_EQ(detector.config().hop, 240u);
    // Half of 1536 input samples minus one decimated step, plus 33 samples of FIR delay.
    EXPECT_NEAR(detector.latency_s() * 1000.0, (1533.0 / 2.0 + 33.0) / 48.0, 1e-9);
    const auto frames = run(detector, sine(220.0, 1.0));
    ASSERT_EQ(frames.size(), (48000u - 1536u) / 240u + 1u);
    for (std::size_t i = 0; i < frames.size(); ++i)
    {
        const double produced = (1536.0 + 240.0 * static_cast<double>(i) - 1.0) / kRate;
        EXPECT_NEAR(frames[i].t_s, produced - detector.latency_s(), 1e-9);
    }
}

TEST(KaraokePitch, ConfigIsRoundedToTheDecimation)
{
    PitchConfig config;
    config.window = 100; // far too short for 70 Hz
    config.hop = 256;    // not a multiple of 3
    PitchDetector detector(config);
    EXPECT_EQ(detector.config().hop % 3, 0u);
    EXPECT_EQ(detector.config().window % 3, 0u);
    // Two periods of 70 Hz at 16 kHz plus the interpolation lag.
    EXPECT_GE(detector.config().window, 2u * 48000u / 70u);
    const auto frames = run(detector, sine(75.0, 0.5));
    EXPECT_LE(max_error(frames, 75.0), 10.0f);
}

TEST(KaraokePitch, FullQueueDropsOldestAndResetRestarts)
{
    PitchConfig config;
    config.queue_capacity = 8;
    PitchDetector detector(config);
    const auto samples = sine(220.0, 1.0);
    EXPECT_EQ(detector.push(samples.data(), samples.size()), 194u);
    EXPECT_EQ(detector.pending(), 8u);
    EXPECT_EQ(detector.dropped(), 186u);
    PitchFrame first;
    ASSERT_TRUE(detector.pop(first));
    EXPECT_NEAR(first.t_s, (1535.0 + 240.0 * 186.0) / kRate - detector.latency_s(), 1e-9);

    detector.reset();
    EXPECT_EQ(detector.pending(), 0u);
    EXPECT_EQ(detector.dropped(), 0u);
    detector.push(samples.data(), 1536);
    ASSERT_TRUE(detector.pop(first));
    EXPECT_NEAR(first.t_s, 1535.0 / kRate - detector.latency_s(), 1e-9);
}

// Run with --gtest_also_run_disabled_tests --gtest_filter=*Benchmark*. Under `make test-unit`
// this build has sanitizers on; the -O2 numbers come from `pitch-wav --bench`.
TEST(KaraokePitchBenchmark, DISABLED_CpuPerSecondOfAudio)
{
    const double seconds = 60.0;
    const auto samples = synth(
        seconds, [](double t) { return 220.0 * std::exp2(std::sin(2.0 * kPi * 0.1 * t)); },
        voice_harmonics());
    struct Case
    {
        int decimation;
        std::size_t window;
    };
    for (const Case c : {Case{1, 1536}, Case{2, 1536}, Case{3, 1536}, Case{3, 2048}})
    {
        PitchConfig config;
        config.decimation = c.decimation;
        config.window = c.window;
        PitchDetector detector(config);
        const auto start = std::chrono::steady_clock::now();
        std::size_t voiced = 0;
        for (std::size_t at = 0; at < samples.size(); at += 256)
        {
            detector.push(samples.data() + at, std::min<std::size_t>(256, samples.size() - at));
            PitchFrame frame;
            while (detector.pop(frame))
            {
                voiced += frame.voiced ? 1 : 0;
            }
        }
        const double elapsed =
            std::chrono::duration<double>(std::chrono::steady_clock::now() - start).count();
        std::printf("decimation %d window %zu: %.1f us per audio second, %.3f%% of a core, "
                    "%zu voiced\n",
                    c.decimation, c.window, elapsed / seconds * 1e6, elapsed / seconds * 100.0,
                    voiced);
    }
}

} // namespace
