// GoldenNote - Party games: rules, rounds, ties and recovery, with given results.
// Copyright (C) 2026 GoldenNote contributors
// SPDX-License-Identifier: GPL-3.0-or-later
#include "app/game.hpp"
#include "app/party.hpp"
#include <gtest/gtest.h>
#include <algorithm>
#include <functional>
#include <map>
#include <set>

namespace hui::app::game
{
namespace
{
using Points = std::function<int(Id)>;
vector<Id> singers(int n)
{
    vector<Id> ids;
    for (int i = 1; i <= n; ++i)
        ids.push_back(i);
    return ids;
}
vector<Cast> results(const Session &g, const Points &points)
{
    auto &r = *g.round();
    vector<Cast> out;
    for (auto &c : r.cast)
        if (!c.done && c.act == r.act_index())
        {
            out.push_back(c);
            auto &x = out.back();
            x.valid = x.heard = true;
            x.tally.out = 20000000;
            x.tally.got = std::int64_t(points(c.id)) * 2000;
            x.sections = 1;
        }
    return out;
}
void perform(Session &g, const Points &points)
{
    ASSERT_TRUE(g.go(Stage::loading));
    ASSERT_TRUE(g.go(Stage::playing));
    ASSERT_TRUE(g.finish_act(g.round()->act()->id, results(g, points)));
}
void play_round(Session &g, const Points &points, int mics = 2)
{
    if (g.stage == Stage::song)
        ASSERT_TRUE(g.choose_song("song-" + std::to_string(g.number), "Song", "Artist", false, 16));
    vector<int> slots;
    for (int i = 0; i < mics; ++i)
        slots.push_back(i);
    while (g.stage == Stage::intro)
    {
        g.deal(slots);
        perform(g, points);
    }
    ASSERT_EQ(g.stage, Stage::results);
}
int by_id(Id id)
{
    return 9000 - id * 300; // a lower id sings better
}
Session started(Mode mode, int n, const Rules &rules = {}, std::uint64_t seed = 3)
{
    Session g;
    const auto ids = singers(n);
    EXPECT_TRUE(g.begin(mode, rules, ids, split_teams(ids, {}), seed));
    return g;
}

TEST(Game, EveryModeIsComplete)
{
    std::set<string> ids;
    for (auto &d : modes())
    {
        EXPECT_EQ(&definition(d.mode), &d);
        EXPECT_TRUE(ids.insert(d.id).second);
        EXPECT_GE(d.least, d.cooperative ? 1 : 2);
        EXPECT_LE(d.most, kMostSingers);
        EXPECT_FALSE(options(d.mode).empty());
        // Whatever the host chooses from the list makes a game that can be saved.
        for (auto &o : options(d.mode))
            for (auto &[value, label] : o.values)
            {
                Rules r;
                r.*o.field = value;
                const int n = d.least;
                auto g = started(d.mode, n, r);
                EXPECT_TRUE(g.valid()) << d.id << " " << o.label << " " << label;
                EXPECT_GT(estimate(d.mode, r, n, 2), 0);
                EXPECT_FALSE(rule_line(d.mode, r).empty());
            }
    }
}

TEST(Game, StagesOnlyGoWhereTheyMay)
{
    auto g = started(Mode::duel, 2);
    EXPECT_EQ(g.stage, Stage::song);
    EXPECT_FALSE(g.go(Stage::playing));
    EXPECT_FALSE(g.go(Stage::results));
    ASSERT_TRUE(g.choose_song("a", "A", "B", false, 0));
    EXPECT_FALSE(g.choose_song("b", "A", "B", false, 0)); // chosen twice
    ASSERT_TRUE(g.go(Stage::loading));
    EXPECT_FALSE(g.go(Stage::loading));
    ASSERT_TRUE(g.go(Stage::playing));
    EXPECT_FALSE(g.go(Stage::playing));
    EXPECT_FALSE(g.advance());
    EXPECT_FALSE(g.finish()); // not in the middle of a song
    ASSERT_TRUE(g.go(Stage::paused));
    EXPECT_FALSE(g.finish_act(g.round()->act()->id, results(g, by_id)));
    ASSERT_TRUE(g.go(Stage::playing));
    for (int from = 0; from <= int(Stage::cancelled); ++from)
        EXPECT_FALSE(may_go(Stage(from), Stage(from)));
    ASSERT_TRUE(g.cancel());
    EXPECT_FALSE(g.active());
    EXPECT_FALSE(g.cancel());
    EXPECT_FALSE(g.begin(Mode::duel, {}, {1, 1}, {}, 1)); // the same singer twice
    EXPECT_TRUE(g.begin(Mode::duel, {}, {1, 2}, {}, 1));
    EXPECT_FALSE(g.begin(Mode::duel, {}, {1, 2}, {}, 1)); // one is on
}

TEST(Game, ResultsCountOnce)
{
    Rules r;
    r.best_of = 3;
    auto g = started(Mode::duel, 2, r);
    g.choose_song("a", "A", "B", false, 0);
    g.deal({0, 1});
    g.go(Stage::loading);
    g.go(Stage::playing);
    const auto got = results(g, by_id);
    const Id act = g.round()->act()->id;
    EXPECT_FALSE(g.finish_act(act + 1, got));
    ASSERT_TRUE(g.finish_act(act, got));
    EXPECT_FALSE(g.finish_act(act, got));
    EXPECT_EQ(g.member(1)->wins, 1);
    EXPECT_EQ(g.member(1)->turns, 1);
    // Also not while the next song is on.
    g.advance();
    g.choose_song("b", "A", "B", false, 0);
    g.deal({0, 1});
    g.go(Stage::loading);
    g.go(Stage::playing);
    EXPECT_FALSE(g.finish_act(act, got));
    EXPECT_EQ(g.member(1)->wins, 1);
}

TEST(Game, TooFewNotesAskTheHostFirst)
{
    auto g = started(Mode::last, 3);
    g.choose_song("a", "A", "B", false, 0);
    g.deal({0, 1, 2});
    g.go(Stage::loading);
    g.go(Stage::playing);
    auto got = results(g, by_id);
    got[2].valid = false;
    ASSERT_TRUE(g.finish_act(g.round()->act()->id, got));
    EXPECT_EQ(g.stage, Stage::interrupted);
    EXPECT_EQ(g.in(), 3);
    ASSERT_TRUE(g.retry());
    EXPECT_FALSE(g.retry());
    play_round(g, by_id, 3);
    EXPECT_EQ(g.in(), 2);
    // Called off: the round is gone and nobody lost anything.
    g.advance();
    g.choose_song("b", "A", "B", false, 0);
    g.deal({0, 1});
    g.go(Stage::loading);
    g.interrupt("The video failed");
    ASSERT_TRUE(g.call_off());
    EXPECT_FALSE(g.call_off());
    EXPECT_EQ(g.in(), 2);
    EXPECT_EQ(g.counted, 1);
    ASSERT_TRUE(g.advance());
    EXPECT_EQ(g.round()->kind, Challenge::final);
}

// ---- Golden Duel ----
TEST(GoldenDuel, BestOfThreeAndFive)
{
    for (int best : {1, 3, 5})
    {
        Rules r;
        r.best_of = best;
        auto g = started(Mode::duel, 2, r);
        const int need = best / 2 + 1;
        for (int i = 0; i < need; ++i)
        {
            play_round(g, by_id);
            g.advance();
        }
        EXPECT_EQ(g.stage, Stage::finished) << best;
        EXPECT_EQ(g.winners(), vector<Id>{1});
        EXPECT_EQ(g.member(1)->wins, need);
        EXPECT_EQ(g.member(2)->losses, need);
    }
    // All five songs: B A B A B.
    Rules r;
    r.best_of = 5;
    auto g = started(Mode::duel, 2, r);
    for (int i = 0; i < 5; ++i)
    {
        EXPECT_EQ(g.stage, Stage::song);
        play_round(g, [i](Id id) { return (id == 1) == (i % 2 == 1) ? 8000 : 7000; });
        g.advance();
    }
    EXPECT_EQ(g.stage, Stage::finished);
    EXPECT_EQ(g.winners(), vector<Id>{2});
}
TEST(GoldenDuel, DrawsFollowTheHostsChoice)
{
    const Points level = [](Id) { return 7000; };
    Rules r;
    r.best_of = 3;
    r.tie = int(Tie::decide);
    auto g = started(Mode::duel, 2, r);
    play_round(g, level);
    EXPECT_TRUE(g.round()->draw);
    EXPECT_EQ(g.round()->winner, 0);
    EXPECT_EQ(g.member(1)->wins + g.member(2)->wins, 0);
    g.advance();
    for (int i = 0; i < 2; ++i)
    {
        play_round(g, by_id); // the draw used up none of the three songs
        g.advance();
    }
    EXPECT_EQ(g.winners(), vector<Id>{1});
    // Nobody wins by chance: after three level songs in a row it is a shared match.
    g = started(Mode::duel, 2, r);
    for (int i = 0; i < kMostDeciders; ++i)
    {
        EXPECT_EQ(g.stage, Stage::song);
        play_round(g, level);
        g.advance();
    }
    EXPECT_EQ(g.stage, Stage::finished);
    EXPECT_EQ(g.winners().size(), 2u);
    r.tie = int(Tie::keep);
    g = started(Mode::duel, 2, r);
    play_round(g, by_id);
    g.advance();
    for (int i = 0; i < 2; ++i)
    {
        play_round(g, level);
        g.advance();
    }
    EXPECT_EQ(g.stage, Stage::finished); // one win, two draws
    EXPECT_EQ(g.winners(), vector<Id>{1});
    r.tie = int(Tie::share);
    r.best_of = 1;
    g = started(Mode::duel, 2, r);
    play_round(g, level);
    g.advance();
    EXPECT_EQ(g.winners().size(), 2u);
}

// ---- King of the Stage ----
TEST(King, WinnerStaysAndEverybodyWaitsTheirTurn)
{
    Rules r;
    r.opening = 1;
    r.ending = 3;
    auto g = started(Mode::king, 5, r);
    vector<Id> challengers;
    // 1 always wins: the others come in the order of the line.
    for (int i = 0; i < 8; ++i)
    {
        EXPECT_EQ(g.round()->cast[0].id, 1);
        challengers.push_back(g.round()->cast[1].id);
        play_round(g, by_id);
        g.advance();
    }
    EXPECT_EQ(challengers, (vector<Id>{2, 3, 4, 5, 2, 3, 4, 5}));
    EXPECT_EQ(g.champion, 1);
    EXPECT_EQ(g.member(1)->streak, 8);
    EXPECT_EQ(g.member(1)->met, 7); // the first one was for the empty throne
    // Beaten: the streak stands as the record, the old champion goes to the end.
    play_round(g, [](Id id) { return id == 1 ? 1000 : 9000; });
    EXPECT_EQ(g.champion, 2);
    EXPECT_EQ(g.member(1)->streak, 0);
    EXPECT_EQ(g.member(1)->record, 8);
    EXPECT_EQ(g.queue.back(), 1);
    EXPECT_FALSE(std::count(g.queue.begin(), g.queue.end(), 2));
    ASSERT_TRUE(g.advance());
    ASSERT_TRUE(g.finish());
    EXPECT_EQ(g.winners(), vector<Id>{1});
    // And on with everything kept.
    ASSERT_TRUE(g.extend());
    EXPECT_EQ(g.member(1)->record, 8);
    EXPECT_EQ(g.round()->cast[0].id, 2);
    EXPECT_EQ(g.queue.size() + g.round()->cast.size(), 5u);
}
TEST(King, AChampionWhoReachesTheLimitStepsDownUnbeaten)
{
    Rules r;
    r.opening = 1;
    r.limit = 3;
    r.ending = 0;
    r.rounds = 8;
    auto g = started(Mode::king, 5, r);
    for (int i = 0; i < 3; ++i)
    {
        play_round(g, by_id);
        EXPECT_EQ(g.round()->retired, i == 2);
        g.advance();
    }
    EXPECT_EQ(g.champion, 0);
    EXPECT_EQ(g.member(1)->losses, 0);
    EXPECT_EQ(g.member(1)->record, 3);
    EXPECT_EQ(g.member(1)->streak, 0);
    EXPECT_EQ(g.round()->cast[0].id, 5); // the two who waited longest
    EXPECT_EQ(g.round()->cast[1].id, 2);
    while (g.stage != Stage::finished)
    {
        play_round(g, by_id);
        g.advance();
    }
    EXPECT_EQ(g.counted, 8);
}
TEST(King, DrawsNeverLengthenAStreak)
{
    const Points level = [](Id) { return 5000; };
    for (Tie tie : {Tie::keep, Tie::decide, Tie::share})
    {
        Rules r;
        r.opening = 1;
        r.ending = 3;
        r.tie = int(tie);
        auto g = started(Mode::king, 4, r);
        play_round(g, by_id); // 1 beats 2
        g.advance();
        play_round(g, level); // 1 against 3
        EXPECT_TRUE(g.round()->draw);
        EXPECT_EQ(g.member(1)->record, 1);
        g.advance();
        auto &next = g.round()->cast;
        if (tie == Tie::keep)
        {
            EXPECT_EQ(g.member(1)->streak, 1);
            EXPECT_EQ(next[0].id, 1);
            EXPECT_EQ(next[1].id, 4);
        }
        else if (tie == Tie::decide)
        {
            EXPECT_EQ(next[0].id, 1);
            EXPECT_EQ(next[1].id, 3); // the same two again
            for (int i = 1; i < kMostDeciders; ++i)
            {
                play_round(g, level);
                g.advance();
            }
            EXPECT_EQ(g.champion, 1); // enough: the crown stays
            EXPECT_EQ(g.round()->cast[1].id, 4);
        }
        else
        {
            EXPECT_EQ(g.champion, 0);
            EXPECT_EQ(next[0].id, 4);
            EXPECT_EQ(next[1].id, 2);
        }
        EXPECT_TRUE(g.valid());
    }
}
TEST(King, EndsByStreakAndByTime)
{
    Rules r;
    r.ending = 1;
    r.target = 3;
    auto g = started(Mode::king, 6, r);
    while (g.stage != Stage::finished)
    {
        play_round(g, by_id);
        g.advance();
        ASSERT_LT(g.counted, 40);
    }
    EXPECT_EQ(g.member(g.winners().front())->record, 3);
    r.ending = 2;
    r.minutes = 15;
    g = started(Mode::king, 3, r);
    play_round(g, by_id);
    g.tick(899);
    ASSERT_TRUE(g.advance());
    g.choose_song("x", "X", "Y", false, 0);
    g.deal({0, 1});
    g.go(Stage::loading);
    g.go(Stage::playing);
    g.tick(200); // the song that is on is finished
    EXPECT_EQ(g.stage, Stage::playing);
    ASSERT_TRUE(g.finish_act(g.round()->act()->id, results(g, by_id)));
    g.advance();
    EXPECT_EQ(g.stage, Stage::finished);
    EXPECT_EQ(g.counted, 2);
}
TEST(King, PeopleLeaveAndComeBack)
{
    Rules r;
    r.opening = 1;
    r.ending = 3;
    auto g = started(Mode::king, 4, r);
    play_round(g, by_id);
    g.advance();   // 1 against 3; 4 and 2 wait
    g.withdraw(3); // the challenger goes home before the song
    EXPECT_EQ(g.stage, Stage::song);
    EXPECT_EQ(g.round()->cast[0].id, 1);
    EXPECT_EQ(g.round()->cast[1].id, 4);
    g.withdraw(1); // the champion too: 4 did nothing wrong and stays on
    EXPECT_EQ(g.champion, 0);
    EXPECT_EQ(g.round()->cast[0].id, 4);
    EXPECT_EQ(g.round()->cast[1].id, 2);
    EXPECT_EQ(g.member(4)->losses, 0);
    g.rejoin(3);
    EXPECT_EQ(g.queue, vector<Id>{3});
    play_round(g, by_id); // 2 wins
    g.advance();
    EXPECT_EQ(g.round()->cast[1].id, 3);
    g.withdraw(2);
    g.withdraw(3);
    EXPECT_EQ(g.stage, Stage::finished);
    EXPECT_TRUE(g.valid());
}
TEST(King, FairInTheLongRun)
{
    Rules r;
    r.ending = 3;
    for (int n = 3; n <= 16; ++n)
    {
        auto g = started(Mode::king, n, r, std::uint64_t(n));
        std::map<Id, int> sung;
        std::uint32_t dice = 5;
        Id before[2] = {0, 0};
        for (int i = 0; i < 20 * n; ++i)
        {
            auto &c = g.round()->cast;
            ++sung[c[0].id];
            ++sung[c[1].id];
            const bool again = std::set<Id>{c[0].id, c[1].id} == std::set<Id>{before[0], before[1]};
            EXPECT_FALSE(again) << n;
            before[0] = c[0].id;
            before[1] = c[1].id;
            dice = dice * 1103515245 + 12345;
            const bool first = dice >> 16 & 1;
            const Id win = c[first ? 0 : 1].id;
            play_round(g, [win](Id id) { return id == win ? 8000 : 6000; });
            g.advance();
        }
        EXPECT_EQ(sung.size(), std::size_t(n));
        for (auto &[id, times] : sung)
            EXPECT_GE(times, 12) << n << " singer " << id;
        EXPECT_LE(g.rounds.size(), kKeptRounds);
        EXPECT_TRUE(g.valid());
    }
}

// ---- Last Singer Standing ----
TEST(LastSinger, EverybodySingsBeforeAnybodyLeaves)
{
    for (int n = 3; n <= 16; ++n)
        for (int mics = 1; mics <= 4; ++mics)
        {
            auto g = started(Mode::last, n);
            int rounds = 0;
            while (g.stage != Stage::finished)
            {
                const int in = g.in();
                ASSERT_TRUE(g.choose_song("s", "S", "A", false, 0));
                vector<int> slots;
                for (int i = 0; i < mics; ++i)
                    slots.push_back(i);
                int acts = 0;
                while (g.stage == Stage::intro)
                {
                    EXPECT_EQ(g.in(), in);
                    g.deal(slots);
                    std::set<int> used;
                    for (auto &c : results(g, by_id))
                        EXPECT_TRUE(used.insert(c.slot).second);
                    EXPECT_LE(int(used.size()), mics);
                    perform(g, by_id);
                    ++acts;
                }
                EXPECT_EQ(acts, (in + mics - 1) / mics);
                EXPECT_EQ(g.in(), in - 1);
                EXPECT_EQ(g.round()->left, vector<Id>{in}); // the highest id sings worst
                g.advance();
                ++rounds;
            }
            EXPECT_EQ(rounds, n - 1);
            EXPECT_EQ(g.winners(), vector<Id>{1});
        }
}
TEST(LastSinger, LivesAndKnockout)
{
    Rules r;
    r.format = 1;
    r.lives = 2;
    auto g = started(Mode::last, 3, r);
    play_round(g, by_id, 3);
    EXPECT_EQ(g.member(3)->lives, 1);
    EXPECT_TRUE(g.round()->left.empty());
    EXPECT_EQ(g.round()->lost, vector<Id>{3});
    g.advance();
    play_round(g, by_id, 3);
    EXPECT_EQ(g.member(3)->out, 2);
    g.advance();
    EXPECT_EQ(g.round()->kind, Challenge::final);
    for (int i = 0; i < 2; ++i)
    {
        play_round(g, by_id, 3);
        g.advance();
    }
    EXPECT_EQ(g.stage, Stage::finished);
    EXPECT_EQ(g.winners(), vector<Id>{1});
    for (int percent : {25, 33, 50, 90})
        for (int n = 3; n <= 16; ++n)
        {
            r = {};
            r.format = 2;
            r.percent = percent;
            g = started(Mode::last, n, r);
            bool final = false;
            while (g.stage != Stage::finished)
            {
                final |= g.round()->kind == Challenge::final;
                const int in = g.in();
                play_round(g, by_id, 4);
                EXPECT_EQ(in - g.in(),
                          in == 2 ? 1 : std::min(in - 2, std::max(1, in * percent / 100)));
                g.advance();
            }
            EXPECT_TRUE(final) << n << " " << percent; // two always get that far
        }
}
TEST(LastSinger, TiesSingOffAndNeverDropByChance)
{
    auto g = started(Mode::last, 5);
    const Points two = [](Id id) { return id >= 4 ? 3000 : 8000; };
    play_round(g, two, 4);
    EXPECT_TRUE(g.round()->draw);
    EXPECT_EQ(g.in(), 5);
    g.advance();
    EXPECT_EQ(g.round()->kind, Challenge::singoff);
    ASSERT_EQ(g.round()->cast.size(), 2u);
    play_round(g, by_id, 4);
    EXPECT_EQ(g.round()->left, vector<Id>{5});
    g.advance();
    EXPECT_EQ(g.round()->cast.size(), 4u);
    // Three times level in a row: they share it.
    for (int i = 0; i < kMostDeciders; ++i)
    {
        play_round(g, [](Id) { return 0; }, 4);
        g.advance();
    }
    EXPECT_EQ(g.stage, Stage::finished);
    EXPECT_EQ(g.winners().size(), 4u);
    // Nobody leaves after a tie, if the host wants it so.
    Rules r;
    r.tie = int(Tie::keep);
    g = started(Mode::last, 4, r);
    play_round(g, [](Id id) { return id >= 3 ? 3000 : 8000; }, 4);
    g.advance();
    EXPECT_EQ(g.round()->kind, Challenge::all);
    EXPECT_EQ(g.round()->cast.size(), 4u);
    // A knockout of two, where the second and third from below are level: only the last goes.
    r = {};
    r.format = 2;
    r.percent = 50;
    g = started(Mode::last, 4, r);
    play_round(g, [](Id id) { return id == 4 ? 2000 : id == 1 ? 9000 : 5000; }, 4);
    EXPECT_EQ(g.round()->left, vector<Id>{4});
}
TEST(LastSinger, HarderTowardsTheEndAndLeavers)
{
    Rules r;
    r.progressive = 1;
    auto g = started(Mode::last, 6, r);
    vector<int> levels;
    while (g.stage != Stage::finished)
    {
        levels.push_back(g.round()->level);
        play_round(g, by_id, 4);
        g.advance();
    }
    EXPECT_EQ(levels, (vector<int>{0, 0, 0, 1, 2}));
    g = started(Mode::last, 4);
    g.choose_song("a", "A", "B", false, 0);
    g.deal({0, 1});
    perform(g, by_id); // 1 and 2
    g.deal({0, 1});
    g.withdraw(4); // before the second group
    EXPECT_EQ(g.stage, Stage::intro);
    g.deal({0, 1});
    perform(g, by_id);
    EXPECT_EQ(g.stage, Stage::results);
    EXPECT_EQ(g.round()->left, vector<Id>{3});
    EXPECT_EQ(g.member(4)->out, 0); // left, not eliminated
    g.advance();
    EXPECT_EQ(g.round()->kind, Challenge::final);
    g.withdraw(2);
    EXPECT_EQ(g.stage, Stage::finished);
    EXPECT_EQ(g.winners(), vector<Id>{1});
    EXPECT_TRUE(g.valid());
}

// ---- Battle of the Bands ----
TEST(Battle, TeamsAreSplitFairly)
{
    for (int n = 4; n <= 16; ++n)
    {
        const auto ids = singers(n);
        const auto team = split_teams(ids, {});
        const auto second = std::count(team.begin(), team.end(), 1);
        EXPECT_LE(std::abs(long(n) - 2 * second), 1);
        vector<int> skill;
        for (Id id : ids)
            skill.push_back(id * 500);
        const auto level = split_teams(ids, skill);
        int sum[2] = {0, 0};
        for (int i = 0; i < n; ++i)
            sum[level[std::size_t(i)]] += skill[std::size_t(i)];
        if (n % 4 == 0)
            EXPECT_EQ(sum[0], sum[1]);
    }
    const vector<int> alone{0, 1, 1, 1};
    EXPECT_FALSE(Session::trouble_with(Mode::battle, singers(4), alone, 1).empty());
    const vector<int> uneven{0, 0, 1, 1, 1, 1, 1};
    EXPECT_TRUE(Session::trouble_with(Mode::battle, singers(7), uneven, 1).empty());
}
TEST(Battle, EveryFormatPlaysThrough)
{
    for (int format = 0; format < 4; ++format)
        for (int mics = 1; mics <= 4; ++mics)
            for (int n : {4, 5, 7, 16})
            {
                Rules r;
                r.battle = format;
                r.custom = 6;
                r.kinds = 0x1f;
                auto g = started(Mode::battle, n, r);
                const int planned = g.final_rounds();
                EXPECT_EQ(planned, format == 3 ? 6 : 3 + 2 * format);
                int total = 0, prizes = 0;
                while (g.stage != Stage::finished)
                {
                    auto &c = g.round()->cast;
                    for (auto &x : c)
                        EXPECT_EQ(g.member(x.id)->team, x.side);
                    if (g.round()->kind == Challenge::captain)
                        EXPECT_NE(g.round()->captain, 0);
                    play_round(g, by_id, mics);
                    prizes += g.round()->prize;
                    g.advance();
                    ASSERT_LT(++total, 20);
                }
                EXPECT_EQ(total, planned);
                EXPECT_EQ(g.teams[0].score + g.teams[1].score, prizes);
                EXPECT_EQ(prizes, 1000 * (planned - 1) + 2000);
                for (auto &m : g.members)
                    EXPECT_GT(m.turns, 0) << n << " singer " << m.id;
                EXPECT_NE(g.mvp(0), 0);
                EXPECT_NE(g.steadiest(), 0);
            }
}
TEST(Battle, RepresentativesRotate)
{
    Rules r;
    r.battle = 3;
    r.custom = 11;
    r.kinds = 1; // solos, then the finale
    const vector<Id> ids = singers(7);
    Session g;
    ASSERT_TRUE(g.begin(Mode::battle, r, ids, {0, 0, 0, 0, 0, 1, 1}, 4));
    for (int i = 0; i < 10; ++i)
    {
        play_round(g, by_id);
        g.advance();
    }
    for (auto &m : g.members)
        EXPECT_EQ(m.turns, m.team ? 5 : 2); // each side takes turns, however big it is
}
TEST(Battle, ABiggerTeamHasNoAdvantage)
{
    // Equally good singers: every round is level, whatever the sizes.
    Session g;
    ASSERT_TRUE(g.begin(Mode::battle, {}, singers(9), {0, 0, 0, 0, 0, 0, 0, 1, 1}, 4));
    while (g.stage != Stage::finished)
    {
        play_round(g, [](Id) { return 7200; });
        EXPECT_EQ(g.round()->award[0], g.round()->award[1]);
        EXPECT_EQ(g.round()->side_points(0), 7200);
        g.advance();
    }
    EXPECT_EQ(g.winners().size(), 2u); // also the tiebreakers were level
    EXPECT_EQ(g.teams[0].score, g.teams[1].score);
}
TEST(Battle, TiebreakerAndPoints)
{
    Rules r;
    r.battle = 0;
    auto g = started(Mode::battle, 4, r);
    const Points level = [](Id) { return 6000; };
    for (int i = 0; i < 3; ++i)
    {
        play_round(g, level);
        g.advance();
    }
    EXPECT_EQ(g.round()->kind, Challenge::tiebreak);
    play_round(g, [](Id id) { return id == 1 || id == 4 ? 9000 : 3000; });
    auto &a = g.round()->award;
    // 1000: half to the winner, half by accuracy, 3 to 1.
    EXPECT_EQ(std::max(a[0], a[1]), 875);
    EXPECT_EQ(std::min(a[0], a[1]), 125);
    g.advance();
    EXPECT_EQ(g.stage, Stage::finished);
    EXPECT_EQ(g.winners().size(), 1u);
    r.tie = int(Tie::share);
    g = started(Mode::battle, 4, r);
    for (int i = 0; i < 3; ++i)
    {
        play_round(g, level);
        g.advance();
    }
    EXPECT_EQ(g.stage, Stage::finished);
    EXPECT_EQ(g.winners().size(), 2u);
    // Silence earns nothing for either.
    g = started(Mode::battle, 4, r);
    play_round(g, [](Id) { return 0; });
    EXPECT_EQ(g.teams[0].score + g.teams[1].score, 0);
}
TEST(Battle, ARepresentativeGoesHome)
{
    auto g = started(Mode::battle, 6);
    const Id gone = g.round()->cast[0].id;
    const int side = g.member(gone)->team;
    g.choose_song("a", "A", "B", false, 0);
    g.deal({0, 1});
    g.withdraw(gone);
    ASSERT_EQ(g.round()->cast.size(), 2u);
    EXPECT_EQ(g.round()->of(gone), nullptr);
    EXPECT_NE(g.round()->cast[0].side, g.round()->cast[1].side);
    EXPECT_EQ(g.stage, Stage::intro);
    const Id now = g.round()->cast[0].side == side ? g.round()->cast[0].id : g.round()->cast[1].id;
    ASSERT_TRUE(g.swap(now));
    EXPECT_EQ(g.round()->of(now), nullptr);
    for (auto &m : g.members)
        if (m.team == side)
            g.withdraw(m.id);
    EXPECT_EQ(g.stage, Stage::finished);
}
TEST(Battle, DuetsUseTheMicrophonesThereAre)
{
    Rules r;
    r.battle = 3;
    r.custom = 2;
    r.kinds = 8;
    for (int mics : {1, 2, 3, 4})
    {
        auto g = started(Mode::battle, 6, r);
        ASSERT_EQ(g.round()->kind, Challenge::duet);
        ASSERT_EQ(g.round()->cast.size(), 4u);
        g.choose_song("a", "A", "B", true, 0);
        vector<int> slots;
        for (int i = 0; i < mics; ++i)
            slots.push_back(i);
        g.deal(slots);
        auto &acts = g.round()->acts;
        EXPECT_EQ(acts.size(), mics == 4 ? 1u : 2u);
        EXPECT_EQ(acts[0].relay, mics == 1);
        if (mics > 1)
        {
            int tracks[2] = {0, 0};
            for (auto &c : g.round()->cast)
                ++tracks[c.track];
            EXPECT_EQ(tracks[0], 2); // each team has both parts
        }
        while (g.stage == Stage::intro)
        {
            g.deal(slots);
            perform(g, by_id);
        }
        EXPECT_EQ(g.stage, Stage::results);
    }
}

// ---- Pass the Mic ----
TEST(PassTheMic, RunsUntilEverybodyHadATurn)
{
    auto g = started(Mode::pass, 9);
    // The song has room for four.
    ASSERT_TRUE(g.choose_song("short", "S", "A", false, 4));
    EXPECT_EQ(g.round()->cast.size(), 4u);
    g.deal({0});
    perform(g, by_id);
    EXPECT_TRUE(g.advance());
    EXPECT_EQ(g.stage, Stage::song); // five haven't sung yet
    ASSERT_TRUE(g.choose_song("other", "S", "A", false, 5));
    g.deal({0});
    for (auto &c : g.round()->cast)
        EXPECT_EQ(g.member(c.id)->turns, 0);
    perform(g, by_id);
    g.advance();
    EXPECT_EQ(g.stage, Stage::finished);
    EXPECT_EQ(g.winners(), vector<Id>{1});
    EXPECT_EQ(g.standings().size(), 9u);
    auto h = started(Mode::pass, 2);
    EXPECT_FALSE(h.choose_song("tiny", "S", "A", false, 1));
}
TEST(PassTheMic, MicrophonesAreSharedOrOwn)
{
    Rules r;
    auto g = started(Mode::pass, 5, r);
    g.choose_song("a", "A", "B", false, 16);
    g.deal({1, 3});
    for (auto &c : g.round()->cast)
        EXPECT_EQ(c.slot, 1);
    ASSERT_TRUE(g.assign(2, 3));
    for (auto &c : g.round()->cast)
        EXPECT_EQ(c.slot, 3); // it is one microphone for all
    r.own_mics = 1;
    g = started(Mode::pass, 5, r);
    g.choose_song("a", "A", "B", false, 16);
    g.deal({0, 1, 2});
    std::map<int, int> used;
    for (auto &c : g.round()->cast)
        ++used[c.slot];
    EXPECT_EQ(used.size(), 3u);
    EXPECT_LE(used[0], 2);
    ASSERT_TRUE(g.assign(1, 2));
    EXPECT_EQ(g.round()->of(1)->slot, 2);
    g.deal({0, 1, 2});
    EXPECT_EQ(g.round()->of(1)->slot, 2); // remembered
}

// ---- saving ----
TEST(GameStore, OldFilesAndFilesWithoutGamesKeepTheFirstFormat)
{
    ::karaoke::MemoryFileSystem fs;
    fs.add_directory("/data");
    party::State s;
    s.begin();
    auto a = s.create("Alex", true), b = s.create("Bea", true), c = s.create("Cem", true);
    ASSERT_TRUE(s.save(fs, "/data/party.dat"));
    EXPECT_TRUE(fs.contents("/data/party.dat").starts_with("GoldenNote party 1\n"));
    party::State old;
    ASSERT_TRUE(old.load(fs, "/data/party.dat"));
    EXPECT_FALSE(old.game.exists());
    Rules r;
    r.ending = 3;
    r.language = "English";
    ASSERT_TRUE(s.game.begin(Mode::king, r, {a, b, c}, {}, 99));
    play_round(s.game, by_id);
    s.game.advance();
    ASSERT_TRUE(s.save(fs, "/data/party.dat"));
    EXPECT_TRUE(fs.contents("/data/party.dat").starts_with("GoldenNote party 2\n"));
    party::State back;
    ASSERT_TRUE(back.load(fs, "/data/party.dat"));
    EXPECT_EQ(back.game.mode, Mode::king);
    EXPECT_EQ(back.game.champion, s.game.champion);
    EXPECT_EQ(back.game.queue, s.game.queue);
    EXPECT_EQ(back.game.rules.language, "English");
    EXPECT_EQ(back.game.rounds.size(), 2u);
    EXPECT_EQ(back.game.rounds[0].cast[0].tally.got, s.game.rounds[0].cast[0].tally.got);
    // The dice go on with the same series.
    EXPECT_EQ(back.game.random(1000), s.game.random(1000));
    // Nonsense inside is refused as a whole.
    s.game.champion = 12345;
    ASSERT_TRUE(s.save(fs, "/data/bad.dat"));
    EXPECT_FALSE(back.load(fs, "/data/bad.dat"));
    EXPECT_EQ(back.game.rounds.size(), 2u);
}
TEST(GameStore, EveryStageComesBack)
{
    ::karaoke::MemoryFileSystem fs;
    fs.add_directory("/data");
    for (auto &d : modes())
        for (Stage stage : {Stage::song, Stage::intro, Stage::loading, Stage::playing,
                            Stage::paused, Stage::interrupted, Stage::results, Stage::finished})
        {
            party::State s;
            s.begin();
            vector<Id> ids;
            for (int i = 0; i < d.least; ++i)
                ids.push_back(s.create("Singer " + std::to_string(i), true));
            auto &g = s.game;
            ASSERT_TRUE(g.begin(d.mode, {}, ids, split_teams(ids, {}), 5));
            if (stage != Stage::song)
            {
                ASSERT_TRUE(g.choose_song("a", "A", "B", false, 16));
                g.deal({0, 1, 2, 3});
            }
            if (stage == Stage::results || stage == Stage::finished)
            {
                perform(g, by_id);
                ASSERT_EQ(g.stage, Stage::results);
                if (stage == Stage::finished)
                    ASSERT_TRUE(g.finish());
            }
            else if (int(stage) > int(Stage::intro))
            {
                g.go(Stage::loading);
                if (stage == Stage::interrupted)
                    g.interrupt("test");
                else if (stage != Stage::loading)
                    g.go(Stage::playing);
                if (stage == Stage::paused)
                    g.go(Stage::paused);
            }
            ASSERT_EQ(g.stage, stage);
            ASSERT_TRUE(s.save(fs, "/data/p"));
            party::State back;
            ASSERT_TRUE(back.load(fs, "/data/p")) << d.id << " " << stage_name(stage);
            const bool broke =
                stage == Stage::loading || stage == Stage::playing || stage == Stage::paused;
            EXPECT_EQ(back.game.stage, broke ? Stage::interrupted : stage);
            if (broke)
            {
                EXPECT_FALSE(back.game.trouble.empty());
                EXPECT_EQ(back.game.counted, 0);
                EXPECT_TRUE(back.game.retry());
                play_round(back.game, by_id, 4);
                EXPECT_EQ(back.game.counted, 1);
            }
        }
}
TEST(GameStore, EndingThePartyEndsTheGame)
{
    party::State s;
    s.begin();
    auto a = s.create("Alex", true), b = s.create("Bea", true);
    ASSERT_TRUE(s.game.begin(Mode::duel, {}, {a, b}, {}, 1));
    s.end();
    EXPECT_FALSE(s.game.active());
    s.begin(); // the guests are gone, and with them their game
    EXPECT_FALSE(s.game.exists());
    EXPECT_TRUE(s.trophies.empty());
}

TEST(Game, LeavingAtAnyMoment)
{
    for (auto &d : modes())
        for (std::uint64_t seed = 1; seed <= 400; ++seed)
        {
            Rules r;
            r.ending = 3;
            r.sections = int(seed % 2);
            r.battle = 2;
            r.songs = 5;
            const int n = std::clamp(4 + int(seed % 6), d.least, d.most);
            auto g = started(d.mode, n, r, seed);
            std::uint32_t dice = std::uint32_t(seed) * 7919;
            const auto roll = [&](int k)
            {
                dice = dice * 1103515245 + 12345;
                return int(dice >> 16) % k;
            };
            for (int i = 0; i < 120 && g.active(); ++i)
            {
                if (!roll(9))
                    g.withdraw(1 + roll(n));
                if (!roll(6))
                    g.rejoin(1 + roll(n));
                ASSERT_TRUE(g.valid()) << d.id << " " << seed << " " << i;
                if (!g.active())
                    break;
                switch (g.stage)
                {
                case Stage::song:
                    ASSERT_GE(g.round()->cast.size(), 2u) << d.id << " " << seed;
                    ASSERT_TRUE(g.choose_song("s", "S", "A", roll(2),
                                              std::max(g.least_turns(), 2 + roll(15))));
                    break;
                case Stage::intro:
                    g.deal(roll(2) ? vector<int>{0, 1} : vector<int>{0, 1, 2, 3});
                    ASSERT_NE(g.round()->act(), nullptr) << d.id << " " << seed;
                    for (auto &c : g.round()->cast)
                        if (!c.done)
                            ASSERT_FALSE(g.member(c.id)->away) << d.id << " " << seed;
                    ASSERT_TRUE(g.go(Stage::loading));
                    ASSERT_TRUE(g.go(Stage::playing));
                    break;
                case Stage::playing:
                    if (roll(5))
                        ASSERT_TRUE(g.finish_act(g.round()->act()->id,
                                                 results(g, [&](Id) { return roll(30) * 300; })));
                    else
                        ASSERT_TRUE(g.interrupt("test"));
                    break;
                case Stage::interrupted:
                    ASSERT_TRUE(roll(3) ? g.retry() : g.call_off());
                    break;
                default:
                    ASSERT_TRUE(g.advance());
                    break;
                }
                if (g.mode == Mode::king && g.active())
                {
                    // Everybody who is in is on stage or in the line, once.
                    std::multiset<Id> all(g.queue.begin(), g.queue.end());
                    if (!g.round()->settled)
                        for (auto &c : g.round()->cast)
                            all.insert(c.id);
                    else if (g.champion)
                        all.insert(g.champion);
                    for (auto &m : g.members)
                        ASSERT_LE(all.count(m.id), 1u) << seed << " " << i;
                }
            }
        }
}
TEST(Game, ThousandsOfTurns)
{
    for (auto &d : modes())
        for (std::uint64_t seed = 1; seed <= 12; ++seed)
        {
            Rules r;
            r.ending = 3;
            r.format = int(seed % 3);
            r.battle = int(seed % 3);
            r.songs = 3;
            r.best_of = 5;
            r.tie = int(seed % 3);
            const int n = std::clamp(std::max(d.least, int(seed) + 2), d.least, d.most);
            auto g = started(d.mode, n, r, seed);
            std::uint32_t dice = std::uint32_t(seed);
            for (int i = 0; i < 300 && g.active(); ++i)
            {
                play_round(
                    g,
                    [&](Id)
                    {
                        dice = dice * 1103515245 + 12345;
                        return int(dice >> 16) % 40 * 250;
                    },
                    1 + int(seed % 4));
                ASSERT_TRUE(g.valid()) << d.id << " " << seed;
                if (i % 7 == 3 && g.mode != Mode::duel)
                    g.withdraw(1 + int(dice >> 18) % n);
                if (i % 7 == 5)
                    g.rejoin(1 + int(dice >> 18) % n);
                if (!g.active())
                    break;
                ASSERT_TRUE(g.advance());
                ASSERT_TRUE(g.valid()) << d.id << " " << seed;
            }
            if (d.mode == Mode::king && g.in() > 1)
                EXPECT_GT(g.counted, 250);
            else
                EXPECT_EQ(g.stage, Stage::finished) << d.id << " " << seed;
        }
}
} // namespace
} // namespace hui::app::game
