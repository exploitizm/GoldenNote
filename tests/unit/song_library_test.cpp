// GoldenNote - Tests: the app's song library owner (cache, worker rescans, hand-over, played).
// Copyright (C) 2026 GoldenNote contributors
// SPDX-License-Identifier: GPL-3.0-or-later

#include "app/song_library.hpp"
#include "app/community_songs.hpp"

#include "karaoke/file_system.hpp"
#include "karaoke/library.hpp"
#include "unit/http_stub.hpp"

#include <gtest/gtest.h>
#include <pthread.h>

#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

namespace
{

using hui::app::SongLibrary;
using hui::app::SongLibraryConfig;

std::string chart(const std::string &title, const std::string &video)
{
    return "#TITLE:" + title + "\n#ARTIST:Test Artist\n#LANGUAGE:English\n#BPM:240\n#GAP:0\n" +
           "#VIDEO:v=" + video + "\n: 0 4 60 la\n: 4 4 62 la\n- 10\n: 12 4 64 la\nE\n";
}

// A MemoryFileSystem the test can hold still: while closed, list_directory (the walk) or
// read_file of a chart (the parse) waits. MemoryFileSystem is not thread-safe, but the
// SongLibrary locks around every call, and the test only touches the tree while no scan runs.
class GatedFileSystem final : public karaoke::FileSystem
{
  public:
    enum class Gate
    {
        none,
        walk,  // list_directory waits
        parse, // read_file of a .txt waits
    };

    karaoke::MemoryFileSystem memory;
    std::vector<std::string> unreadable;

    GatedFileSystem()
    {
        memory.add_directory("/data"); // the app's data root exists before the library starts
    }

    void close(Gate gate)
    {
        const std::lock_guard<std::mutex> lock(mutex_);
        gate_ = gate;
        allowed_ = 0;
    }
    void open()
    {
        const std::lock_guard<std::mutex> lock(mutex_);
        gate_ = Gate::none;
        wake_.notify_all();
    }
    // Lets `count` more calls through the closed gate.
    void allow(int count)
    {
        const std::lock_guard<std::mutex> lock(mutex_);
        allowed_ += count;
        wake_.notify_all();
    }
    // Waits until a call is held at the gate (the scan is in the middle of its work).
    bool wait_until_held()
    {
        std::unique_lock<std::mutex> lock(mutex_);
        return wake_.wait_for(lock, std::chrono::seconds(10), [this] { return held_ > 0; });
    }
    int root_listings() const
    {
        return root_listings_.load();
    }
    int chart_reads() const
    {
        return chart_reads_.load();
    }

    bool stat(const std::string &path, karaoke::FileInfo &info) override
    {
        return memory.stat(path, info);
    }
    bool list_directory(const std::string &path, std::vector<karaoke::DirEntry> &entries) override
    {
        if (path == "/songs")
            ++root_listings_;
        pass(Gate::walk);
        for (const auto &folder : unreadable)
            if (path == folder)
                return false;
        return memory.list_directory(path, entries);
    }
    bool read_file(const std::string &path, std::size_t max_bytes, std::string &data) override
    {
        const bool is_chart = path.size() > 4 && path.compare(path.size() - 4, 4, ".txt") == 0 &&
                              path.rfind("/songs/", 0) == 0;
        if (is_chart)
        {
            ++chart_reads_;
            pass(Gate::parse);
        }
        return memory.read_file(path, max_bytes, data);
    }
    bool write_file_atomic(const std::string &path, std::string_view data) override
    {
        return memory.write_file_atomic(path, data);
    }
    bool make_directory(const std::string &path) override
    {
        return memory.make_directory(path);
    }

  private:
    void pass(Gate kind)
    {
        std::unique_lock<std::mutex> lock(mutex_);
        if (gate_ != kind)
            return;
        ++held_;
        wake_.notify_all();
        wake_.wait(lock, [&] { return gate_ != kind || allowed_ > 0; });
        if (gate_ == kind)
            --allowed_;
        --held_;
    }

