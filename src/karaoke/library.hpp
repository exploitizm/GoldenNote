// GoldenNote - Song library: find charts under song folders, index them, search, sort, cache.
// Copyright (C) 2026 GoldenNote contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// How the game uses it (docs/ARCHITECTURE.md, karaoke::SongLibrary):
//
//   1. At start, load_cache() gives the last known Library at once (no chart is parsed).
//   2. A worker thread runs scan(), passing that Library as `previous`: files whose root,
//      relative path, size and modification time are unchanged reuse their SongInfo, the
//      rest are parsed. The result is a new Library; save_cache() stores it.
//   3. The frame thread swaps in the new Library. A Library never changes after it is built,
//      so the old one can still be read while the new one is made.
//
// A Library holds only metadata (SongInfo), never a whole Chart: the karaoke screen parses
// the file again (full_path()) when the song is played. Nothing here throws.

#pragma once

#include "karaoke/chart.hpp"
#include "karaoke/file_system.hpp"

#include <atomic>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <optional>
#include <string>
#include <string_view>
#include <unordered_map>
#include <unordered_set>
#include <vector>

namespace karaoke
{

struct SongInfo
{
    // #ALLKARAOKE_ID when present, else 16 hex digits hashed from the relative path (salted
    // with the root index if two roots hold the same relative path). Unique in a Library.
    std::string id;
    bool id_from_path = false; // recompute the ID from the current relative path
    // What decides a score, as 32 hex digits: equal on every console that has the same chart,
    // whatever the file is called (karaoke/fingerprint.hpp). Not unique in a Library.
    std::string fingerprint;
    int root = 0;     // index into Library::roots()
    std::string path; // relative to the root, '/'-separated, e.g. "Some Band/Song.txt"
    std::uint64_t file_size = 0;
    std::int64_t file_mtime_ns = 0;

    std::string title;
    std::string artist;
    std::vector<std::string> languages; // #LANGUAGE split on ',' and ';', trimmed
    std::optional<int> year;
    std::string genre;
    std::string creator;
    std::string video_id; // 11-character YouTube ID
    std::optional<double> preview_start_s;
    double duration_s = 0.0; // #ALLKARAOKE_DURATION, else the end of the last note
    double bpm = 0.0;
    bool duet = false;
    std::vector<std::string> singers; // one per track for duets (may be empty strings)
    int note_count = 0;
    int golden_count = 0;                     // golden and golden-rap notes
    Severity worst_severity = Severity::Info; // highest diagnostic, Info if there are none
    int diagnostic_count = 0;
};

enum class SkipReason
{
    Unreadable,       // could not be opened or read
    TooLarge,         // larger than ScanOptions::max_file_bytes
    Fatal,            // the parser reported a fatal problem (no BPM, no notes)
    NoVideo,          // no YouTube video ID in #VIDEO
    FolderUnreadable, // list_directory failed for an existing folder
    Duplicate,        // same video, title and artist as another chart that was kept
    DuplicateId,      // same #ALLKARAOKE_ID as another chart that was kept
};

struct SkippedChart
{
    bool duplicate() const
    {
        return reason == SkipReason::Duplicate || reason == SkipReason::DuplicateId;
    }

    int root = 0;
    std::string path;
    SkipReason reason = SkipReason::Unreadable;
    std::string message; // for the user, e.g. "duplicate of Band/Song.txt"
    std::uint64_t file_size = 0;
    std::int64_t file_mtime_ns = 0;
};

struct LanguageCount
{
    std::string name; // as written in the first chart (by root and path) that uses it
    int songs = 0;
};

enum class SortOrder
{
    Title,         // title, then artist
    Artist,        // artist, then title
    Year,          // oldest first, songs without a year last; then title, artist
    RecentlyAdded, // local chart file time, newest first
    TitleDesc,
    ArtistDesc,
    Newest,
    Shortest,
    Longest,
    RecentlyPlayed, // most recently played first; never-played songs after, by title
};

using Favourites = std::unordered_set<std::string>;
struct SongQuery
{
    std::string text;     // every word must occur in the title or the artist (folded)
    std::string language; // empty: every language; else compared folded
    bool duets_only = false;
    SortOrder sort = SortOrder::Title;
    bool solo = false, never = false, favourites_only = false;
    int decade = 0, year = 0, duration = 0, source = 0;
    int community_root = -1;
    std::int64_t added_since_ns = 0;
    std::string genre{};
    const Favourites *favourites = nullptr;
};

struct ScanOptions;
struct ScanProgress;
using ScanProgressFn = std::function<void(const ScanProgress &)>;

// Song id -> last-played time (any increasing unit, e.g. seconds since the epoch).
using PlayedMap = std::unordered_map<std::string, std::int64_t>;

class Library
{
  public:
    Library() = default;

