// GoldenNote - Calibration through the real mixer, mic clock and scoring timeline.
// Copyright (C) 2026 GoldenNote contributors
// SPDX-License-Identifier: GPL-3.0-or-later

#include "../../host/fake_room.hpp"
#include "audio/round_trip.hpp"
#include "app/sing_session.hpp"
#include <gtest/gtest.h>

namespace
{
using namespace hui;
using State = audio::RoundTrip::State;
struct RoomTest : testing::Test
{
    host::FakeRoom room;
    audio::VoiceInput voice;
    audio::RoundTrip test;
    const audio::RoundTrip::Result &got() const
    {
        return test.results()[0];
    }
    State state() const
    {
        return got().state;
    }
    void tick()
    {
        room.advance();
        voice.poll();
        test.update();
    }
    void begin()
    {
        voice.set_source(&room);
        tick();
        test.start(voice, &room.mixer);
    }
    void run()
    {
        begin();
        for (int i = 0; i < 700 && state() == State::running; ++i)
            tick();
        EXPECT_FALSE(voice.has_listener());
        EXPECT_EQ(room.clicks, 12);
    }
};
TEST(MixerCalibration, ExclusiveUntilCancelled)
{
    audio::Mixer mixer;
    std::array<std::int16_t, 512> block;
    mixer.play_tone({}, {});
    unsigned id = mixer.request_click();
    mixer.render(block.data(), 256);
    EXPECT_NE(block[0], 0);
    EXPECT_EQ(block.back(), 0);
    std::int64_t stamp = -1;
    EXPECT_FALSE(mixer.click_time(id, stamp));
    mixer.submitted(123456);
    ASSERT_TRUE(mixer.click_time(id, stamp));
    EXPECT_EQ(stamp, 123456);
    mixer.play_tone({}, {});
    mixer.render(block.data(), 256);
    EXPECT_TRUE(std::all_of(block.begin(), block.end(), [](auto sample) { return sample == 0; }));
    mixer.end_calibration();
    mixer.play_tone({}, {});
    mixer.render(block.data(), 256);
    EXPECT_NE(block.back(), 0);
}
TEST_F(RoomTest, DelaysWithEchoJitterNoiseAndSlams)
{
    room.slam = true;
    for (int d : {60, 150, 280, 600})
    {
        room.delay = d;
        room.clicks = 0;
        run();
        EXPECT_EQ(state(), State::success);
        EXPECT_NEAR(got().delay_ms, d, 3);
        EXPECT_EQ(got().good, 9);
        EXPECT_EQ(got().heard_ms[3], 0);
        EXPECT_EQ(got().heard_ms[7], 0);
    }
}
TEST_F(RoomTest, FirstArrivalBeforeStrongerReflection)
{
    room.echo = 1.3f;
    run();
    EXPECT_EQ(state(), State::success);
    EXPECT_NEAR(got().delay_ms, room.delay, 3);
    EXPECT_EQ(got().good, 11);
}
TEST_F(RoomTest, SixAgreeingClicksRequiredAfterWarmup)
{
    for (int count : {5, 6})
    {
        room.clicks = 0;
        begin();
        // The warm-up would give a false pass in the five-click case.
        const int delays[] = {280, 280, 295, 284, 281, 282, 293, 410, 450, 490, 530, 570};
        for (int i = 0; i < 700 && state() == State::running; ++i)
        {
            int index = test.completed();
            room.delay = index > count ? 400 + index * 20 : delays[index];
            tick();
        }
        EXPECT_EQ(got().good, count);
        EXPECT_EQ(got().spread_ms, 15);
        if (count == 6)
        {
            EXPECT_EQ(state(), State::success);
            EXPECT_EQ(got().delay_ms, 283);
        }
        else
            EXPECT_EQ(state(), State::inconsistent);
    }
}
TEST_F(RoomTest, Talking)
{
    room.talking = true;
    run();
    EXPECT_EQ(state(), State::noisy);
}
TEST_F(RoomTest, SilentTV)
{
    room.tv = false;
    run();
    EXPECT_EQ(state(), State::silent);
}
TEST_F(RoomTest, Disagreement)
{
    room.variable = true;
    run();
    EXPECT_EQ(state(), State::inconsistent);
}
TEST_F(RoomTest, MuteAndLoss)
{
    room.silent = 4;
    begin();
    EXPECT_EQ(state(), State::muted);
    room.silent = 0;
    begin();
    for (int i = 0; i < 320; ++i)
        tick();
    room.silent = 4;
    tick();
    EXPECT_EQ(state(), State::muted);
    EXPECT_FALSE(voice.has_listener());
    room.silent = 0;
    begin();
    room.vanished = true;
    for (int i = 0; i < 40; ++i)
        tick();
    EXPECT_EQ(state(), State::missing);
    EXPECT_FALSE(voice.has_listener());
}
TEST_F(RoomTest, CancelAndRetry)
{
    begin();
    tick();
    test.cancel();
    EXPECT_FALSE(voice.has_listener());
    room.clicks = 0;
    run();
    EXPECT_EQ(state(), State::success);
}
TEST_F(RoomTest, ScoringUsesMeasuredDelay)
{
    room.delay = 150;
    run();
    ASSERT_EQ(state(), State::success);
    auto chart = ::karaoke::parse_chart(
        "#BPM:120\n#GAP:500\n#END:1800\n: 0 2 9 A\n: 2 2 12 B\n: 4 2 9 C\n: 6 2 12 D\nE\n");
    app::SingSession song(std::move(chart), {app::Part{true}}, got().delay_ms * 1000);
    for (int t = 0; t < 2200; t += 5)
    {
        int sung = t - 20 - room.delay;
        audio::VoiceFrame v{(t - 20) * 1000 + 2500, (sung / 250) % 2 ? 523.251f : 440.f, 1, -10,
                            true};
        song.update(t * 1000, t * .001, true, false,
                    {app::VoiceBatch{audio::VoiceState::connected, {&v, 1}}});
    }
    ASSERT_TRUE(song.finished);
    EXPECT_EQ(song.singers[0].scorer->result().score, 10000);
}
} // namespace