    std::mutex mutex_;
    std::condition_variable wake_;
    Gate gate_ = Gate::none;
    int allowed_ = 0;
    int held_ = 0;
    std::atomic<int> root_listings_{0};
    std::atomic<int> chart_reads_{0};
};

SongLibraryConfig config_for(karaoke::FileSystem &fs)
{
    SongLibraryConfig config;
    config.fs = &fs;
    config.roots = {"/songs", "/bundled"};
    config.create_root = "/songs";
    config.cache_path = "/data/library.cache";
    config.favourites_path = "/data/favourites-default.txt";
    config.played_path = "/data/played.txt";
    return config;
}

// Waits (bounded) for `done`, calling SongLibrary::update() like the frame thread would.
template <typename Done> bool pump_until(SongLibrary &library, Done done)
{
    const auto give_up = std::chrono::steady_clock::now() + std::chrono::seconds(10);
    while (std::chrono::steady_clock::now() < give_up)
    {
        library.update();
        if (done())
            return true;
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }
    return false;
}

void add_songs(karaoke::MemoryFileSystem &fs, int first, int count)
{
    for (int i = first; i < first + count; ++i)
    {
        char video[16];
        std::snprintf(video, sizeof(video), "PKtest%05d", i);
        fs.add_file("/songs/Song " + std::to_string(i) + "/song.txt",
                    chart("Song " + std::to_string(i), video));
    }
}

karaoke::Library scan_tree(GatedFileSystem &fs, const karaoke::Library *previous = nullptr)
{
    std::atomic<bool> cancel{false};
    auto result = karaoke::scan(fs, {"/songs", "/bundled"}, {}, previous, {}, cancel);
    EXPECT_TRUE(result);
    return result ? std::move(*result) : karaoke::Library{};
}

TEST(SongLibrary, FailedListingsKeepOnlyTheirOwnSubtreesUntilRecovery)
{
    for (const std::string folder : {"/songs", "/songs/Band"})
    {
        SCOPED_TRACE(folder);
        GatedFileSystem fs;
        fs.memory.add_directory(folder);
        fs.unreadable = {folder};
        const auto initial = scan_tree(fs);
        ASSERT_EQ(initial.skipped().size(), 1u);
        EXPECT_EQ(initial.skipped()[0].reason, karaoke::SkipReason::FolderUnreadable);
        EXPECT_EQ(hui::app::summarize_scan(initial).unreadable_folder, folder);
        EXPECT_TRUE(initial.songs().empty());

        fs.unreadable.clear();
        const std::string sibling = folder == "/songs" ? "/bundled" : "/songs/Bandits";
        fs.memory.add_file(folder + "/deep/a.txt", chart("One", "PKtest00001"));
        fs.memory.add_file(folder + "/deep/b.txt", "#TITLE:x\nE");
        fs.memory.add_file(folder + "/deep/copy.txt", chart("One", "PKtest00001"));
        fs.memory.add_file(sibling + "/gone.txt", chart("Two", "PKtest00002"));
        fs.memory.add_file(sibling + "/gone/bad.txt", "#BPM:0");
        const auto before = scan_tree(fs);
        ASSERT_EQ(before.songs().size(), 2u);
        fs.memory.remove(sibling + "/gone.txt");
        fs.memory.remove(sibling + "/gone");
        fs.memory.remove(folder + "/deep/a.txt");
        fs.unreadable = {folder};
        auto failed = scan_tree(fs, &before);
        ASSERT_TRUE(karaoke::save_cache(fs, "/data/library.cache", failed));
        auto cached = karaoke::load_cache(fs, "/data/library.cache");
        ASSERT_TRUE(cached);
        auto again = scan_tree(fs, &*cached);
        for (const auto *lib : {&failed, &*cached, &again})
        {
            ASSERT_EQ(lib->songs().size(), 1u);
            EXPECT_TRUE(lib->songs()[0].path.ends_with("deep/a.txt"));
            ASSERT_EQ(lib->skipped().size(), 3u);
            EXPECT_EQ(lib->skipped()[0].reason, karaoke::SkipReason::FolderUnreadable);
            EXPECT_EQ(lib->skipped()[1].reason, karaoke::SkipReason::Fatal);
            EXPECT_TRUE(lib->skipped()[1].path.ends_with("deep/b.txt"));
            EXPECT_EQ(lib->skipped()[2].reason, karaoke::SkipReason::Duplicate);
            EXPECT_EQ(hui::app::summarize_scan(*lib).unreadable_folder, folder);
        }

        fs.unreadable.clear();
        const auto recovered = scan_tree(fs, &again);
        ASSERT_EQ(recovered.songs().size(), 1u);
        EXPECT_TRUE(recovered.songs()[0].path.ends_with("deep/copy.txt"));
        ASSERT_EQ(recovered.skipped().size(), 1u);
        EXPECT_EQ(recovered.skipped()[0].reason, karaoke::SkipReason::Fatal);
        fs.memory.remove(folder);
        const auto gone = scan_tree(fs, &again);
        EXPECT_TRUE(gone.songs().empty());
        EXPECT_TRUE(gone.skipped().empty());
    }
}

TEST(SongLibrary, ScanSummarySeparatesProblemsAndDuplicates)
{
    GatedFileSystem fs;
    const auto check = [&](const char *settings, const char *browser)
    {
        const auto summary = hui::app::summarize_scan(scan_tree(fs));
        EXPECT_EQ(summary.settings, settings);
        EXPECT_EQ(summary.browser, browser);
    };
    check("0 songs", "");
    fs.memory.add_directory("/songs/A");
    fs.unreadable = {"/songs/A"};
    check("0 songs, 1 folder could not be read", "1 folder could not be read (see Settings)");
    fs.unreadable.clear();
    const auto one = "#ALLKARAOKE_ID:one\n" + chart("One", "PKtest00001");
    fs.memory.add_file("/songs/a.txt", one);
    check("1 song", "");
    fs.memory.add_file("/songs/b.txt", one);
    check("1 song, 1 duplicate", "");
    fs.memory.add_file("/songs/c.txt", "#ALLKARAOKE_ID:one\n" + chart("Two", "PKtest00002"));
    check("1 song, 2 duplicates", "");
    fs.memory.add_file("/songs/z.txt", "#TITLE:x\nE");
    check("1 song, 1 song file could not be read, 2 duplicates",
          "1 song file could not be read (see Settings)");
    const auto mixed = scan_tree(fs);
    ASSERT_EQ(mixed.skipped().size(), 3u);
    EXPECT_EQ(mixed.skipped().front().reason, karaoke::SkipReason::Fatal);
    fs.memory.add_file("/songs/y.txt", "#TITLE:y\nE");
    fs.memory.add_file("/songs/d.txt", chart("Three", "PKtest00003"));
    fs.unreadable = {"/songs/A"};
    check("2 songs, 2 song files and 1 folder could not be read, 2 duplicates",
          "2 song files and 1 folder could not be read (see Settings)");
    fs.memory.add_directory("/bundled");
    fs.unreadable.push_back("/bundled");
    check("2 songs, 2 song files and 2 folders could not be read, 2 duplicates",
          "2 song files and 2 folders could not be read (see Settings)");
}

TEST(SongLibrary, NothingIsReadBeforeStart)
{
    GatedFileSystem fs;
    SongLibrary library(config_for(fs));
    EXPECT_FALSE(library.started());
    EXPECT_FALSE(library.update());
    EXPECT_FALSE(library.loaded());
    ASSERT_NE(library.library(), nullptr);
    EXPECT_TRUE(library.library()->songs().empty());
    EXPECT_FALSE(library.progress().scanning);
    EXPECT_FALSE(fs.memory.exists("/songs")); // not even the folder
    library.rescan();                         // ignored before start()
    EXPECT_FALSE(library.progress().scanning);
}

TEST(SongLibrary, FirstScanWithoutCacheCreatesTheFolderAndSavesTheCache)
{
    GatedFileSystem fs;
    SongLibrary library(config_for(fs));
    library.start();
    EXPECT_TRUE(library.progress().scanning);
    ASSERT_TRUE(pump_until(library, [&] { return library.scans_done() == 1 && library.loaded(); }));
    EXPECT_TRUE(library.scanned());
    EXPECT_TRUE(library.library()->songs().empty());
    // The tree is read directly only once the worker is idle (it is not thread-safe).
    ASSERT_TRUE(pump_until(library, [&] { return !library.progress().scanning; }));
    EXPECT_TRUE(fs.memory.exists("/songs"));
    // An empty library is cached too, so the next start knows there is nothing.
    const std::optional<karaoke::Library> cached =
        karaoke::load_cache(fs.memory, "/data/library.cache");
    ASSERT_TRUE(cached.has_value());
    EXPECT_TRUE(cached->songs().empty());
}

TEST(SongLibrary, CacheShowsAtOnceThenTheRescanSwapsIn)
{
    GatedFileSystem fs;
    add_songs(fs.memory, 0, 3);
    {
        // A previous run's cache, with the three songs.
        std::atomic<bool> cancel{false};
        const std::optional<karaoke::Library> first =
            karaoke::scan(fs.memory, {"/songs", "/bundled"}, {}, nullptr, {}, cancel);
        ASSERT_TRUE(first.has_value());
        ASSERT_TRUE(karaoke::save_cache(fs.memory, "/data/library.cache", *first));
    }
    add_songs(fs.memory, 3, 2); // copied in since

    fs.close(GatedFileSystem::Gate::walk);
    SongLibrary library(config_for(fs));
    library.start();
    // The cache arrives while the scan is held at its first folder.
    ASSERT_TRUE(fs.wait_until_held());
    ASSERT_TRUE(pump_until(library, [&] { return library.loaded(); }));
    EXPECT_FALSE(library.scanned());
    EXPECT_EQ(library.library()->songs().size(), 3u);
    EXPECT_TRUE(library.progress().scanning);
    const std::shared_ptr<const karaoke::Library> cached = library.library();

    fs.open();
    ASSERT_TRUE(
        pump_until(library, [&] { return library.scans_done() == 1 && library.scanned(); }));
    EXPECT_EQ(library.library()->songs().size(), 5u);
    // The old Library is untouched: a screen still holding it reads it safely.
    EXPECT_EQ(cached->songs().size(), 3u);
    // Only the two new charts were parsed; the cached three were reused.
    EXPECT_EQ(fs.chart_reads(), 2);
    ASSERT_TRUE(pump_until(library, [&] { return !library.progress().scanning; }));
    const std::optional<karaoke::Library> saved =
        karaoke::load_cache(fs.memory, "/data/library.cache");
    ASSERT_TRUE(saved.has_value());
    EXPECT_EQ(saved->songs().size(), 5u);
}

TEST(SongLibrary, AnOlderCacheIsRebuiltOnceAndWhatWasPlayedSurvives)
{
    GatedFileSystem fs;
    add_songs(fs.memory, 0, 3);
    std::string id;
    {
        SongLibrary library(config_for(fs));
        library.start();
        ASSERT_TRUE(pump_until(library, [&] { return library.scans_done() == 1; }));
        id = library.library()->songs().at(1).id; // the key of played.txt and of scores.txt
        library.mark_played(id, 1234);
    }
    // Back to the version before fingerprints: byte 8 is the version's lowest.
    std::string cache = fs.memory.contents("/data/library.cache");
    ASSERT_GT(cache.size(), 8u);
    cache[8] = 4;
    fs.memory.add_file("/data/library.cache", cache);
    const std::string played = fs.memory.contents("/data/played.txt");

    for (const int parsed : {3, 0}) // the first start reads every chart again, the next none
    {
        const int before = fs.chart_reads();
        SongLibrary library(config_for(fs));
        library.start();
        ASSERT_TRUE(pump_until(library, [&] { return library.scans_done() == 1; }));
        EXPECT_EQ(fs.chart_reads() - before, parsed);
        ASSERT_NE(library.library()->find(id), nullptr);
        EXPECT_EQ(library.library()->find(id)->fingerprint.size(), 32u);
        EXPECT_EQ(library.played().at(id), 1234);
    }
    EXPECT_EQ(fs.memory.contents("/data/played.txt"), played);
}

TEST(SongLibrary, RescanPicksUpChangesAndReportsProgress)
{
    GatedFileSystem fs;
    add_songs(fs.memory, 0, 4);
    SongLibrary library(config_for(fs));
    library.start();
    ASSERT_TRUE(
        pump_until(library, [&] { return library.scans_done() == 1 && library.scanned(); }));
    ASSERT_TRUE(pump_until(library, [&] { return !library.progress().scanning; }));
    EXPECT_EQ(library.library()->songs().size(), 4u);

    fs.memory.remove("/songs/Song 0");
    fs.memory.add_file("/songs/Broken/broken.txt", "#TITLE:No notes\n#ARTIST:Nobody\nE\n");
    fs.close(GatedFileSystem::Gate::parse);
    library.rescan();
    EXPECT_TRUE(library.progress().scanning);
    ASSERT_TRUE(fs.wait_until_held());
    const SongLibrary::Progress held = library.progress();
    EXPECT_TRUE(held.scanning);
    EXPECT_TRUE(held.walk_done);
    EXPECT_EQ(held.files_found, 4u);
    EXPECT_FALSE(library.update()); // nothing finished: the frame keeps the old Library
    EXPECT_EQ(library.library()->songs().size(), 4u);
    fs.open();
    ASSERT_TRUE(pump_until(library, [&] { return library.scans_done() == 2; }));
    ASSERT_TRUE(pump_until(library, [&] { return !library.progress().scanning; }));
    library.update();
    EXPECT_EQ(library.library()->songs().size(), 3u);
    ASSERT_EQ(library.library()->skipped().size(), 1u);
    EXPECT_EQ(library.library()->skipped()[0].path, "Broken/broken.txt");
    EXPECT_EQ(library.progress().files_done, 4u);
}

TEST(SongLibrary, RequestsDuringAScanRunOnceAfterIt)
{
    GatedFileSystem fs;
    add_songs(fs.memory, 0, 2);
    fs.close(GatedFileSystem::Gate::walk);
    SongLibrary library(config_for(fs));
    library.start();
    ASSERT_TRUE(fs.wait_until_held());
    EXPECT_EQ(fs.root_listings(), 1);
    // Three requests while the first scan runs: remembered as one.
    library.rescan();
    library.rescan();
    library.rescan();
    EXPECT_TRUE(library.progress().scanning);
    fs.open();
    ASSERT_TRUE(pump_until(library, [&] { return library.scans_done() == 2; }));
    ASSERT_TRUE(pump_until(library, [&] { return !library.progress().scanning; }));
    std::this_thread::sleep_for(std::chrono::milliseconds(20));
    EXPECT_EQ(library.scans_done(), 2u);
    EXPECT_EQ(fs.root_listings(), 2); // never two at a time, and no third
    EXPECT_EQ(library.library()->songs().size(), 2u);
}

TEST(SongLibrary, ShutdownCancelsARunningScan)
{
    GatedFileSystem fs;
    add_songs(fs.memory, 0, 200);
    fs.close(GatedFileSystem::Gate::parse);
    SongLibrary library(config_for(fs));
    library.start();
    ASSERT_TRUE(fs.wait_until_held());

    std::atomic<bool> stopping{false};
    std::atomic<bool> stopped{false};
    std::thread quitter(
        [&]
        {
            stopping = true;
            library.shutdown(); // sets the cancel flag, then joins the worker
            stopped = true;
        });
    while (!stopping)
        std::this_thread::yield();
    // Let the scan go one file at a time until it notices the flag.
    const auto give_up = std::chrono::steady_clock::now() + std::chrono::seconds(10);
    while (!stopped && std::chrono::steady_clock::now() < give_up)
    {
        fs.allow(1);
        std::this_thread::sleep_for(std::chrono::milliseconds(2));
    }
    fs.open();
    quitter.join();
    EXPECT_TRUE(stopped);
    EXPECT_EQ(library.scans_done(), 0u);
    EXPECT_LT(fs.chart_reads(), 200);
    EXPECT_FALSE(library.progress().scanning);
    EXPECT_FALSE(library.update());
    EXPECT_FALSE(fs.memory.exists("/data/library.cache")); // a cancelled scan saves nothing
    library.rescan();                                      // a no-op once stopped
    EXPECT_FALSE(library.progress().scanning);
    library.shutdown(); // twice is fine; so is the destructor after it
}

TEST(SongLibrary, DestructorStopsTheWorker)
{
    GatedFileSystem fs;
    add_songs(fs.memory, 0, 50);
    {
        SongLibrary library(config_for(fs));
        library.start();
        ASSERT_TRUE(pump_until(library, [&] { return library.progress().files_found > 0; }));
    } // must not hang or leave a thread behind (ASan/LSan watch this)
    SUCCEED();
}

TEST(PlayedFile, RoundTrip)
{
    karaoke::PlayedMap played;
    played["0123456789abcdef"] = 1700000000;
    played["fixture-0001"] = 1700000123;
    played["other"] = -5;
    const std::string data = hui::app::encode_played(played);
    EXPECT_EQ(hui::app::decode_played(data), played);
    // Same map, same bytes.
    EXPECT_EQ(hui::app::encode_played(hui::app::decode_played(data)), data);
    EXPECT_TRUE(hui::app::decode_played(hui::app::encode_played({})).empty());
}

TEST(PlayedFile, BadFilesReadAsEmpty)
{
    karaoke::PlayedMap played;
    played["a"] = 10;
    played["b"] = 20;
    const std::string good = hui::app::encode_played(played);
    EXPECT_TRUE(hui::app::decode_played("").empty());
    EXPECT_TRUE(hui::app::decode_played("garbage\n12 a\n").empty());
    EXPECT_TRUE(hui::app::decode_played("PS5Karoke played 9\n12 a\n").empty());
    for (std::size_t size = 0; size < good.size(); ++size)
    {
        const karaoke::PlayedMap cut = hui::app::decode_played(good.substr(0, size));
        // A prefix is either rejected or (cut right after a line) a subset: never a crash.
        for (const auto &[id, seconds] : cut)
            EXPECT_EQ(played.at(id), seconds);
    }
    EXPECT_TRUE(hui::app::decode_played(good + "12\n").empty());
    EXPECT_TRUE(hui::app::decode_played(good + "x1 c\n").empty());
    EXPECT_TRUE(hui::app::decode_played(good + "1 c d\n").empty());
    EXPECT_TRUE(hui::app::decode_played(good + " c\n").empty());
    EXPECT_TRUE(hui::app::decode_played(good + "99999999999999999999999 c\n").empty());
    std::string binary = good;
    binary[good.size() - 3] = '\0';
    (void)hui::app::decode_played(binary);
}

TEST(PlayedFile, MarkPlayedWritesTheFileAndTheNextStartReadsIt)
{
    GatedFileSystem fs;
    {
        SongLibrary library(config_for(fs));
        library.start();
        const std::uint64_t revision = library.played_revision();
        library.mark_played("song-a", 1000);
        library.mark_played("song-b", 2000);
        EXPECT_GT(library.played_revision(), revision);
        // The console clock went back: still the most recent.
        library.mark_played("song-c", 500);
        EXPECT_GT(library.played().at("song-c"), library.played().at("song-b"));
        library.mark_played("song-a"); // now
        library.mark_played("");       // ignored
        EXPECT_EQ(library.played().size(), 3u);
    }
    const karaoke::PlayedMap written =
        hui::app::decode_played(fs.memory.contents("/data/played.txt"));
    ASSERT_EQ(written.size(), 3u);
    EXPECT_GT(written.at("song-a"), written.at("song-c"));

    SongLibrary again(config_for(fs));
    EXPECT_TRUE(again.played().empty());
    again.start();
    EXPECT_EQ(again.played(), written);
}

TEST(PlayedFile, ABadFileOnDiskMeansNothingPlayed)
{
    GatedFileSystem fs;
    fs.memory.add_file("/data/played.txt", "PS5Karoke played 1\n12 a\n13");
    SongLibrary library(config_for(fs));
    library.start();
    EXPECT_TRUE(library.played().empty());
    library.mark_played("a", 50);
    ASSERT_TRUE(pump_until(library, [&] { return !library.progress().scanning; }));
    EXPECT_EQ(hui::app::decode_played(fs.memory.contents("/data/played.txt")).size(), 1u);
}

TEST(SongLibrary, CommunityStorageMigration)
{
    karaoke::MemoryFileSystem fs;
    fs.add_directory("/data");
    karaoke::PosixFileSystem disk;
    std::string bytes;
    ASSERT_TRUE(
        disk.read_file(HUI_SOURCE_DIR "/tests/fixtures/charts/fingerprint_e1.txt", 1024, bytes));
    const std::string hash = "37d24c60691da20c0bb23425a0ef68a00a5c96818ec8d5ae3d845e149541d24e";
    const std::string original(64, 'f');
    const std::string index =
        R"({"schemaVersion":1,"version":")" + hash +
        R"(","totalSongs":1,"songs":[{"id":"example-one","path":"songs/e/example-one.txt",)"
        R"("bytes":232,"fingerprintVersion":1,"fingerprint":"415022c2788a3a754368b1135bfcf994",)"
        R"("sha256":")" +
        hash + R"(","original":")" + original + R"("}]})";
    auto config = hui::app::console_song_library_config(fs, "/download0/hui");
    auto old = config.previous_community_folder;
    const auto file = "/" + hash + ".txt";
    fs.add_file(old + "/catalogue.json", index);
    fs.add_file(old + file, bytes);
    fs.add_file(old + "/mine.txt", "not managed");

    hui::app::CommunitySongs cache;
    cache.folder = "/missing/parent";
    std::atomic<bool> cancel = false;
    cache.prepare_storage(fs, old, cancel);
    EXPECT_EQ(cache.folder, old);
    cache.folder = config.community_folder;
    fs.add_directory("/data/GoldenNote");
    cancel = true;
    cache.prepare_storage(fs, old, cancel);
    EXPECT_EQ(fs.contents(old + file), bytes);
    EXPECT_FALSE(fs.exists(config.community_folder + "/catalogue.json"));

    // The worker can make the move and open the result with the network disabled.
    for (int launch = 0; launch < 2; ++launch)
    {
        SongLibrary library(config);
        library.start(true, false);
        ASSERT_TRUE(pump_until(library, [&] { return !library.progress().scanning; }));
        library.update();
        ASSERT_EQ(library.library()->songs().size(), 1u);
        const auto &song = library.library()->songs().front();
        EXPECT_EQ(library.library()->full_path(song), config.community_folder + file);
        std::string text;
        EXPECT_TRUE(library.read_chart(song.id, text));
        EXPECT_EQ(text, bytes);
    }
    EXPECT_EQ(fs.contents(config.community_folder + "/catalogue.json"), index);
    EXPECT_EQ(fs.contents(old + "/mine.txt"), "not managed");
    EXPECT_FALSE(fs.exists(old + file));

    // A failed first download can leave verified files but no catalogue.
    karaoke::MemoryFileSystem partial;
    partial.add_directory("/data/GoldenNote");
    partial.add_file(old + file, bytes);
    partial.add_file(old + "/" + original + ".txt", "not a matching chart");
    cache.folder = config.community_folder;
    cancel = false;
    cache.prepare_storage(partial, old, cancel);
    EXPECT_EQ(partial.contents(config.community_folder + file), bytes);
    EXPECT_TRUE(partial.exists(old + "/" + original + ".txt"));
    EXPECT_FALSE(partial.exists(config.community_folder + "/catalogue.json"));
}

