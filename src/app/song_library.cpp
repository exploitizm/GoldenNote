// GoldenNote - The app's song library: cache, worker-thread rescans, hand-over to the frame.
// Copyright (C) 2026 GoldenNote contributors
// SPDX-License-Identifier: GPL-3.0-or-later

#include "app/song_library.hpp"

#include "app/community_songs.hpp"
#include "core/folders.hpp"
#include "yt/log.hpp"

#include <pthread.h>

#include <algorithm>
#include <cerrno>
#include <charconv>
#include <condition_variable>
#include <ctime>
#include <mutex>
#include <string_view>
#include <utility>

namespace hui::app
{
namespace
{

// The worker's stack. The scan's deepest path is the folder walk (one small frame per level,
// at most ScanOptions::max_depth + 1 levels; the entry lists live on the heap) and then one
// chart parse, whose largest local is PosixFileSystem::read_file's 16 KiB buffer. The unit
// test SongLibraryStack measures the scan's peak under AddressSanitizer at well below this.
constexpr std::size_t kScanStack = 1u << 20; // 1 MiB, like every worker

// Saved-file header keeps the original PS5Karoke prefix so existing played.txt files
// remain readable and compatible across versions (D-041).
constexpr std::string_view kPlayedHeader = "PS5Karoke played 1\n";
constexpr std::size_t kPlayedMaxBytes = 4u << 20;

bool spawn(pthread_t *thread, void *(*entry)(void *), void *argument)
{
    pthread_attr_t attributes;
    if (pthread_attr_init(&attributes) != 0)
        return false;
    pthread_attr_setstacksize(&attributes, kScanStack);
    const int created = pthread_create(thread, &attributes, entry, argument);
    pthread_attr_destroy(&attributes);
    return created == 0;
}

// The worker scans while the frame thread may write the last-played file: one lock around
// every call makes any FileSystem safe to share. Each call is one stat, listing or file, so
// the frame thread waits at most that long (and only in mark_played).
class LockedFileSystem final : public ::karaoke::FileSystem
{
  public:
    explicit LockedFileSystem(::karaoke::FileSystem &inner) : inner_(inner)
    {
    }
    CommunitySongs community;
    bool filter_community = false;
    bool remove_file(const std::string &path) override
    {
        const std::lock_guard<std::mutex> lock(mutex_);
        return inner_.remove_file(path);
    }

    bool stat(const std::string &path, ::karaoke::FileInfo &info) override
    {
        const std::lock_guard<std::mutex> lock(mutex_);
        return inner_.stat(path, info);
    }
    bool list_directory(const std::string &path, std::vector<::karaoke::DirEntry> &entries) override
    {
        const std::lock_guard<std::mutex> lock(mutex_);
        const bool listed = inner_.list_directory(path, entries);
        if (!listed)
            yt::log::line("songs: cannot list %s (errno %d)", path.c_str(), errno);
        if (listed && filter_community && path == community.folder)
        {
            // Do not expose staged files or charts removed from the latest catalogue.
            entries.erase(std::remove_if(entries.begin(), entries.end(),
                                         [this](const ::karaoke::DirEntry &entry) {
                                             return entry.info.is_dir ||
                                                    !community.identities.count(entry.name);
                                         }),
                          entries.end());
        }
        return listed;
    }
    bool read_file(const std::string &path, std::size_t max_bytes, std::string &data) override
    {
        const std::lock_guard<std::mutex> lock(mutex_);
        return inner_.read_file(path, max_bytes, data);
    }
    bool write_file_atomic(const std::string &path, std::string_view data) override
    {
        const std::lock_guard<std::mutex> lock(mutex_);
        return inner_.write_file_atomic(path, data);
    }
    bool make_directory(const std::string &path) override
    {
        const std::lock_guard<std::mutex> lock(mutex_);
        return inner_.make_directory(path);
    }

