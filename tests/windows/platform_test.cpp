// GoldenNote - What only Windows does differently: files, the crash record, the network, sizes.
// Copyright (C) 2026 GoldenNote contributors
// SPDX-License-Identifier: GPL-3.0-or-later

#if defined(_WIN32)
#include "core/save_file.hpp"
#include "karaoke/library.hpp"
#include "net/server.hpp"
#include "online/storage.hpp"
#include "windows/files.hpp"
#include "windows/network.hpp"
#include "windows/window_size.hpp"
#include "yt/log.hpp"

#include <gtest/gtest.h>
#define WIN32_LEAN_AND_MEAN
#include <pthread.h>
#include <windows.h>

#include <algorithm>
#include <atomic>
#include <cstdlib>
#include <string>
#include <thread>

namespace
{
using namespace hui;

struct Folder
{
    std::string path;
    Folder()
    {
        char pattern[] = "/tmp/windows-XXXXXX";
        path = mkdtemp(pattern);
    }
    ~Folder()
    {
        remove(windows::long_path(path));
    }
    static void remove(const std::wstring &folder)
    {
        WIN32_FIND_DATAW found;
        const HANDLE search = FindFirstFileW((folder + L"\\*").c_str(), &found);
        if (search != INVALID_HANDLE_VALUE)
        {
            do
            {
                const std::wstring name = found.cFileName;
                if (name == L"." || name == L"..")
                    continue;
                if ((found.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) != 0)
                    remove(folder + L"\\" + name);
                else
                    DeleteFileW((folder + L"\\" + name).c_str());
            } while (FindNextFileW(search, &found) != 0);
            FindClose(search);
        }
        RemoveDirectoryW(folder.c_str());
    }
};

std::string chart(const std::string &title)
{
    return "#TITLE:" + title + "\n#ARTIST:Test\n#VIDEO:v=XXfakeID000\n#BPM:120\n#GAP:0\n" +
           ": 0 8 0 Glow\nE\n";
}

karaoke::Library scan(karaoke::FileSystem &files, const std::string &root,
                      const karaoke::Library *previous, karaoke::ScanProgress &last)
{
    std::atomic<bool> cancel{false};
    auto library = karaoke::scan(
        files, {root}, {}, previous, [&](const karaoke::ScanProgress &p) { last = p; }, cancel);
    EXPECT_TRUE(library.has_value());
    return std::move(*library);
}

const char *const kNames[] = {"Группа крови", "夜に駆ける", "كتاب الأغاني",
                              "🎤 Party 🎉",  "Ünïcödé ß",  "dots... and space "};

TEST(WindowsFiles, TheProgramUsesUtf8)
{
    EXPECT_EQ(GetACP(), 65001u) << "the manifest is missing";
}

TEST(WindowsFiles, NamesInAllLanguagesAreFoundReadAndCached)
{
    const Folder folder;
    karaoke::PosixFileSystem files;
    const std::string root = folder.path + "/песни 歌";
    ASSERT_TRUE(files.make_directory(root));
    for (const std::string name : kNames)
    {
        ASSERT_TRUE(files.make_directory(root + "/" + name)) << name;
        ASSERT_TRUE(files.write_file_atomic(root + "/" + name + "/" + name + ".txt", chart(name)))
            << name;
    }
    karaoke::ScanProgress last;
    const auto library = scan(files, root, nullptr, last);
    ASSERT_EQ(library.songs().size(), std::size(kNames));
    for (const auto &song : library.songs())
    {
        std::string text;
        ASSERT_TRUE(files.read_file(library.full_path(song), 1 << 20, text));
        EXPECT_NE(text.find("#TITLE:" + song.title), std::string::npos);
    }
    const std::string cache = folder.path + "/данные.cache";
    ASSERT_TRUE(karaoke::save_cache(files, cache, library));
    const auto loaded = karaoke::load_cache(files, cache);
    ASSERT_TRUE(loaded.has_value());
    const auto again = scan(files, root, &*loaded, last);
    EXPECT_EQ(last.files_parsed, 0u);
    EXPECT_EQ(again.songs().size(), std::size(kNames));
}

TEST(WindowsFiles, PathsBeyond260CharactersWork)
{
    const Folder folder;
    karaoke::PosixFileSystem files;
    std::string path = folder.path;
    for (int i = 0; i < 5; ++i)
    {
        path += "/" + std::string(90, static_cast<char>('a' + i));
        ASSERT_TRUE(files.make_directory(path));
    }
    ASSERT_TRUE(files.write_file_atomic(path + "/song.txt", chart("Deep")));
    karaoke::ScanProgress last;
    const auto library = scan(files, folder.path, nullptr, last);
    ASSERT_EQ(library.songs().size(), 1u);
    std::string text;
    EXPECT_TRUE(files.read_file(library.full_path(library.songs()[0]), 1 << 20, text));
    EXPECT_EQ(text, chart("Deep"));
}

// With --gtest_also_run_disabled_tests --gtest_filter=*EightThousand*
TEST(WindowsFiles, DISABLED_EightThousandCharts)
{
    const Folder folder;
    karaoke::PosixFileSystem files;
    for (int i = 0; i < 8000; ++i)
    {
        const std::string place = folder.path + "/Künstler " + std::to_string(i / 4);
        ASSERT_TRUE(files.make_directory(place));
        std::string text = "#TITLE:Song " + std::to_string(i) + "\n#ARTIST:Künstler " +
                           std::to_string(i / 4) + "\n#VIDEO:v=XXfake" + std::to_string(10000 + i) +
                           "\n#BPM:300\n#GAP:0\n";
        for (int beat = 0; beat < 2400; beat += 6)
            text += ": " + std::to_string(beat) + " 4 " + std::to_string((i + beat / 6) % 12) +
                    " silber\n" + (beat % 48 == 42 ? "- " + std::to_string(beat + 5) + "\n" : "");
        // Not through write_file_atomic(): its flushing would take minutes.
        std::FILE *f = std::fopen((place + "/" + std::to_string(i) + ".txt").c_str(), "wb");
        ASSERT_NE(f, nullptr);
        std::fwrite(text.data(), 1, text.size(), f);
        std::fclose(f);
    }
    const auto ms = [] { return static_cast<long long>(GetTickCount64()); };
    karaoke::ScanProgress last;
    const auto start = ms();
    const auto library = scan(files, folder.path, nullptr, last);
    const auto scanned = ms();
    ASSERT_EQ(library.songs().size(), 8000u);
    const std::string cache = folder.path + "/library.cache";
    ASSERT_TRUE(karaoke::save_cache(files, cache, library));
    const auto saved = ms();
    const auto loaded = karaoke::load_cache(files, cache);
    ASSERT_TRUE(loaded.has_value());
    const auto read = ms();
    (void)scan(files, folder.path, &*loaded, last);
    EXPECT_EQ(last.files_parsed, 0u);
    const auto done = ms();
    (void)scan(files, folder.path, nullptr, last);
    // The virus scanner looks at every file that is opened for the first time.
    std::printf("8000 charts: first scan %lld ms, save %lld ms; later load %lld ms, scan %lld ms; "
                "all charts read again %lld ms\n",
                scanned - start, saved - scanned, read - saved, done - read, ms() - done);
}

HANDLE hold(const std::string &path, DWORD share)
{
    return CreateFileW(windows::long_path(path).c_str(), GENERIC_READ, share, nullptr,
                       OPEN_EXISTING, 0, nullptr);
}

TEST(WindowsFiles, BytesAreKeptAsTheyAre)
{
    const Folder folder;
    const std::string path = folder.path + "/bytes", bytes("a\nb\r\n\x1a\0c", 8);
    EXPECT_EQ(save::write_atomic(path, bytes), "");
    std::string read;
    ASSERT_TRUE(save::read_file(path, &read));
    EXPECT_EQ(read, bytes);
}

TEST(WindowsFiles, AFileIsReplacedWhileAnotherProgramReadsIt)
{
    const Folder folder;
    const std::string path = folder.path + "/settings.bin";
    ASSERT_EQ(save::write_atomic(path, "old"), "");
    const HANDLE reader = hold(path, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE);
    ASSERT_NE(reader, INVALID_HANDLE_VALUE);
    EXPECT_EQ(save::write_atomic(path, "new"), "");
    EXPECT_EQ(GetFileAttributesW(windows::long_path(path + ".new").c_str()),
              INVALID_FILE_ATTRIBUTES)
        << "in place at once";
    std::string read;
    EXPECT_TRUE(save::read_file(path, &read));
    EXPECT_EQ(read, "new");
    char text[8] = {};
    DWORD got = 0;
    EXPECT_NE(ReadFile(reader, text, sizeof(text), &got, nullptr), 0);
    EXPECT_EQ(std::string(text, got), "old") << "the reader keeps what it opened";
    CloseHandle(reader);
}

TEST(WindowsFiles, OnlineDataDeletedWhileScannerHoldsIt)
{
    const Folder folder;
    online::OnlineData data;
    std::uint64_t rng = 42;
    online::ensure_names(data, &rng);
    data.room = online::SavedRoom{"KPMZQ", 1, "0123456789abcdef0123456789abcdef"};
    ASSERT_TRUE(online::save_online_data(folder.path, data));
    const std::string path = online::online_data_path(folder.path);
    const HANDLE scanner = hold(path, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE);
    ASSERT_NE(scanner, INVALID_HANDLE_VALUE);
    online::delete_online_data(folder.path);
    const online::OnlineData after = online::load_online_data(folder.path);
    EXPECT_FALSE(after.has_names);
    EXPECT_FALSE(after.room.has_value());
    CloseHandle(scanner);
}

TEST(WindowsFiles, AScannerThatHoldsTheFileForAMomentIsWaitedFor)
{
    const Folder folder;
    const std::string path = folder.path + "/settings.bin";
    ASSERT_EQ(save::write_atomic(path, "old"), "");
    const HANDLE scanner = hold(path, FILE_SHARE_READ); // refuses replacing
    ASSERT_NE(scanner, INVALID_HANDLE_VALUE);
    std::thread leaves(
        [&]
        {
            Sleep(20);
            CloseHandle(scanner);
        });
    EXPECT_EQ(save::write_atomic(path, "new"), "");
    leaves.join();
    EXPECT_EQ(GetFileAttributesW(windows::long_path(path + ".new").c_str()),
              INVALID_FILE_ATTRIBUTES);
    std::string read;
    EXPECT_TRUE(save::read_file(path, &read));
    EXPECT_EQ(read, "new");
}

TEST(WindowsFiles, NothingIsLostWhenTheFileStaysHeld)
{
    const Folder folder;
    const std::string path = folder.path + "/scores.txt";
    ASSERT_EQ(save::write_atomic(path, "1"), "");
    HANDLE other = hold(path, FILE_SHARE_READ);
    ASSERT_NE(other, INVALID_HANDLE_VALUE);
    std::string read;
    for (const char *content : {"2", "3"})
    {
        EXPECT_EQ(save::write_atomic(path, content), "");
        EXPECT_TRUE(save::read_file(path, &read));
        EXPECT_EQ(read, content);
    }
    // The game ends here and starts again while the file is still held, then when it is free.
    windows::finish_replacing(folder.path);
    EXPECT_TRUE(save::read_file(path, &read));
    EXPECT_EQ(read, "3");
    CloseHandle(other);
    windows::finish_replacing(folder.path);
    EXPECT_EQ(GetFileAttributesW(windows::long_path(path + ".new").c_str()),
              INVALID_FILE_ATTRIBUTES);
    EXPECT_TRUE(save::read_file(path, &read));
    EXPECT_EQ(read, "3");
    EXPECT_EQ(save::write_atomic(path, "4"), "");
    EXPECT_TRUE(save::read_file(path, &read));
    EXPECT_EQ(read, "4");
}

TEST(WindowsFiles, AFolderInTheWayIsAnError)
{
    const Folder folder;
    ASSERT_TRUE(windows::make_directories(folder.path + "/a/b/c"));
    EXPECT_NE(save::write_atomic(folder.path + "/a", "x"), "");
    EXPECT_NE(save::write_atomic(folder.path + "/missing/file", "x"), "");
}

// ---------------------------------------------------------------------------
// The crash record. The test program starts itself again, with the crash to have.

char *volatile nowhere = reinterpret_cast<char *>(0x123);

__attribute__((noinline)) int bottomless(int depth)
{
    volatile char frame[512] = {};
    frame[depth % 512] = 1;
    return depth < 0 ? 0 : bottomless(depth + 1) + frame[0];
}

void *die(void *)
{
    const yt::log::ThreadRole role("reader");
    const std::string how = std::getenv("CRASH_KIND");
    volatile char token[] = "ya29.SECRET-token";
    if (how == "read")
        token[0] = *nowhere;
    if (how == "overflow")
        token[0] = static_cast<char>(bottomless(0));
    if (how == "abort" && token[0] != 0)
        std::abort();
    return nullptr;
}

TEST(WindowsCrash, DISABLED_Child)
{
    yt::log::open(std::getenv("CRASH_LOG"));
    yt::log::line("before");
    pthread_t thread;
    pthread_attr_t attributes;
    pthread_attr_init(&attributes);
    pthread_attr_setstacksize(&attributes, 256 * 1024);
    pthread_create(&thread, &attributes, die, nullptr);
    pthread_join(thread, nullptr);
}

std::string record_of(const char *kind, DWORD *code)
{
    const Folder folder;
    const std::string path = folder.path + "/yt.log";
    SetEnvironmentVariableA("CRASH_KIND", kind);
    SetEnvironmentVariableA("CRASH_LOG", path.c_str());
    wchar_t program[MAX_PATH];
    GetModuleFileNameW(nullptr, program, MAX_PATH);
    std::wstring command = L"\"" + std::wstring(program) +
                           L"\" --gtest_also_run_disabled_tests --gtest_brief=1 "
                           L"--gtest_filter=WindowsCrash.DISABLED_Child";
    STARTUPINFOW start{};
    start.cb = sizeof(start);
    PROCESS_INFORMATION child{};
    if (CreateProcessW(nullptr, command.data(), nullptr, nullptr, FALSE, 0, nullptr, nullptr,
                       &start, &child) == 0)
        return "not started";
    WaitForSingleObject(child.hProcess, 20000);
    GetExitCodeProcess(child.hProcess, code);
    CloseHandle(child.hThread);
    CloseHandle(child.hProcess);
    std::string log;
    EXPECT_TRUE(save::read_file(path, &log));
    return log;
}

void expect_record(const std::string &log, const std::string &first)
{
    EXPECT_NE(log.find(first), std::string::npos) << log;
    EXPECT_NE(log.find(" thread=reader at "), std::string::npos) << log;
    EXPECT_NE(log.find("\n[ytv] CRASH rsp=0x"), std::string::npos) << log;
    EXPECT_NE(log.find("\n[ytv] CRASH returns "), std::string::npos) << log;
    EXPECT_NE(log.find(" +0x"), std::string::npos) << log;
    EXPECT_EQ(log.find("SECRET"), std::string::npos);
}

TEST(WindowsCrash, BadRead)
{
    DWORD code = 0;
    const std::string log = record_of("read", &code);
    EXPECT_EQ(code, 0xc0000005u);
    expect_record(log, "before\r\n[ytv] CRASH code=0xc0000005 address=0x123 thread=reader at +0x");
}

TEST(WindowsCrash, StackOverflow)
{
    DWORD code = 0;
    expect_record(record_of("overflow", &code), "before\r\n[ytv] CRASH code=0xc00000fd ");
    EXPECT_EQ(code, 0xc00000fdu);
}

TEST(WindowsCrash, Abort)
{
    DWORD code = 0;
    expect_record(record_of("abort", &code), "before\r\n[ytv] CRASH code=0xe0000006 ");
    EXPECT_NE(code, 0u);
}

// ---------------------------------------------------------------------------

TEST(WindowsNetwork, TheRealCardWins)
{
    using windows::Adapter, windows::adapter_rank, windows::kNotHome;
    constexpr Adapter cable{6, true, true, false}, wifi{71, true, true, false};
    constexpr Adapter cable_without_router{6, true, false, false};
    constexpr Adapter wsl{6, false, false, true}, external_switch{6, false, true, true};
    constexpr Adapter tap_vpn{6, false, true, false}, tunnel{53, false, true, false};
    constexpr Adapter ppp{23, false, true, false}, loopback{24, false, false, false};
    EXPECT_EQ(adapter_rank(cable), adapter_rank(wifi)) << "the route decides between them";
    EXPECT_LT(adapter_rank(cable), adapter_rank(external_switch));
    EXPECT_LT(adapter_rank(external_switch), adapter_rank(cable_without_router));
    for (const Adapter &other : {wsl, tap_vpn, tunnel, ppp, loopback})
        EXPECT_EQ(adapter_rank(other), kNotHome);
}

TEST(WindowsNetwork, AskingThisPcDoesNotFail)
{
    const net::AddressSearch search = net::find_address(); // asks the system, sends nothing
    EXPECT_EQ(search.list_error, 0);
    for (unsigned i = 0; i < search.count; ++i)
    {
        EXPECT_TRUE(net::is_home_address(search.interfaces[i].address));
        EXPECT_NE(search.interfaces[i].mask, 0u);
        EXPECT_EQ(std::string(search.interfaces[i].name).find("vEthernet (WSL"), std::string::npos);
        // Not the address itself: reports and logs are copied around.
        RecordProperty("adapter", search.interfaces[i].name);
        std::printf("home network adapter %u: %s%s\n", i, search.interfaces[i].name,
                    search.chosen.address == search.interfaces[i].address ? " (chosen)" : "");
    }
}

TEST(WindowsNetwork, APortInUseIsNotTakenOver)
{
    net::ServerConfig config;
    config.find_address = []
    {
        net::AddressSearch a;
        a.found = true;
        a.chosen = {"test", 0x7f000001, 0xff000000};
        return a;
    };
    net::Server first, second;
    const auto running = [](net::Server &server)
    {
        for (int i = 0; i < 200; ++i, Sleep(20))
            if (server.status().state == net::ServerState::running)
                return true;
        return false;
    };
    ASSERT_EQ(first.start(config), 0);
    ASSERT_TRUE(running(first));
    ASSERT_EQ(second.start(config), 0);
    ASSERT_TRUE(running(second));
    EXPECT_NE(first.status().port, second.status().port);
    first.stop();
    second.stop();
}

TEST(WindowsWindow, OpensAsLargeAtAnyScaling)
{
    const auto size = [](float scale, int w, int h)
    {
        const auto s = windows::window_size(scale, w, h);
        EXPECT_EQ(s.width * 9, s.height * 16);
        return s.width;
    };
    EXPECT_EQ(size(1, 2560, 1392), 1280);
    EXPECT_EQ(size(1.25f, 2560, 1392), 1600);
    EXPECT_EQ(size(1.5f, 2560, 1392), 1920);
    EXPECT_EQ(size(1.5f, 1920, 1008), 1600) << "fits on the desktop, 907 of 1008 lines";
    EXPECT_EQ(size(0, 0, 0), 1280) << "Windows said nothing";
}
} // namespace
#endif
