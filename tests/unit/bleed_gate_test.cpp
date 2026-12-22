// GoldenNote - Synthetic speaker, room and singer through the real pitch and scoring paths.
// Copyright (C) 2026 GoldenNote contributors
// SPDX-License-Identifier: GPL-3.0-or-later

#include "app/sing_session.hpp"
#include <gtest/gtest.h>
#include <cmath>
#include <thread>

namespace
{
using namespace hui::audio;
using namespace hui::app;

TEST(OutputLevels, TwoThreads)
{
    LevelRing ring;
    constexpr int total = 100000;
    std::thread producer(
        [&]
        {
            for (int i = 0; i < total; ++i)
                while (!ring.push_with([&](OutputLevel &level) { level = {i, -float(i)}; }))
                    std::this_thread::yield();
        });
    for (int i = 0; i < total; ++i)
    {
        OutputLevel level;
        while (!ring.pop(level))
            std::this_thread::yield();
        EXPECT_EQ(level.us, i);
        EXPECT_EQ(level.db, -float(i));
    }
    producer.join();
}

TEST(OutputLevels, WindowAndStereoPower)
{
    EXPECT_NEAR(output_db(std::array<std::int16_t, 2>{16384, -16384}), -6.02, .01);
    LevelRing ring;
    OutputHistory output;
    for (int i = 0; i < 2000; ++i)
    {
        ring.push_with([&](OutputLevel &level) { level = {i * 5000, i == 1800 ? -10.f : -40.f}; });
        output.poll(ring);
    }
    EXPECT_EQ(output.compare(8920000).peak, -10);
    EXPECT_EQ(output.compare(9080000).peak, -10);
    EXPECT_EQ(output.compare(9080001).peak, -40);
    EXPECT_EQ(output.compare(11000000).peak, -120);
}

TEST(BleedGate, RoomPersistsAcrossSongsAndRecoversAfterVolumeChanges)
{
    BleedGate gate;
    BleedStats first;
    for (int i = 0; i < 1200; ++i)
        gate.accept(i * 5000, i % 4 ? -28 : -46, -16, first);
    EXPECT_EQ(first.leak, -30);
    BleedStats second;
    EXPECT_TRUE(gate.accept(7000000, -36, -16, second));
    EXPECT_EQ(second.leak, -30);
    EXPECT_TRUE(gate.accept(7010000, -39, -16, second)); // hysteresis
    EXPECT_TRUE(gate.accept(7050000, -46, -16, second)); // hold
    EXPECT_FALSE(gate.accept(7060000, -46, -16, second));
    EXPECT_TRUE(gate.accept(7065000, -48, -120, second));
    int now = 8000000;
    for (int level : {-26, -46})
    {
        for (int i = 0; i < 900; ++i)
            gate.accept(now += 5000, level, -16, second);
        EXPECT_EQ(second.leak, level + 16);
        EXPECT_FALSE(gate.accept(now += 5000, level, -16, second));
    }
    EXPECT_LE(second.high, -22);
    EXPECT_EQ(second.accepted.count() + second.rejected.count(), 1807u);
}

TEST(BleedGate, BriefMicDropoutsDoNotTeachTheGateThatTheTVIsSilent)
{
    for (bool phone : {false, true})
    {
        BleedGate gate;
        BleedStats stats;
        const float tv = phone ? -46.f : -28.f;
        for (int i = 0; i < 2400; ++i)
        {
            // 100 ms missing every half second. The remaining TV level moves
            // enough to keep the stable volume change detector from firing.
            const float mic = i % 100 < 20 ? -65.f : tv + (i % 40 < 20 ? 1.f : -1.f);
            EXPECT_FALSE(gate.accept(i * 5000, mic, -16, stats, phone));
        }
        EXPECT_TRUE(stats.learned);
        EXPECT_NEAR(stats.leak, tv + 16, 1);
    }
}

TEST(BleedGate, SustainedLouderTVNearTheCeilingIsRelearned)
{
    BleedGate gate;
    BleedStats stats;
    for (int i = 0; i < 1000; ++i)
        gate.accept(i * 5000, i < 500 ? -46 : -24, -16, stats);
    EXPECT_EQ(stats.leak, -8);
    EXPECT_FALSE(gate.accept(5000000, -24, -16, stats));
}

TEST(BleedGate, HeadphonesAndContinuousStrongVoice)
{
    BleedGate gate;
    BleedStats intro;
    for (int i = 0; i < 200; ++i)
        gate.accept(i * 5000, -90, -15, intro);
    EXPECT_TRUE(gate.accept(1000000, -90, -15, intro));
    BleedStats next;
    for (int i = 0; i < 2000; ++i)
        EXPECT_TRUE(gate.accept(2000000 + i * 5000, -16, -15, next));
    EXPECT_EQ(next.leak, -75);
    EXPECT_EQ(next.accepted.percentile(50), -16);
    EXPECT_EQ(next.rejected.count(), 0u);
}

constexpr int rate = kMicSampleRate;
constexpr int note = rate / 2;
constexpr int pitches[] = {9, 12, 14, 12, 7, 9, 5, 7, 9, 12, 14, 7};
constexpr int off = -120;
double gain(int db)
{
    return db == off ? 0 : std::pow(10., db / 20.);
}

// Synthesise each path directly at its own delay. No recordings or sample history.
class Room final : public MicSource
{
  public:
    Room(int tv, int voice, int intro_ms, bool pause, bool change)
        : leak(gain(tv)), singer(gain(voice)), intro(intro_ms * 48), stop(pause ? rate / 2 : 0),
          step(change)
    {
    }
    const double leak, singer;
    const int intro, stop;
    const bool step;
    int sample = 0;
    bool ready = false, layered = false;
    int media(int wall) const
    {
        return wall - std::clamp(wall - intro - 5 * note, 0, stop);
    }
    bool paused(int wall) const
    {
        return wall >= intro + 5 * note && wall < intro + 5 * note + stop;
    }
    double tone(int wall, bool human) const
    {
        if (wall < 0 || paused(wall))
            return 0;
        int t = media(wall) - intro;
        if (t < 0 && human)
            return 0;
        int index = t < 0 ? 0 : t / note;
        if (index >= int(std::size(pitches)))
            return 0;
        double hz = 440 * std::exp2((pitches[index] - 9) / 12.);
        // A separate voice, slightly sharp, with a second harmonic.
        double phase = 6.283185307179586 * hz * (t % note) / rate;
        if (human)
            return singer * std::sqrt(2. / 1.09) *
                   (std::sin(phase * 1.006 + .7) + .3 * std::sin(phase * 2.012));
        double playback = std::sin(phase);
        if (layered)
        {
            // Harmonics plus a quieter, independent bass line.
            playback += .32 * std::sin(2 * phase) + .18 * std::sin(3 * phase) +
                        .15 * std::sin(6.283185307179586 * 110 * t / rate);
        }
        return std::sqrt(2.) * (.15 + .022 * std::sin(4. * wall / rate)) * playback;
    }
    std::int64_t now_us() const override
    {
        return std::int64_t(sample) * 1000000 / rate;
    }
    bool read(MicGrain &grain) override
    {
        if (!ready)
            return false;
        ready = false;
        for (unsigned i = 0; i < kMicGrainFrames; ++i)
        {
            int t = sample++ - 280 * 48;
            double tv =
                tone(t, false) + .16 * tone(t - 17 * 48, false) + .09 * tone(t - 39 * 48, false);
            double mix =
                tone(t, true) + (step && media(t) >= intro + 3 * note ? .31622777 : leak) * tv;
            grain.samples[i] = static_cast<std::int16_t>(std::clamp(mix, -1., 1.) * 32767);
        }
        grain.frames = kMicGrainFrames;
        grain.arrived_us = now_us();
        grain.serial = sample / kMicGrainFrames;
        return true;
    }
};

struct PlaybackOptions
{
    bool profiles = true;
    bool layered = false;
};

int take(int tv, int voice, bool gated, int delay = 280, int intro = 2000, bool pause = false,
         bool change = false, PlaybackOptions playback = {})
{
    Room room(tv, voice, intro, pause, change);
    room.layered = playback.layered;
    std::string chart =
        "#BPM:120\n#GAP:" + std::to_string(intro) + "\n#END:" + std::to_string(intro + 6000) + "\n";
    int beat = 0;
    for (int pitch : pitches)
    {
        chart += (beat == 12 ? "R " : ": ") + std::to_string(beat) + " 4 " + std::to_string(pitch) +
                 " la\n";
        beat += 4;
    }
    SingSession session(karaoke::parse_chart(chart + "E\n"), {Part{true}}, delay * 1000);
    VoiceInput input;
    input.set_source(&room);
    input.set_listening(true);
    BleedInputs bleed;
    LevelRing ring;
    SpectrumWindow window;
    session.update(0, 0, true, false, {});
    while (!session.finished && room.sample < rate * 10)
    {
        std::array<std::int16_t, kMicGrainFrames * 2> stereo;
        for (unsigned i = 0; i < kMicGrainFrames; ++i)
            stereo[i * 2] = stereo[i * 2 + 1] =
                static_cast<std::int16_t>(room.tone(room.sample + i, false) * 32767);
        ring.push_with(
            [&](OutputLevel &out)
            {
                out = output_level(window, room.now_us(), stereo);
                if (!playback.profiles)
                    out.spectrum = {};
            });
        bleed.output.poll(ring);
        room.ready = true;
        input.poll();
        session.update(room.now_us(), double(room.media(room.sample)) / rate,
                       !room.paused(room.sample), false,
                       {VoiceBatch{input.state(0), input.frames(0)}}, gated ? &bleed : nullptr);
    }
    EXPECT_TRUE(session.finished);
    auto &s = session.singers[0];
    if (gated && voice == off && change)
    {
        // Enough time after turning up the TV for the previous window to expire.
        EXPECT_NEAR(s.bleed.leak, -10, 4);
        for (auto point : s.trail)
            if (point.song_s > 5.5)
                EXPECT_FALSE(point.valid);
    }
    if (gated && voice == off && tv > -10 && playback.profiles)
        EXPECT_GT(s.bleed.suppressed, 800u);
    if (gated && voice == off && !change && tv <= -10)
    {
        EXPECT_FALSE(s.heard);
        for (auto point : s.trail)
            EXPECT_FALSE(point.valid);
        EXPECT_NEAR(s.bleed.leak, tv, 4);
    }
    return s.scorer->result().score;
}

TEST(BleedGate, LoudPlaybackAboveTheVoiceCeiling)
{
    for (bool layered : {false, true})
    {
        auto loud = [layered](int voice, bool profiles)
        { return take(-2, voice, true, 280, 2000, false, false, {profiles, layered}); };
        const int levels = loud(off, false), matched = loud(off, true);
        const int sung = loud(-12, true);
        printf("Loud TV (%s): levels %d, with profiles %d, sung %d\n", layered ? "layered" : "tone",
               levels, matched, sung);
        EXPECT_GT(levels, 9000);
        EXPECT_LT(matched, 1000);
        EXPECT_GT(sung, 9500);
    }
}

TEST(BleedGate, ProfilesDistinguishHarmonicsAtTheSamePitch)
{
    SpectrumWindow output, echo, singer;
    for (int i = 0; i < 1536; ++i)
    {
        const float phase = 6.2831853f * 440 * i / rate;
        output.push(.2f * (std::sin(phase) + .4f * std::sin(phase * 2)));
        echo.push(.05f * (std::sin(phase + .3f) + .4f * std::sin(phase * 2 + .6f)));
        singer.push(.2f * (std::sin(phase) + .4f * std::sin(phase * 3)));
    }
    EXPECT_TRUE(output.profile().matches(echo.profile()));
    EXPECT_FALSE(output.profile().matches(singer.profile()));
    LevelRing ring;
    OutputHistory history;
    const auto mic = echo.profile();
    for (int i = 0; i < 2; ++i)
    {
        ring.push_with([&](OutputLevel &level)
                       { level = {200000 + i * 5333, -18, output.profile()}; });
        history.poll(ring);
        EXPECT_EQ(history.compare(190000, &mic).match, i == 1);
    }
    EXPECT_FALSE(history.compare(300000, &mic).match);
    EXPECT_FALSE(history.compare(190000).match);
    echo.reset();
    EXPECT_FALSE(output.profile().matches(echo.profile()));
    EXPECT_FALSE(echo.profile().matches(echo.profile()));
}

TEST(BleedGate, GapsAndNewVoicesBreakTheMatch)
{
    BleedGate gate;
    BleedStats stats;
    for (int i = 0; i < 7; ++i)
        EXPECT_TRUE(gate.accept(i * 5000, -12, -16, stats, false, true));
    for (int i = 0; i < 7; ++i)
        EXPECT_TRUE(gate.accept(100000 + i * 5000, -12, -16, stats, false, true));
    EXPECT_FALSE(gate.accept(135000, -12, -16, stats, false, true));
    EXPECT_TRUE(gate.accept(140000, -12, -16, stats, false, false));
    EXPECT_TRUE(gate.accept(145000, -12, -16, stats, false, true));
    EXPECT_EQ(stats.suppressed, 1u);
    EXPECT_EQ(stats.rejected.count(), 1u);
}

TEST(BleedGate, RoomScores)
{
    for (int tv : {-10, -20, -30})
    {
        int before = take(tv, off, false), after = take(tv, off, true);
        printf("TV %d before %d after %d\n", tv, before, after);
        EXPECT_GT(before, 7000);
        EXPECT_LE(after, 100);
    }
    for (int voice : {-8, -16, -24})
    {
        int dry = take(off, voice, false);
        EXPECT_GT(dry, 9800);
        if (voice == -16)
            EXPECT_EQ(take(off, voice, true), dry);
        for (int tv : {-10, -20, -30})
        {
            int score = take(tv, voice, true);
            printf("Singer %d dry %d TV %d gated %d\n", voice, dry, tv, score);
            if (voice >= -16)
                EXPECT_GE(score, .98 * dry);
            else
                EXPECT_GE(score, (tv == -10 ? .65 : .95) * dry);
        }
    }
}
TEST(BleedGate, TimingPauseAndContinuousVoice)
{
    for (int delay : {220, 340})
    {
        EXPECT_LE(take(-10, off, true, delay), 100);
        EXPECT_GT(take(-10, -16, true, delay), 8500);
    }
    EXPECT_GT(take(-30, -16, true, 280, 0, true, true), 9700);
    int transient = take(-30, off, true, 280, 0, false, true);
    EXPECT_LT(transient, 100);
    printf("TV step -30 to -10 score %d\n", transient);
    EXPECT_LE(take(-10, off, true, 280, 0, true), 100);
}
} // namespace