  private:
    ::karaoke::FileSystem &inner_;
    std::mutex mutex_;
};

// make_directory for every component of an absolute path.
void make_directories(::karaoke::FileSystem &fs, const std::string &path)
{
    std::size_t pos = 1;
    while (pos <= path.size())
    {
        std::size_t slash = path.find('/', pos);
        if (slash == std::string::npos)
            slash = path.size();
        if (slash > pos)
            fs.make_directory(path.substr(0, slash));
        pos = slash + 1;
    }
}

} // namespace

SongLibraryConfig console_song_library_config(::karaoke::FileSystem &fs,
                                              const std::string &data_root)
{
    SongLibraryConfig config;
    config.fs = &fs;
    // The user's charts first: they win over a bundled chart of the same song.
#if defined(__PS4__)
    const folders::Ps4Folders resolved = folders::resolve_ps4(fs);
    config.roots = resolved.songs.roots;
    config.create_root = resolved.songs.primary;
#else
    const folders::AppFolders resolved = folders::resolve_ps5(fs, data_root);
    config.roots = resolved.songs.roots;
    config.create_root = resolved.songs.primary;
#endif
    if (!data_root.empty())
        config.community_folder = ::karaoke::join_path(data_root, "community");
    // The PS5 title mount is reserved for saves. Thousands of small files can fill
    // it even when their combined chart text would fit.
    if (data_root == "/download0/hui")
    {
        config.previous_community_folder = config.community_folder;
        config.community_folder = "/data/GoldenNote/community-ps5";
    }
    config.cache_path = ::karaoke::join_path(data_root, "library.cache");
    config.favourites_path = ::karaoke::join_path(data_root, "favourites-default.txt");
    config.played_path = ::karaoke::join_path(data_root, "played.txt");
    return config;
}

std::string encode_played(const ::karaoke::PlayedMap &played)
{
    // Sorted, so the same map always writes the same bytes.
    std::vector<std::pair<std::string_view, std::int64_t>> entries;
    entries.reserve(played.size());
    for (const auto &[id, seconds] : played)
        entries.emplace_back(id, seconds);
    std::sort(entries.begin(), entries.end());
    std::string out(kPlayedHeader);
    for (const auto &[id, seconds] : entries)
    {
        out += std::to_string(seconds);
        out.push_back(' ');
        out.append(id);
        out.push_back('\n');
    }
    return out;
}

::karaoke::PlayedMap decode_played(std::string_view data)
{
    ::karaoke::PlayedMap played;
    if (data.substr(0, kPlayedHeader.size()) != kPlayedHeader)
        return played;
    data.remove_prefix(kPlayedHeader.size());
    while (!data.empty())
    {
        const std::size_t end = data.find('\n');
        if (end == std::string_view::npos)
            return {}; // a torn last line: the file is not one we wrote
        const std::string_view line = data.substr(0, end);
        data.remove_prefix(end + 1);
        const std::size_t space = line.find(' ');
        if (space == std::string_view::npos || space == 0 || space + 1 >= line.size())
            return {};
        std::int64_t seconds = 0;
        const auto parsed = std::from_chars(line.data(), line.data() + space, seconds);
        if (parsed.ec != std::errc() || parsed.ptr != line.data() + space)
            return {};
        const std::string_view id = line.substr(space + 1);
        if (id.find_first_of(" \t\r") != std::string_view::npos)
            return {};
        played[std::string(id)] = seconds;
    }
    return played;
}

// ---------------------------------------------------------------------------------------------
// The worker

struct SongLibrary::Shared
{
    explicit Shared(const SongLibraryConfig &config_, std::atomic<std::uint64_t> &scans_done_)
        : config(config_), fs(*config_.fs), scans_done(scans_done_)
    {
    }

    const SongLibraryConfig &config;
    LockedFileSystem fs;
    std::atomic<std::uint64_t> &scans_done;

