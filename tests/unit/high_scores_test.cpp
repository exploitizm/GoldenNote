// GoldenNote - High score rules and persistence.
// Copyright (C) 2026 GoldenNote contributors
// SPDX-License-Identifier: GPL-3.0-or-later

#include "app/high_scores.hpp"
#include <gtest/gtest.h>
#include <chrono>

namespace hui::app
{
namespace
{
using ::karaoke::Difficulty;
constexpr auto path = "/game/scores.txt";
constexpr auto header = "PS5Karoke scores 1 scoring 1\n";
struct HighScoresTest : testing::Test
{
    ::karaoke::MemoryFileSystem fs;
    HighScores scores;
    Results run;
    void SetUp() override
    {
        fs.add_directory("/game");
        scores.load(fs, "/game");
        run.id = "a";
        run.finished = true;
    }
    SingerResult &add(int score, size_t track = 0, Difficulty level = Difficulty::Normal)
    {
        auto &s = run.singers.emplace_back();
        s.part = {true, track, level};
        s.heard = s.points.scorable = true;
        s.points.score = score;
        return s;
    }
};

TEST_F(HighScoresTest, OnlyImprovementsWrite)
{
    add(0);
    scores.record(run, 1);
    EXPECT_EQ(run.singers.front().record, Record::first);
    run.singers.clear();
    add(8450);
    scores.record(run, 2);
    EXPECT_EQ(run.singers.front().record, Record::improved);
    EXPECT_EQ(run.singers.front().best, 0);
    fs.set_mtime(path, 1234);
    for (int value : {8450, 8449})
    {
        run.singers.clear();
        add(value);
        scores.record(run, 3);
        EXPECT_EQ(run.singers.front().record, Record::held);
        EXPECT_EQ(run.singers.front().best, 8450);
    }
    ::karaoke::FileInfo info;
    ASSERT_TRUE(fs.stat(path, info));
    EXPECT_EQ(info.mtime_ns, 1234);
    scores.load(fs, "/game");
    ASSERT_NE(scores.find("a", {}), nullptr);
    EXPECT_EQ(scores.find("a", {})->seconds, 2);
    EXPECT_EQ(score_text(10000), "10 000");
    EXPECT_EQ(score_text(8450), "8 450");
    EXPECT_EQ(score_text(999), "999");
}

TEST_F(HighScoresTest, SharedPartsAndDifficulties)
{
    add(3000);
    add(4000);
    scores.record(run, 1);
    EXPECT_EQ(run.singers[0].best, 4000);
    EXPECT_EQ(run.singers[1].record, Record::first);
    run.singers.clear();
    add(5000);
    add(6000);
    add(6000);
    add(1000, 1);
    scores.record(run, 2);
    EXPECT_EQ(run.singers[0].best, 6000);
    EXPECT_EQ(run.singers[1].record, Record::improved);
    EXPECT_EQ(run.singers[1].best, 4000);
    EXPECT_EQ(run.singers[2].record, Record::held);
    EXPECT_EQ(run.singers[3].record, Record::first);
    run.singers.clear();
    add(10000, 0, Difficulty::Easy);
    add(50, 0, Difficulty::Hard);
    scores.record(run, 3);
    scores.load(fs, "/game");
    for (const auto &s : run.singers)
    {
        ASSERT_TRUE(scores.find("a", s.part));
        EXPECT_EQ(scores.find("a", s.part)->score, s.points.score);
    }
    ASSERT_TRUE(scores.find("a", {}));
    EXPECT_EQ(scores.find("a", {})->score, 6000);
    ASSERT_TRUE(scores.find("a", {true, 1}));
    EXPECT_EQ(scores.find("a", {true, 1})->score, 1000);
}

TEST_F(HighScoresTest, FourOnOnePartHaveOneWinner)
{
    for (int score : {4000, 7000, 7000, 2000})
        add(score);
    scores.record(run, 1);
    for (size_t i : {0u, 2u, 3u})
    {
        EXPECT_EQ(run.singers[i].record, Record::held);
        EXPECT_EQ(run.singers[i].best, 7000);
    }
    EXPECT_EQ(run.singers[1].record, Record::first);
    // Two parts of a duet: a winner each, whoever was better over all.
    run.singers.clear();
    for (auto [score, track] : {std::pair{7500, 0u}, {3000, 1u}, {8100, 0u}, {3500, 1u}})
        add(score, track);
    scores.record(run, 2);
    EXPECT_EQ(run.singers[0].record, Record::held);
    EXPECT_EQ(run.singers[0].best, 8100);
    EXPECT_EQ(run.singers[1].record, Record::held);
    EXPECT_EQ(run.singers[2].record, Record::improved);
    EXPECT_EQ(run.singers[2].best, 7000);
    EXPECT_EQ(run.singers[3].record, Record::first);
    scores.load(fs, "/game");
    ASSERT_TRUE(scores.find("a", {}));
    EXPECT_EQ(scores.find("a", {})->score, 8100);
    ASSERT_TRUE(scores.find("a", {true, 1}));
    EXPECT_EQ(scores.find("a", {true, 1})->score, 3500);
}

TEST_F(HighScoresTest, QuitSilentOrFreestyle)
{
    run.finished = false;
    auto &s = add(9000);
    scores.record(run, 1);
    run.finished = true;
    s.heard = false;
    scores.record(run, 2);
    s.heard = true;
    s.points.scorable = false;
    scores.record(run, 3);
    EXPECT_EQ(s.record, Record::none);
    EXPECT_FALSE(scores.find(run.id, {}));
    EXPECT_FALSE(fs.exists(path));
}

TEST_F(HighScoresTest, SilentSingerCannotBeatHeardSinger)
{
    add(9900).heard = false;
    add(7400);
    scores.record(run, 1);
    EXPECT_EQ(run.singers[0].record, Record::none);
    EXPECT_EQ(run.singers[1].record, Record::first);
    ASSERT_TRUE(scores.find(run.id, {}));
    EXPECT_EQ(scores.find(run.id, {})->score, 7400);
}

TEST_F(HighScoresTest, BadLinesAndOddIds)
{
    fs.add_file(path, std::string(header) +
                          "1 7000 0 1 61\n2 -1 0 1 62\n2 10001 0 1 63\n2 9999 0 3 64\n"
                          "bad\n2 9000 0 1 xx\n3 1234 0 1 65\n4 9000 0 1 61");
    scores.load(fs, "/game");
    run.id = std::string(" \t\r\nНочь") + char(0) + " !";
    add(9999);
    scores.record(run, 7);
    scores.load(fs, "/game");
    ASSERT_TRUE(scores.find(run.id, {}));
    EXPECT_EQ(scores.find(run.id, {})->score, 9999);
    ASSERT_TRUE(scores.find("a", {}));
    EXPECT_EQ(scores.find("a", {})->score, 7000);
    ASSERT_TRUE(scores.find("e", {}));
    EXPECT_EQ(scores.find("e", {})->score, 1234);
    EXPECT_FALSE(scores.find("b", {}));
    EXPECT_FALSE(scores.find("c", {}));
}

TEST_F(HighScoresTest, UnknownOrEmptyHeaderStaysUntouched)
{
    for (auto data : {"", "PS5Karoke scores 2 scoring 1\n", "PS5Karoke scores 1 scoring 2\n"})
    {
        fs.add_file(path, data);
        scores.load(fs, "/game");
        run.singers.clear();
        add(8000);
        scores.record(run, 1);
        ASSERT_TRUE(scores.find("a", {}));
        EXPECT_EQ(fs.contents(path), data);
    }
}

TEST_F(HighScoresTest, FailedWriteRetriedWithNextImprovement)
{
    fs.remove("/game");
    add(5555);
    scores.record(run, 1);
    EXPECT_FALSE(fs.exists(path));
    ASSERT_TRUE(scores.find("a", {}));
    fs.add_directory("/game");
    run.id = "other";
    run.singers.clear();
    add(2222);
    scores.record(run, 2);
    scores.load(fs, "/game");
    ASSERT_TRUE(scores.find("a", {}));
    EXPECT_EQ(scores.find("a", {})->score, 5555);
}

TEST_F(HighScoresTest, TenThousand)
{
    // Hex for "abcdefghijk" followed by five ASCII digits.
    std::string data(header);
    for (int i = 0; i < 10000; ++i)
    {
        data += "1 1234 0 1 6162636465666768696a6b";
        for (char digit : std::to_string(i + 10000))
        {
            data += '3';
            data += digit;
        }
        data += '\n';
    }
    fs.add_file(path, data);
    using Clock = std::chrono::steady_clock;
    auto start = Clock::now();
    scores.load(fs, "/game");
    auto loaded = Clock::now();
    run.id = "abcdefghijk10001";
    ASSERT_TRUE(scores.find(run.id, {}));
    add(5678);
    scores.record(run, 2);
    auto saved = Clock::now();
    std::fprintf(stderr, "10000 scores load %.2f ms save %.2f ms\n",
                 std::chrono::duration<double, std::milli>(loaded - start).count(),
                 std::chrono::duration<double, std::milli>(saved - loaded).count());
    EXPECT_EQ(fs.contents(path).size(), data.size());
    scores.load(fs, "/game");
    ASSERT_TRUE(scores.find(run.id, {}));
    EXPECT_EQ(scores.find(run.id, {})->score, 5678);
}
} // namespace
} // namespace hui::app