TEST(SongLibrary, CommunityRefreshOfflineRemovalAndPersonalPriority)
{
    karaoke::MemoryFileSystem fs;
    fs.add_directory("/data");
    auto config = config_for(fs);
    config.community_folder = "/data/community";
    karaoke::PosixFileSystem disk;
    std::string bytes;
    ASSERT_TRUE(
        disk.read_file(HUI_SOURCE_DIR "/tests/fixtures/charts/fingerprint_e1.txt", 1024, bytes));
    const std::string hash = "37d24c60691da20c0bb23425a0ef68a00a5c96818ec8d5ae3d845e149541d24e";
    const std::string prefix = R"({"schemaVersion":1,"version":")" + hash + R"(",)";
    const std::string entry =
        R"({"id":"example-one","path":"songs/e/example-one.txt","bytes":232,)"
        R"("fingerprintVersion":1,"fingerprint":"415022c2788a3a754368b1135bfcf994",)"
        R"("sha256":")" +
        hash + R"("})";
    const std::string feed = prefix + R"("totalSongs":1,"songs":[)" + entry + "]}";
    auto &http = hui::testing::HttpStub::instance();
    const auto serve = [&](std::string manifest, std::string chart_data)
    {
        http.set_handler(
            [=](const yt::http::Request &request)
            {
                EXPECT_TRUE(request.headers.empty());
                return yt::http::Response{
                    200, request.url.ends_with("catalogue.json") ? manifest : chart_data, {}};
            });
    };
    const auto scan = [&](std::size_t count, int root)
    {
        SongLibrary library(config);
        library.start();
        ASSERT_TRUE(pump_until(library, [&] { return !library.progress().scanning; }));
        library.update();
        ASSERT_EQ(library.library()->songs().size(), count);
        if (count)
        {
            const auto &song = library.library()->songs().front();
            EXPECT_EQ(song.root, root);
            std::string data;
            ASSERT_TRUE(library.read_chart(song.id, data));
            EXPECT_EQ(data, bytes);
        }
    };

    serve(feed, std::string(bytes.size(), 'x'));
    scan(0, 0);
    EXPECT_FALSE(fs.exists("/data/community/catalogue.json"));
    serve(feed, bytes);
    {
        SongLibrary library(config);
        library.start(true, false);
        const auto wait = [&]
        {
            const bool idle = pump_until(library, [&] { return !library.progress().scanning; });
            library.update();
            return idle;
        };
        ASSERT_TRUE(wait());
        EXPECT_TRUE(http.exchanges().empty());
        library.rescan();
        ASSERT_TRUE(wait());
        EXPECT_TRUE(http.exchanges().empty());
        library.rescan(true);
        ASSERT_TRUE(wait());
        EXPECT_EQ(library.progress().community, 1u);
        EXPECT_EQ(library.personal_count(), 0u);
        EXPECT_EQ(library.take_notice().text, "Community songs: 1 new");
        EXPECT_TRUE(library.take_notice().text.empty());
        library.set_community(false, false);
        ASSERT_TRUE(wait());
        EXPECT_TRUE(library.library()->songs().empty());
        library.set_community(true, false);
        ASSERT_TRUE(wait());
        EXPECT_EQ(library.library()->songs().size(), 1u);
    }
    ASSERT_EQ(http.exchanges().size(), 2u);
    EXPECT_EQ(http.exchanges().back().request.url,
              "https://exploitizm.github.io/GoldenNote-songs/songs/e/example-one.txt");
    http.clear();
    {
        SongLibrary disabled(config);
        disabled.start(false, true);
        ASSERT_TRUE(pump_until(disabled, [&] { return !disabled.progress().scanning; }));
        disabled.update();
        EXPECT_TRUE(disabled.library()->songs().empty());
        EXPECT_TRUE(http.exchanges().empty());
    }
    serve(feed, "");
    scan(1, 2);
    EXPECT_EQ(http.exchanges().size(), 1u);
    http.clear();
    scan(1, 2);
    serve(prefix + R"("totalSongs":1,"songs":[]})", "");
    scan(1, 2);
    auto invalid = feed;
    invalid.replace(invalid.find("songs/e"), 7, "../data");
    serve(invalid, bytes);
    scan(1, 2);
    EXPECT_EQ(http.exchanges().size(), 1u);
    fs.add_file("/songs/mine.txt", bytes);
    scan(1, 0);
    serve(prefix + R"("totalSongs":0,"songs":[]})", "");
    scan(1, 0);
    EXPECT_EQ(fs.contents("/songs/mine.txt"), bytes);
    fs.remove("/songs/mine.txt");
    http.clear();
    scan(0, 0);
    std::string second = bytes;
    second.replace(second.find("Example One"), 11, "Example Two");
    second.replace(second.find("PKfpExampl1"), 11, "PKfpExampl2");
    const std::string another =
        R"({"id":"example-two","path":"songs/e/example-two.txt","bytes":232,)"
        R"("fingerprintVersion":1,"fingerprint":"dbcb736d060e828f2bddcb0aee74b25a",)"
        R"("sha256":"4c07572ffb28fa98dd7f4e57306c6414a4ed76f0992a2664a9c86cababe27aed"})";
    const std::string packed =
        prefix + R"("packSize":128,"totalSongs":2,"songs":[)" + entry + "," + another + "]}";
    fs.remove("/data/community");
    serve(packed, bytes + second);
    scan(2, 2);
    ASSERT_EQ(http.exchanges().size(), 2u);
    EXPECT_EQ(http.exchanges().back().request.url,
              "https://exploitizm.github.io/GoldenNote-songs/packs/0.bin");
    fs.remove("/data/community");
    serve(packed, bytes + bytes);
    scan(1, 2);
    EXPECT_TRUE(fs.exists("/data/community/catalogue.json"));
    EXPECT_EQ(http.exchanges().size(), 3u);
    http.clear();
    scan(1, 2);
    serve(packed, second);
    scan(2, 2);
    ASSERT_EQ(http.exchanges().size(), 2u);
    EXPECT_EQ(http.exchanges().back().request.url,
              "https://exploitizm.github.io/GoldenNote-songs/songs/e/example-two.txt");
    http.clear();

    // An existing installation used the initial hash filename as the score/history key.
    fs.remove("/data/community");
    fs.add_file("/data/community/catalogue.json", feed);
    fs.add_file("/data/community/" + hash + ".txt", bytes);
    fs.add_file("/data/community/personal.txt", "keep");
    fs.add_file("/data/community/" + std::string(64, 'a') + ".txt", "keep");
    std::string original_id;
    {
        SongLibrary library(config);
        library.start(true, false);
        ASSERT_TRUE(pump_until(library, [&] { return !library.progress().scanning; }));
        library.update();
        ASSERT_EQ(library.library()->songs().size(), 1u);
        original_id = library.library()->songs().front().id;
        ASSERT_TRUE(library.toggle_favourite(original_id));
        library.mark_played(original_id, 42);
    }
    auto revision = another;
    for (auto pos = revision.find("example-two"); pos != revision.npos;
         pos = revision.find("example-two"))
        revision.replace(pos, 11, "example-one");
    auto revised = prefix + R"("totalSongs":1,"songs":[)" + revision + "]}";
    serve(revised, "unavailable");
    scan(1, 2);
    serve(revised, second);
    for (int launch = 0; launch < 2; ++launch)
    {
        SongLibrary library(config);
        library.start(true, launch == 0);
        ASSERT_TRUE(pump_until(library, [&] { return !library.progress().scanning; }));
        library.update();
        ASSERT_EQ(library.library()->songs().size(), 1u);
        const auto &song = library.library()->songs().front();
        EXPECT_EQ(song.id, original_id);
        EXPECT_TRUE(library.favourites().count(song.id));
        EXPECT_EQ(song.title, "Example Two");
        EXPECT_EQ(library.played().at(song.id), 42);
        std::string actual;
        ASSERT_TRUE(library.read_chart(original_id, actual));
        EXPECT_EQ(actual, second);
    }
    EXPECT_FALSE(fs.exists("/data/community/" + hash + ".txt"));
    EXPECT_EQ(fs.contents("/data/community/personal.txt"), "keep");
    EXPECT_EQ(fs.contents("/data/community/" + std::string(64, 'a') + ".txt"), "keep");
    http.clear();
}