    std::mutex mutex;
    std::condition_variable wake;
    // ---- under mutex ----
    bool quit = false;
    bool enabled = true;
    bool check = false;
    bool manual = false;
    bool syncing = false;
    std::size_t installed = 0;
    std::int64_t last_update = 0;
    Notice notice;
    std::atomic<bool> cancel_sync{false};

    void publish_counts()
    {
        ::karaoke::FileInfo info;
        const auto path = ::karaoke::join_path(fs.community.folder, "catalogue.json");
        const bool saved = fs.stat(path, info);
        const std::lock_guard<std::mutex> lock(mutex);
        installed = fs.community.identities.size();
        last_update = saved ? info.mtime_ns / 1000000000 : 0;
    }

    bool requested = false;                          // a scan was asked for and has not started yet
    std::shared_ptr<const ::karaoke::Library> ready; // finished, not yet taken by the frame
    bool ready_scanned = false;                      // `ready` came from a scan (else the cache)
    // ---- lock-free ----
    std::atomic<bool> cancel{false};
    std::atomic<bool> scanning{false};
    std::atomic<bool> walk_done{false};
    std::atomic<std::size_t> files_found{0};
    std::atomic<std::size_t> files_done{0};

    pthread_t thread = {};
    bool thread_started = false;

    void hand_over(std::shared_ptr<const ::karaoke::Library> library, bool scanned)
    {
        const std::lock_guard<std::mutex> lock(mutex);
        ready = std::move(library);
        ready_scanned = scanned;
    }