    const std::vector<std::string> &roots() const
    {
        return roots_;
    }
    const std::vector<SongInfo> &songs() const
    {
        return songs_;
    }
    const std::vector<SkippedChart> &skipped() const
    {
        return skipped_;
    }
    // True when the scan stopped at ScanOptions::max_files.
    bool truncated() const
    {
        return truncated_;
    }

    const SongInfo *find(std::string_view id) const;
    // The song with this chart, or nullptr. When several files hold the same chart (under
    // another title, say), the first in songs().
    const SongInfo *find_fingerprint(std::string_view fingerprint) const;
    std::string full_path(const SongInfo &song) const;

    // Every language present, sorted by folded name, with the number of songs using it.
    const std::vector<LanguageCount> &languages() const
    {
        return languages_;
    }

    // Indices into songs() that match the query, in display order. `played` is only read for
    // SortOrder::RecentlyPlayed. Ties always end in root index, then path: the order is total.
    std::vector<std::size_t> query(const SongQuery &query, const PlayedMap *played = nullptr) const;

  private:
    friend class LibraryBuilder;
    friend std::optional<Library> scan(FileSystem &, const std::vector<std::string> &,
                                       const ScanOptions &, const Library *, const ScanProgressFn &,
                                       std::atomic<bool> &);
    friend std::string encode_cache(const Library &);

    struct Keys
    {
        std::string title;                  // folded
        std::string artist;                 // folded
        std::vector<std::string> languages; // folded, each once
    };

    std::vector<std::string> roots_;
    std::vector<SongInfo> songs_;
    std::vector<Keys> keys_; // parallel to songs_
    std::vector<SkippedChart> skipped_;
    // Charts dropped as duplicates still have their metadata, so a rescan or the cache can
    // reuse it without parsing; the UI never sees these.
    std::vector<SongInfo> shadowed_;
    std::vector<LanguageCount> languages_;
    std::unordered_map<std::string, std::size_t> by_id_;
    std::unordered_map<std::string, std::size_t> by_fingerprint_;
    bool truncated_ = false;
};

struct ScanOptions
{
    int max_depth = 6; // folders below a root; files directly in a root are at depth 0
    std::uint64_t max_file_bytes = 1u << 20;
    std::size_t max_files = 50000; // .txt files considered; the rest are ignored
    // Content-addressed files can keep the original path used for scores and play history.
    std::function<std::string(int, const std::string &)> identity_path = {};
};

struct ScanProgress
{
    std::size_t files_found = 0; // .txt files found so far (final once the walk is done)
    bool walk_done = false;
    std::size_t files_done = 0;   // handled: parsed, reused, skipped or ignored
    std::size_t files_parsed = 0; // of those, how many were read and parsed
    std::size_t files_reused = 0; // of those, how many came from `previous`
};

// Walks `roots` (searched in order; earlier roots win duplicates), builds a new Library.
// Touches no global state, so it can run on any thread. `cancel` is checked between
// directories and between files; when it is set the scan stops and returns nullopt.
// `previous` (may be null) supplies SongInfo for files that did not change.
std::optional<Library> scan(FileSystem &fs, const std::vector<std::string> &roots,
                            const ScanOptions &options, const Library *previous,
                            const ScanProgressFn &progress, std::atomic<bool> &cancel);

// Builds the SongInfo for one chart, or the reason it is not a song (Fatal or NoVideo).
// `relative_path` feeds the fallback id. Exposed for tests.
std::optional<SongInfo> describe_chart(const Chart &chart, std::string_view relative_path,
                                       SkipReason &reason, std::string &message);

// The cache: one file, binary, versioned, CRC-32 checked. save_cache writes it atomically.
bool save_cache(FileSystem &fs, const std::string &path, const Library &library);
// nullopt when the file is missing, from another version, truncated or corrupt.
std::optional<Library> load_cache(FileSystem &fs, const std::string &path);

// Encoding without the file system, for tests and the benchmark.
std::string encode_cache(const Library &library);
std::optional<Library> decode_cache(std::string_view data);

} // namespace karaoke
