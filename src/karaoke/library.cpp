// GoldenNote - Song library: find charts under song folders, index them, search, sort, cache.
// Copyright (C) 2026 GoldenNote contributors
// SPDX-License-Identifier: GPL-3.0-or-later

#include "karaoke/library.hpp"

#include "karaoke/fingerprint.hpp"
#include "karaoke/text_fold.hpp"
#include "karaoke/timing.hpp"

#include <algorithm>
#include <cstring>
#include <map>
#include <tuple>
#include <unordered_set>
#include <utility>

namespace karaoke
{

namespace
{

// Bump whenever the file layout *or* the way a SongInfo is derived from a chart changes
// (parser fixes included): an old cache is then ignored and every chart parsed again.
constexpr std::uint32_t kCacheVersion = 9; // Genre and variable tempo timing
// Magic keeps the original PS5KLIB bytes so existing library.cache files stay readable (D-041).
constexpr char kCacheMagic[8] = {'P', 'S', '5', 'K', 'L', 'I', 'B', '\x1a'};

std::uint64_t fnv1a64(std::string_view text)
{
    std::uint64_t hash = 0xcbf29ce484222325ull;
    for (char c : text)
    {
        hash ^= static_cast<unsigned char>(c);
        hash *= 0x100000001b3ull;
    }
    return hash;
}

std::string hex64(std::uint64_t value)
{
    static constexpr char kDigits[] = "0123456789abcdef";
    std::string out(16, '0');
    for (int i = 15; i >= 0; --i)
    {
        out[static_cast<std::size_t>(i)] = kDigits[value & 0xf];
        value >>= 4;
    }
    return out;
}

std::string path_id(std::string_view relative_path, int salt_root)
{
    if (salt_root < 0)
        return hex64(fnv1a64(relative_path));
    std::string salted(relative_path);
    salted += '#';
    salted += std::to_string(salt_root);
    return hex64(fnv1a64(salted));
}

std::string_view trim(std::string_view text)
{
    const auto space = [](char c) { return c == ' ' || c == '\t' || c == '\r' || c == '\n'; };
    while (!text.empty() && space(text.front()))
        text.remove_prefix(1);
    while (!text.empty() && space(text.back()))
        text.remove_suffix(1);
    return text;
}

std::vector<std::string> split_languages(std::string_view value)
{
    std::vector<std::string> out;
    std::size_t start = 0;
    while (start <= value.size())
    {
        std::size_t end = value.find_first_of(",;", start);
        if (end == std::string_view::npos)
            end = value.size();
        const std::string_view piece = trim(value.substr(start, end - start));
        if (!piece.empty())
            out.emplace_back(piece);
        start = end + 1;
    }
    return out;
}

bool ends_with_txt(std::string_view name)
{
    if (name.size() < 4)
        return false;
    const std::string_view ext = name.substr(name.size() - 4);
    return ext[0] == '.' && (ext[1] == 't' || ext[1] == 'T') && (ext[2] == 'x' || ext[2] == 'X') &&
           (ext[3] == 't' || ext[3] == 'T');
}

std::string normalise_root(const std::string &root)
{
    std::string out = root;
    while (out.size() > 1 && out.back() == '/')
        out.pop_back();
    return out;
}

// One .txt file's outcome, before duplicates are resolved.
struct FileRecord
{
    int root = 0;
    std::string path;
    std::uint64_t size = 0;
    std::int64_t mtime_ns = 0;
    std::optional<SongInfo> song;
    SkipReason reason = SkipReason::Unreadable;
    std::string message;
};

} // namespace

// Turns per-file records into a Library: duplicates, ids, sort keys, languages.
class LibraryBuilder
{
  public:
    static Library build(std::vector<std::string> roots, std::vector<FileRecord> records,
                         bool truncated);
};

Library LibraryBuilder::build(std::vector<std::string> roots, std::vector<FileRecord> records,
                              bool truncated)
{
    Library lib;
    lib.roots_ = std::move(roots);
    lib.truncated_ = truncated;

    // Priority for duplicates: earlier root, then shorter path, then path bytes.
    std::sort(records.begin(), records.end(),
              [](const FileRecord &a, const FileRecord &b)
              {
                  return std::make_tuple(a.root, a.path.size(), std::string_view(a.path)) <
                         std::make_tuple(b.root, b.path.size(), std::string_view(b.path));
              });

    std::unordered_map<std::string, const FileRecord *> by_content;
    std::unordered_map<std::string, const FileRecord *> by_id;
    std::vector<FileRecord *> kept;
    for (FileRecord &record : records)
    {
        if (!record.song)
        {
            lib.skipped_.push_back({record.root, record.path, record.reason, record.message,
                                    record.size, record.mtime_ns});
            continue;
        }
        SongInfo &song = *record.song;
        song.root = record.root;
        song.path = record.path;
        song.file_size = record.size;
        song.file_mtime_ns = record.mtime_ns;

        const std::string content_key =
            song.video_id + '\n' + fold_text(song.title) + '\n' + fold_text(song.artist);
        if (const auto it = by_content.find(content_key); it != by_content.end())
        {
            lib.skipped_.push_back({record.root, record.path, SkipReason::Duplicate,
                                    "Duplicate of " + it->second->path, record.size,
                                    record.mtime_ns});
            lib.shadowed_.push_back(std::move(song));
            continue;
        }

        if (song.id_from_path)
        {
            // The same relative path under two roots: salt the later one with its root.
            song.id = path_id(song.path, -1);
            if (by_id.count(song.id) != 0)
                song.id = path_id(song.path, song.root);
        }
        if (const auto it = by_id.find(song.id); it != by_id.end())
        {
            lib.skipped_.push_back({record.root, record.path, SkipReason::DuplicateId,
                                    "Same song ID (#ALLKARAOKE_ID) as " + it->second->path,
                                    record.size, record.mtime_ns});
            lib.shadowed_.push_back(std::move(song));
            continue;
        }
        by_content.emplace(content_key, &record);
        by_id.emplace(song.id, &record);
        kept.push_back(&record);
    }

    // Storage order: root, then path.
    std::sort(kept.begin(), kept.end(), [](const FileRecord *a, const FileRecord *b)
              { return std::tie(a->root, a->path) < std::tie(b->root, b->path); });
    std::sort(lib.skipped_.begin(), lib.skipped_.end(),
              [](const SkippedChart &a, const SkippedChart &b)
              {
                  if (a.duplicate() != b.duplicate())
                      return !a.duplicate();
                  return std::tie(a.root, a.path) < std::tie(b.root, b.path);
              });

    lib.by_fingerprint_.reserve(kept.size());
    lib.songs_.reserve(kept.size());
    lib.keys_.reserve(kept.size());
    std::map<std::string, LanguageCount> languages; // folded name -> first spelling, count
    for (FileRecord *record : kept)
    {
        SongInfo &song = *record->song;
        Library::Keys keys;
        keys.title = fold_text(song.title);
        keys.artist = fold_text(song.artist);
        for (const std::string &language : song.languages)
        {
            std::string folded = fold_text(language);
            if (std::find(keys.languages.begin(), keys.languages.end(), folded) !=
                keys.languages.end())
                continue; // "English, english" counts once
            LanguageCount &count = languages[folded];
            if (count.songs == 0)
                count.name = language;
            ++count.songs;
            keys.languages.push_back(std::move(folded));
        }
        lib.by_id_.emplace(song.id, lib.songs_.size());
        lib.by_fingerprint_.emplace(song.fingerprint, lib.songs_.size()); // the first one stays
        lib.songs_.push_back(std::move(song));
        lib.keys_.push_back(std::move(keys));
    }
    for (auto &entry : languages)
        lib.languages_.push_back(std::move(entry.second));
    return lib;
}

// ---------------------------------------------------------------------------------------------
// Library queries

const SongInfo *Library::find(std::string_view id) const
{
    const auto it = by_id_.find(std::string(id));
    return it == by_id_.end() ? nullptr : &songs_[it->second];
}

const SongInfo *Library::find_fingerprint(std::string_view fingerprint) const
{
    const auto it = by_fingerprint_.find(std::string(fingerprint));
    return it == by_fingerprint_.end() ? nullptr : &songs_[it->second];
}

std::string Library::full_path(const SongInfo &song) const
{
    if (song.root < 0 || static_cast<std::size_t>(song.root) >= roots_.size())
        return {};
    return join_path(roots_[static_cast<std::size_t>(song.root)], song.path);
}

std::vector<std::size_t> Library::query(const SongQuery &query, const PlayedMap *played) const
{
    const std::string folded_text = fold_text(query.text);
    const std::vector<std::string_view> words = split_words(folded_text);
    const std::string language = fold_text(trim(query.language));

    std::vector<std::size_t> result;
    result.reserve(songs_.size());
    for (std::size_t i = 0; i < songs_.size(); ++i)
    {
        const SongInfo &song = songs_[i];
        const Keys &keys = keys_[i];
        if ((query.solo && song.duet) || (query.year && song.year != query.year) ||
            (query.decade && song.year.value_or(0) / 10 * 10 != query.decade) ||
            (!query.genre.empty() && song.genre != query.genre) ||
            (query.source && (song.root == query.community_root) != (query.source == 2)) ||
            (query.never && played && played->count(song.id)) ||
            (query.added_since_ns && song.file_mtime_ns < query.added_since_ns) ||
            (query.favourites_only && (!query.favourites || !query.favourites->count(song.id))))
            continue;
        if (query.duration &&
            (song.duration_s <= 0 || query.duration != (song.duration_s < 180    ? 1
                                                        : song.duration_s < 240  ? 2
                                                        : song.duration_s <= 300 ? 3
                                                                                 : 4)))
            continue;
        if (query.duets_only && !song.duet)
            continue;
        if (!language.empty() && std::find(keys.languages.begin(), keys.languages.end(),
                                           language) == keys.languages.end())
            continue;
        const bool all_words = std::all_of(words.begin(), words.end(),
                                           [&](std::string_view word)
                                           {
                                               return keys.title.find(word) != std::string::npos ||
                                                      keys.artist.find(word) != std::string::npos;
                                           });
        if (all_words)
            result.push_back(i);
    }

    // Every comparison ends in (root, path), which is unique, so the order is total.
    const auto tail = [&](std::size_t a, std::size_t b)
    { return std::tie(songs_[a].root, songs_[a].path) < std::tie(songs_[b].root, songs_[b].path); };
    const auto by_title = [&](std::size_t a, std::size_t b)
    {
        const int c = keys_[a].title.compare(keys_[b].title);
        if (c != 0)
            return c < 0;
        const int d = keys_[a].artist.compare(keys_[b].artist);
        if (d != 0)
            return d < 0;
        return tail(a, b);
    };
    const auto by_artist = [&](std::size_t a, std::size_t b)
    {
        const int c = keys_[a].artist.compare(keys_[b].artist);
        if (c != 0)
            return c < 0;
        return by_title(a, b);
    };
    const auto by_year = [&](std::size_t a, std::size_t b)
    {
        const std::optional<int> &ya = songs_[a].year;
        const std::optional<int> &yb = songs_[b].year;
        if (ya.has_value() != yb.has_value())
            return ya.has_value(); // songs with a year first
        if (ya && *ya != *yb)
            return query.sort == SortOrder::Newest ? *ya > *yb : *ya < *yb;
        return by_title(a, b);
    };
    const auto last_played = [&](std::size_t i) -> std::optional<std::int64_t>
    {
        if (played == nullptr)
            return std::nullopt;
        const auto it = played->find(songs_[i].id);
        if (it == played->end())
            return std::nullopt;
        return it->second;
    };
    const auto by_recent = [&](std::size_t a, std::size_t b)
    {
        const std::optional<std::int64_t> pa = last_played(a);
        const std::optional<std::int64_t> pb = last_played(b);
        if (pa.has_value() != pb.has_value())
            return pa.has_value();
        if (pa && *pa != *pb)
            return *pa > *pb;
        return by_title(a, b);
    };

    switch (query.sort)
    {
    case SortOrder::Title:
        std::stable_sort(result.begin(), result.end(), by_title);
        break;
    case SortOrder::Artist:
        std::stable_sort(result.begin(), result.end(), by_artist);
        break;
    case SortOrder::TitleDesc:
        std::sort(result.rbegin(), result.rend(), by_title);
        break;
    case SortOrder::ArtistDesc:
        std::sort(result.rbegin(), result.rend(), by_artist);
        break;
    case SortOrder::Shortest:
    case SortOrder::Longest:
        std::sort(result.begin(), result.end(),
                  [&](size_t a, size_t b)
                  {
                      double x = songs_[a].duration_s, y = songs_[b].duration_s;
                      if ((x > 0) != (y > 0))
                          return x > 0;
                      if (x == y)
                          return by_title(a, b);
                      return query.sort == SortOrder::Longest ? x > y : x < y;
                  });
        break;
    case SortOrder::Newest:
    case SortOrder::Year:
        std::stable_sort(result.begin(), result.end(), by_year);
        break;
    case SortOrder::RecentlyAdded:
        std::stable_sort(result.begin(), result.end(),
                         [&](std::size_t a, std::size_t b)
                         {
                             const auto left = songs_[a].file_mtime_ns;
                             const auto right = songs_[b].file_mtime_ns;
                             return left == right ? by_title(a, b) : left > right;
                         });
        break;
    case SortOrder::RecentlyPlayed:
        std::stable_sort(result.begin(), result.end(), by_recent);
        break;
    }
    return result;
}

// ---------------------------------------------------------------------------------------------
// One chart -> SongInfo

std::optional<SongInfo> describe_chart(const Chart &chart, std::string_view relative_path,
                                       SkipReason &reason, std::string &message)
{
    if (chart.has_fatal())
    {
        reason = SkipReason::Fatal;
        message = "This song file cannot be played";
        for (const Diagnostic &d : chart.diagnostics)
        {
            if (d.severity == Severity::Fatal)
            {
                message = d.message;
                break;
            }
        }
        return std::nullopt;
    }
    if (chart.youtube_id.empty())
    {
        reason = SkipReason::NoVideo;
        message = "The file has no YouTube video (#VIDEO)";
        return std::nullopt;
    }

    SongInfo song;
    if (!chart.allkaraoke_id.empty())
        song.id = chart.allkaraoke_id;
    else
    {
        song.id = path_id(relative_path, -1);
        song.id_from_path = true;
    }
    song.fingerprint = chart_fingerprint(chart);
    song.path.assign(relative_path);
    song.title = chart.title;
    song.artist = chart.artist;
    song.languages = split_languages(chart.language);
    song.year = chart.year;
    if (auto genre = chart.header("GENRE"))
        song.genre = trim(*genre);
    song.creator = chart.creator;
    song.video_id = chart.youtube_id;
    song.preview_start_s = chart.preview_start_s;
    song.bpm = chart.bpm.value_or(0.0);
    song.duet = chart.is_duet();

    double last_end = 0.0;
    for (const Track &track : chart.tracks)
    {
        if (song.duet)
            song.singers.push_back(track.singer);
        for (const Line &line : track.lines)
        {
            for (const Note &note : line.notes)
            {
                ++song.note_count;
                if (note.type == NoteType::Golden || note.type == NoteType::RapGolden)
                    ++song.golden_count;
                last_end = std::max(last_end, note_end_s(chart, note));
            }
        }
    }
    song.duration_s = chart.allkaraoke_duration_s.value_or(last_end);
    for (const Diagnostic &d : chart.diagnostics)
    {
        ++song.diagnostic_count;
        if (static_cast<int>(d.severity) > static_cast<int>(song.worst_severity))
            song.worst_severity = d.severity;
    }
    return song;
}

// ---------------------------------------------------------------------------------------------
// Scan

namespace
{

// Look for evidence of a chart even when it is too broken to parse successfully.
bool chart_header(std::string_view line)
{
    const auto colon = line.find(':');
    if (colon == std::string_view::npos)
        return false;
    const auto key = trim(line.substr(1, colon - 1));
    if (key.size() > 32)
        return false;
    std::string tag(key);
    for (char &c : tag)
        if (c >= 'a' && c <= 'z')
            c = static_cast<char>(c - 'a' + 'A');
    static constexpr std::string_view tags[] = {
        "TITLE",
        "ARTIST",
        "BPM",
        "GAP",
        "MP3",
        "AUDIO",
        "VIDEO",
        "LANGUAGE",
        "YEAR",
        "CREATOR",
        "ENCODING",
        "VIDEOGAP",
        "START",
        "END",
        "PREVIEWSTART",
        "RELATIVE",
        "ALLKARAOKE_ID",
        "ALLKARAOKE_DURATION",
        "ALLKARAOKE_VOLUME",
        "GENRE",
        "EDITION",
        "COVER",
        "BACKGROUND",
        "COMMENT",
        "VERSION",
        "MEDLEYSTARTBEAT",
        "MEDLEYENDBEAT",
        "INSTRUMENTAL",
        "VOCALS",
        "RESOLUTION",
        "ALBUM",
        "TAGS",
    };
    if (!tag.empty() && tag.back() >= '1' && tag.back() <= '9')
    {
        const auto prefix = std::string_view(tag).substr(0, tag.size() - 1);
        if (prefix == "P" || prefix == "DUETSINGERP")
            return true;
    }
    return std::find(std::begin(tags), std::end(tags), tag) != std::end(tags);
}

bool note_line(std::string_view line)
{
    if (std::string_view(":*FRG").find(line.front()) == std::string_view::npos)
        return false;
    line.remove_prefix(1);
    for (int i = 0; i < 3; ++i)
    {
        line = trim(line);
        if (line.starts_with('-') || line.starts_with('+'))
            line.remove_prefix(1);
        const auto end = line.find_first_not_of("0123456789");
        if (end == std::string_view::npos)
            return i == 2 && !line.empty();
        if (end == 0 || (line[end] != ' ' && line[end] != '\t'))
            return false;
        line.remove_prefix(end);
    }
    return true;
}

bool looks_like_chart(std::string_view bytes)
{
    if (bytes.starts_with("\xff\xfe") || bytes.starts_with("\xfe\xff"))
        return true;
    if (bytes.starts_with("\xef\xbb\xbf"))
        bytes.remove_prefix(3);
    while (!bytes.empty())
    {
        const auto end = bytes.find_first_of("\r\n\0", 0, 3);
        const auto line = trim(bytes.substr(0, end));
        if (!line.empty() && (line.front() == '#' ? chart_header(line) : note_line(line)))
            return true;
        if (end == std::string_view::npos)
            break;
        if (bytes[end] == '\0')
            return true; // possible UTF-16
        bytes.remove_prefix(end + 1);
    }
    return false;
}

struct Candidate
{
    int root = 0;
    std::string path; // relative
    FileInfo info;
};

struct Walker
{
    FileSystem &fs;
    const ScanOptions &options;
    std::atomic<bool> &cancel;
    const ScanProgressFn &progress;
    ScanProgress &state;
    std::vector<Candidate> &found;
    std::unordered_set<std::uint64_t> visited;
    bool truncated = false;
    std::vector<DirEntry> entries;
    std::vector<FileRecord> failures;