    void run()
    {
        if (!config.create_root.empty())
            make_directories(fs, config.create_root);

        std::shared_ptr<const ::karaoke::Library> previous;
        if (!config.cache_path.empty())
        {
            if (auto cached = ::karaoke::load_cache(fs, config.cache_path))
            {
                previous = std::make_shared<const ::karaoke::Library>(std::move(*cached));
                // Even a mixed cache can reuse personal charts during the scan. Only
                // display it immediately when it describes the selected folders.
                auto expected = config.roots;
                {
                    const std::lock_guard<std::mutex> lock(mutex);
                    if (enabled && !config.community_folder.empty())
                        expected.push_back(config.community_folder);
                }
                if (previous->roots() == expected)
                    hand_over(previous, false);
            }
        }

        auto options = config.options;
        if (!config.community_folder.empty())
        {
            options.identity_path = [this](int root, const std::string &path) -> std::string
            {
                if (root == static_cast<int>(config.roots.size()))
                {
                    auto it = fs.community.identities.find(path);
                    if (it != fs.community.identities.end())
                        return it->second;
                }
                return {};
            };
        }

        for (;;)
        {
            auto roots = config.roots;
            bool show, refresh, report;
            {
                std::unique_lock<std::mutex> lock(mutex);
                wake.wait(lock, [this] { return quit || requested; });
                if (quit)
                    return;
                requested = false;
                show = enabled && !config.community_folder.empty();
                refresh = show && check;
                report = manual;
                check = manual = false;
                cancel_sync.store(false);
            }
            if (show && !fs.filter_community)
            {
                fs.community.folder = config.community_folder;
                if (!config.previous_community_folder.empty())
                {
                    make_directories(fs, config.community_folder);
                    fs.community.prepare_storage(fs, config.previous_community_folder, cancel);
                }
                fs.community.load(fs, cancel);
                fs.filter_community = true;
                publish_counts();
            }
            if (show)
                roots.push_back(fs.community.folder);
            // Hand over the local library before waiting on the network.
            const auto scan_local = [&]()
            {
                walk_done.store(false, std::memory_order_relaxed);
                files_found.store(0, std::memory_order_relaxed);
                files_done.store(0, std::memory_order_relaxed);
                const ::karaoke::ScanProgressFn progress =
                    [this](const ::karaoke::ScanProgress &state)
                {
                    files_found.store(state.files_found, std::memory_order_relaxed);
                    files_done.store(state.files_done, std::memory_order_relaxed);
                    walk_done.store(state.walk_done, std::memory_order_relaxed);
                };
                std::optional<::karaoke::Library> result =
                    ::karaoke::scan(fs, roots, options, previous.get(), progress, cancel);
                if (result)
                {
                    previous = std::make_shared<const ::karaoke::Library>(std::move(*result));
                    yt::log::line("songs: scan done, files=%zu songs=%zu skipped=%zu",
                                  files_found.load(std::memory_order_relaxed),
                                  previous->songs().size(), previous->skipped().size());
                    if (!config.cache_path.empty())
                        ::karaoke::save_cache(fs, config.cache_path, *previous);
                    hand_over(previous, true);
                    scans_done.fetch_add(1, std::memory_order_release);
                }
            };
            scan_local();
            if (refresh && !cancel.load() && !cancel_sync.load())
            {
                auto &feed = fs.community;
                {
                    const std::lock_guard<std::mutex> lock(mutex);
                    feed.done.store(0);
                    feed.total.store(0);
                    syncing = true;
                }
                const bool changed = feed.refresh(fs, cancel_sync);
                if (changed && !cancel_sync.load())
                {
                    publish_counts();
                    scan_local();
                }
                const std::lock_guard<std::mutex> lock(mutex);
                syncing = false;
                if (!cancel_sync.load())
                {
                    if (feed.storage_error)
                        notice = {true, "Cannot save songs. Check storage and retry in Settings."};
                    else if (feed.failed)
                        notice = {true,
                                  std::to_string(feed.failed) +
                                      " community songs could not update. Retry in Settings."};
                    else if (!feed.success)
                        notice = {true, "Song update failed. Retry in Settings."};
                    else if (feed.added || feed.updated || feed.removed)
                    {
                        std::string message;
                        const auto append = [&](std::size_t count, const char *kind)
                        {
                            if (count)
                                message += (message.empty() ? "" : ", ") + std::to_string(count) +
                                           " " + kind;
                        };
                        append(feed.added, "new");
                        append(feed.updated, "updated");
                        append(feed.removed, "removed");
                        notice = {false, "Community songs: " + message};
                    }
                    else if (report)
                        notice = {false, "Community songs are up to date"};
                }
            }
            const std::lock_guard<std::mutex> lock(mutex);
            if (quit)
                return;
            // A request that came in during this scan keeps the flag up: it runs next.
            scanning.store(requested, std::memory_order_release);
        }
    }

