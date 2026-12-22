// GoldenNote - How well singing fits in time, and the steady click of the timing test.
// Copyright (C) 2026 GoldenNote contributors
// SPDX-License-Identifier: GPL-3.0-or-later

#include "app/lyrics_timing.hpp"
#include "karaoke/timing.hpp"

#include <gtest/gtest.h>

namespace
{
using namespace hui;
namespace k = ::karaoke;

// Eight lines of notes with rests, a rap and a free note; no tune that repeats itself soon.
k::Chart chart()
{
    std::string text = "#BPM:100\n#GAP:1500\n";
    constexpr int tune[] = {0, 4, 7, 2, 9, 5, 11, 3};
    for (int line = 0; line < 8; ++line)
    {
        for (int n = 0; n < 8; ++n)
            text += std::string(n == 5 && line == 3   ? "R "
                                : n == 6 && line == 4 ? "F "
                                                      : ": ") +
                    std::to_string(line * 40 + n * 4 + (n > 3 ? 2 : 0)) + " 3 " +
                    std::to_string(tune[(n * 3 + line) % 8]) + " la\n";
        text += "- " + std::to_string(line * 40 + 37) + "\n";
    }
    return k::parse_chart(text + "E\n");
}
// Sings every note, that many ms late and a little out of tune, an octave lower.
std::vector<k::SungMoment> sing(const k::PreparedSong &song, int late_ms, double hold = 1)
{
    std::vector<k::SungMoment> out;
    for (const auto &note : song.notes)
        for (int i = 0; i * .005 < (note.end_s - note.start_s) * hold; ++i)
            out.push_back(
                {float(note.start_s + i * .005 + late_ms * .001), float(note.target_midi - 12.3)});
    return out;
}
k::TimingFit::Result fit(const k::PreparedSong &song, std::vector<k::SungMoment> sung,
                         std::size_t piece = 1000)
{
    k::TimingFit f(song, std::move(sung));
    int calls = 0;
    while (!f.step(piece))
        if (++calls > 1000000)
            break;
    return f.result();
}

TEST(TimingFit, FindsHowLateSomebodySang)
{
    const auto song = k::prepare_song(chart(), 0, k::Difficulty::Normal);
    for (int late : {-200, -60, 0, 100, 180})
    {
        const auto r = fit(song, sing(song, late));
        ASSERT_TRUE(r.enough) << late;
        EXPECT_NEAR(r.best_ms, late, 20);
        EXPECT_GT(r.best, .95);
        if (late)
            EXPECT_LT(r.unshifted, r.best - .1) << late;
        else
            EXPECT_EQ(r.best_ms, 0);
    }
}
TEST(TimingFit, ShortNotesInTimeStayAtZero)
{
    const auto song = k::prepare_song(chart(), 0, k::Difficulty::Normal);
    const auto r = fit(song, sing(song, 0, .6));
    EXPECT_EQ(r.best_ms, 0);
    EXPECT_LE(r.from_ms, -100); // they would fit that much earlier too
    EXPECT_LE(r.to_ms, 20);
}
TEST(TimingFit, PiecesGiveTheSameAnswer)
{
    const auto song = k::prepare_song(chart(), 0, k::Difficulty::Hard);
    const auto whole = fit(song, sing(song, 100), 1u << 30);
    const auto pieces = fit(song, sing(song, 100), 7);
    EXPECT_EQ(whole.best_ms, pieces.best_ms);
    EXPECT_EQ(whole.best, pieces.best);
    EXPECT_EQ(whole.unshifted, pieces.unshifted);
}
TEST(TimingFit, SilenceIsNotEnough)
{
    const auto song = k::prepare_song(chart(), 0, k::Difficulty::Normal);
    EXPECT_FALSE(fit(song, {}).enough);
    auto little = sing(song, 100);
    little.resize(k::TimingFit::kFewest - 1);
    EXPECT_FALSE(fit(song, little).enough);
    // Nothing to sing.
    EXPECT_FALSE(fit({}, sing(song, 0)).enough);
    // Never on a note.
    auto wrong = sing(song, 0);
    for (auto &m : wrong)
        m.song_s += 1000;
    EXPECT_FALSE(fit(song, wrong).enough);
}
TEST(TimingFit, RoomForASong)
{
    EXPECT_GE(k::sung_moments(300, .005), 60000u);
    EXPECT_LE(k::sung_moments(1e9, .005) * sizeof(k::SungMoment), 2000000u);
    EXPECT_EQ(k::sung_moments(-5, .005), 1u);
}
TEST(LyricsTiming, Words)
{
    EXPECT_EQ(app::lyrics_timing_words(-20), "20 ms earlier");
    EXPECT_EQ(app::lyrics_timing_words(300), "300 ms later");
    EXPECT_EQ(app::lyrics_timing_words(0), "0 ms");
}
// Sample by sample: where clicks begin and what the mixer says about it.
TEST(LyricsTiming, SteadyClick)
{
    audio::Mixer mixer;
    std::int16_t out[512];
    std::vector<std::int64_t> heard, told;
    std::int64_t frame = 0;
    int quiet = 10000;
    const auto run = [&](int grains)
    {
        for (; grains > 0; --grains)
        {
            mixer.render(out, 256);
            mixer.submitted(frame * 1000000 / 48000);
            for (int i = 0; i < 256; ++i, ++frame)
            {
                if (out[2 * i] && quiet > 1000)
                    heard.push_back(frame);
                quiet = out[2 * i] ? 0 : quiet + 1;
            }
            for (std::int64_t us; mixer.pulse_time(us);)
                told.push_back(us);
        }
    };
    run(10);
    EXPECT_TRUE(heard.empty() && told.empty());
    mixer.set_pulse(true);
    run(800);
    ASSERT_EQ(heard.size(), 5u);
    ASSERT_EQ(told.size(), heard.size());
    for (std::size_t i = 0; i < heard.size(); ++i)
    {
        EXPECT_NEAR(double(told[i]), double(heard[i]) * 1e6 / 48000, 50);
        EXPECT_NEAR(double(heard[i] - heard[0]), double(i) * audio::Mixer::kPulseFrames, 1);
    }
    mixer.set_pulse(false);
    run(400);
    EXPECT_EQ(told.size(), 5u);
    // A calibration clicks alone.
    mixer.set_pulse(true);
    (void)mixer.request_click();
    run(400);
    EXPECT_EQ(told.size(), 5u);
    mixer.end_calibration();
    run(1);
    EXPECT_EQ(told.size(), 6u);
}
TEST(LyricsTiming, TheMarkGoesWithTheClick)
{
    app::PulseClock clock;
    EXPECT_FALSE(clock.known());
    // A sound card that takes 21 ms at a time.
    for (int i = 0; i < 30; ++i)
        clock.heard(5000000 + i * 1000000 + (i * 7 % 5 - 2) * 4000);
    EXPECT_NEAR(clock.position(36000000), 31, .006);
    EXPECT_NEAR(clock.position(36000000 + 80000), 31.08, .006); // 80 ms earlier
    // After a gap it starts over.
    clock.heard(40400000);
    EXPECT_NEAR(std::remainder(clock.position(40400000), 1), 0, .001);
}
} // namespace