TEST(SongLibrary, PersonalCacheIsReusedWhenCommunityIsHidden)
{
    GatedFileSystem fs;
    add_songs(fs.memory, 0, 3);
    auto config = config_for(fs);
    config.community_folder = "/data/community";
    {
        SongLibrary library(config);
        library.start(false, false);
        ASSERT_TRUE(pump_until(library, [&] { return !library.progress().scanning; }));
    }
    const auto reads = fs.chart_reads();
    SongLibrary library(config);
    library.start(false, false);
    ASSERT_TRUE(pump_until(library, [&] { return !library.progress().scanning; }));
    library.update();
    ASSERT_EQ(library.library()->songs().size(), 3u);
    EXPECT_EQ(fs.chart_reads(), reads);
}

TEST(SongLibrary, ShutdownInterruptsCatalogueRequest)
{
    karaoke::MemoryFileSystem fs;
    auto config = config_for(fs);
    config.community_folder = "/data/community";
    std::atomic<bool> started{false}, cancelled{false};
    auto &http = hui::testing::HttpStub::instance();
    http.set_handler(
        [&](const yt::http::Request &request)
        {
            started = true;
            const auto until = std::chrono::steady_clock::now() + std::chrono::seconds(5);
            while (request.cancel && !request.cancel->load() &&
                   std::chrono::steady_clock::now() < until)
                std::this_thread::yield();
            cancelled = request.cancel && request.cancel->load();
            return yt::http::Response{0, {}, "cancelled"};
        });
    SongLibrary library(config);
    library.start();
    EXPECT_TRUE(pump_until(library, [&] { return started.load(); }));
    library.shutdown();
    EXPECT_TRUE(cancelled);
    http.clear();
}

