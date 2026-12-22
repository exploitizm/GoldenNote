// GoldenNote - Tests: microphone state, level and pitch frames with their capture times.
// Copyright (C) 2026 GoldenNote contributors
// SPDX-License-Identifier: GPL-3.0-or-later

#include "audio/voice_input.hpp"

#include <gtest/gtest.h>

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdlib>
#include <functional>
#include <memory>
#include <string>
#include <vector>

#if defined(__SANITIZE_ADDRESS__)
#define HUI_COUNT_ALLOCATIONS 1
#elif defined(__has_feature)
#if __has_feature(address_sanitizer)
#define HUI_COUNT_ALLOCATIONS 1
#endif
#endif
#ifdef HUI_COUNT_ALLOCATIONS
#include <sanitizer/allocator_interface.h>
#endif

namespace
{

using hui::audio::kMicGrainFrames;
using hui::audio::kMicRingGrains;
using hui::audio::kMicSampleRate;
using hui::audio::MicGrain;
using hui::audio::MicRing;
using hui::audio::MicSource;
using hui::audio::voice_level;
using hui::audio::voice_state;
using hui::audio::VoiceFrame;
using hui::audio::VoiceInput;
using hui::audio::VoiceState;
using karaoke::cents_between;

constexpr double kPi = 3.14159265358979323846;
constexpr double kStart = 5.0e9; // microseconds; a console that has been up for a while
constexpr double kGrainUs = 1e6 * kMicGrainFrames / kMicSampleRate;

// A microphone in simulated time. Sample n is captured at exactly
// kStart + n / rate; the grain holding it arrives up to 0.7 ms after its last
// sample, so arrivals are 4.6-6.0 ms apart like the console's.
class FakeMic final : public MicSource
{
  public:
    // The sound: frequency over time (seconds since the start), amplitude,
    // clipping at full scale, optionally with a voice's harmonics.
    std::function<double(double)> hz = [](double) { return 220.0; };
    double amplitude = 0.4;
    bool harmonics = false;
    double rate = kMicSampleRate; // the capture clock's true rate
    double jitter_us = 700.0;
    std::int32_t silent = 0;
    std::uint64_t overflowed = 0;
    double closest_us = 1e9; // between two arrivals
    double furthest_us = 0.0;

    bool read(MicGrain &out) override
    {
        return ring_->pop(out);
    }
    std::int64_t now_us() const override
    {
        return static_cast<std::int64_t>(now_);
    }
    double now() const
    {
        return now_;
    }
    double seconds() const
    {
        return (now_ - kStart) / 1e6;
    }
    // True capture time of a sample.
    double captured_us(double sample) const
    {
        return kStart + sample * 1e6 / rate;
    }

    // Lets time pass; every grain that arrives goes into the ring.
    void run_until(double time_us)
    {
        while (next_arrival() <= time_us)
            deliver(true);
        now_ = time_us;
    }
    void run(double seconds)
    {
        run_until(now_ + seconds * 1e6);
    }
    // A failed read: time passes, the grain is gone, its serial is used up.
    void lose(int grains)
    {
        for (int i = 0; i < grains; ++i)
            deliver(false);
    }
    // Audio the port loses without telling: no serial is missing.
    void lose_quietly(std::uint32_t samples)
    {
        sample_ += samples;
    }

  private:
    double next_arrival()
    {
        if (jitter_ < 0.0)
        {
            state_ = state_ * 1664525u + 1013904223u;
            jitter_ = jitter_us * static_cast<double>(state_ >> 8) / 16777216.0;
        }
        return captured_us(static_cast<double>(sample_ + kMicGrainFrames)) + jitter_;
    }
    void deliver(bool keep)
    {
        const double arrival = next_arrival();
        if (last_arrival_ > 0.0)
        {
            closest_us = std::min(closest_us, arrival - last_arrival_);
            furthest_us = std::max(furthest_us, arrival - last_arrival_);
        }
        last_arrival_ = arrival;
        ++serial_;
        const auto fill = [&](MicGrain &grain)
        {
            grain.arrived_us = static_cast<std::int64_t>(arrival);
            grain.serial = serial_;
            grain.silent = silent;
            grain.frames = kMicGrainFrames;
            grain.channels = 1;
            for (std::uint32_t i = 0; i < kMicGrainFrames; ++i)
                grain.samples[i] = sample(sample_ + i);
        };
        if (keep && !ring_->push_with(fill))
            ++overflowed;
        sample_ += kMicGrainFrames;
        jitter_ = -1.0;
    }
    std::int16_t sample(std::uint64_t n)
    {
        phase_ += 2.0 * kPi * hz(static_cast<double>(n) / rate) / rate;
        double v = std::sin(phase_);
        if (harmonics)
            v = 0.3 * v + 0.9 * std::sin(2.0 * phase_) + 0.7 * std::sin(3.0 * phase_) +
                0.4 * std::sin(4.0 * phase_) + 0.2 * std::sin(5.0 * phase_);
        return static_cast<std::int16_t>(std::clamp(v * amplitude, -1.0, 1.0) * 32767.0);
    }

