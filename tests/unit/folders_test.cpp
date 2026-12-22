// GoldenNote - Unit tests for GoldenNote folder resolution and legacy data compatibility.
// Copyright (C) 2026 GoldenNote contributors
// SPDX-License-Identifier: GPL-3.0-or-later

#include "app/high_scores.hpp"
#include "app/song_library.hpp"
#include "core/folders.hpp"
#include "core/settings.hpp"
#include "karaoke/file_system.hpp"
#include "karaoke/library.hpp"
#include "online/storage.hpp"

#include <gtest/gtest.h>

#include <atomic>
#include <filesystem>
#include <fstream>
#include <string>
#include <vector>

namespace
{

using hui::folders::AppFolders;
using hui::folders::Ps4Folders;
using hui::folders::resolve_linux;
using hui::folders::resolve_ps4;
using hui::folders::resolve_ps5;
using hui::folders::resolve_windows;
using karaoke::MemoryFileSystem;

std::string sample_chart(const char *id, const char *title, const char *video)
{
    return std::string("#TITLE:") + title + "\n#ARTIST:Test Artist\n#VIDEO:v=" + video +
           "\n#ALLKARAOKE_ID:" + id + "\n#BPM:120\n#GAP:0\n: 0 4 0 la\nE\n";
}

// ---------------------------------------------------------------------------------------------
// The folder rule on all four systems:
//   only old, only new, both, empty new beside full old, none.

TEST(FoldersRule, Ps5AllFiveCases)
{
    // 1. None
    {
        MemoryFileSystem fs;
        const AppFolders f = resolve_ps5(fs, "/download0/hui", "/data", "/app0");
        EXPECT_EQ(f.data, "/download0/hui");
        EXPECT_EQ(f.songs.primary, "/data/GoldenNote/songs");
        EXPECT_EQ(f.songs.roots,
                  (std::vector<std::string>{"/data/GoldenNote/songs", "/app0/songs"}));
    }
    // 2. Only old
    {
        MemoryFileSystem fs;
        fs.add_file("/data/PS5Karoke/songs/a/song.txt", "chart");
        const AppFolders f = resolve_ps5(fs, "/download0/hui", "/data", "/app0");
        EXPECT_EQ(f.songs.primary, "/data/PS5Karoke/songs");
        EXPECT_EQ(f.songs.roots,
                  (std::vector<std::string>{"/data/GoldenNote/songs", "/data/PS5Karoke/songs",
                                            "/app0/songs"}));
    }
    // 3. Only new
    {
        MemoryFileSystem fs;
        fs.add_file("/data/GoldenNote/songs/a/song.txt", "chart");
        const AppFolders f = resolve_ps5(fs, "/download0/hui", "/data", "/app0");
        EXPECT_EQ(f.songs.primary, "/data/GoldenNote/songs");
        EXPECT_EQ(f.songs.roots,
                  (std::vector<std::string>{"/data/GoldenNote/songs", "/app0/songs"}));
    }
    // 4. Both
    {
        MemoryFileSystem fs;
        fs.add_file("/data/GoldenNote/songs/new/song.txt", "chart");
        fs.add_file("/data/PS5Karoke/songs/old/song.txt", "chart");
        const AppFolders f = resolve_ps5(fs, "/download0/hui", "/data", "/app0");
        EXPECT_EQ(f.songs.primary, "/data/GoldenNote/songs");
        EXPECT_EQ(f.songs.roots,
                  (std::vector<std::string>{"/data/GoldenNote/songs", "/data/PS5Karoke/songs",
                                            "/app0/songs"}));
    }
    // 5. Empty new beside full old
    {
        MemoryFileSystem fs;
        fs.make_directory("/data/GoldenNote");
        fs.make_directory("/data/GoldenNote/songs");
        fs.add_file("/data/PS5Karoke/songs/old/song.txt", "chart");
        const AppFolders f = resolve_ps5(fs, "/download0/hui", "/data", "/app0");
        EXPECT_EQ(f.songs.primary, "/data/PS5Karoke/songs");
        EXPECT_EQ(f.songs.roots,
                  (std::vector<std::string>{"/data/GoldenNote/songs", "/data/PS5Karoke/songs",
                                            "/app0/songs"}));
    }
}

TEST(FoldersRule, Ps4AllFiveCases)
{
    // 1. None
    {
        MemoryFileSystem fs;
        const Ps4Folders f = resolve_ps4(fs, "/data");
        EXPECT_EQ(f.root, "/data/GoldenNote");
        EXPECT_EQ(f.data, "/data/GoldenNote/data");
        EXPECT_EQ(f.log, "/data/GoldenNote.log");
        EXPECT_EQ(f.graphics, "/data/GoldenNote/graphics.txt");
        EXPECT_EQ(f.shader_skip, "/data/GoldenNote/shader_skip.txt");
        EXPECT_EQ(f.songs.primary, "/data/GoldenNote/songs");
        EXPECT_EQ(f.songs.roots, (std::vector<std::string>{"/data/GoldenNote/songs"}));
    }
    // 2. Only old
    {
        MemoryFileSystem fs;
        fs.add_file("/data/PS4Karoke/data/settings.bin", "s");
        fs.add_file("/data/PS4Karoke/songs/a/song.txt", "c");
        fs.add_file("/data/PS4Karoke/graphics.txt", "config=2\n");
        fs.add_file("/data/PS4Karoke/shader_skip.txt", "blur\n");
        const Ps4Folders f = resolve_ps4(fs, "/data");
        EXPECT_EQ(f.root, "/data/PS4Karoke");
        EXPECT_EQ(f.data, "/data/PS4Karoke/data");
        EXPECT_EQ(f.log, "/data/PS4Karoke.log");
        EXPECT_EQ(f.graphics, "/data/PS4Karoke/graphics.txt");
        EXPECT_EQ(f.shader_skip, "/data/PS4Karoke/shader_skip.txt");
        EXPECT_EQ(f.songs.primary, "/data/PS4Karoke/songs");
        EXPECT_EQ(f.songs.roots,
                  (std::vector<std::string>{"/data/GoldenNote/songs", "/data/PS4Karoke/songs"}));
    }
    // 3. Only new
    {
        MemoryFileSystem fs;
        fs.add_file("/data/GoldenNote/data/settings.bin", "s");
        fs.add_file("/data/GoldenNote/songs/a/song.txt", "c");
        const Ps4Folders f = resolve_ps4(fs, "/data");
        EXPECT_EQ(f.root, "/data/GoldenNote");
        EXPECT_EQ(f.data, "/data/GoldenNote/data");
        EXPECT_EQ(f.log, "/data/GoldenNote.log");
        EXPECT_EQ(f.songs.primary, "/data/GoldenNote/songs");
        EXPECT_EQ(f.songs.roots, (std::vector<std::string>{"/data/GoldenNote/songs"}));
    }
    // 4. Both (plus legacy PS5Karoke songs)
    {
        MemoryFileSystem fs;
        fs.add_file("/data/GoldenNote/data/settings.bin", "s");
        fs.add_file("/data/GoldenNote/songs/new/song.txt", "c");
        fs.add_file("/data/PS4Karoke/data/settings.bin", "old");
        fs.add_file("/data/PS4Karoke/songs/old4/song.txt", "c");
        fs.add_file("/data/PS5Karoke/songs/old5/song.txt", "c");
        const Ps4Folders f = resolve_ps4(fs, "/data");
        EXPECT_EQ(f.root, "/data/GoldenNote");
        EXPECT_EQ(f.data, "/data/GoldenNote/data");
        EXPECT_EQ(f.log, "/data/GoldenNote.log");
        EXPECT_EQ(f.songs.primary, "/data/GoldenNote/songs");
        EXPECT_EQ(f.songs.roots,
                  (std::vector<std::string>{"/data/GoldenNote/songs", "/data/PS4Karoke/songs",
                                            "/data/PS5Karoke/songs"}));
    }
    // 5. Empty new beside full old
    {
        MemoryFileSystem fs;
        fs.make_directory("/data/GoldenNote");
        fs.make_directory("/data/GoldenNote/data");
        fs.make_directory("/data/GoldenNote/songs");
        fs.add_file("/data/PS4Karoke/data/settings.bin", "old");
        fs.add_file("/data/PS4Karoke/songs/old4/song.txt", "c");
        const Ps4Folders f = resolve_ps4(fs, "/data");
        EXPECT_EQ(f.data, "/data/PS4Karoke/data");
        EXPECT_EQ(f.songs.primary, "/data/PS4Karoke/songs");
        EXPECT_EQ(f.songs.roots,
                  (std::vector<std::string>{"/data/GoldenNote/songs", "/data/PS4Karoke/songs"}));
    }
}

TEST(FoldersRule, LinuxAllFiveCases)
{
    const std::string home = "/home/player";
    // 1. None
    {
        MemoryFileSystem fs;
        const AppFolders f = resolve_linux(fs, home);
        EXPECT_EQ(f.data, "/home/player/.local/share/GoldenNote");
        EXPECT_EQ(f.songs.primary, "/home/player/GoldenNote/songs");
        EXPECT_EQ(f.songs.roots, (std::vector<std::string>{"/home/player/GoldenNote/songs"}));
    }
    // 2. Only old
    {
        MemoryFileSystem fs;
        fs.add_file("/home/player/.local/share/PS5Karoke/settings.bin", "s");
        fs.add_file("/home/player/PS5Karoke/songs/a/song.txt", "c");
        const AppFolders f = resolve_linux(fs, home);
        EXPECT_EQ(f.data, "/home/player/.local/share/PS5Karoke");
        EXPECT_EQ(f.songs.primary, "/home/player/PS5Karoke/songs");
        EXPECT_EQ(f.songs.roots, (std::vector<std::string>{"/home/player/GoldenNote/songs",
                                                           "/home/player/PS5Karoke/songs"}));
    }
    // 3. Only new
    {
        MemoryFileSystem fs;
        fs.add_file("/home/player/.local/share/GoldenNote/settings.bin", "s");
        fs.add_file("/home/player/GoldenNote/songs/a/song.txt", "c");
        const AppFolders f = resolve_linux(fs, home);
        EXPECT_EQ(f.data, "/home/player/.local/share/GoldenNote");
        EXPECT_EQ(f.songs.primary, "/home/player/GoldenNote/songs");
        EXPECT_EQ(f.songs.roots, (std::vector<std::string>{"/home/player/GoldenNote/songs"}));
    }
    // 4. Both
    {
        MemoryFileSystem fs;
        fs.add_file("/home/player/.local/share/GoldenNote/settings.bin", "n");
        fs.add_file("/home/player/.local/share/PS5Karoke/settings.bin", "o");
        fs.add_file("/home/player/GoldenNote/songs/n/song.txt", "c");
        fs.add_file("/home/player/PS5Karoke/songs/o/song.txt", "c");
        const AppFolders f = resolve_linux(fs, home);
        EXPECT_EQ(f.data, "/home/player/.local/share/GoldenNote");
        EXPECT_EQ(f.songs.primary, "/home/player/GoldenNote/songs");
        EXPECT_EQ(f.songs.roots, (std::vector<std::string>{"/home/player/GoldenNote/songs",
                                                           "/home/player/PS5Karoke/songs"}));
    }
    // 5. Empty new beside full old (also with XDG_DATA_HOME)
    {
        MemoryFileSystem fs;
        fs.make_directory("/xdg/GoldenNote");
        fs.add_file("/xdg/PS5Karoke/settings.bin", "o");
        fs.make_directory("/home/player/GoldenNote");
        fs.make_directory("/home/player/GoldenNote/songs");
        fs.add_file("/home/player/PS5Karoke/songs/o/song.txt", "c");
        const AppFolders f = resolve_linux(fs, home, "/xdg");
        EXPECT_EQ(f.data, "/xdg/PS5Karoke");
        EXPECT_EQ(f.songs.primary, "/home/player/PS5Karoke/songs");
    }
}

TEST(FoldersRule, WindowsAllFiveCases)
{
    const std::string docs = "C:/Users/Singer/Documents";
    const std::string local = "C:/Users/Singer/AppData/Local";
    // 1. None
    {
        MemoryFileSystem fs;
        const AppFolders f = resolve_windows(fs, docs, local);
        EXPECT_EQ(f.data, local + "/GoldenNote");
        EXPECT_EQ(f.songs.primary, docs + "/GoldenNote/songs");
        EXPECT_EQ(f.songs.roots, (std::vector<std::string>{docs + "/GoldenNote/songs"}));
    }
    // 2. Only old
    {
        MemoryFileSystem fs;
        fs.add_file(local + "/PS5Karoke/settings.bin", "s");
        fs.add_file(docs + "/PS5Karoke/songs/a/song.txt", "c");
        const AppFolders f = resolve_windows(fs, docs, local);
        EXPECT_EQ(f.data, local + "/PS5Karoke");
        EXPECT_EQ(f.songs.primary, docs + "/PS5Karoke/songs");
        EXPECT_EQ(f.songs.roots, (std::vector<std::string>{docs + "/GoldenNote/songs",
                                                           docs + "/PS5Karoke/songs"}));
    }
    // 3. Only new
    {
        MemoryFileSystem fs;
        fs.add_file(local + "/GoldenNote/settings.bin", "s");
        fs.add_file(docs + "/GoldenNote/songs/a/song.txt", "c");
        const AppFolders f = resolve_windows(fs, docs, local);
        EXPECT_EQ(f.data, local + "/GoldenNote");
        EXPECT_EQ(f.songs.primary, docs + "/GoldenNote/songs");
        EXPECT_EQ(f.songs.roots, (std::vector<std::string>{docs + "/GoldenNote/songs"}));
    }
    // 4. Both
    {
        MemoryFileSystem fs;
        fs.add_file(local + "/GoldenNote/settings.bin", "n");
        fs.add_file(local + "/PS5Karoke/settings.bin", "o");
        fs.add_file(docs + "/GoldenNote/songs/n/song.txt", "c");
        fs.add_file(docs + "/PS5Karoke/songs/o/song.txt", "c");
        const AppFolders f = resolve_windows(fs, docs, local);
        EXPECT_EQ(f.data, local + "/GoldenNote");
        EXPECT_EQ(f.songs.primary, docs + "/GoldenNote/songs");
        EXPECT_EQ(f.songs.roots, (std::vector<std::string>{docs + "/GoldenNote/songs",
                                                           docs + "/PS5Karoke/songs"}));
    }
    // 5. Empty new beside full old
    {
        MemoryFileSystem fs;
        fs.make_directory(local + "/GoldenNote");
        fs.add_file(local + "/PS5Karoke/settings.bin", "o");
        fs.make_directory(docs + "/GoldenNote");
        fs.make_directory(docs + "/GoldenNote/songs");
        fs.add_file(docs + "/PS5Karoke/songs/o/song.txt", "c");
        const AppFolders f = resolve_windows(fs, docs, local);
        EXPECT_EQ(f.data, local + "/PS5Karoke");
        EXPECT_EQ(f.songs.primary, docs + "/PS5Karoke/songs");
        EXPECT_EQ(f.songs.roots, (std::vector<std::string>{docs + "/GoldenNote/songs",
                                                           docs + "/PS5Karoke/songs"}));
    }
}

// ---------------------------------------------------------------------------------------------
// Songs in both folders: no duplicates, cache reuse, and recently played preserved.

TEST(FoldersRule, BothSongFoldersNoDuplicatesAndRecentlyPlayedPreserved)
{
    MemoryFileSystem fs;
    fs.add_file("/data/PS5Karoke/songs/alpha/song.txt",
                sample_chart("song-alpha", "Alpha", "AAAAAAAAAAA"));
    fs.add_file("/data/PS5Karoke/songs/shared/song.txt",
                sample_chart("song-shared", "Shared", "BBBBBBBBBBB"));

    // Simulate cache written by old version (only PS5Karoke root).
    std::atomic<bool> cancel{false};
    auto old_lib = karaoke::scan(fs, {"/data/PS5Karoke/songs"}, {}, nullptr, nullptr, cancel);
    ASSERT_TRUE(old_lib.has_value());
    ASSERT_EQ(old_lib->songs().size(), 2u);
    fs.make_directory("/download0");
    fs.make_directory("/download0/hui");
    ASSERT_TRUE(karaoke::save_cache(fs, "/download0/hui/library.cache", *old_lib));

    // User adds new folder with a new song AND a duplicate of Shared.
    fs.add_file("/data/GoldenNote/songs/beta/song.txt",
                sample_chart("song-beta", "Beta", "CCCCCCCCCCC"));
    fs.add_file("/data/GoldenNote/songs/shared/song.txt",
                sample_chart("song-shared", "Shared", "BBBBBBBBBBB"));

    const AppFolders resolved = resolve_ps5(fs, "/download0/hui", "/data", "/app0");
    auto cached = karaoke::load_cache(fs, "/download0/hui/library.cache");
    ASSERT_TRUE(cached.has_value());

    karaoke::ScanProgress final_progress;
    auto lib = karaoke::scan(
        fs, resolved.songs.roots, {}, &*cached,
        [&](const karaoke::ScanProgress &p) { final_progress = p; }, cancel);
    ASSERT_TRUE(lib.has_value());
    // 3 distinct songs (Alpha, Beta, Shared) — never 4!
    EXPECT_EQ(lib->songs().size(), 3u);
    // Cached entries from the old folder were reused.
    EXPECT_EQ(final_progress.files_reused, 2u);
    // Shared wins from GoldenNote (root 0).
    const karaoke::SongInfo *shared = lib->find("song-shared");
    ASSERT_NE(shared, nullptr);
    EXPECT_EQ(lib->roots()[static_cast<std::size_t>(shared->root)], "/data/GoldenNote/songs");

    // Recently played from pre-rename played.txt still sorts Alpha and Shared first.
    const auto played =
        hui::app::decode_played("PS5Karoke played 1\n100 song-alpha\n200 song-shared\n");
    ASSERT_EQ(played.size(), 2u);
    karaoke::SongQuery q;
    q.sort = karaoke::SortOrder::RecentlyPlayed;
    const auto order = lib->query(q, &played);
    ASSERT_EQ(order.size(), 3u);
    EXPECT_EQ(lib->songs()[order[0]].id, "song-shared");
    EXPECT_EQ(lib->songs()[order[1]].id, "song-alpha");
    EXPECT_EQ(lib->songs()[order[2]].id, "song-beta");
}

// ---------------------------------------------------------------------------------------------
// Pre-rename saved files (settings, scores, played, auth dummy, rooms, phone calibration)
// are all read back identically through the resolved legacy data folder.

TEST(FoldersRule, PreRenameSavedFilesAreReadBackUnchanged)
{
    namespace fs_std = std::filesystem;
    const fs_std::path temp = fs_std::temp_directory_path() / "goldennote_legacy_data_test";
    std::error_code ec;
    fs_std::remove_all(temp, ec);
    const fs_std::path home = temp / "home";
    const fs_std::path legacy_data = home / ".local/share/PS5Karoke";
    const fs_std::path empty_new_data = home / ".local/share/GoldenNote";
    fs_std::create_directories(legacy_data);
    fs_std::create_directories(empty_new_data); // empty new must not hide legacy!

    // 1. Settings (including controller/phone calibration delay)
    hui::Settings orig_settings;
    orig_settings.max_height = 720;
    orig_settings.round_trip_ms = 245;
    orig_settings.measured = true;
    orig_settings.swap_confirm = true;
    orig_settings.online_enabled = true;
    {
        std::ofstream out(legacy_data / "settings.bin", std::ios::binary);
        out << hui::encode_settings(orig_settings);
    }

    // 2. High scores with legacy header ("song-alpha" = 736f6e672d616c706861)
    {
        std::ofstream out(legacy_data / "scores.txt", std::ios::binary);
        out << "PS5Karoke scores 1 scoring 1\n"
            << "1000 9850 0 1 736f6e672d616c706861\n";
    }

    // 3. Recently played with legacy header
    {
        std::ofstream out(legacy_data / "played.txt", std::ios::binary);
        out << "PS5Karoke played 1\n1700000000 song-alpha\n";
    }

    // 4. Dummy auth.json (empty sign-in file)
    {
        std::ofstream out(legacy_data / "auth.json", std::ios::binary);
        out << "{}";
    }

    // 5. Online rooms and names
    hui::online::OnlineData orig_online;
    orig_online.names[0] = hui::online::SingerName{3, 7, 42};
    orig_online.has_names = true;
    orig_online.room = hui::online::SavedRoom{"BCDFG", 1, "0123456789abcdef0123456789abcdef"};
    ASSERT_TRUE(hui::online::save_online_data(legacy_data.string(), orig_online));

    // Resolve using PosixFileSystem: must pick legacy_data despite empty_new_data existing.
    karaoke::PosixFileSystem pfs;
    const AppFolders resolved = resolve_linux(pfs, home.string());
    EXPECT_EQ(fs_std::path(resolved.data), legacy_data);

    // Verify all 5 files read back with the exact same values!
    std::string settings_bytes;
    ASSERT_TRUE(pfs.read_file(resolved.data + "/settings.bin", 65536, settings_bytes));
    hui::Settings loaded_settings;
    ASSERT_TRUE(hui::decode_settings(settings_bytes, &loaded_settings));
    EXPECT_EQ(loaded_settings.max_height, 720);
    EXPECT_EQ(loaded_settings.round_trip_ms, 245);
    EXPECT_TRUE(loaded_settings.measured);
    EXPECT_TRUE(loaded_settings.swap_confirm);
    EXPECT_TRUE(loaded_settings.online_enabled);

    hui::app::HighScores scores;
    scores.load(pfs, resolved.data);
    hui::app::Part part;
    part.track = 0;
    part.difficulty = karaoke::Difficulty::Normal;
    const hui::app::HighScore *best = scores.find("song-alpha", part);
    ASSERT_NE(best, nullptr);
    EXPECT_EQ(best->score, 9850);

    std::string played_bytes;
    ASSERT_TRUE(pfs.read_file(resolved.data + "/played.txt", 1024, played_bytes));
    const auto played = hui::app::decode_played(played_bytes);
    ASSERT_EQ(played.count("song-alpha"), 1u);
    EXPECT_EQ(played.at("song-alpha"), 1700000000);

    std::string auth_bytes;
    ASSERT_TRUE(pfs.read_file(resolved.data + "/auth.json", 1024, auth_bytes));
    EXPECT_EQ(auth_bytes, "{}");

    const hui::online::OnlineData loaded_online = hui::online::load_online_data(resolved.data);
    EXPECT_TRUE(loaded_online.has_names);
    EXPECT_EQ(loaded_online.names[0], (hui::online::SingerName{3, 7, 42}));
    ASSERT_TRUE(loaded_online.room.has_value());
    EXPECT_EQ(loaded_online.room->code, "BCDFG");
    EXPECT_EQ(loaded_online.room->seat, 1);
    EXPECT_EQ(loaded_online.room->secret, "0123456789abcdef0123456789abcdef");

    fs_std::remove_all(temp, ec);
}

} // namespace