TEST(SongLibrary, CommunityProgressLabels)
{
    SongLibrary::Progress state;
    EXPECT_EQ(state.label(), "Checking for song updates...");
    state.verified = 125;
    state.total = 500;
    EXPECT_EQ(state.label(), "Preparing songs: 125 of 500  (25%)");
    state.verified = 500;
    EXPECT_EQ(state.label(), "Opening 500 songs...");
}

TEST(SongLibrary, ConsoleConfig)
{
    karaoke::MemoryFileSystem fs;
    const SongLibraryConfig config = hui::app::console_song_library_config(fs, "/download0/hui");
    ASSERT_EQ(config.roots.size(), 2u);
    EXPECT_EQ(config.roots[0], "/data/GoldenNote/songs");
    EXPECT_EQ(config.roots[1], "/app0/songs");
    EXPECT_EQ(config.create_root, "/data/GoldenNote/songs");
    EXPECT_EQ(config.cache_path, "/download0/hui/library.cache");
    EXPECT_EQ(config.played_path, "/download0/hui/played.txt");
    EXPECT_EQ(config.fs, &fs);
}

// ---- the worker's stack ----

struct StackRun
{
    karaoke::MemoryFileSystem *fs = nullptr;
    bool ok = false;
};

void *scan_entry(void *argument)
{
    auto *run = static_cast<StackRun *>(argument);
    std::atomic<bool> cancel{false};
    karaoke::ScanOptions options;
    const std::optional<karaoke::Library> library =
        karaoke::scan(*run->fs, {"/songs"}, options, nullptr, {}, cancel);
    run->ok = library.has_value() && !library->songs().empty();
    return nullptr;
}

