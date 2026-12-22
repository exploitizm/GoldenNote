// GoldenNote - Performance summaries and reveal timing.
// Copyright (C) 2026 GoldenNote contributors
// SPDX-License-Identifier: GPL-3.0-or-later

#include "app/results_model.hpp"
#include <gtest/gtest.h>

namespace hui::app
{
TEST(Results, NeighbouringLinesKeepAllWeightAndCredit)
{
    for (size_t n : {1, 7, 80, 300})
    {
        std::vector<ResultLine> lines;
        for (size_t i = 0; i < n; ++i)
            lines.push_back({{double(i) / n, double(i + 1)}, {}});
        auto bars = accuracy_bars(lines);
        ASSERT_EQ(bars.size(), std::min<size_t>(n, 40));
        size_t next = 0;
        for (auto bar : bars)
        {
            double weight = 0, credit = 0;
            while (weight < bar.weight && next < n)
            {
                auto &line = lines[next++];
                weight += line.weight;
                credit += line.weight * line.accuracy;
            }
            EXPECT_GT(weight, 0);
            EXPECT_EQ(weight, bar.weight);
            EXPECT_NEAR(credit, bar.weight * bar.accuracy, 1e-9);
        }
        EXPECT_EQ(next, n);
    }
}
TEST(Results, BestLineBreaksTiesByWeight)
{
    std::vector<ResultLine> lines = {{{.6, 10}, "long"}, {{.9, 1}, "short"}, {{.9, 2}, "Ночь"}};
    EXPECT_EQ(best_line(lines), "Ночь");
    lines[1].accuracy = 1;
    EXPECT_EQ(best_line(lines), "short");
    EXPECT_TRUE(best_line({}).empty());
}
TEST(Results, OnlyHeardScorableSingersCompete)
{
    std::vector<SingerResult> singers;
    for (int i = 1; i <= 4; ++i)
    {
        auto &s = singers.emplace_back();
        s.number = i;
        s.points.scorable = s.heard = true;
        s.points.score = i * 2000;
    }
    EXPECT_EQ(outcome(singers), "Singer 4 wins");
    singers[2].points.score = 8000;
    EXPECT_EQ(outcome(singers), "Draw: Singers 3 and 4");
    singers.resize(2);
    singers[1].heard = false;
    EXPECT_EQ(outcome(singers), "Singer 1 wins");
    EXPECT_TRUE(result_hint(singers[1]).starts_with("Connect"));
    singers[1].mic = audio::VoiceState::muted;
    EXPECT_TRUE(result_hint(singers[1]).starts_with("Unmute"));
    singers[1].mic = audio::VoiceState::connected;
    EXPECT_TRUE(result_hint(singers[1]).starts_with("Try singing"));
    singers[0].heard = false;
    EXPECT_TRUE(outcome(singers).empty());
}
TEST(Results, PlacesAndDrawsOfUpToFour)
{
    struct Case
    {
        std::vector<int> scores; // -1: not heard
        std::vector<int> places;
        const char *words;
    };
    for (const auto &c : std::vector<Case>{{{5000}, {1}, ""},
                                           {{5000, 5000}, {1, 1}, "It's a draw"},
                                           {{5000, -1}, {1, 0}, "Singer 1 wins"},
                                           {{-1, -1}, {0, 0}, ""},
                                           {{0, 0}, {1, 1}, "It's a draw"},
                                           {{100, 300, 200}, {3, 1, 2}, "Singer 2 wins"},
                                           {{300, 100, 300}, {1, 3, 1}, "Draw: Singers 1 and 3"},
                                           {{300, 300, 300}, {1, 1, 1}, "Everybody wins"},
                                           {{300, 300, -1}, {1, 1, 0}, "Draw: Singers 1 and 2"},
                                           {{1, 2, 3, 4}, {4, 3, 2, 1}, "Singer 4 wins"},
                                           {{9, 5, 5, 1}, {1, 2, 2, 4}, "Singer 1 wins"},
                                           {{9, 9, 1, 9}, {1, 1, 4, 1}, "Draw: Singers 1, 2 and 4"},
                                           {{7, 7, 7, 7}, {1, 1, 1, 1}, "Everybody wins"},
                                           {{-1, 4, -1, 2}, {0, 1, 0, 2}, "Singer 2 wins"}})
    {
        std::vector<SingerResult> singers(c.scores.size());
        for (size_t i = 0; i < singers.size(); ++i)
        {
            singers[i].number = int(i) + 1;
            singers[i].points.scorable = true;
            singers[i].heard = c.scores[i] >= 0;
            singers[i].points.score = std::max(0, c.scores[i]);
        }
        for (size_t i = 0; i < singers.size(); ++i)
            EXPECT_EQ(place(singers, i), c.places[i]) << c.words << " singer " << i + 1;
        EXPECT_EQ(outcome(singers), c.words);
    }
}
TEST(Results, DuetKeepsEachTracksLyricsAndPoints)
{
    SingSession session(::karaoke::parse_chart("#TITLE:Bay\n#ARTIST:Sky\n#BPM:120\nP1\nR 0 8 9 "
                                               "Hold\nR 8 8 9  on\nP2\nR 0 8 9 Ночь\nE\n"),
                        {Part{true, 1}, Part{true, 0}});
    for (auto &s : session.singers)
    {
        if (!s.scorer)
            continue;
        s.heard = true;
        for (int i = 0; i < 200; ++i)
            s.scorer->push({i * .005, 0, 0, -10, false}, 0);
        s.scorer->finish();
    }
    auto result = collect_results("bay", session, {});
    ASSERT_EQ(result.singers.size(), 2u);
    EXPECT_EQ(best_line(result.singers[0].lines), "Ночь");
    EXPECT_EQ(best_line(result.singers[1].lines), "Hold on");
    EXPECT_GT(result.singers[0].points.note_points, 8900);
    EXPECT_GT(result.singers[0].points.bonus_points, 990);
    EXPECT_EQ(outcome(result.singers), "Singer 1 wins");
}
TEST(Results, FreestyleHasNoScoreOrMicAdvice)
{
    SingSession session(
        ::karaoke::parse_chart("#TITLE:Air\n#ARTIST:Sky\n#BPM:120\nF 0 4 9 la\nE\n"));
    auto results = collect_results("air", session, {});
    ASSERT_EQ(results.singers.size(), 1u);
    const auto &s = results.singers.front();
    EXPECT_FALSE(s.points.scorable);
    EXPECT_TRUE(s.rating.empty());
    EXPECT_TRUE(s.lines.empty());
    EXPECT_TRUE(result_hint(s).starts_with("No notes"));
}
TEST(Results, RevealEndsExactlyAndGrowsInOrder)
{
    for (int score : {0, 1, 999, 9677, 10000})
    {
        int last = 0;
        for (int i = 0; i <= 400; ++i)
        {
            int value = count_up(score, i * .01f);
            EXPECT_GE(value, last);
            EXPECT_LE(value, score);
            last = value;
        }
        EXPECT_EQ(count_up(score, 3), score);
    }
    EXPECT_EQ(bar_growth(0, 1, 0), 0);
    EXPECT_EQ(bar_growth(39, 40, 3), 1);
    EXPECT_GT(bar_growth(0, 7, 1), bar_growth(6, 7, 1));
}
} // namespace hui::app
