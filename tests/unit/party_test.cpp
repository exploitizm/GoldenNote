// GoldenNote - Local karaoke parties and singer profiles.
// Copyright (C) 2026 GoldenNote contributors
// SPDX-License-Identifier: GPL-3.0-or-later
#include "app/party.hpp"
#include <gtest/gtest.h>
namespace hui::app::party
{
namespace
{
::karaoke::SongInfo song(int id)
{
    ::karaoke::SongInfo s;
    s.id = std::to_string(id);
    s.title = "Echo";
    s.duet = true;
    s.fingerprint = "rev1";
    return s;
}
TEST(Party, Profiles)
{
    State s;
    EXPECT_FALSE(s.create(" ", false));
    EXPECT_FALSE(s.create(string(49, 'a'), false));
    auto a = s.create("Alex", false), b = s.create("Alex", false);
    EXPECT_NE(a, b);
    s.player(a)->name = "A";
    s.player(a)->record({"track", 1, 0, 300}, 50);
    EXPECT_TRUE(s.player(b)->best.empty());
    EXPECT_FALSE(s.player(a)->record({"track", 1, 0, 299}, 60));
    EXPECT_TRUE(s.player(a)->record({"track", 2, 0, 299}, 60));
    EXPECT_EQ(s.player(a)->seconds, 170);
    EXPECT_TRUE(s.erase(b));
    EXPECT_FALSE(s.player(b));
    s.begin();
    auto g = s.create("Maria", true);
    s.player(g)->guest = false;
    s.end();
    s.begin();
    EXPECT_TRUE(s.player(g));
}
TEST(Party, PermissionsAndRecovery)
{
    State s;
    s.begin();
    auto a = s.create("A", true), b = s.create("B", true);
    s.options.approval = true;
    ASSERT_TRUE(s.request(song(1), a, {a}).empty());
    auto id = s.serial;
    EXPECT_FALSE(s.next());
    EXPECT_FALSE(s.start(id));
    EXPECT_FALSE(s.remove(id, b));
    EXPECT_TRUE(s.remove(id, a));
    EXPECT_TRUE(s.request(song(2), a, {a}).empty());
    id = s.serial;
    s.entry(id)->pending = false;
    EXPECT_FALSE(s.request(song(2), b, {b}).empty());
    s.options.duplicates = true;
    EXPECT_TRUE(s.request(song(2), b, {b}).empty());
    ASSERT_TRUE(s.start(id));
    ::karaoke::MemoryFileSystem fs;
    ASSERT_TRUE(s.save(fs, "/party"));
    State r;
    ASSERT_TRUE(r.load(fs, "/party"));
    EXPECT_TRUE(r.queue.front().pending);
    EXPECT_TRUE(r.complete(id, {800}, 80));
    EXPECT_FALSE(r.complete(id, {900}, 80));
    EXPECT_TRUE(r.save(fs, "/party"));
    fs.add_file("/party.tmp", "bad");
    ASSERT_TRUE(s.load(fs, "/party"));
    EXPECT_FALSE(s.complete(id, {900}, 80));
    EXPECT_EQ(s.board()[0].best, 800);
    fs.add_file("/party", fs.contents("/party").substr(0, 90));
    EXPECT_FALSE(s.load(fs, "/party"));
    EXPECT_EQ(s.history.size(), 1u);
}
TEST(Party, Evening)
{
    State s;
    s.begin();
    s.options.approval = true;
    s.options.limit = 20;
    for (int i = 0; i < 16; ++i)
        s.create("Guest " + std::to_string(i), true);
    for (int i = 0; i < 200; ++i)
    {
        auto a = 2 + i % 16;
        ASSERT_TRUE(s.request(song(i), a, {a, i % 3 ? 0 : 2 + (i + 1) % 16}).empty());
        s.queue.back().pending = false;
    }
    EXPECT_FALSE(s.request(song(201), 2, {2}).empty());
    auto id = s.next();
    EXPECT_TRUE(s.move(id, 199));
    EXPECT_NE(s.next(), id);
    EXPECT_TRUE(s.move(id, 0));
    ASSERT_TRUE(s.start(id));
    s.current = {};
    EXPECT_TRUE(s.remove(s.next()));
    s.player(4)->here = false;
    ASSERT_TRUE(s.start(s.next()));
    EXPECT_FALSE(s.current.has(4));
    s.player(4)->here = true;
    ASSERT_TRUE(s.complete(s.current.id, {500, 500}, 80));
    for (int i = 0; i < 197; ++i)
    {
        if (i == 100)
        {
            ::karaoke::MemoryFileSystem fs;
            ASSERT_TRUE(s.save(fs, "/save"));
            State r;
            ASSERT_TRUE(r.load(fs, "/save"));
            s = std::move(r);
        }
        auto n = s.next();
        ASSERT_TRUE(s.start(n));
        ASSERT_TRUE(s.complete(n, {700, 700}, 80));
    }
    EXPECT_FALSE(s.next());
    EXPECT_EQ(s.history.size(), 198u);
    EXPECT_TRUE(s.history.back().vote(2, true));
    EXPECT_FALSE(s.history.back().vote(2, true));
    s.end();
    EXPECT_EQ(s.board().size(), 16u);
    EXPECT_FALSE(s.awards().empty());
}
TEST(Party, FairDuets)
{
    State s;
    s.begin();
    auto a = s.create("A", true), b = s.create("B", true);
    s.request(song(1), a, {a});
    s.request(song(2), a, {a, b});
    s.request(song(3), b, {b});
    ASSERT_TRUE(s.start(s.next()));
    s.complete(s.current.id, {500}, 30);
    EXPECT_EQ(s.next(), s.serial);
    s.options.rotation = 0;
    EXPECT_NE(s.next(), s.serial);
    ASSERT_TRUE(s.start(s.next()));
    s.complete(s.current.id, {700, 700}, 30);
    auto rows = s.board();
    ASSERT_EQ(rows.size(), 2u);
    EXPECT_EQ(rows[0].rank, rows[1].rank);
    EXPECT_EQ(rows[0].average(), 600);
    s.options.ranking = 1;
    EXPECT_EQ(s.board().front().id, b);
    s.options.ranking = 2;
    EXPECT_EQ(s.board().front().id, a);
}
} // namespace
} // namespace hui::app::party