    // Returns false when the walk must stop (cancelled or the file cap was reached).
    bool walk(int root, const std::string &absolute, const std::string &relative, int depth)
    {
        if (cancel.load(std::memory_order_relaxed))
            return false;
        if (!fs.list_directory(absolute, entries))
        {
            failures.push_back({root, relative, 0, 0, std::nullopt, SkipReason::FolderUnreadable,
                                "This folder could not be read"});
            return true;
        }
        std::vector<DirEntry> list = std::move(entries);
        std::sort(list.begin(), list.end(),
                  [](const DirEntry &a, const DirEntry &b) { return a.name < b.name; });
        for (const DirEntry &entry : list)
        {
            if (entry.name.empty() || entry.name.front() == '.')
                continue; // hidden (and "." / "..")
            const std::string child_relative =
                relative.empty() ? entry.name : relative + "/" + entry.name;
            if (entry.info.is_dir)
            {
                if (depth >= options.max_depth)
                    continue;
                if (entry.info.node_id != 0 && !visited.insert(entry.info.node_id).second)
                    continue; // been here already, through a link
                if (!walk(root, join_path(absolute, entry.name), child_relative, depth + 1))
                    return false;
                continue;
            }
            if (!ends_with_txt(entry.name))
                continue;
            if (found.size() >= options.max_files)
            {
                truncated = true;
                return false;
            }
            found.push_back({root, child_relative, entry.info});
        }
        state.files_found = found.size();
        if (progress)
            progress(state);
        return true;
    }
};

std::string record_key(std::string_view root, std::string_view path)
{
    std::string key(root);
    key.push_back('\0');
    key.append(path);
    return key;
}

} // namespace

std::optional<Library> scan(FileSystem &fs, const std::vector<std::string> &roots_in,
                            const ScanOptions &options, const Library *previous,
                            const ScanProgressFn &progress, std::atomic<bool> &cancel)
{
    std::vector<std::string> roots;
    roots.reserve(roots_in.size());
    for (const std::string &root : roots_in)
        roots.push_back(normalise_root(root));

    // What the previous Library knew, keyed by root *string* and path, so reordering the
    // roots does not throw the cache away.
    struct Known
    {
        const SongInfo *song = nullptr;
        const SkippedChart *skip = nullptr;
    };
    std::unordered_map<std::string, Known> known;
    if (previous != nullptr)
    {
        const auto root_name = [&](int index) -> std::string_view
        {
            return index >= 0 && static_cast<std::size_t>(index) < previous->roots_.size()
                       ? std::string_view(previous->roots_[static_cast<std::size_t>(index)])
                       : std::string_view();
        };
        for (const SongInfo &song : previous->songs_)
            known[record_key(root_name(song.root), song.path)].song = &song;
        for (const SongInfo &song : previous->shadowed_)
            known[record_key(root_name(song.root), song.path)].song = &song;
        for (const SkippedChart &skip : previous->skipped_)
            if (!skip.duplicate() && skip.reason != SkipReason::FolderUnreadable)
                known[record_key(root_name(skip.root), skip.path)].skip = &skip;
    }

    ScanProgress state;
    std::vector<Candidate> found;
    Walker walker{fs, options, cancel, progress, state, found, {}, false, {}, {}};
    for (std::size_t r = 0; r < roots.size(); ++r)
    {
        FileInfo info;
        if (!fs.stat(roots[r], info) || !info.is_dir)
            continue; // a missing root (no bundled songs, say) is not an error
        if (info.node_id != 0 && !walker.visited.insert(info.node_id).second)
            continue; // the same folder given twice
        if (!walker.walk(static_cast<int>(r), roots[r], std::string(), 0))
            break;
    }
    if (cancel.load(std::memory_order_relaxed))
        return std::nullopt;
    state.files_found = found.size();
    state.walk_done = true;
    if (progress)
        progress(state);

    std::vector<FileRecord> records = std::move(walker.failures);
    if (!records.empty() && !known.empty())
    {
        // Failed subtrees never overlap. Include the separator so "Band" cannot keep
        // deleted files from "Bandits". The root in the key survives root reordering.
        std::map<std::string, int> prefixes;
        for (const auto &folder : records)
            prefixes.emplace(record_key(roots[static_cast<std::size_t>(folder.root)],
                                        folder.path.empty() ? "" : folder.path + "/"),
                             folder.root);
        for (const auto &[key, old] : known)
        {
            if (cancel.load(std::memory_order_relaxed))
                return std::nullopt;
            auto it = prefixes.upper_bound(key);
            if (it == prefixes.begin())
                continue;
            --it;
            if (!key.starts_with(it->first))
                continue;
            if (old.song)
                records.push_back({it->second,
                                   old.song->path,
                                   old.song->file_size,
                                   old.song->file_mtime_ns,
                                   *old.song,
                                   SkipReason::Unreadable,
                                   {}});
            else
                records.push_back({it->second, old.skip->path, old.skip->file_size,
                                   old.skip->file_mtime_ns, std::nullopt, old.skip->reason,
                                   old.skip->message});
        }
    }
    records.reserve(records.size() + found.size());
    std::string bytes;
    for (Candidate &candidate : found)
    {
        if (cancel.load(std::memory_order_relaxed))
            return std::nullopt;
        FileRecord record;
        record.root = candidate.root;
        record.path = std::move(candidate.path);
        record.size = candidate.info.size;
        record.mtime_ns = candidate.info.mtime_ns;

        const auto it =
            known.find(record_key(roots[static_cast<std::size_t>(record.root)], record.path));
        const bool unchanged_song = it != known.end() && it->second.song != nullptr &&
                                    it->second.song->file_size == record.size &&
                                    it->second.song->file_mtime_ns == record.mtime_ns;
        const bool unchanged_skip = it != known.end() && it->second.skip != nullptr &&
                                    (it->second.skip->reason == SkipReason::Fatal ||
                                     it->second.skip->reason == SkipReason::NoVideo) &&
                                    it->second.skip->file_size == record.size &&
                                    it->second.skip->file_mtime_ns == record.mtime_ns;
        bool ignored = false;
        if (record.size > options.max_file_bytes)
        {
            record.reason = SkipReason::TooLarge;
            record.message = options.max_file_bytes >= (1024 * 1024)
                                 ? "The file is too large to read (over " +
                                       std::to_string(options.max_file_bytes / (1024 * 1024)) +
                                       " MB)"
                                 : "The file is too large to read (over " +
                                       std::to_string(options.max_file_bytes) + " bytes)";
        }
        else if (unchanged_song)
        {
            record.song = *it->second.song;
            ++state.files_reused;
        }
        else if (unchanged_skip)
        {
            record.reason = it->second.skip->reason;
            record.message = it->second.skip->message;
            ++state.files_reused;
        }
        else
        {
            const std::string full =
                join_path(roots[static_cast<std::size_t>(record.root)], record.path);
            if (!fs.read_file(full, static_cast<std::size_t>(options.max_file_bytes), bytes))
            {
                record.reason = SkipReason::Unreadable;
                record.message = "The file could not be read";
            }
            else if (!looks_like_chart(bytes))
                ignored = true;
            else
            {
                const Chart chart = parse_chart(bytes);
                record.song = describe_chart(chart, record.path, record.reason, record.message);
                ++state.files_parsed;
            }
        }
        if (record.song && options.identity_path)
        {
            const auto original = options.identity_path(record.root, record.path);
            if (!original.empty())
            {
                record.song->id = path_id(original, -1);
                record.song->id_from_path = false;
            }
        }
        if (!ignored)
            records.push_back(std::move(record));
        ++state.files_done;
        if (progress)
            progress(state);
    }
    return LibraryBuilder::build(std::move(roots), std::move(records), walker.truncated);
}

// ---------------------------------------------------------------------------------------------
// Cache

namespace
{

std::uint32_t crc32(std::string_view data)
{
    std::uint32_t crc = 0xffffffffu;
    for (char c : data)
    {
        crc ^= static_cast<unsigned char>(c);
        for (int bit = 0; bit < 8; ++bit)
            crc = (crc >> 1) ^ (0xedb88320u & (0u - (crc & 1u)));
    }
    return ~crc;
}

class Writer
{
  public:
    std::string out;