// Runs a scan of the deepest tree the walk accepts on a thread whose stack is painted, and
// reports how much of it the scan touched. The SongLibrary worker gets 1 MiB; this runs
// under AddressSanitizer, whose frames are larger than the console build's.
TEST(SongLibraryStack, ScanFitsWellInsideTheWorkerStack)
{
    karaoke::MemoryFileSystem fs;
    std::string deep = "/songs";
    for (int depth = 0; depth < karaoke::ScanOptions{}.max_depth; ++depth)
    {
        deep += "/level" + std::to_string(depth);
        fs.add_file(deep + "/song.txt",
                    chart("Deep " + std::to_string(depth), "PKdeep0000" + std::to_string(depth)));
    }
    constexpr std::size_t kStack = 1u << 20;
    std::vector<unsigned char> stack(kStack, 0xA5);
    pthread_attr_t attributes;
    ASSERT_EQ(pthread_attr_init(&attributes), 0);
    ASSERT_EQ(pthread_attr_setstack(&attributes, stack.data(), stack.size()), 0);
    StackRun run{&fs, false};
    pthread_t thread;
    ASSERT_EQ(pthread_create(&thread, &attributes, &scan_entry, &run), 0);
    pthread_join(thread, nullptr);
    pthread_attr_destroy(&attributes);
    EXPECT_TRUE(run.ok);
    // The stack grows down: the untouched paint is at the low end.
    std::size_t untouched = 0;
    while (untouched < stack.size() && stack[untouched] == 0xA5)
        ++untouched;
    const std::size_t used = stack.size() - untouched;
    std::printf("[ stack    ] scan used %zu KiB of the worker's %zu KiB\n", used / 1024,
                kStack / 1024);
    EXPECT_LT(used, kStack / 4);
}

} // namespace

TEST(SongLibrary, FavouritesSurviveMissingSongs)
{
    karaoke::MemoryFileSystem fs;
    fs.add_directory("/data");
    auto config = config_for(fs);
    for (int i = 0; i < 2; ++i)
    {
        SongLibrary lib(config);
        lib.start();
        if (i == 0)
        {
            EXPECT_TRUE(lib.favourites().empty());
            ASSERT_TRUE(lib.toggle_favourite("missing"));
        }
        EXPECT_EQ(lib.favourites().count("missing"), 1u);
        if (i)
            EXPECT_TRUE(lib.toggle_favourite("missing"));
    }
    EXPECT_EQ(fs.contents(config.favourites_path), "GoldenNote favourites 1\n");
    for (std::string suffix : {"broken", "key\nkey\n"})
    {
        fs.add_file(config.favourites_path, "GoldenNote favourites 1\n" + suffix);
        SongLibrary lib(config);
        lib.start();
        EXPECT_EQ(lib.favourites().size(), suffix == "broken" ? 0u : 1u);
    }
}
