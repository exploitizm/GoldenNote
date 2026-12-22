// GoldenNote - Local karaoke parties and singer profiles.
// Copyright (C) 2026 GoldenNote contributors
// SPDX-License-Identifier: GPL-3.0-or-later
#include "app/party_controller.hpp"
#include "app/song_library.hpp"
#include "third_party/yyjson/yyjson.h"
#include <gtest/gtest.h>
#include <chrono>
#include <cstdio>

namespace hui::app::party
{
namespace
{
auto library(int n, int pitch = 60)
{
    ::karaoke::MemoryFileSystem fs;
    fs.add_directory("/songs");
    for (int i = 0; i < n; ++i)
        fs.add_file("/songs/" + std::to_string(i) + ".txt",
                    "#TITLE:Café " + std::to_string(i) + "\n#ALLKARAOKE_ID:party-" +
                        std::to_string(i) +
                        "\n#ARTIST:Luna\n#LANGUAGE:English\n#YEAR:1998\n#BPM:120\n#GAP:0\n#VIDEO:v="
                        "PKmodel0001\n: 0 4 " +
                        std::to_string(pitch) + " la\nE\n");
    std::atomic<bool> stop = false;
    return std::make_shared<const ::karaoke::Library>(
        std::move(*::karaoke::scan(fs, {"/songs"}, {}, nullptr, {}, stop)));
}
TEST(Party, StorageFallbackSurvivesRestart)
{
    ::karaoke::MemoryFileSystem fs;
    fs.add_directory("/data");
    Controller host;
    host.open(fs, "/download0/hui", "/data/GoldenNote");
    host.state.begin();
    auto id = host.state.create("Jamie", true);
    ASSERT_TRUE(host.flush());
    EXPECT_EQ(host.path, "/data/GoldenNote/party-ps5.dat");
    fs.add_directory("/download0/hui");
    State old;
    ASSERT_TRUE(old.save(fs, "/download0/hui/party.dat"));
    Controller restored;
    restored.open(fs, "/download0/hui", "/data/GoldenNote");
    EXPECT_TRUE(restored.recover);
    ASSERT_NE(restored.state.player(id), nullptr);
    EXPECT_EQ(restored.state.name(id), "Jamie");
    restored.state.end();
    ASSERT_TRUE(restored.flush());
    Controller ended;
    ended.open(fs, "/download0/hui", "/data/GoldenNote");
    EXPECT_FALSE(ended.recover);
    EXPECT_EQ(ended.state.name(id), "Jamie");
}

TEST(Party, PreserveUnreadableStorageAndRetryMissingDirectory)
{
    ::karaoke::MemoryFileSystem fs;
    Controller host;
    host.open(fs, "/title", "/data/GoldenNote");
    host.state.begin();
    EXPECT_FALSE(host.flush());
    fs.add_directory("/title");
    EXPECT_TRUE(host.flush());
    EXPECT_TRUE(fs.exists("/title/party.dat"));
    fs.add_file("/title/party.dat", "unknown format");
    fs.add_directory("/data");
    Controller locked;
    locked.open(fs, "/title", "/data/GoldenNote");
    EXPECT_TRUE(locked.locked);
    EXPECT_FALSE(locked.flush());
    EXPECT_EQ(fs.contents("/title/party.dat"), "unknown format");
    EXPECT_FALSE(fs.exists("/data/GoldenNote/party-ps5.dat"));
}

TEST(Party, SharedHeartsAndIsolatedProfiles)
{
    ::karaoke::MemoryFileSystem fs;
    SongLibraryConfig config;
    config.fs = &fs;
    config.roots = {"/songs"};
    config.favourites_path = "/favourites-default.txt";
    fs.add_file(config.favourites_path, "GoldenNote favourites 1\nshared\n");
    SongLibrary songs(config);
    songs.start(false, false);
    EXPECT_TRUE(songs.favourites().count("shared"));
    songs.select_favourites(17);
    EXPECT_TRUE(songs.favourites().empty());
    EXPECT_TRUE(songs.toggle_favourite("party-0"));
    songs.select_favourites(18);
    EXPECT_TRUE(songs.favourites().empty());
    songs.select_favourites(17);
    EXPECT_TRUE(songs.favourites().count("party-0"));
    songs.delete_favourites(17);
    songs.select_favourites(17);
    EXPECT_TRUE(songs.favourites().empty());
    songs.select_favourites(0);
    EXPECT_TRUE(songs.favourites().count("shared"));
    songs.shutdown();
    EXPECT_EQ(fs.contents(config.favourites_path), "GoldenNote favourites 1\nshared\n");
}
TEST(Party, RevisionAndRescan)
{
    auto first = library(1), second = library(1, 62), missing = library(0);
    ASSERT_EQ(first->songs().size(), 1u);
    State s;
    s.begin();
    auto a = s.create("Alex", true);
    ASSERT_TRUE(s.request(first->songs()[0], a, {a}).empty());
    auto id = s.next();
    EXPECT_FALSE(s.next(missing.get()));
    EXPECT_EQ(s.next(second.get()), id);
    EXPECT_NE(s.entry(id)->revision, second->songs()[0].fingerprint);
    EXPECT_EQ(s.entry(id)->song, second->songs()[0].id);
}
TEST(Party, SeparatedLevelsAndUnscoredTurns)
{
    State s;
    s.begin();
    auto a = s.create("Alex", true), b = s.create("Bea", true);
    auto lib = library(1);
    s.player(b)->level = 2;
    ASSERT_TRUE(s.request(lib->songs()[0], a, {a, b}).empty());
    ASSERT_TRUE(s.start(s.next()));
    ASSERT_TRUE(s.complete(s.current.id, {6300, 9000}, 150));
    auto rows = s.board();
    ASSERT_EQ(rows.size(), 2u);
    EXPECT_EQ(rows[0].rank, 1);
    EXPECT_EQ(rows[1].rank, 1);
    s.options.scoring = false;
    ASSERT_TRUE(s.request(lib->songs()[0], a, {a, b}).empty());
    ASSERT_TRUE(s.start(s.next()));
    ASSERT_TRUE(s.complete(s.current.id, {10000, 10000}, 150));
    EXPECT_EQ(s.board().front().total, 6300);
    EXPECT_EQ(s.player(a)->count, 2);
}
TEST(Party, UnavailablePartnersAndHostOverrides)
{
    State s;
    s.begin();
    auto a = s.create("Alex", true), b = s.create("Bea", true);
    auto lib = library(3);
    s.request(lib->songs()[0], a, {a, b});
    auto duet = s.serial;
    s.request(lib->songs()[1], a, {a});
    auto solo = s.serial;
    s.player(b)->here = false;
    EXPECT_EQ(s.next(), solo);
    EXPECT_FALSE(s.start(duet));
    s.player(b)->here = true;
    EXPECT_EQ(s.next(), duet);
    s.move(solo, 0);
    EXPECT_EQ(s.next(), solo);
    s.paused = true;
    EXPECT_FALSE(s.start(solo));
    s.paused = false;
    ASSERT_TRUE(s.start(solo));
    EXPECT_FALSE(s.start(duet));
    EXPECT_TRUE(s.remove(duet));
    EXPECT_EQ(s.current.id, solo);
}
TEST(Party, BoundedInbox)
{
    net::Companion channel;
    for (int i = 0; i < 32; ++i)
        ASSERT_NE(channel.submit("poll"), nullptr);
    EXPECT_EQ(channel.submit("overflow"), nullptr);
    for (int i = 0; i < 32; ++i)
        EXPECT_EQ(channel.take()->input, "poll");
    EXPECT_EQ(channel.take(), nullptr);
}
TEST(Party, PhoneCatalogue)
{
    auto lib = library(10000);
    ASSERT_EQ(lib->songs().size(), 10000u);
    Controller host;
    host.state.begin();
    auto invoke = [&](string op, string fields = "")
    {
        net::PartyCall call;
        call.input = R"({"v":1,"session":1,"token":"0123456789abcdef0123456789abcdef","op":")" +
                     op + "\"" + fields + "}";
        host.handle(call, lib);
        return call.search ? call.search() : call.output;
    };
    EXPECT_NE(invoke("join", R"(,"name":"Alex")").find("\"me\":"), string::npos);
    auto start = std::chrono::steady_clock::now();
    for (int i = 0; i < 16; ++i)
    {
        auto result =
            invoke("search", R"(,"q":"cafe luna","lang":"English","decade":1990,"offset":)" +
                                 std::to_string(20 * i));
        auto *doc = yyjson_read(result.data(), result.size(), 0);
        ASSERT_TRUE(doc);
        auto *root = yyjson_doc_get_root(doc);
        EXPECT_EQ(yyjson_get_uint(yyjson_obj_get(root, "total")), 10000u);
        EXPECT_EQ(yyjson_arr_size(yyjson_obj_get(root, "songs")), 20u);
        yyjson_doc_free(doc);
    }
    std::fprintf(stderr, "16 companion searches over 10000 songs: %.1f ms\n",
                 std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start)
                     .count());
    EXPECT_NE(
        invoke("request", ",\"song\":\"" + lib->songs()[0].id + "\",\"seq\":1").find("Approved"),
        string::npos);
    EXPECT_EQ(host.state.queue.size(), 1u);
    host.state.end();
    host.state.begin();
    host.pump(lib);
    EXPECT_TRUE(host.phones.empty());
}
} // namespace
} // namespace hui::app::party
