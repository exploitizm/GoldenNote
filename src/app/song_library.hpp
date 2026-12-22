// GoldenNote - The app's song library: loads the cache, rescans on a worker thread, swaps in.
// Copyright (C) 2026 GoldenNote contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// Owns the ::karaoke::Library the menus show (docs/ARCHITECTURE.md, ::karaoke::SongLibrary) and
// runs the start-up flow described at the top of karaoke/library.hpp:
//
//   start()     the worker loads library.cache and hands it over (songs show at once), then
//               rescans the roots with the cached Library as `previous`, saves the cache and
//               hands the new Library over.
//   update()    the frame thread picks up whatever the worker finished, under a mutex held
//               only for a pointer swap; it never waits for a scan.
//   rescan()    asks for another scan. A request during a scan is remembered and runs once
//               that scan is done: never two scans at a time.
//   ~SongLibrary  sets the scan's cancel flag and joins the worker.
//
// Every Library handed out is immutable, so screens keep a shared_ptr to the one they show
// while the worker builds the next. It also keeps the songs' last-played times (a small file
// under the data root) for the "Recently played" sort.

#pragma once

#include "karaoke/file_system.hpp"
#include "karaoke/library.hpp"

#include <atomic>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <string>
#include <vector>

namespace hui::app
{

struct SongScanSummary
{
    std::string settings = "0 songs";
    std::string browser;
    std::string unreadable_folder; // first full path, for the empty browser
};

SongScanSummary summarize_scan(const ::karaoke::Library &library);

struct SongLibraryConfig
{
    // Where the charts are read, the cache written and the folder created. Not owned: it
    // must outlive the SongLibrary. The worker and the frame thread both use it, through a
    // lock, so a MemoryFileSystem (not thread-safe on its own) works too.
    ::karaoke::FileSystem *fs = nullptr;
    std::vector<std::string> roots; // searched in order: earlier roots win duplicates
    // Created (with its parents) before the first scan when missing, so the user finds the
    // folder to copy charts into. Empty: none.
    std::string create_root;
    std::string cache_path;  // the Library cache; empty: no cache
    std::string played_path; // the last-played times; empty: kept in memory only
    ::karaoke::ScanOptions options = {};
    std::string favourites_path{};
    std::string community_folder;            // empty disables network and managed charts
    std::string previous_community_folder{}; // managed download cache only
};

// The console's song folders and files under `data_root` (the folder settings.bin is in).
SongLibraryConfig console_song_library_config(::karaoke::FileSystem &fs,
                                              const std::string &data_root);

// The last-played file: one line per song, "<seconds> <id>", after a header line. Exposed
// for tests. decode returns an empty map for anything it does not recognise.
std::string encode_played(const ::karaoke::PlayedMap &played);
::karaoke::PlayedMap decode_played(std::string_view data);

class SongLibrary
{
  public:
    struct Progress
    {
        bool syncing = false;
        std::size_t verified = 0, total = 0, community = 0;
        std::int64_t last_update = 0;
        std::string label() const;
        bool scanning = false;  // a scan is running (or queued to run at once)
        bool walk_done = false; // all the files are found; now they are read
        std::size_t files_found = 0;
        std::size_t files_done = 0;
    };

    explicit SongLibrary(SongLibraryConfig config);
    ~SongLibrary();
    SongLibrary(const SongLibrary &) = delete;
    SongLibrary &operator=(const SongLibrary &) = delete;

    // Reads the last-played file, then starts the worker (cache, then a scan). Once.
    void start(bool community = true, bool automatic = true);
    bool started() const
    {
        return started_;
    }
    // Asks for a scan; see the top of the file.
    void rescan(bool check_updates = false);
    void set_community(bool enabled, bool automatic);
    struct Notice
    {
        bool failed = false;
        std::string text;
    };
    Notice take_notice();
    std::size_t personal_count() const
    {
        return personal_;
    }
    // Frame thread: takes over a Library the worker finished. True when it changed.
    bool update();
    // Stops a running scan and the worker; the current Library stays. Called by the
    // destructor; safe to call twice.
    void shutdown();

    // The Library to show; never null (empty until the cache or a scan delivers one).
    const std::shared_ptr<const ::karaoke::Library> &library() const
    {
        return current_;
    }
    const SongScanSummary &summary() const
    {
        return summary_;
    }
    // Primary song folder shown to the player ("No songs yet", Settings).
    const std::string &song_folder() const;
    const std::vector<std::string> &roots() const
    {
        return config_.roots;
    }
    // True once the cache or a finished scan delivered a Library, even an empty one: until
    // then an empty library means "still looking", not "no songs".
    bool loaded() const
    {
        return loaded_;
    }
    // True when the shown Library came from a finished scan, not only from the cache.
    bool scanned() const
    {
        return scanned_;
    }
    Progress progress() const;
    // Scans that finished (not cancelled) since start; tests wait on it.
    std::uint64_t scans_done() const
    {
        return scans_done_.load(std::memory_order_acquire);
    }

    const ::karaoke::Favourites &favourites() const
    {
        return favourites_;
    }
    void select_favourites(int id);
    void delete_favourites(int id);
    bool toggle_favourite(const std::string &id);
    // ---- recently played ----
    const ::karaoke::PlayedMap &played() const
    {
        return played_;
    }
    // Records that a song was played now and writes the file (atomically). The karaoke
    // screen calls it when a song ends.
    void mark_played(const std::string &id);
    bool read_chart(const std::string &id, std::string &bytes) const;
    // The same with an explicit time (seconds); a time not after the newest entry is moved
    // just past it, so the order survives a console clock that goes back.
    void mark_played(const std::string &id, std::int64_t seconds);
    // Grows on every change to played(), so a screen can sort again.
    std::uint64_t played_revision() const
    {
        return played_revision_;
    }

  private:
    struct Shared;

    std::size_t personal_ = 0;
    SongLibraryConfig config_;
    std::unique_ptr<Shared> shared_;
    std::shared_ptr<const ::karaoke::Library> current_;
    SongScanSummary summary_;
    bool started_ = false;
    bool loaded_ = false;
    bool scanned_ = false;
    std::atomic<std::uint64_t> scans_done_{0};
    ::karaoke::Favourites favourites_;
    std::string shared_favourites_;
    ::karaoke::PlayedMap played_;
    std::uint64_t played_revision_ = 0;
};

} // namespace hui::app
