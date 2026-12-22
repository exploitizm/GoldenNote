// GoldenNote - The PS4 version's log from its first instruction on, and the checks it makes.
// Copyright (C) 2026 GoldenNote contributors
// SPDX-License-Identifier: GPL-3.0-or-later

#include "boot_ps4.hpp"

#include "graphics_plan.hpp"
#include "heap_ps4.hpp"
#include "kernel_ps4.hpp"

#include "core/folders.hpp"
#include "karaoke/file_system.hpp"
#include "platform/ps5/system.hpp"
#include "yt/log.hpp"

#include <orbis/libkernel.h>

#include <atomic>
#include <cerrno>
#include <chrono>
#include <condition_variable>
#include <cstdarg>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <dirent.h>
#include <fcntl.h>
#include <iterator>
#include <mutex>
#include <pthread.h>
#include <string>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>
#include <vector>

// The kernel fills struct stat as FreeBSD 9 has it. A release of OpenOrbis (0.5.4) declared
// mode_t with 32 bits, which moves everything after it: sizes and times would be wrong. The
// pinned one is right; this stops the build if an update brings the fault in.
#if defined(__PS4__)
static_assert(sizeof(mode_t) == 2 && offsetof(struct stat, st_mode) == 8 &&
                  offsetof(struct stat, st_mtim) == 40 && offsetof(struct stat, st_size) == 72 &&
                  sizeof(struct stat) == 120,
              "struct stat does not have the PS4 kernel's layout");
#endif

extern "C"
{
    int __real_clock_gettime(clockid_t clock, timespec *time);

    struct MspaceStats
    {
        std::uint16_t size;
        std::uint16_t version;
        std::uint32_t reserved;
        std::size_t max_system;
        std::size_t current_system;
        std::size_t max_in_use;
        std::size_t current_in_use;
    };
    int sceLibcMspaceMallocStatsFast(void *mspace, MspaceStats *stats);
#if defined(__PS4__)
    int sceKernelGetdents(int fd, char *buffer, int size);
#endif
}