    std::unique_ptr<MicRing> ring_ = std::make_unique<MicRing>();
    double now_ = kStart;
    std::uint64_t sample_ = 0;
    std::uint64_t serial_ = 0;
    double phase_ = 0.0;
    double jitter_ = -1.0;
    double last_arrival_ = 0.0;
    std::uint32_t state_ = 12345u;
};

class VoiceInputTest : public ::testing::Test
{
  protected:
    FakeMic mic;
    // On the heap: it holds its buffers inside itself.
    std::unique_ptr<VoiceInput> owned = std::make_unique<VoiceInput>();
    VoiceInput &voice = *owned;
    std::vector<VoiceFrame> frames;

    void listen()
    {
        voice.set_source(&mic);
        voice.set_listening(true);
    }
    void poll()
    {
        voice.poll();
        const auto fresh = voice.frames(0);
        frames.insert(frames.end(), fresh.begin(), fresh.end());
    }
    // `seconds` of 60 Hz frames.
    void play(double seconds)
    {
        const double end = mic.now() + seconds * 1e6;
        while (mic.now() < end)
        {
            mic.run_until(std::min(mic.now() + 1e6 / 60.0, end));
            poll();
        }
    }
    void expect_ordered() const
    {
        for (std::size_t i = 1; i < frames.size(); ++i)
            ASSERT_GE(frames[i].time_us, frames[i - 1].time_us) << i;
    }
    // True time of pitch frame `index` of a detector started at sample `start`:
    // the centre of its window, worked out here from the detector's published
    // window, hop and delay.
    double true_time(std::size_t index, double start = 0.0) const
    {
        const karaoke::PitchDetector reference{karaoke::PitchConfig{}};
        const double newest = start + static_cast<double>(reference.config().window - 1 +
                                                          index * reference.config().hop);
        return mic.captured_us(newest - reference.latency_s() * kMicSampleRate);
    }
};

TEST_F(VoiceInputTest, ASteadyToneHasItsPitchAndItsTimes)
{
    listen();
    play(3.0);
    // The arrivals were as ragged as the console's.
    EXPECT_LT(mic.closest_us, 4900.0);
    EXPECT_GT(mic.closest_us, 4600.0);
    EXPECT_GT(mic.furthest_us, 5800.0);
    EXPECT_LT(mic.furthest_us, 6050.0);

    ASSERT_GT(frames.size(), 550u);
    for (std::size_t i = 0; i < frames.size(); ++i)
    {
        ASSERT_TRUE(frames[i].voiced) << i;
        ASSERT_LT(std::fabs(cents_between(220.0f, frames[i].hz)), 10.0f) << i;
        if (true_time(i) > kStart + 0.5e6)
        {
            ASSERT_NEAR(static_cast<double>(frames[i].time_us), true_time(i), 2000.0) << i;
        }
    }
    expect_ordered();
    EXPECT_EQ(voice.restarts(), 0u);
}

// Uses no knowledge of the detector's delay, so a delay taken out twice or not
// at all moves the change out of the allowed band.
TEST_F(VoiceInputTest, AChangeShowsAtTheMomentItHappened)
{
    constexpr double kChange = 1.2345;
    mic.hz = [](double t) { return t < kChange ? 220.0 : 330.0; };
    listen();
    play(2.0);
    const double change_us = kStart + kChange * 1e6;
    double last_old = 0.0;
    double first_new = 0.0;
    for (const VoiceFrame &frame : frames)
    {
        if (!frame.voiced)
            continue;
        if (std::fabs(cents_between(220.0f, frame.hz)) < 50.0f)
            last_old = static_cast<double>(frame.time_us);
        if (first_new == 0.0 && std::fabs(cents_between(330.0f, frame.hz)) < 50.0f)
            first_new = static_cast<double>(frame.time_us);
    }
    const karaoke::PitchConfig config;
    const double band = 0.5e6 * static_cast<double>(config.window) / kMicSampleRate + 2000.0;
    EXPECT_NEAR(last_old, change_us, band);
    EXPECT_NEAR(first_new, change_us, band);
    EXPECT_LT(last_old, first_new);
    // Their middle is sharper still. It is not exactly the change: the detector
    // by itself changes over 3-6 ms late, as its difference function looks at
    // the window's older part first.
    EXPECT_NEAR((last_old + first_new) / 2.0, change_us, 8000.0);
}

TEST_F(VoiceInputTest, ListeningStartsCleanWithASettledClock)
{
    voice.set_source(&mic);
    play(1.0);
    EXPECT_TRUE(frames.empty()); // nobody asked
    voice.set_listening(true);
    mic.hz = [](double) { return 440.0; };
    play(0.5);
    ASSERT_GT(frames.size(), 80u);
    for (const VoiceFrame &frame : frames)
        EXPECT_LT(std::fabs(cents_between(440.0f, frame.hz)), 5.0f);
    // 187 grains fit into the first second.
    for (std::size_t i = 0; i < frames.size(); ++i)
        ASSERT_NEAR(static_cast<double>(frames[i].time_us), true_time(i, 187.0 * kMicGrainFrames),
                    2000.0)
            << i;
    voice.set_listening(false);
    EXPECT_TRUE(voice.frames(0).empty());
    frames.clear();
    play(0.2);
    EXPECT_TRUE(frames.empty());
    voice.set_listening(true);
    play(0.2);
    EXPECT_FALSE(frames.empty());
}

TEST_F(VoiceInputTest, ADriftingCaptureClockBuildsUpNoError)
{
    for (const double ppm : {100.0, -100.0})
    {
        FakeMic drifting;
        drifting.rate = kMicSampleRate * (1.0 + ppm * 1e-6);
        VoiceInput &input = voice;
        input.set_source(&drifting);
        input.set_listening(false);
        const std::uint64_t restarts = input.restarts();
        // Five minutes; pitch runs only in the last second, to keep it quick.
        for (int second = 0; second < 299; ++second)
            for (int i = 0; i < 10; ++i)
            {
                drifting.run(0.1);
                input.poll();
            }
        // The grains that arrived so far, as the fake counts them.
        MicGrain unread;
        ASSERT_FALSE(drifting.read(unread));
        const double start =
            std::floor((drifting.seconds() * drifting.rate) / kMicGrainFrames) * kMicGrainFrames;
        input.set_listening(true);
        std::vector<VoiceFrame> seen;
        for (int i = 0; i < 60; ++i)
        {
            drifting.run(1.0 / 60.0);
            input.poll();
            seen.insert(seen.end(), input.frames(0).begin(), input.frames(0).end());
        }
        EXPECT_EQ(input.restarts(), restarts) << ppm;
        ASSERT_GT(seen.size(), 180u);
        const karaoke::PitchDetector reference{karaoke::PitchConfig{}};
        const double newest = static_cast<double>(reference.config().window - 1 +
                                                  (seen.size() - 1) * reference.config().hop);
        const double sample = start + newest - reference.latency_s() * kMicSampleRate;
        // Without following the drift this is 30 ms off. The last grain may
        // have been counted or not (its jitter), hence one grain of doubt is
        // removed by taking the nearer of the two.
        const double time = static_cast<double>(seen.back().time_us);
        const double error = time - drifting.captured_us(sample);
        const double other = time - drifting.captured_us(sample - kMicGrainFrames);
        EXPECT_LT(std::min(std::fabs(error), std::fabs(other)), 2000.0) << ppm;
        input.set_source(nullptr);
    }
}

TEST_F(VoiceInputTest, ATwoSecondStallLosesNoFrames)
{
    listen();
    play(1.0);
    const std::size_t before = frames.size();
    mic.run(2.0);
    poll(); // all of it at once
    EXPECT_GT(frames.size() - before, 390u);
    play(0.5);
    EXPECT_EQ(mic.overflowed, 0u);
    EXPECT_EQ(voice.restarts(), 0u);
    const std::size_t samples = static_cast<std::size_t>(3.5 * kMicSampleRate) / 256 * 256;
    EXPECT_NEAR(static_cast<double>(frames.size()), static_cast<double>((samples - 1536) / 240 + 1),
                1.1);
    for (std::size_t i = 150; i < frames.size(); ++i)
        ASSERT_NEAR(static_cast<double>(frames[i].time_us), true_time(i), 2000.0) << i;
    expect_ordered();
    EXPECT_EQ(voice.state(0), VoiceState::connected);
}

// After an interruption: the new tone has the right pitch and a later change
// shows at the right moment, so nothing of the old time base is left.
void expect_change_at(const std::vector<VoiceFrame> &frames, double change_us, float to)
{
    for (const VoiceFrame &frame : frames)
    {
        if (frame.voiced && std::fabs(cents_between(to, frame.hz)) < 50.0f)
        {
            EXPECT_NEAR(static_cast<double>(frame.time_us), change_us, 18000.0);
            return;
        }
    }
    ADD_FAILURE() << "the change never showed";
}

TEST_F(VoiceInputTest, AFullRingLeadsToACleanRestart)
{
    mic.hz = [](double t) { return t < 6.0 ? 220.0 : 330.0; };
    listen();
    play(1.0);
    mic.run(4.0); // the ring holds 2.7 s
    EXPECT_GT(mic.overflowed, 200u);
    poll();
    EXPECT_EQ(voice.state(0), VoiceState::connected); // a long frame is not a missing mic
    play(2.0);
    EXPECT_EQ(voice.restarts(), 1u);
    expect_ordered();
    expect_change_at(frames, kStart + 6.0e6, 330.0f);
    // The lost stretch has no frames, and those after it are in step again.
    double widest = 0.0;
    for (std::size_t i = 1; i < frames.size(); ++i)
        widest = std::max(widest, static_cast<double>(frames[i].time_us - frames[i - 1].time_us));
    EXPECT_NEAR(widest, static_cast<double>(mic.overflowed) * kGrainUs, 45000.0);
}

TEST_F(VoiceInputTest, FailedReadsLeadToACleanRestart)
{
    mic.hz = [](double t) { return t < 2.5 ? 220.0 : 330.0; };
    listen();
    play(1.0);
    mic.lose(40);
    play(2.5);
    EXPECT_EQ(voice.restarts(), 1u);
    expect_ordered();
    expect_change_at(frames, kStart + 2.5e6, 330.0f);
}

TEST_F(VoiceInputTest, LossTheSourceMissedIsFoundFromTheTimes)
{
    // One grain, then a suspended title (ten seconds).
    for (const std::uint32_t samples : {kMicGrainFrames, 480000u})
    {
        const std::uint64_t before = voice.restarts();
        listen();
        play(3.0);
        mic.lose_quietly(samples);
        mic.run(samples / 48000.0);
        play(3.0);
        EXPECT_EQ(voice.restarts(), before + 1) << samples;
        const double changed = mic.seconds() + 0.25;
        mic.hz = [changed](double t) { return t < changed ? 220.0 : 330.0; };
        frames.clear();
        play(0.5);
        expect_change_at(frames, kStart + changed * 1e6, 330.0f);
        mic.hz = [](double) { return 220.0; };
        expect_ordered();
    }
}

TEST_F(VoiceInputTest, SilentStates)
{
    EXPECT_EQ(voice_state(0), VoiceState::connected);
    EXPECT_EQ(voice_state(1), VoiceState::none);
    EXPECT_EQ(voice_state(2), VoiceState::muted);
    EXPECT_EQ(voice_state(4), VoiceState::muted);
    EXPECT_EQ(voice_state(5), VoiceState::none);
    EXPECT_EQ(voice_state(6), VoiceState::muted);

    listen();
    EXPECT_EQ(voice.state(0), VoiceState::none); // nothing heard yet
    play(0.5);
    EXPECT_EQ(voice.state(0), VoiceState::connected);
    EXPECT_GT(voice.level(0), 0.5f);
    // Muted: zeros keep coming, which is normal audio and not a gap.
    mic.silent = 4;
    mic.amplitude = 0.0;
    play(0.5);
    EXPECT_EQ(voice.state(0), VoiceState::muted);
    EXPECT_EQ(voice.level(0), 0.0f);
    EXPECT_FALSE(frames.back().voiced);
    mic.silent = 0;
    mic.amplitude = 0.4;
    play(0.5);
    EXPECT_EQ(voice.state(0), VoiceState::connected);
    EXPECT_TRUE(frames.back().voiced);
    EXPECT_EQ(voice.restarts(), 0u);
}

TEST_F(VoiceInputTest, ASilentPortCountsAsNoMic)
{
    voice.poll();
    EXPECT_EQ(voice.state(0), VoiceState::none); // no source at all
    listen();
    play(0.5);
    mic.lose(150); // 0.8 s without a grain
    const double end = mic.now() + 0.7e6;
    mic.run_until(end);
    poll();
    EXPECT_EQ(voice.state(0), VoiceState::none);
    EXPECT_EQ(voice.level(0), 0.0f);
    play(0.5);
    EXPECT_EQ(voice.state(0), VoiceState::connected);
}

TEST_F(VoiceInputTest, TheSecondSingerHasNoMic)
{
    listen();
    play(0.5);
    EXPECT_EQ(voice.state(1), VoiceState::none);
    EXPECT_EQ(voice.level(1), 0.0f);
    EXPECT_TRUE(voice.frames(1).empty());
}

TEST_F(VoiceInputTest, LevelMapsLoudnessAndFallsSlowly)
{
    EXPECT_EQ(voice_level(-90.0f), 0.0f);
    EXPECT_NEAR(voice_level(-45.0f), 0.0f, 1e-6f);
    EXPECT_NEAR(voice_level(-25.5f), 0.5f, 1e-6f);
    EXPECT_NEAR(voice_level(-6.0f), 1.0f, 1e-6f);
    EXPECT_EQ(voice_level(0.0f), 1.0f);

    voice.set_source(&mic);
    mic.amplitude = std::sqrt(2.0) * std::pow(10.0, -25.5 / 20.0);
    play(1.0);
    EXPECT_NEAR(voice.level(0), 0.5f, 0.03f);
    mic.amplitude = std::sqrt(2.0) * std::pow(10.0, -6.0 / 20.0);
    play(0.1);
    EXPECT_GT(voice.level(0), 0.9f); // up within a tenth of a second
    mic.amplitude = 0.0;
    play(0.1);
    EXPECT_GT(voice.level(0), 0.5f); // down takes longer
    play(1.5);
    EXPECT_LT(voice.level(0), 0.02f);
}

TEST_F(VoiceInputTest, AClippedVoiceKeepsItsPitch)
{
    mic.harmonics = true;
    mic.amplitude = 2.5; // most peaks are cut flat
    for (const double hz : {110.0, 220.0, 440.0})
    {
        mic.hz = [hz](double) { return hz; };
        listen();
        play(0.2); // the change itself
        frames.clear();
        play(1.0);
        ASSERT_GT(frames.size(), 150u);
        for (const VoiceFrame &frame : frames)
        {
            ASSERT_TRUE(frame.voiced) << hz;
            ASSERT_LT(std::fabs(cents_between(static_cast<float>(hz), frame.hz)), 50.0f) << hz;
        }
    }
}

#ifdef HUI_COUNT_ALLOCATIONS
// volatile: the compiler may not assume that malloc leaves it unread.
thread_local volatile bool counting = false;
std::uint64_t allocations = 0;
void count_allocation(const volatile void *, std::size_t)
{
    allocations += counting ? 1 : 0;
}
void ignore_free(const volatile void *)
{
}

TEST_F(VoiceInputTest, RunningAllocatesNothing)
{
    static const int installed =
        __sanitizer_install_malloc_and_free_hooks(count_allocation, ignore_free);
    ASSERT_NE(installed, 0);
    voice.set_source(&mic);
    // The hook works: one allocation is seen.
    counting = true;
    void *volatile probe = std::malloc(16);
    counting = false;
    std::free(probe);
    ASSERT_EQ(allocations, 1u);

    const auto polls = [&](int count, double seconds)
    {
        for (int i = 0; i < count; ++i)
        {
            mic.run(seconds);
            counting = true;
            voice.poll();
            counting = false;
        }
    };
    allocations = 0;
    counting = true;
    voice.set_listening(true);
    counting = false;
    polls(120, 1.0 / 60.0);
    polls(1, 2.0); // a stall
    polls(1, 4.0); // and an overflow with its restart
    polls(60, 1.0 / 60.0);
    EXPECT_GT(voice.restarts(), 0u);
    EXPECT_EQ(allocations, 0u);
}
#endif

} // namespace
