// GoldenNote - Offline preview timing and cancellation.
// Copyright (C) 2026 GoldenNote contributors
// SPDX-License-Identifier: GPL-3.0-or-later

#include "app/song_preview.hpp"
#include "audio/mixer.hpp"
#include "audio/stream_ring.hpp"
#include "../../host/fake_song_video.hpp"
#include "karaoke/library.hpp"
#include <gtest/gtest.h>
#include <vector>

namespace
{
using hui::PreviewMode;
using hui::app::Playback;
using State = hui::app::SongPreview::State;
struct Preview : testing::Test
{
    hui::host::FakeSongVideo v;
    hui::app::SongPreview p;
    karaoke::SongInfo song;
    PreviewMode mode = PreviewMode::on;
    Preview()
    {
        song.duration_s = 200;
        song.id = song.video_id = "one";
    }
    void tick(double dt = 0)
    {
        p.advance(dt);
        p.update(v, &song, mode);
    }
    void move()
    {
        song.id += "x";
        song.video_id = song.id;
        tick();
    }
    void play()
    {
        tick();
        tick(1);
        v.state = Playback::ready;
        tick();
        tick(.5);
    }
};
TEST_F(Preview, RestScrollAndFallback)
{
    for (int i = 0; i < 200; ++i)
    {
        move();
        tick(.125);
    }
    tick(.465);
    EXPECT_EQ(v.opens, 0);
    tick(.01);
    EXPECT_EQ(v.opens, 1);
    EXPECT_EQ(v.cap, 360);
    EXPECT_EQ(v.clock_s, 50);
    EXPECT_EQ(p.gain(), 0);
}
TEST_F(Preview, CancelBeforeAdoptionAndThrottle)
{
    tick();
    tick(1);
    v.state = Playback::ready; // published between frames, never adopted
    move();
    EXPECT_FALSE(v.opened);
    EXPECT_EQ(v.closes, 1);
    EXPECT_EQ(p.opacity(), 0);
    song.preview_start_s = 42;
    tick(2.99);
    EXPECT_EQ(v.opens, 1);
    tick(.02);
    EXPECT_EQ(v.video_id, song.video_id);
    EXPECT_EQ(v.clock_s, 42);
    move();
    EXPECT_EQ(v.closes, 2);
    tick(1);
    EXPECT_EQ(v.opens, 2);
}
TEST_F(Preview, FadeAndStayQuiet)
{
    play();
    EXPECT_FLOAT_EQ(p.gain(), .5);
    tick(29.25);
    EXPECT_FLOAT_EQ(p.opacity(), .5);
    tick(.25);
    EXPECT_FALSE(v.opened);
    tick(100);
    EXPECT_EQ(v.opens, 1);
    move();
    play();
    move();
    tick(.25);
    EXPECT_FLOAT_EQ(p.opacity(), .5);
    move();
    tick(.25);
    EXPECT_EQ(p.state(), State::waiting);
    EXPECT_FALSE(v.opened);
}
// The frame loop's use of gain(): the fade follows the picture's, no step drops
// queued sound, and the next song starts without the preview's remains.
TEST_F(Preview, SoundFollowsThePictureThroughTheMixer)
{
    using namespace hui::audio;
    Mixer mixer;
    StreamRing ring;
    mixer.attach_stream(1, &ring);
    float gain = 1;
    mixer.set_stream_gain(1, gain, 0);
    const std::vector<float> sound(8192 * 2, .25f);
    const auto level = [&]
    {
        const float next = p.gain();
        if (next != gain)
        {
            if (next > gain && next == 1)
                ring.drain();
            if (mixer.set_stream_gain(1, next, 0))
                gain = next;
        }
        std::int16_t out[Mixer::kMaxGrain * 2] = {};
        mixer.render(out, Mixer::kMaxGrain);
        return out[0] / 32768.f;
    };
    tick();
    tick(1);
    ring.write(sound.data(), 8192);
    EXPECT_EQ(level(), 0);
    v.state = Playback::ready;
    tick();
    tick(.25);
    const float half = level();
    EXPECT_GT(half, 0);
    tick(.25);
    const float full = level();
    EXPECT_NEAR(full, 2 * half, .01);
    EXPECT_GT(ring.available(), 0u) << "the fade dropped nothing";
    p.stop(v);
    EXPECT_EQ(level(), 0) << "what the preview left is gone at full volume";
    ring.write(sound.data(), 8192);
    EXPECT_NEAR(level(), 2 * full, .01);
}
TEST_F(Preview, MutedOffAndEarlyEnd)
{
    mode = PreviewMode::off;
    tick();
    tick(10);
    EXPECT_EQ(v.opens, 0);
    mode = PreviewMode::muted;
    play();
    EXPECT_EQ(p.opacity(), 1);
    EXPECT_EQ(p.gain(), 0);
    v.state = Playback::ended;
    tick();
    tick(90);
    EXPECT_EQ(v.opens, 1);
    EXPECT_FALSE(v.opened);
}
TEST_F(Preview, FailureAndLoginCooldownSurviveLeaving)
{
    for (int n : {3, 1})
    {
        for (int i = 0; i < n; ++i)
        {
            move();
            tick(3);
            ASSERT_TRUE(v.opened);
            v.state = Playback::failed;
            v.detail = n == 1 ? "login_required" : "timeout";
            tick();
            EXPECT_FALSE(v.opened);
        }
        p.stop(v);
        move();
        tick(599);
        EXPECT_FALSE(v.opened);
        tick(1);
        EXPECT_TRUE(v.opened);
        p.stop(v);
    }
}
TEST_F(Preview, ImmediateStopInEveryState)
{
    for (bool keyboard : {false, true})
        for (auto state :
             {State::idle, State::waiting, State::loading, State::playing, State::fading})
        {
            p.advance(4);
            if (state != State::idle)
                tick();
            if (state >= State::loading)
                tick(1);
            if (state >= State::playing)
            {
                v.state = Playback::ready;
                tick();
                tick(.5);
            }
            if (state == State::fading)
                move();
            EXPECT_EQ(p.state(), state);
            if (keyboard)
                p.update(v, nullptr, mode);
            else
                p.stop(v);
            EXPECT_FALSE(v.opened);
            EXPECT_EQ(p.gain(), 1);
            EXPECT_EQ(p.opacity(), 0);
            EXPECT_EQ(p.state(), State::idle);
        }
}
} // namespace