namespace hui::ps4::boot
{

namespace
{

constexpr const char *kNewRoot = "/data/GoldenNote";
// Legacy PS4Karoke folder stays in place if it already exists with content (D-041).
constexpr const char *kLegacyRoot = "/data/PS4Karoke";
constexpr const char *kNewLog = "/data/GoldenNote.log";
constexpr const char *kNewLogPrev = "/data/GoldenNote.log.prev";
constexpr const char *kLegacyLog = "/data/PS4Karoke.log";
constexpr const char *kLegacyLogPrev = "/data/PS4Karoke.log.prev";
constexpr long long kMaxBytes = 256 * 1024; // as src/yt/log.cpp, which would move the file away
constexpr unsigned long long kMiB = 1024 * 1024;

const char *g_log = kNewLog;
const char *g_log_prev = kNewLogPrev;
folders::Ps4Folders g_folders;
int g_file = -1;
bool g_data_writable = false;
char g_step[96] = "start";
std::int64_t g_started = 0;

bool is_dir_noalloc(const char *path)
{
    struct stat st
    {
    };
    return ::stat(path, &st) == 0 && S_ISDIR(st.st_mode);
}

bool has_entries_noalloc(const char *path)
{
    if (!is_dir_noalloc(path))
        return false;
#if defined(__PS4__)
    static char dent_buf[65536];
    const int fd = ::open(path, O_RDONLY | O_DIRECTORY);
    if (fd < 0)
        return false;
    bool found = false;
    for (;;)
    {
        const int n = sceKernelGetdents(fd, dent_buf, static_cast<int>(sizeof(dent_buf)));
        if (n <= 0)
            break;
        int pos = 0;
        while (pos + 8 <= n)
        {
            std::uint16_t reclen = 0;
            std::memcpy(&reclen, dent_buf + pos + 4, sizeof(reclen));
            const auto namelen = static_cast<unsigned char>(dent_buf[pos + 7]);
            if (reclen < 8 || pos + reclen > n)
                break;
            if (pos + 8 + namelen <= n)
            {
                const char *name = dent_buf + pos + 8;
                const bool dot = (namelen == 1 && name[0] == '.') ||
                                 (namelen == 2 && name[0] == '.' && name[1] == '.');
                if (namelen > 0 && !dot)
                {
                    found = true;
                    break;
                }
            }
            pos += reclen;
        }
        if (found)
            break;
    }
    ::close(fd);
    return found;
#else
    DIR *dir = ::opendir(path);
    if (dir == nullptr)
        return false;
    bool found = false;
    while (const struct dirent *entry = ::readdir(dir))
    {
        if (entry->d_name[0] != '\0' && std::strcmp(entry->d_name, ".") != 0 &&
            std::strcmp(entry->d_name, "..") != 0)
        {
            found = true;
            break;
        }
    }
    ::closedir(dir);
    return found;
#endif
}

const char *pick_root_noalloc()
{
    if (has_entries_noalloc(kNewRoot))
        return kNewRoot;
    if (has_entries_noalloc(kLegacyRoot))
        return kLegacyRoot;
    if (is_dir_noalloc(kNewRoot))
        return kNewRoot;
    if (is_dir_noalloc(kLegacyRoot))
        return kLegacyRoot;
    return kNewRoot;
}

void write_all(const char *text, std::size_t size)
{
    while (g_file >= 0 && size > 0)
    {
        const ssize_t written = ::write(g_file, text, size);
        if (written <= 0)
            return;
        text += written;
        size -= static_cast<std::size_t>(written);
    }
}

double milliseconds(const timespec &from, const timespec &to)
{
    return static_cast<double>(to.tv_sec - from.tv_sec) * 1e3 +
           static_cast<double>(to.tv_nsec - from.tv_nsec) / 1e6;
}

void check_clocks()
{
    step("clock check: sleeping 100 ms");
    timespec wall[2]{};
    timespec kernel_one[2]{};
    const std::int64_t steady = sys::monotonic_us();
    const auto library = std::chrono::steady_clock::now();
    (void)clock_gettime(CLOCK_REALTIME, &wall[0]);
    (void)__real_clock_gettime(1, &kernel_one[0]);
    sys::sleep_us(100000);
    const double ours = static_cast<double>(sys::monotonic_us() - steady) / 1e3;
    const double theirs =
        std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - library)
            .count();
    (void)clock_gettime(CLOCK_REALTIME, &wall[1]);
    (void)__real_clock_gettime(1, &kernel_one[1]);
    const bool right = ours > 95 && ours < 200 && theirs > 95 && theirs < 200;
    char text[200];
    std::snprintf(text, sizeof(text),
                  "game %.1f ms, libc++ %.1f ms, wall clock %.1f ms; the kernel's clock 1, used "
                  "until now: %.1f ms",
                  ours, theirs, milliseconds(wall[0], wall[1]),
                  milliseconds(kernel_one[0], kernel_one[1]));
    if (right)
        step_ok(text);
    else
        step_failed(text);
}

void check_sizes()
{
    constexpr const char *kFile = "/app0/assets/fonts/google-sans-regular.huifont";
    step("file size check: stat against lseek");
    struct stat by_name
    {
    };
    struct stat by_file
    {
    };
    const int named = ::stat(kFile, &by_name);
    const int named_error = errno;
    long long sought = -1;
    const int file = ::open(kFile, O_RDONLY);
    if (file >= 0)
    {
        (void)::fstat(file, &by_file);
        sought = static_cast<long long>(::lseek(file, 0, SEEK_END));
        ::close(file);
    }
    char text[200];
    std::snprintf(text, sizeof(text),
                  "stat=%d errno=%d size=%lld, fstat %lld, lseek %lld, time=%lld", named,
                  named == 0 ? 0 : named_error, static_cast<long long>(by_name.st_size),
                  static_cast<long long>(by_file.st_size), sought,
                  static_cast<long long>(by_name.st_mtim.tv_sec));
    if (named == 0 && sought > 0 && by_name.st_size == sought && by_file.st_size == sought)
        step_ok(text);
    else
        step_failed(text);
}

void check_folder()
{
    char label[128];
    std::snprintf(label, sizeof(label), "folder check: reading %s", root_dir());
    step(label);
    ::karaoke::PosixFileSystem files;
    std::vector<::karaoke::DirEntry> entries;
    const bool read = files.list_directory(root_dir(), entries);
    char text[96];
    std::snprintf(text, sizeof(text), "%zu entries (there is at least \"data\")", entries.size());
    if (read && !entries.empty())
        step_ok(text);
    else
        step_failed(text);
}

struct TimedWait
{
    std::atomic<bool> done{false};
    double took_ms = 0;
};

void *timed_wait_thread(void *argument)
{
    auto *const wait = static_cast<TimedWait *>(argument);
    std::mutex mutex;
    std::condition_variable never;
    std::unique_lock<std::mutex> lock(mutex);
    const std::int64_t from = sys::monotonic_us();
    (void)never.wait_for(lock, std::chrono::milliseconds(50), [] { return false; });
    wait->took_ms = static_cast<double>(sys::monotonic_us() - from) / 1e3;
    wait->done.store(true, std::memory_order_release);
    return nullptr;
}

} // namespace