    void u8(std::uint8_t v)
    {
        out.push_back(static_cast<char>(v));
    }
    void u32(std::uint32_t v)
    {
        for (int shift = 0; shift < 32; shift += 8)
            out.push_back(static_cast<char>((v >> shift) & 0xffu));
    }
    void u64(std::uint64_t v)
    {
        for (int shift = 0; shift < 64; shift += 8)
            out.push_back(static_cast<char>((v >> shift) & 0xffu));
    }
    void i64(std::int64_t v)
    {
        u64(static_cast<std::uint64_t>(v));
    }
    // IEEE-754 bits, little-endian: exact, no text conversion, no locale.
    void f64(double v)
    {
        std::uint64_t bits = 0;
        static_assert(sizeof(bits) == sizeof(v));
        std::memcpy(&bits, &v, sizeof(bits));
        u64(bits);
    }
    void str(std::string_view s)
    {
        u32(static_cast<std::uint32_t>(s.size()));
        out.append(s);
    }
    void strings(const std::vector<std::string> &list)
    {
        u32(static_cast<std::uint32_t>(list.size()));
        for (const std::string &s : list)
            str(s);
    }
};

class Reader
{
  public:
    explicit Reader(std::string_view data) : data_(data)
    {
    }
    bool ok() const
    {
        return ok_;
    }
    bool at_end() const
    {
        return pos_ == data_.size();
    }

