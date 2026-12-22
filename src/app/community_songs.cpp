// GoldenNote - Fetch the community catalogue and stage verified UltraStar charts.
// Copyright (C) 2026 GoldenNote contributors
// SPDX-License-Identifier: GPL-3.0-or-later

#include "app/community_songs.hpp"

#include "karaoke/chart.hpp"
#include "karaoke/fingerprint.hpp"
#include "third_party/yyjson/yyjson.h"
#include "update/self_update_sha256.h"
#include "yt/http.hpp"
#include "yt/log.hpp"

#include <algorithm>
#include <cerrno>
#include <memory>
#include <string_view>
#include <unordered_set>
#include <utility>
#include <vector>

namespace hui::app
{
namespace
{
constexpr auto kOrigin = "https://exploitizm.github.io/GoldenNote-songs/";
constexpr auto kIndex = "catalogue.json";
constexpr std::size_t kMaxIndex = 16u << 20;
constexpr std::size_t kMaxChart = 1u << 20;
constexpr std::size_t kMaxPack = 8u << 20;
constexpr std::size_t kMaxTotal = 512u << 20;

using Entry = CommunitySongs::Entry;
constexpr std::size_t kMaxLocalIndex = 32u << 20;

std::string field(yyjson_val *object, const char *name)
{
    const auto *value = yyjson_obj_get(object, name);
    return yyjson_is_str(value) ? std::string(yyjson_get_str(value), yyjson_get_len(value)) : "";
}

bool hex_digest(const std::string &text)
{
    return text.size() == 64 && text.find_first_not_of("0123456789abcdef") == std::string::npos;
}

bool parse(const std::string &data, std::vector<Entry> &entries,
           std::unordered_set<std::string> &names, std::size_t &pack_size, bool local = false,
           std::string *version = nullptr)
{
    std::unique_ptr<yyjson_doc, decltype(&yyjson_doc_free)> doc(
        yyjson_read(data.data(), data.size(), 0), yyjson_doc_free);
    if (!doc)
        return false;
    auto *root = yyjson_doc_get_root(doc.get());
    if (yyjson_get_uint(yyjson_obj_get(root, "packSize")) == 128)
        pack_size = 128;
    auto *songs = yyjson_obj_get(root, "songs");
    auto *count = yyjson_obj_get(root, "totalSongs");
    if (yyjson_get_uint(yyjson_obj_get(root, "schemaVersion")) != 1 ||
        !hex_digest(field(root, "version")) || !yyjson_is_arr(songs) || !yyjson_is_uint(count) ||
        yyjson_get_uint(count) != yyjson_arr_size(songs) || yyjson_arr_size(songs) > 50000)
        return false;

    if (version)
        *version = field(root, "version");
    std::unordered_set<std::string> ids;
    std::size_t total = 0;
    std::size_t i, max;
    yyjson_val *song;
    yyjson_arr_foreach(songs, i, max, song)
    {
        const auto id = field(song, "id");
        const auto path = field(song, "path");
        const auto hash = field(song, "sha256");
        const auto fingerprint = field(song, "fingerprint");
        const auto size = yyjson_get_uint(yyjson_obj_get(song, "bytes"));
        if (id.empty() || id.size() > 116 || id.front() == '-' ||
            id.find_first_not_of("abcdefghijklmnopqrstuvwxyz0123456789-") != std::string::npos ||
            path != "songs/" + id.substr(0, 1) + "/" + id + ".txt" || !hex_digest(hash) ||
            !ids.insert(id).second || !names.insert(hash + ".txt").second ||
            !karaoke::is_fingerprint(fingerprint) ||
            yyjson_get_uint(yyjson_obj_get(song, "fingerprintVersion")) !=
                karaoke::kFingerprintVersion ||
            size == 0 || size > kMaxChart || size > kMaxTotal - total)
            return false;
        total += size;
        const auto original = local ? field(song, "original") : std::string{};
        if (!original.empty() && !hex_digest(original))
            return false;
        entries.push_back({path, hash, fingerprint, static_cast<std::size_t>(size),
                           original.empty() ? hash : original});
    }
    return true;
}

bool fetch(const std::string &path, std::size_t limit, std::string &data,
           const std::atomic<bool> &cancel)
{
    yt::http::Request request;
    if (cancel.load())
        return false;
    request.cancel = &cancel;
    request.url = kOrigin + path;
    request.timeout_s = 12;
    request.max_bytes = limit + 1; // the transport truncates long responses
    auto response = yt::http::perform(request);
    if (!response.ok() || response.status != 200 || response.body.size() > limit)
        return false;
    data = std::move(response.body);
    return true;
}

bool matches(const Entry &entry, const std::string &bytes)
{
    if (bytes.size() != entry.size)
        return false;
    self_update_sha256 hash;
    unsigned char digest[32];
    self_update_sha256_start(&hash);
    self_update_sha256_add(&hash, bytes.data(), bytes.size());
    self_update_sha256_finish(&hash, digest);
    return self_update_sha256_matches(digest, entry.hash.c_str()) != 0;
}

void activate(CommunitySongs &feed, const std::vector<Entry> &entries)
{
    feed.identities.clear();
    feed.revisions.clear();
    for (const auto &entry : entries)
    {
        const auto file = entry.hash + ".txt";
        feed.identities.emplace(file, entry.original + ".txt");
        feed.revisions.emplace(entry.path, entry);
    }
}

// Store the actual installed subset, including any previous revisions retained on failure.
// parse() restricts every string to digits, lowercase letters, '-', '.' and '/'.
std::string local_index(const std::vector<Entry> &entries, const std::string &version)
{
    std::string out = R"({"schemaVersion":1,"version":")" + version + R"(","totalSongs":)" +
                      std::to_string(entries.size()) + R"(,"songs":[)";
    for (const auto &entry : entries)
    {
        if (out.back() != '[')
            out += ',';
        const auto id = entry.path.substr(8, entry.path.size() - 12);
        out += R"({"id":")" + id + R"(","path":")" + entry.path + R"(","bytes":)" +
               std::to_string(entry.size) + R"(,"fingerprintVersion":)" +
               std::to_string(karaoke::kFingerprintVersion) + R"(,"fingerprint":")" +
               entry.fingerprint + R"(","sha256":")" + entry.hash + R"(","original":")" +
               entry.original + R"("})";
    }
    return out + "]}";
}
} // namespace