// Other constructors need the heap, so without this its making would leave no trace. This file
// comes before all others that have one in tools/build-ps4.sh.
__attribute__((constructor)) static void start_first()
{
    start();
}

void start()
{
    static bool started = false;
    if (started)
        return;
    started = true;
    g_started = sys::monotonic_us();
    const char *early_root = pick_root_noalloc();
    if (std::strcmp(early_root, kLegacyRoot) == 0)
    {
        g_log = kLegacyLog;
        g_log_prev = kLegacyLogPrev;
    }
    else
    {
        g_log = kNewLog;
        g_log_prev = kNewLogPrev;
    }
    struct stat facts
    {
    };
    if (::stat(g_log, &facts) == 0 && facts.st_size > kMaxBytes)
    {
        (void)::unlink(g_log_prev);
        (void)::rename(g_log, g_log_prev);
    }
    g_file = ::open(g_log, O_WRONLY | O_CREAT | O_APPEND, 0666);
    if (g_file >= 0)
    {
        std::fflush(nullptr);
        (void)::dup2(g_file, STDOUT_FILENO);
        (void)::dup2(g_file, STDERR_FILENO);
    }
    // A line that still sits in a buffer is lost when the next step crashes.
    (void)std::setvbuf(stdout, nullptr, _IONBF, 0);
    (void)std::setvbuf(stderr, nullptr, _IONBF, 0);

    say("======== start, build %s ========", yt::log::build_stamp());

    say("-> making the heap");
    const HeapReport &heap = heap_report();
    for (int i = 0; i < heap.count; ++i)
        say("heap: %llu MiB of %s: %s", heap.tries[i].size / kMiB,
            heap_kind_name(heap.tries[i].kind),
            heap.tries[i].error == 0 ? "ok" : system_error(heap.tries[i].error).text);

    ::karaoke::PosixFileSystem files;
    g_folders = folders::resolve_ps4(files);
    (void)::mkdir(g_folders.root.c_str(), 0777);
    (void)::mkdir(g_folders.data.c_str(), 0777);
    (void)::mkdir(g_folders.songs.primary.c_str(), 0777);

    say("folders: root=%s data=%s songs=%s", g_folders.root.c_str(), g_folders.data.c_str(),
        g_folders.songs.primary.c_str());
    for (const std::string &root : g_folders.songs.roots)
        say("folders: song_root=%s", root.c_str());
    say("folders: graphics=%s shader_skip=%s", g_folders.graphics.c_str(),
        g_folders.shader_skip.c_str());

    const std::string probe = g_folders.data + "/.write-test";
    const int test = ::open(probe.c_str(), O_WRONLY | O_CREAT | O_TRUNC, 0666);
    g_data_writable = test >= 0 && ::write(test, "ok", 2) == 2;
    const int error = errno;
    if (test >= 0)
        ::close(test);
    (void)::unlink(probe.c_str());
    if (g_data_writable)
        say("data folder %s: writable", g_folders.data.c_str());
    else
        say("data folder %s: NOT writable (errno %d), nothing will be saved",
            g_folders.data.c_str(), error);
}

const char *log_path()
{
    return g_log;
}

const char *root_dir()
{
    return g_folders.root.empty() ? kNewRoot : g_folders.root.c_str();
}

const char *data_root()
{
    return g_folders.data.empty() ? "/data/GoldenNote/data" : g_folders.data.c_str();
}

const char *songs_primary()
{
    return g_folders.songs.primary.empty() ? "/data/GoldenNote/songs"
                                           : g_folders.songs.primary.c_str();
}

const char *graphics_path()
{
    return g_folders.graphics.empty() ? "/data/GoldenNote/graphics.txt"
                                      : g_folders.graphics.c_str();
}

const char *shader_skip_path()
{
    return g_folders.shader_skip.empty() ? "/data/GoldenNote/shader_skip.txt"
                                         : g_folders.shader_skip.c_str();
}

bool data_writable()
{
    return g_data_writable;
}

void say(const char *format, ...)
{
    char line[640];
    const double now = static_cast<double>(sys::monotonic_us() - g_started) / 1e3;
    int used = std::snprintf(line, sizeof(line), "%.1f ms [PS4] ", now);
    if (used < 0)
        return;
    va_list arguments;
    va_start(arguments, format);
    std::vsnprintf(line + used, sizeof(line) - 1 - static_cast<std::size_t>(used), format,
                   arguments);
    va_end(arguments);
    std::size_t size = std::strlen(line);
    line[size++] = '\n';
    line[size < sizeof(line) ? size : sizeof(line) - 1] = '\0';
    write_all(line, size);
    if (g_file >= 0)
        (void)::fsync(g_file);
    (void)ps4_debug_out(0, line);
}