    static void *entry(void *argument)
    {
        static_cast<Shared *>(argument)->run();
        return nullptr;
    }
};

SongScanSummary summarize_scan(const ::karaoke::Library &library)
{
    SongScanSummary summary;
    std::size_t charts = 0, folders = 0, duplicates = 0;
    for (const auto &skip : library.skipped())
    {
        if (skip.duplicate())
            ++duplicates;
        else if (skip.reason == ::karaoke::SkipReason::FolderUnreadable)
        {
            if (folders == 0)
                summary.unreadable_folder = ::karaoke::join_path(
                    library.roots()[static_cast<std::size_t>(skip.root)], skip.path);
            ++folders;
        }
        else
            ++charts;
    }

    const auto count = [](std::size_t n, const char *noun)
    { return std::to_string(n) + " " + noun + (n == 1 ? "" : "s"); };
    summary.settings = count(library.songs().size(), "song");
    if (charts || folders)
    {
        std::string problems;
        if (charts)
            problems = count(charts, "song file");
        if (charts && folders)
            problems += " and ";
        if (folders)
            problems += count(folders, "folder");
        problems += " could not be read";
        summary.settings += ", " + problems;
        summary.browser = problems + " (see Settings)";
    }
    if (duplicates)
        summary.settings += ", " + count(duplicates, "duplicate");
    return summary;
}

SongLibrary::SongLibrary(SongLibraryConfig config)
    : config_(std::move(config)), current_(std::make_shared<const ::karaoke::Library>())
{
    if (config_.fs != nullptr)
        shared_ = std::make_unique<Shared>(config_, scans_done_);
}

SongLibrary::~SongLibrary()
{
    shutdown();
}

const std::string &SongLibrary::song_folder() const
{
    static const std::string kEmpty;
    if (!config_.create_root.empty())
        return config_.create_root;
    if (!config_.roots.empty())
        return config_.roots.front();
    return kEmpty;
}

bool SongLibrary::toggle_favourite(const std::string &id)
{
    if (id.empty() || id.find_first_of("\r\n") != std::string::npos)
        return false;
    auto next = favourites_;
    if (!next.erase(id))
        next.insert(id);
    if (shared_ && !config_.favourites_path.empty())
    {
        std::string data = "GoldenNote favourites 1\n";
        for (const auto &key : next)
            data += key + "\n";
        if (data.size() > kPlayedMaxBytes ||
            !shared_->fs.write_file_atomic(config_.favourites_path, data))
            return false;
    }
    favourites_.swap(next);
    return true;
}

void SongLibrary::start(bool community, bool automatic)
{
    if (started_ || shared_ == nullptr)
        return;
    started_ = true;
    std::string data;
    if (!config_.played_path.empty() &&
        shared_->fs.read_file(config_.played_path, kPlayedMaxBytes, data))
        played_ = decode_played(data);
    shared_favourites_ = config_.favourites_path;
    select_favourites(0);
    {
        const std::lock_guard<std::mutex> lock(shared_->mutex);
        shared_->enabled = community;
        shared_->check = automatic;
        shared_->requested = true;
        shared_->scanning.store(true, std::memory_order_release);
    }
    shared_->thread_started = spawn(&shared_->thread, &Shared::entry, shared_.get());
    if (!shared_->thread_started)
        shared_->scanning.store(false, std::memory_order_release);
}

void SongLibrary::set_community(bool enabled, bool automatic)
{
    if (!shared_ || !shared_->thread_started)
        return;
    const std::lock_guard<std::mutex> lock(shared_->mutex);
    shared_->enabled = enabled;
    if (!enabled || !automatic)
        shared_->cancel_sync.store(true);
    shared_->check = enabled && automatic;
    shared_->notice = {};
    shared_->requested = true;
    shared_->scanning.store(true);
    shared_->wake.notify_one();
}

SongLibrary::Notice SongLibrary::take_notice()
{
    if (!shared_)
        return {};
    const std::lock_guard<std::mutex> lock(shared_->mutex);
    return std::exchange(shared_->notice, Notice{});
}

void SongLibrary::rescan(bool check_updates)
{
    if (shared_ == nullptr || !shared_->thread_started)
        return;
    const std::lock_guard<std::mutex> lock(shared_->mutex);
    if (shared_->quit)
        return;
    if (check_updates)
    {
        if (shared_->syncing)
            return;
        shared_->check = shared_->manual = true;
    }
    shared_->requested = true;
    shared_->scanning.store(true, std::memory_order_release);
    shared_->wake.notify_one();
}

bool SongLibrary::update()
{
    if (shared_ == nullptr)
        return false;
    std::shared_ptr<const ::karaoke::Library> taken;
    bool scanned = false;
    {
        const std::lock_guard<std::mutex> lock(shared_->mutex);
        if (shared_->ready == nullptr)
            return false;
        taken = std::move(shared_->ready);
        shared_->ready.reset();
        scanned = shared_->ready_scanned;
    }
    current_ = std::move(taken);
    personal_ = 0;
    for (const auto &song : current_->songs())
        if (song.root >= 0 && static_cast<std::size_t>(song.root) < config_.roots.size() &&
            config_.roots[static_cast<std::size_t>(song.root)] != "/app0/songs")
            ++personal_;
    summary_ = summarize_scan(*current_);
    loaded_ = true;
    scanned_ = scanned_ || scanned;
    return true;
}

void SongLibrary::shutdown()
{
    if (shared_ == nullptr || !shared_->thread_started)
        return;
    shared_->cancel.store(true, std::memory_order_relaxed);
    {
        const std::lock_guard<std::mutex> lock(shared_->mutex);
        shared_->quit = true;
        shared_->cancel_sync.store(true);
        shared_->wake.notify_one();
    }
    pthread_join(shared_->thread, nullptr);
    shared_->thread_started = false;
    shared_->scanning.store(false, std::memory_order_release);
}

std::string SongLibrary::Progress::label() const
{
    if (total == 0)
        return "Checking for song updates...";
    if (verified == total)
        return "Opening " + std::to_string(total) + " songs...";
    return "Preparing songs: " + std::to_string(verified) + " of " + std::to_string(total) + "  (" +
           std::to_string(100 * verified / total) + "%)";
}

SongLibrary::Progress SongLibrary::progress() const
{
    Progress progress;
    if (shared_ == nullptr)
        return progress;
    const std::lock_guard<std::mutex> lock(shared_->mutex);
    progress.community = shared_->installed;
    progress.last_update = shared_->last_update;
    progress.syncing = shared_->syncing && shared_->enabled;
    if (progress.syncing)
    {
        progress.total = shared_->fs.community.total.load();
        progress.verified = std::min(progress.total, shared_->fs.community.done.load());
    }
    progress.scanning = shared_->scanning.load(std::memory_order_acquire);
    progress.walk_done = shared_->walk_done.load(std::memory_order_relaxed);
    progress.files_found = shared_->files_found.load(std::memory_order_relaxed);
    progress.files_done = shared_->files_done.load(std::memory_order_relaxed);
    return progress;
}

bool SongLibrary::read_chart(const std::string &id, std::string &bytes) const
{
    auto *song = current_->find(id);
    return song &&
           shared_->fs.read_file(current_->full_path(*song), config_.options.max_file_bytes, bytes);
}

void SongLibrary::mark_played(const std::string &id)
{
    mark_played(id, static_cast<std::int64_t>(std::time(nullptr)));
}

void SongLibrary::mark_played(const std::string &id, std::int64_t seconds)
{
    if (id.empty())
        return;
    std::int64_t newest = 0;
    for (const auto &entry : played_)
        newest = std::max(newest, entry.second);
    played_[id] = std::max(seconds, played_.empty() ? seconds : newest + 1);
    ++played_revision_;
    if (shared_ != nullptr && !config_.played_path.empty())
        shared_->fs.write_file_atomic(config_.played_path, encode_played(played_));
}

} // namespace hui::app

namespace hui::app
{
void SongLibrary::delete_favourites(int id)
{
    if (shared_ && id && !shared_favourites_.empty())
        shared_->fs.remove_file(shared_favourites_ + "." + std::to_string(id));
}
void SongLibrary::select_favourites(int id)
{
    if (!shared_)
        return;
    favourites_.clear();
    config_.favourites_path = shared_favourites_;
    if (id && !config_.favourites_path.empty())
        config_.favourites_path += "." + std::to_string(id);
    std::string data;
    constexpr std::string_view header = "GoldenNote favourites 1\n";
    if (!config_.favourites_path.empty() &&
        shared_->fs.read_file(config_.favourites_path, kPlayedMaxBytes, data) &&
        data.starts_with(header) && data.back() == '\n')
    {
        for (auto i = header.size(); i < data.size();)
        {
            auto end = data.find('\n', i);
            auto key = data.substr(i, end - i);
            if (key.empty() || key.find('\r') != std::string::npos ||
                key.find('\0') != std::string::npos)
            {
                favourites_.clear();
                break;
            }
            favourites_.insert(std::move(key));
            i = end + 1;
        }
    }
}
} // namespace hui::app