    std::uint8_t u8()
    {
        if (!need(1))
            return 0;
        return static_cast<std::uint8_t>(data_[pos_++]);
    }
    std::uint32_t u32()
    {
        if (!need(4))
            return 0;
        std::uint32_t v = 0;
        for (int i = 3; i >= 0; --i)
            v = (v << 8) | static_cast<unsigned char>(data_[pos_ + static_cast<std::size_t>(i)]);
        pos_ += 4;
        return v;
    }
    std::uint64_t u64()
    {
        if (!need(8))
            return 0;
        std::uint64_t v = 0;
        for (int i = 7; i >= 0; --i)
            v = (v << 8) | static_cast<unsigned char>(data_[pos_ + static_cast<std::size_t>(i)]);
        pos_ += 8;
        return v;
    }
    std::int64_t i64()
    {
        return static_cast<std::int64_t>(u64());
    }
    double f64()
    {
        const std::uint64_t bits = u64();
        double v = 0.0;
        std::memcpy(&v, &bits, sizeof(v));
        return v;
    }
    std::string str()
    {
        const std::uint32_t size = u32();
        if (!need(size))
            return {};
        std::string s(data_.substr(pos_, size));
        pos_ += size;
        return s;
    }
    // A count of items that each take at least `min_bytes`: rejects counts the remaining data
    // cannot hold, so a corrupt count never triggers a huge allocation.
    std::uint32_t count(std::size_t min_bytes)
    {
        const std::uint32_t n = u32();
        if (ok_ && static_cast<std::uint64_t>(n) * min_bytes > data_.size() - pos_)
            ok_ = false;
        return ok_ ? n : 0;
    }
    std::vector<std::string> strings()
    {
        std::vector<std::string> list(count(4));
        for (std::string &s : list)
            s = str();
        return list;
    }
    void fail()
    {
        ok_ = false;
    }