void step(const char *name)
{
    std::snprintf(g_step, sizeof(g_step), "%s", name);
    say("-> %s", name);
}

void step_ok(const char *details)
{
    say("   ok: %s%s%s", g_step, details != nullptr ? ": " : "", details != nullptr ? details : "");
}

void step_failed(const char *details)
{
    say("   FAILED: %s: %s", g_step, details);
}

const char *last_step()
{
    return g_step;
}

Memory memory(const char *when)
{
    Memory out;
    const std::size_t total = ps4_direct_memory_size();
    std::int64_t physical = 0;
    std::size_t direct = 0;
    std::size_t flexible = 0;
    const std::int32_t direct_error =
        ps4_free_direct(0, static_cast<std::int64_t>(total), 0, &physical, &direct);
    const std::int32_t flexible_error = ps4_free_flexible(&flexible);
    out.direct_block = direct_error == 0 ? direct : 0;
    out.flexible = flexible_error == 0 ? flexible : 0;

    MspaceStats stats{};
    stats.size = sizeof(stats);
    stats.version = 1;
    const bool known =
        heap_space() != nullptr && sceLibcMspaceMallocStatsFast(heap_space(), &stats) == 0;
    say("memory %s: direct %llu of %llu MiB free in one block (0x%08x), flexible %llu MiB free "
        "(0x%08x), heap %llu of %llu MiB used, %llu at most (%s)",
        when, out.direct_block / kMiB, static_cast<unsigned long long>(total) / kMiB,
        static_cast<unsigned>(direct_error), out.flexible / kMiB,
        static_cast<unsigned>(flexible_error), known ? stats.current_in_use / kMiB : 0ull,
        heap_capacity_bytes() / kMiB, known ? stats.max_in_use / kMiB : 0ull,
        known ? heap_kind_name(heap_report().kind) : "use unknown");
    return out;
}

void check_console()
{
    check_clocks();
    check_sizes();
    check_folder();
}

void check_timed_wait()
{
    // A thread of its own that may stay behind: so this can't stop the game.
    static TimedWait wait;
    pthread_t thread{};
    step("timed wait check: 50 ms");
    if (pthread_create(&thread, nullptr, &timed_wait_thread, &wait) != 0)
    {
        step_failed("no thread");
        return;
    }
    (void)pthread_detach(thread);
    for (int i = 0; i < 100 && !wait.done.load(std::memory_order_acquire); ++i)
        sys::sleep_us(10000);
    char text[64];
    if (!wait.done.load(std::memory_order_acquire))
    {
        step_failed("still waiting after 1 s: waits use a wrong clock");
        return;
    }
    std::snprintf(text, sizeof(text), "took %.1f ms", wait.took_ms);
    if (wait.took_ms > 45 && wait.took_ms < 150)
        step_ok(text);
    else
        step_failed(text);
}

void flush_system_output()
{
    OrbisKernelModule handles[256];
    std::size_t count = 0;
    if (sceKernelGetModuleList(handles, std::size(handles), &count) != 0)
        return;
    for (std::size_t i = 0; i < count && i < std::size(handles); ++i)
    {
        OrbisKernelModuleInfo info{};
        info.size = sizeof(info);
        if (sceKernelGetModuleInfo(handles[i], &info) != 0 ||
            std::strncmp(info.name, "libSceLibcInternal.", 19) != 0)
            continue;
        void *address = nullptr;
        if (sceKernelDlsym(handles[i], "fflush", &address) == 0 && address != nullptr)
            (void)reinterpret_cast<int (*)(void *)>(address)(nullptr);
        return;
    }
}

void fail(const char *message)
{
    say("FATAL: %s (step: %s)", message, g_step);

    static OrbisNotificationRequest request; // 3 KB, zero
    request.type = NotificationRequest;
    request.useIconImageUri = 1;
    request.targetId = -1;
    std::snprintf(request.message, sizeof(request.message), "GoldenNote can't start: %s\nLog: %s",
                  message, g_log);
    std::snprintf(request.iconUri, sizeof(request.iconUri),
                  "cxml://psnotification/tex_icon_system");
    const std::int32_t shown = sceKernelSendNotificationRequest(0, &request, sizeof(request), 0);
    say("notification: %s", shown == 0 ? "sent" : system_error(shown).text);
    flush_system_output();

    say("leaving");
    (void)sys::hide_splash_screen();
    yt::log::close();
    sys::quit();
}

} // namespace hui::ps4::boot