// Copy only managed, verified cache files. The index is committed last, so an
// interrupted transfer can be resumed without hiding the working offline library.
void CommunitySongs::prepare_storage(karaoke::FileSystem &fs, const std::string &previous,
                                     const std::atomic<bool> &cancel)
{
    if (previous.empty() || previous == folder)
        return;
    karaoke::FileInfo info;
    const auto target = karaoke::join_path(folder, kIndex);
    if (fs.stat(target, info))
        return;
    const auto source = karaoke::join_path(previous, kIndex);
    const auto copy = [&]()
    {
        if (!fs.make_directory(folder))
            return false;
        if (!fs.stat(previous, info))
            return true;
        std::string index;
        std::vector<Entry> entries;
        std::unordered_set<std::string> names;
        std::size_t pack = 1;
        if (fs.stat(source, info))
        {
            if (!fs.read_file(source, kMaxLocalIndex, index) ||
                !parse(index, entries, names, pack, true))
                return false;
        }
        else
        {
            // A full volume can stop the very first sync before it commits an index.
            // Reuse the staged bytes, but only refresh can make them playable.
            std::vector<karaoke::DirEntry> files;
            if (!fs.list_directory(previous, files))
                return false;
            for (auto &file : files)
            {
                if (file.info.is_dir || file.info.size > kMaxChart || file.name.size() != 68 ||
                    !file.name.ends_with(".txt"))
                    continue;
                auto hash = file.name.substr(0, 64);
                if (hex_digest(hash))
                    entries.push_back({{}, hash, {}, static_cast<std::size_t>(file.info.size), {}});
            }
        }
        std::vector<std::string> copied;
        for (const auto &entry : entries)
        {
            if (cancel.load())
                return false;
            auto name = entry.hash + ".txt";
            auto old = karaoke::join_path(previous, name);
            auto file = karaoke::join_path(folder, name);
            std::string bytes, check;
            if (!fs.stat(old, info))
                continue; // An already missing chart is repaired by refresh().
            if (!fs.read_file(old, entry.size, bytes))
                return false;
            if (!matches(entry, bytes))
                continue;
            if (!fs.stat(file, info) && !fs.write_file_atomic(file, bytes))
                return false;
            if (!fs.read_file(file, entry.size, check) || check != bytes)
                return false;
            copied.push_back(old);
        }
        if (cancel.load() || (!index.empty() && !fs.write_file_atomic(target, index)))
            return false;
        // Only reclaim verified, duplicated downloads from the limited title mount.
        for (auto &old : copied)
        {
            if (cancel.load())
                break;
            fs.remove_file(old);
        }
        yt::log::line("songs: migrated %zu verified community charts", copied.size());
        return true;
    };
    if (!copy())
    {
        folder = previous;
        yt::log::line("songs: retaining previous community folder");
    }
}