  private:
    bool need(std::size_t n)
    {
        if (!ok_ || n > data_.size() - pos_)
        {
            ok_ = false;
            return false;
        }
        return true;
    }

    std::string_view data_;
    std::size_t pos_ = 0;
    bool ok_ = true;
};

void write_song(Writer &w, const SongInfo &s)
{
    w.str(s.id);
    w.u8(s.id_from_path ? 1 : 0);
    w.str(s.fingerprint);
    w.u32(static_cast<std::uint32_t>(s.root));
    w.str(s.path);
    w.u64(s.file_size);
    w.i64(s.file_mtime_ns);
    w.str(s.title);
    w.str(s.artist);
    w.strings(s.languages);
    w.u8(s.year ? 1 : 0);
    w.u32(static_cast<std::uint32_t>(s.year.value_or(0)));
    w.str(s.genre);
    w.str(s.creator);
    w.str(s.video_id);
    w.u8(s.preview_start_s ? 1 : 0);
    w.f64(s.preview_start_s.value_or(0.0));
    w.f64(s.duration_s);
    w.f64(s.bpm);
    w.u8(s.duet ? 1 : 0);
    w.strings(s.singers);
    w.u32(static_cast<std::uint32_t>(s.note_count));
    w.u32(static_cast<std::uint32_t>(s.golden_count));
    w.u8(static_cast<std::uint8_t>(s.worst_severity));
    w.u32(static_cast<std::uint32_t>(s.diagnostic_count));
}

bool read_bool(Reader &r)
{
    const std::uint8_t v = r.u8();
    if (v > 1)
        r.fail();
    return v == 1;
}

SongInfo read_song(Reader &r)
{
    SongInfo s;
    s.id = r.str();
    s.id_from_path = read_bool(r);
    s.fingerprint = r.str();
    if (!is_fingerprint(s.fingerprint))
        r.fail();
    s.root = static_cast<int>(r.u32());
    s.path = r.str();
    s.file_size = r.u64();
    s.file_mtime_ns = r.i64();
    s.title = r.str();
    s.artist = r.str();
    s.languages = r.strings();
    const bool has_year = read_bool(r);
    const auto year = static_cast<std::int32_t>(r.u32());
    if (has_year)
        s.year = year;
    s.genre = r.str();
    s.creator = r.str();
    s.video_id = r.str();
    const bool has_preview = read_bool(r);
    const double preview = r.f64();
    if (has_preview)
        s.preview_start_s = preview;
    s.duration_s = r.f64();
    s.bpm = r.f64();
    s.duet = read_bool(r);
    s.singers = r.strings();
    s.note_count = static_cast<int>(r.u32());
    s.golden_count = static_cast<int>(r.u32());
    const std::uint8_t severity = r.u8();
    if (severity > static_cast<std::uint8_t>(Severity::Fatal))
        r.fail();
    s.worst_severity = static_cast<Severity>(severity);
    s.diagnostic_count = static_cast<int>(r.u32());
    return s;
}

} // namespace

std::string encode_cache(const Library &library)
{
    Writer payload;
    payload.u8(library.truncated() ? 1 : 0);
    payload.strings(library.roots());

    // Kept and shadowed songs alike: duplicates are worked out again when loading.
    const std::vector<SongInfo> &songs = library.songs();
    const std::vector<SongInfo> &shadowed = library.shadowed_;
    payload.u32(static_cast<std::uint32_t>(songs.size() + shadowed.size()));
    for (const SongInfo &song : songs)
        write_song(payload, song);
    for (const SongInfo &song : shadowed)
        write_song(payload, song);

    std::uint32_t skips = 0;
    for (const SkippedChart &skip : library.skipped())
        if (!skip.duplicate())
            ++skips;
    payload.u32(skips);
    for (const SkippedChart &skip : library.skipped())
    {
        if (skip.duplicate())
            continue;
        payload.u32(static_cast<std::uint32_t>(skip.root));
        payload.str(skip.path);
        payload.u8(static_cast<std::uint8_t>(skip.reason));
        payload.str(skip.message);
        payload.u64(skip.file_size);
        payload.i64(skip.file_mtime_ns);
    }

    Writer file;
    file.out.assign(kCacheMagic, sizeof(kCacheMagic));
    file.u32(kCacheVersion);
    file.u64(payload.out.size());
    file.out += payload.out;
    file.u32(crc32(file.out));
    return std::move(file.out);
}

std::optional<Library> decode_cache(std::string_view data)
{
    constexpr std::size_t kHeader = sizeof(kCacheMagic) + 4 + 8;
    if (data.size() < kHeader + 4 || std::memcmp(data.data(), kCacheMagic, sizeof(kCacheMagic)))
        return std::nullopt;
    Reader header(data.substr(sizeof(kCacheMagic), 12));
    if (header.u32() != kCacheVersion)
        return std::nullopt;
    const std::uint64_t size = header.u64();
    if (size != data.size() - kHeader - 4)
        return std::nullopt;
    Reader trailer(data.substr(data.size() - 4));
    if (crc32(data.substr(0, data.size() - 4)) != trailer.u32())
        return std::nullopt;

    Reader r(data.substr(kHeader, static_cast<std::size_t>(size)));
    const bool truncated = read_bool(r);
    std::vector<std::string> roots = r.strings();
    const auto valid_root = [&](std::uint32_t root) { return root < roots.size(); };

    std::vector<FileRecord> records;
    const std::uint32_t songs = r.count(32);
    records.reserve(songs);
    for (std::uint32_t i = 0; i < songs && r.ok(); ++i)
    {
        SongInfo song = read_song(r);
        if (!valid_root(static_cast<std::uint32_t>(song.root)) || song.video_id.empty())
            r.fail();
        FileRecord record;
        record.root = song.root;
        record.path = song.path;
        record.size = song.file_size;
        record.mtime_ns = song.file_mtime_ns;
        record.song = std::move(song);
        records.push_back(std::move(record));
    }
    const std::uint32_t skips = r.count(16);
    for (std::uint32_t i = 0; i < skips && r.ok(); ++i)
    {
        FileRecord record;
        const std::uint32_t root = r.u32();
        record.root = static_cast<int>(root);
        record.path = r.str();
        const std::uint8_t reason = r.u8();
        record.message = r.str();
        record.size = r.u64();
        record.mtime_ns = r.i64();
        if (!valid_root(root) || reason > static_cast<std::uint8_t>(SkipReason::FolderUnreadable))
            r.fail();
        record.reason = static_cast<SkipReason>(reason);
        records.push_back(std::move(record));
    }
    if (!r.ok() || !r.at_end())
        return std::nullopt;
    return LibraryBuilder::build(std::move(roots), std::move(records), truncated);
}

bool save_cache(FileSystem &fs, const std::string &path, const Library &library)
{
    return fs.write_file_atomic(path, encode_cache(library));
}

std::optional<Library> load_cache(FileSystem &fs, const std::string &path)
{
    std::string data;
    // Generous cap: about 300 bytes a song, so 64 MiB holds far more than max_files.
    if (!fs.read_file(path, 64u << 20, data))
        return std::nullopt;
    return decode_cache(data);
}

} // namespace karaoke
