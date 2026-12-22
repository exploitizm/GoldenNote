// GoldenNote - Round trip, pause, duet and detector integration.
// Copyright (C) 2026 GoldenNote contributors
// SPDX-License-Identifier: GPL-3.0-or-later

#include "app/sing_session.hpp"
#include "karaoke/timing.hpp"
#include "../../host/fake_mic.hpp"
#include <gtest/gtest.h>
#include <cstdlib>
#if defined(__SANITIZE_ADDRESS__)
#define COUNT_SESSION_ALLOCATIONS
#elif defined(__has_feature)
#if __has_feature(address_sanitizer)
#define COUNT_SESSION_ALLOCATIONS
#endif
#endif
#ifdef COUNT_SESSION_ALLOCATIONS
#include <sanitizer/allocator_interface.h>
#endif

namespace
{
using namespace hui;
using namespace hui::app;
namespace k = ::karaoke;
k::Chart song(double gap)
{
    return k::parse_chart(
        "#BPM:120\n#GAP:1000\n#START:0.75\n#END:2000\n#VIDEOGAP:" + std::to_string(gap) +
        "\nP1\n: 0 2 9 Sun\n: 2 2 12  on\n: 4 2 9  the\n: 6 2 12  bay\nP2\n: 0 8 6 Moon\nE\n");
}
int run(SingSession &s, bool pause = false, bool mute = false)
{
    for (int t = 0; t <= 2400; t += 5)
    {
        // The detector reports the centre of a window some time after capture.
        int wall = t - 20 - 280;
        int ms = wall - (pause ? std::clamp(wall - 625, 0, 500) : 0);
        bool high = (ms / 250) % 2 == 0;
        audio::VoiceFrame v{(t - 20) * 1000 + 2500, k::midi_to_hz(high ? 72 : 69), 1, -10, true};
        audio::VoiceFrame v2{(t - 20) * 1000 + 2500, k::midi_to_hz(66), 1, -10, true};
        auto state = mute && ms >= 500 && ms < 1000 ? audio::VoiceState::muted
                                                    : audio::VoiceState::connected;
        int pos = t - (pause ? std::clamp(t - 625, 0, 500) : 0);
        s.update(t * 1000, s.seek_s() + pos * .001, !pause || t < 625 || t >= 1125, false,
                 {VoiceBatch{state, {&v, 1}}, VoiceBatch{audio::VoiceState::connected, {&v2, 1}}});
        if (pos == 1300)
        {
            EXPECT_TRUE(s.draining);
            EXPECT_FALSE(s.finished);
        }
    }
    EXPECT_TRUE(s.finished);
    EXPECT_NEAR(s.picture, 2., .001);
    return s.singers[0].scorer->result().score;
}
TEST(SingSession, LatencyAndTiming)
{
    for (double gap : {-.5, .5})
    {
        SingSession s(song(gap));
        EXPECT_DOUBLE_EQ(s.seek_s(), .75 + gap);
        int perfect = run(s);
        EXPECT_GE(perfect, 9900);
        s.restart();
        EXPECT_EQ(run(s), perfect);
        s.restart();
        EXPECT_NEAR(run(s, true), perfect, 50);
        s.restart();
        EXPECT_LT(run(s, false, true), 6000);
        SingSession wrong(song(gap), s.parts, 180000);
        int shifted = run(wrong);
        EXPECT_LT(shifted, perfect - 1000);
        printf("VIDEOGAP %.1f perfect %d, wrong delay %d\n", gap, perfect, shifted);
    }
}
// What the others see of a singer online (T-070): every 50 ms, only what the gate let through.
TEST(SingSession, PitchGridForTheOthers)
{
    PitchGrid g;
    std::vector<std::optional<int>> out;
    g.recent(0, 16, out);
    EXPECT_TRUE(out.empty()) << "nothing sealed yet";
    for (int ms = 1000; ms < 2000; ms += 5)
    {
        g.add(ms * .001, ms < 1500 ? 12.04 : 9, ms < 1500 || ms >= 1700);
        g.seal(ms * .001 - .002);
    }
    EXPECT_EQ(g.sealed, 39); // 1975 ms: slot 39 (1925..1975) has had all its frames
    g.recent(39, 32, out);
    ASSERT_EQ(out.size(), 32u);
    for (int slot = 8; slot <= 39; ++slot)
    {
        const auto &v = out[size_t(slot - 8)];
        if (slot < 20 || (slot >= 31 && slot <= 33))
            EXPECT_FALSE(v.has_value()) << slot;
        else
        {
            ASSERT_TRUE(v.has_value()) << slot;
            EXPECT_EQ(*v, slot <= 30 ? 120 : 90) << slot;
        }
    }
    // A frame for a slot already sealed changes nothing; a long jump forgets the old ones.
    g.add(1.9, 0, true);
    g.recent(38, 1, out);
    EXPECT_EQ(out[0], 90);
    g.add(10, 1, true);
    g.seal(10.03);
    g.recent(g.sealed, 32, out);
    EXPECT_EQ(g.sealed, 200);
    EXPECT_FALSE(out.front().has_value());
    EXPECT_EQ(out.back(), 10);
    g.recent(39, 4, out);
    for (const auto &v : out)
        EXPECT_FALSE(v.has_value()) << "no longer held";
}
TEST(SingSession, TheGridFollowsTheVoiceThatCounts)
{
    SingSession s(song(.5));
    run(s, false, true); // muted for half a second
    const auto &g = s.singers[0].grid;
    ASSERT_GT(g.sealed, 30);
    std::vector<std::optional<int>> out;
    g.recent(g.sealed, PitchGrid::kSlots, out);
    size_t sung = 0, silent = 0;
    for (const auto &v : out)
    {
        if (v)
        {
            EXPECT_TRUE(*v == 90 || *v == 120) << *v;
            ++sung;
        }
        else
            ++silent;
    }
    EXPECT_GT(sung, 10u);
    EXPECT_GT(silent, 5u) << "nothing where the mic was muted";
}
#ifdef COUNT_SESSION_ALLOCATIONS
thread_local volatile bool counting = false;
thread_local size_t allocations = 0;
TEST(SingSession, PlaybackDoesNotAllocate)
{
    static const auto installed = __sanitizer_install_malloc_and_free_hooks(
        [](const volatile void *, size_t)
        {
            if (counting)
                ++allocations;
        },
        [](const volatile void *) {});
    ASSERT_NE(installed, 0);
    allocations = 0;
    counting = true;
    void *volatile probe = std::malloc(8);
    counting = false;
    std::free(probe);
    ASSERT_EQ(allocations, 1u);
    Parts parts;
    parts.fill(Part{true});
    SingSession s(song(.5), parts);
    BleedInputs bleed;
    audio::LevelRing ring;
    std::array<std::int16_t, 512> stereo;
    stereo.fill(4096);
    allocations = 0;
    counting = true;
    for (int t = 0; t < 2000; t += 5)
    {
        auto db = audio::output_db(stereo);
        ring.push_with([&](audio::OutputLevel &out) { out = {t * 1000, db}; });
        bleed.output.poll(ring);
        audio::VoiceFrame f{t * 1000 - 20000, 440, 1, -30, true};
        std::array<VoiceBatch, kMaxSingers> voices;
        voices.fill({audio::VoiceState::connected, {&f, 1}});
        s.update(t * 1000, s.seek_s() + t * .001, true, false, voices, &bleed);
    }
    counting = false;
    EXPECT_TRUE(s.finished);
    EXPECT_EQ(allocations, 0u);
}
#endif
// The lyrics move by exactly what was set, and nothing else does.
TEST(SingSession, LyricsTimingMovesThePictureOnly)
{
    struct Run
    {
        std::vector<double> picture, position;
        double exact = 0;
        int finished = 0;
        std::size_t sung = 0;
    };
    const auto sing = [](SingSession &s, int ms, bool change)
    {
        Run r;
        s.set_lyrics_ms(ms);
        for (int t = 0; !s.finished && t < 4000; t += 5)
        {
            if (change && t == 600)
                s.set_lyrics_ms(ms = -ms);
            const int at = t - 20 - 280;
            audio::VoiceFrame v{(t - 20) * 1000 + 2500,
                                k::midi_to_hz((at / 250) % 2 == 0 ? 72 : 69), 1, -10, true};
            // Paused from 625 to 1125.
            const int pos = t - std::clamp(t - 625, 0, 500);
            s.update(t * 1000, s.seek_s() + pos * .001, t < 625 || t >= 1125, false,
                     {VoiceBatch{audio::VoiceState::connected, {&v, 1}}, VoiceBatch{}});
            EXPECT_NEAR(s.picture, s.position - ms * .001, 1e-12);
            r.picture.push_back(s.picture);
            r.position.push_back(s.position);
            r.finished = t;
        }
        r.exact = s.singers[0].scorer->result().exact;
        r.sung = s.singers[0].sung.size();
        return r;
    };
    SingSession plain(song(.5));
    const auto zero = sing(plain, 0, false);
    EXPECT_EQ(zero.picture, zero.position);
    EXPECT_GT(zero.exact, 1000);
    EXPECT_GT(zero.sung, 100u);
    for (int ms : {-300, -80, 10, 300})
        for (bool change : {false, true})
        {
            SingSession s(song(.5));
            const auto moved = sing(s, ms, change);
            EXPECT_EQ(moved.position, zero.position);
            EXPECT_EQ(moved.finished, zero.finished);
            EXPECT_EQ(moved.exact, zero.exact);
            EXPECT_EQ(moved.sung, zero.sung);
            // Once more from the start: the value stays, the singing is forgotten.
            s.restart();
            EXPECT_NEAR(s.picture, s.position - (change ? -ms : ms) * .001, 1e-12);
            EXPECT_TRUE(s.singers[0].sung.empty());
            EXPECT_EQ(sing(s, ms, false).exact, zero.exact);
        }
}
TEST(SingSession, OnlyActivePartsSetTheEndAndVideoCanFinishFirst)
{
    auto chart = k::parse_chart("#BPM:120\nP1\n: 0 8 9 One\nP2\n: 0 24 6 Two\nE\n");
    SingSession solo(chart);
    EXPECT_DOUBLE_EQ(solo.end, 3);
    SingSession duet(chart, {Part{true}, Part{true, 1}});
    EXPECT_DOUBLE_EQ(duet.end, 5);
    duet.update(0, 0, true, false, {});
    duet.update(500000, .5, false, true, {});
    EXPECT_TRUE(duet.draining);
    EXPECT_FALSE(duet.finished);
    duet.update(900000, .5, false, true, {});
    EXPECT_TRUE(duet.finished);
    EXPECT_FALSE(duet.singers.front().heard);
}
TEST(SingSession, SameTrackAndDuet)
{
    for (size_t track : {0u, 1u})
    {
        SingSession s(song(0), {Part{true}, Part{true, track}});
        EXPECT_GE(run(s), 9900);
        auto second = s.singers[1].scorer->result().score;
        if (track)
            EXPECT_GE(second, 9900);
        else
            EXPECT_EQ(second, 0);
    }
}
TEST(SingSession, FourIndependentSoloScores)
{
    Parts parts;
    parts.fill(Part{true});
    SingSession s(k::parse_chart("#BPM:120\n#END:1000\n: 0 8 9 Shine\nE\n"), parts);
    for (int t = 0; t <= 1400; t += 5)
    {
        std::array<audio::VoiceFrame, kMaxSingers> frames;
        std::array<VoiceBatch, kMaxSingers> batches;
        for (size_t i = 0; i < frames.size(); ++i)
        {
            bool correct = t < 1280 - int(i) * 300;
            frames[i] = {t * 1000 - 2500, correct ? 440.f : 523.f, 1, -10, true};
            batches[i] = {audio::VoiceState::connected, {&frames[i], 1}};
        }
        s.update(t * 1000, t * .001, true, false, batches);
    }
    ASSERT_TRUE(s.finished);
    int previous = 10001;
    for (auto &singer : s.singers)
    {
        ASSERT_TRUE(singer.scorer);
        int points = singer.scorer->result().score;
        EXPECT_LT(points, previous);
        previous = points;
    }
}
// Four singers, each with a delay and mistakes of their own, on one part or on two. Nobody
// may gain or lose by the others being there.
TEST(SingSession, FourScoreAsMuchAsEachAlone)
{
    const auto chart = k::parse_chart(
        "#BPM:120\n#END:5000\nP1\n: 0 4 9 Sun\n* 4 4 12  on\n- 8\n: 8 8 7  the\n: 16 8 9  bay\n"
        "P2\n: 0 8 6 Moon\n- 9\n: 10 6 4  on\n: 16 12 11  snow\nE\n");
    constexpr std::array<int, kMaxSingers> delays{80, 215, 355, 640};
    const auto sing = [&](const Parts &parts)
    {
        SingSession s(chart, parts);
        std::array<int, kMaxSingers> scores{};
        std::int64_t now = 0;
        for (; !s.finished && now < 8000; now += 15)
        {
            std::array<std::array<audio::VoiceFrame, 3>, kMaxSingers> frames;
            std::array<VoiceBatch, kMaxSingers> voices;
            for (size_t i = 0; i < kMaxSingers; ++i)
            {
                for (int n = 0; n < 3; ++n)
                {
                    const std::int64_t at = now - 60 + n * 5;
                    const double t = double(at - delays[i]) * .001;
                    float hz = 0;
                    for (const auto &line : chart.tracks[parts[i].track].lines)
                        for (const auto &note : line.notes)
                            if (t >= k::note_start_s(chart, note) && t < k::note_end_s(chart, note))
                                hz = float(k::midi_to_hz(note.pitch + 60));
                    // Singer 1 is perfect; the others miss more and more of every second.
                    if (t - std::floor(t) < .2 * double(i))
                        hz *= 1.3f;
                    frames[i][size_t(n)] = {at * 1000, hz, hz > 0 ? 1.f : 0.f, -20, hz > 0};
                }
                voices[i] = {audio::VoiceState::connected, frames[i], int(i), 1, delays[i]};
            }
            s.update(now * 1000, double(now) * .001, true, false, voices);
        }
        EXPECT_TRUE(s.finished);
        for (size_t i = 0; i < kMaxSingers; ++i)
            if (s.singers[i].scorer)
                scores[i] = s.singers[i].scorer->result().score;
        return scores;
    };
    for (const auto &tracks : {std::array<size_t, 4>{0, 0, 0, 0}, {0, 1, 0, 1}, {1, 1, 1, 0}})
    {
        Parts parts;
        for (size_t i = 0; i < kMaxSingers; ++i)
            parts[i] = {true, tracks[i]};
        const auto together = sing(parts);
        EXPECT_GT(together[0], 9800);
        for (size_t i = 0; i < kMaxSingers; ++i)
        {
            Parts alone = parts;
            for (size_t other = 0; other < kMaxSingers; ++other)
                alone[other].on = other == i;
            EXPECT_EQ(sing(alone)[i], together[i]) << "singer " << i + 1;
            for (size_t other = 0; other < i; ++other)
                EXPECT_NE(together[i], together[other]);
        }
    }
}
int tone(double hz)
{
    host::FakeMic mic(0, hz);
    audio::VoiceInput input;
    input.set_source(&mic);
    input.set_listening(true);
    SingSession s(k::parse_chart("#BPM:120\n: 4 16 9 Shine\nE\n"));
    for (int i = 0; i < 330; ++i)
    {
        input.poll();
        auto us = mic.now_us();
        s.update(us, us * 1e-6, true, false,
                 {VoiceBatch{input.state(0), input.frames(0)}, VoiceBatch{}});
    }
    EXPECT_TRUE(s.finished);
    int score = s.singers[0].scorer->result().score;
    printf("tone %.2f Hz score %d\n", hz, score);
    return score;
}
TEST(SingSession, Detector)
{
    EXPECT_GT(tone(440), 9800);
    EXPECT_LT(tone(k::midi_to_hz(72)), 100);
}
} // namespace