void CommunitySongs::load(karaoke::FileSystem &fs, const std::atomic<bool> &cancel)
{
    std::string data;
    std::vector<Entry> entries;
    std::size_t pack_size = 1;
    std::unordered_set<std::string> names;
    if (!fs.read_file(karaoke::join_path(folder, kIndex), kMaxLocalIndex, data) ||
        !parse(data, entries, names, pack_size, true))
        return;
    activate(*this, entries);

    // Wait until the next launch so a screen using the previous library can finish.
    // Only remove inactive chart files whose contents match their managed filename.
    std::vector<karaoke::DirEntry> files;
    if (!fs.list_directory(folder, files))
        return;
    for (const auto &file : files)
    {
        if (cancel.load())
            return;
        if (file.info.is_dir || file.name.size() != 68 || !file.name.ends_with(".txt") ||
            identities.count(file.name) || file.info.size > kMaxChart)
            continue;
        const auto hash = file.name.substr(0, 64);
        const auto path = karaoke::join_path(folder, file.name);
        std::string bytes;
        if (hex_digest(hash) && fs.read_file(path, kMaxChart, bytes) &&
            matches({{}, hash, {}, bytes.size(), {}}, bytes))
            fs.remove_file(path);
    }
}

bool CommunitySongs::refresh(karaoke::FileSystem &fs, const std::atomic<bool> &cancel)
{
    std::string data;
    std::vector<Entry> entries;
    std::size_t pack_size = 1;
    std::unordered_set<std::string> names;
    std::string version;
    success = storage_error = false;
    added = updated = removed = failed = 0;
    if (!fetch(kIndex, kMaxIndex, data, cancel) ||
        !parse(data, entries, names, pack_size, false, &version))
    {
        yt::log::line("songs: community catalogue unavailable, keeping previous library");
        return false;
    }

    if (!fs.make_directory(folder))
    {
        storage_error = true;
        yt::log::line("songs: community folder unavailable (errno %d)", errno);
        return false;
    }
    total.store(entries.size());
    bool repaired = false;
    std::vector<Entry> installed;
    int consecutive_failures = 0;
    for (std::size_t first = 0; first < entries.size(); first += pack_size)
    {
        const auto end = std::min(entries.size(), first + pack_size);
        std::vector<std::size_t> missing;
        std::size_t pack_bytes = 0;
        for (auto i = first; i < end; ++i)
        {
            if (cancel.load())
                return false;
            auto &entry = entries[i];
            const auto old = revisions.find(entry.path);
            if (old != revisions.end())
                entry.original = old->second.original;
            pack_bytes += entry.size;
            const auto file = karaoke::join_path(folder, entry.hash + ".txt");
            std::string bytes;
            if (!fs.read_file(file, entry.size, bytes) || !matches(entry, bytes))
                missing.push_back(i);
            else
            {
                installed.push_back(entry);
                ++done;
            }
        }
        if (missing.empty())
            continue;

        std::string pack;
        if (consecutive_failures < 4 && missing.size() > 1 && missing.size() * 2 >= end - first &&
            pack_bytes <= kMaxPack)
        {
            const auto path = "packs/" + std::to_string(first / pack_size) + ".bin";
            if (!fetch(path, pack_bytes, pack, cancel) || pack.size() != pack_bytes)
                pack.clear();
        }
        std::size_t offset = 0;
        auto cursor = first;
        for (const auto i : missing)
        {
            if (cancel.load())
                return false;
            const auto &entry = entries[i];
            std::string bytes;
            if (!pack.empty())
            {
                while (cursor < i)
                    offset += entries[cursor++].size;
                bytes = pack.substr(offset, entry.size);
            }
            // A bad pack or slice can be recovered from the individual chart. Bound the
            // number of consecutive requests when the entire service goes offline.
            bool valid = matches(entry, bytes);
            if (!valid && consecutive_failures < 4)
                valid = fetch(entry.path, entry.size, bytes, cancel) && matches(entry, bytes);
            if (cancel.load())
                return false;
            if (valid)
            {
                consecutive_failures = 0;
                const auto chart = karaoke::parse_chart(bytes);
                const auto file = karaoke::join_path(folder, entry.hash + ".txt");
                valid = !chart.has_fatal() && !chart.youtube_id.empty() &&
                        chart.allkaraoke_id.empty() &&
                        karaoke::chart_fingerprint(chart) == entry.fingerprint;
                if (valid && !fs.write_file_atomic(file, bytes))
                {
                    storage_error = true;
                    yt::log::line("songs: chart write failed (errno %d)", errno);
                    return false;
                }
            }
            else
                ++consecutive_failures;

            if (valid)
            {
                repaired = true;
                installed.push_back(entry);
                ++done;
            }
            else
            {
                ++failed;
                const auto old = revisions.find(entry.path);
                if (old != revisions.end() && !names.count(old->second.hash + ".txt"))
                {
                    const auto &previous = old->second;
                    const auto file = karaoke::join_path(folder, previous.hash + ".txt");
                    if (fs.read_file(file, previous.size, bytes) && matches(previous, bytes))
                        installed.push_back(previous);
                }
            }
        }
    }

    if (cancel.load() || (failed && installed.empty()))
        return false;
    for (const auto &entry : installed)
    {
        const auto old = revisions.find(entry.path);
        if (old == revisions.end())
            ++added;
        else if (old->second.hash != entry.hash)
            ++updated;
    }
    removed = revisions.size() + added - installed.size();
    if (!added && !updated && !removed && !repaired)
    {
        success = failed == 0;
        return false;
    }
    // A mixture of old and new revisions must also fit the parser's total-size limit.
    std::size_t installed_bytes = 0;
    for (const auto &entry : installed)
    {
        if (entry.size > kMaxTotal - installed_bytes)
            return false;
        installed_bytes += entry.size;
    }
    auto index = local_index(installed, version);
    if (cancel.load() || index.size() > kMaxLocalIndex)
        return false;
    if (!fs.write_file_atomic(karaoke::join_path(folder, kIndex), index))
    {
        storage_error = true;
        yt::log::line("songs: catalogue write failed (errno %d)", errno);
        return false;
    }
    activate(*this, installed);
    success = failed == 0;
    yt::log::line("songs: activated %zu community charts, %zu failed", identities.size(), failed);
    return true;
}
} // namespace hui::app
