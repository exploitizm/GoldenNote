// GoldenNote - What the PS4 version decides before its picture: clocks, modules, configurations.
// Copyright (C) 2026 GoldenNote contributors
// SPDX-License-Identifier: GPL-3.0-or-later

#include "../../ps4/clock_numbers.hpp"
#include "../../ps4/crash_context.hpp"
#include "../../ps4/graphics_plan.hpp"
#include "../../ps4/kernel_numbers.hpp"

#include <gtest/gtest.h>

#include <atomic>
#include <chrono>
#include <condition_variable>
#include <csignal>
#include <cstdint>
#include <cstring>
#include <functional>
#include <mutex>
#include <set>
#include <string>
#include <thread>
#include <unistd.h>
#include <vector>

namespace yt::log
{
void write_crash_record_for_test(int fd, int number, const void *info, std::uintptr_t ip,
                                 std::uintptr_t sp, std::uintptr_t bp,
                                 const std::uintptr_t general[14], const char *role);
}

namespace hui::ps4
{
namespace
{

constexpr std::size_t kMiB = std::size_t{1024} * 1024;

std::vector<int> order(std::size_t direct_mib, std::size_t flexible_mib, int first = 0)
{
    std::vector<int> out;
    for (const PigletConfig &config : piglet_configs(direct_mib * kMiB, flexible_mib * kMiB, first))
        out.push_back(config.number);
    return out;
}

std::vector<ModuleChoice> choose(const std::set<std::string> &files)
{
    return module_choices(module_folders("word", ""),
                          [&](const std::string &path) { return files.count(path) != 0; });
}

TEST(Ps4Clock, HeaderNumbersBecomeTheKernels)
{
    EXPECT_EQ(kernel_clock(0), 0);  // the time of day
    EXPECT_EQ(kernel_clock(1), 4);  // steady; 1 is the processor time there
    EXPECT_EQ(kernel_clock(2), 15); // the program's processor time
    EXPECT_EQ(kernel_clock(3), 14); // the thread's
    EXPECT_EQ(kernel_clock(4), 4);
    EXPECT_EQ(kernel_clock(5), 10);
    EXPECT_EQ(kernel_clock(6), 12);
    EXPECT_EQ(kernel_clock(7), 4);
}

TEST(Ps4Clock, UnknownNumbersAreRefused)
{
    for (const int clock : {-1, 10, 11, 12, 99})
        EXPECT_EQ(kernel_clock(clock), kNoSuchClock) << clock;
}

TEST(Ps4Modules, TheUsersFoldersComeFirst)
{
    const std::vector<std::string> expected = {"/app0/sce_module",
                                               "/data/GoldenNote/modules",
                                               "/data/PS4Karoke/modules",
                                               "/data/PS5Karoke/modules",
                                               "/data/piglet",
                                               "/data/self/system/common/lib",
                                               "/word/common/lib",
                                               "/system/common/lib"};
    EXPECT_EQ(module_folders("word", ""), expected);
    EXPECT_EQ(module_folders("word", "/data/mine").front(), "/data/mine");
    EXPECT_EQ(module_folders(nullptr, "").size(), expected.size() - 1);
    EXPECT_EQ(module_folders("", "").size(), expected.size() - 1);
}

TEST(Ps4Modules, BothComeFromOneFolder)
{
    // As on 2026-12-14: the console has Piglet alone, the user's folder has both.
    const auto found = choose({"/word/common/lib/libScePigletv2VSH.sprx",
                               "/data/PS4Karoke/modules/libScePigletv2VSH.sprx",
                               "/data/PS4Karoke/modules/libSceShaccVSH.sprx"});
    ASSERT_EQ(found.size(), 2u);
    EXPECT_EQ(found[0].folder, "/data/PS4Karoke/modules");
    EXPECT_TRUE(found[0].compiler);
    EXPECT_EQ(found[1].folder, "/word/common/lib");
    EXPECT_FALSE(found[1].compiler);
}

TEST(Ps4Modules, ACompletePairBeatsAnEarlierHalf)
{
    const auto found = choose({"/data/PS4Karoke/modules/libScePigletv2VSH.sprx",
                               "/data/self/system/common/lib/libScePigletv2VSH.sprx",
                               "/data/self/system/common/lib/libSceShaccVSH.sprx"});
    ASSERT_EQ(found.size(), 2u);
    EXPECT_EQ(found[0].folder, "/data/self/system/common/lib");
    EXPECT_EQ(found[1].folder, "/data/PS4Karoke/modules");
}

TEST(Ps4Modules, ACompilerAloneIsNothing)
{
    EXPECT_TRUE(choose({"/data/piglet/libSceShaccVSH.sprx"}).empty());
    EXPECT_TRUE(choose({}).empty());
}

TEST(Ps4Configs, TheProvenOneComesFirst)
{
    EXPECT_EQ(order(768, 255), (std::vector<int>{1, 2, 3, 4, 5, 6, 7, 8, 9}));
    const PigletConfig first = piglet_configs(768 * kMiB, 255 * kMiB, 0).front();
    EXPECT_EQ(first.flags, 0xe8u);
    EXPECT_EQ(first.system_mib, 128u);
    EXPECT_EQ(first.video_mib, 512u);
    EXPECT_EQ(first.flexible_mib, 236u);
}

TEST(Ps4Configs, WhatFitsComesBeforeWhatDoesNot)
{
    // The heap in direct memory, 256 MiB of it.
    EXPECT_EQ(order(512, 255), (std::vector<int>{4, 5, 6, 7, 9, 1, 2, 3, 8}));
    // Little flexible memory, as with our first heap.
    EXPECT_EQ(order(768, 40), (std::vector<int>{7, 1, 2, 3, 4, 5, 6, 8, 9}));
    // Nothing known about the memory: all are still tried.
    EXPECT_EQ(order(0, 0).size(), 9u);
}

TEST(Ps4Configs, TheTextFileDecidesTheFirst)
{
    EXPECT_EQ(order(768, 255, 6), (std::vector<int>{6, 1, 2, 3, 4, 5, 7, 8, 9}));
}

TEST(Ps4Configs, SharedMemoryFitsIntoWhatATitleGets)
{
    for (const PigletConfig &config : piglet_configs(0, 0, 0))
    {
        EXPECT_LE(config.system_mib + config.video_mib, config.needs_direct_mib) << config.number;
        EXPECT_LE(config.needs_direct_mib, 768u) << config.number;
        EXPECT_EQ((config.flags & 0x80u) != 0, config.flexible_mib != 0) << config.number;
    }
}

TEST(Ps4Overrides, ReadsWhatItKnows)
{
    const auto found =
        parse_overrides("# a note\r\n config = 4 \r\nswap=1\nmodules=/data/other\nconfig=77\nx=1");
    EXPECT_EQ(found.config, 4);
    EXPECT_EQ(found.swap_interval, 1);
    EXPECT_EQ(found.modules, "/data/other");
}

TEST(Ps4Overrides, IgnoresNonsense)
{
    for (const char *text :
         {"", "\n\n", "config=", "config=0", "config=x", "swap=2", "modules=data", "modules=", "="})
    {
        const auto found = parse_overrides(text);
        EXPECT_EQ(found.config, 0) << text;
        EXPECT_EQ(found.swap_interval, 0) << text;
        EXPECT_TRUE(found.modules.empty()) << text;
    }
}

TEST(Ps4Errors, InWords)
{
    EXPECT_STREQ(system_error(0).text, "0x00000000 (no error)");
    EXPECT_STREQ(system_error(static_cast<std::int32_t>(0x80020002)).text,
                 "0x80020002 (no such file)");
    EXPECT_STREQ(system_error(static_cast<std::int32_t>(0x8002000c)).text,
                 "0x8002000c (out of memory)");
    EXPECT_STREQ(system_error(static_cast<std::int32_t>(0x8bad0000)).text,
                 "0x8bad0000 (unknown error)");
    EXPECT_STREQ(egl_error(0x3000).text, "0x00003000 (EGL_SUCCESS: no error given)");
    EXPECT_STREQ(egl_error(0x3003).text, "0x00003003 (EGL_BAD_ALLOC: out of memory)");
    EXPECT_STREQ(egl_error(0x2fff).text, "0x00002fff (unknown EGL error)");
    EXPECT_STREQ(egl_error(0x300f).text, "0x0000300f (unknown EGL error)");
}

TEST(Ps4ShaderSkip, ParsesAndFormatsMarkerFile)
{
    const auto parsed = parse_shader_skip("# comment\r\n backdrop \n\nblur\nbackdrop\n");
    ASSERT_EQ(parsed.size(), 2u);
    EXPECT_EQ(parsed[0], "backdrop");
    EXPECT_EQ(parsed[1], "blur");
    EXPECT_EQ(format_shader_skip(parsed), "backdrop\nblur\n");
    EXPECT_TRUE(parse_shader_skip("").empty());
    EXPECT_EQ(format_shader_skip({}), "");
}

TEST(Ps4KernelNumbers, SignalsRoundTrip)
{
    EXPECT_EQ(kernel_signal(7), 10);  // SIGBUS
    EXPECT_EQ(kernel_signal(10), 30); // SIGUSR1
    EXPECT_EQ(kernel_signal(12), 31); // SIGUSR2
    EXPECT_EQ(kernel_signal(11), 11); // SIGSEGV unchanged
    EXPECT_EQ(kernel_signal(13), 13); // SIGPIPE unchanged
    for (int sig : {1, 2, 4, 6, 7, 8, 10, 11, 12, 13, 15, 17, 18, 19, 20, 23, 29, 31})
        EXPECT_EQ(user_signal(kernel_signal(sig)), sig) << sig;
}

TEST(Ps4KernelNumbers, SignalFlagsAndMaskHow)
{
    EXPECT_EQ(kernel_sa_flags(4), 0x40);                             // SA_SIGINFO
    EXPECT_EQ(kernel_sa_flags(0x08000000), 0x01);                    // SA_ONSTACK
    EXPECT_EQ(kernel_sa_flags(4 | 0x08000000), 0x41);                // SA_SIGINFO | SA_ONSTACK
    EXPECT_EQ(kernel_sa_flags(0x10000000), 0x02);                    // SA_RESTART
    EXPECT_EQ(kernel_sa_flags(static_cast<int>(0x80000000u)), 0x04); // SA_RESETHAND
    EXPECT_EQ(user_sa_flags(kernel_sa_flags(4 | 0x08000000)), 4 | 0x08000000);

    EXPECT_EQ(kernel_sigmask_how(0), 1); // SIG_BLOCK
    EXPECT_EQ(kernel_sigmask_how(1), 2); // SIG_UNBLOCK
    EXPECT_EQ(kernel_sigmask_how(2), 3); // SIG_SETMASK

    EXPECT_EQ(kernel_ss_flags(2), 4); // SS_DISABLE
    EXPECT_EQ(user_ss_flags(4), 2);
}

TEST(Ps4KernelNumbers, SocketMsgFlagsAndOptions)
{
    // MSG_DONTWAIT (0x40 -> 0x80) and MSG_NOSIGNAL (0x4000 -> 0x20000).
    EXPECT_EQ(kernel_msg_flags(0x40), 0x80);
    EXPECT_EQ(kernel_msg_flags(0x4000), 0x20000);
    EXPECT_EQ(kernel_msg_flags(0x40 | 0x4000), 0x20080);
    EXPECT_EQ(kernel_msg_flags(0x100), 0x40); // MSG_WAITALL
    EXPECT_EQ(kernel_msg_flags(0x01 | 0x02 | 0x04), 0x07);

    // TCP/IP/IPv6 options that differ from Linux.
    EXPECT_EQ(kernel_sockopt(6, 1), 1);     // TCP_NODELAY unchanged
    EXPECT_EQ(kernel_sockopt(6, 4), 0x100); // TCP_KEEPIDLE
    EXPECT_EQ(kernel_sockopt(6, 5), 0x200); // TCP_KEEPINTVL
    EXPECT_EQ(kernel_sockopt(6, 6), 0x400); // TCP_KEEPCNT
    EXPECT_EQ(kernel_sockopt(0, 2), 4);     // IP_TTL
    EXPECT_EQ(kernel_sockopt(41, 26), 27);  // IPV6_V6ONLY
}

TEST(Ps4CrashRecord, ReadsFreeBsdUcontextAndHandlesBothCallingConventions)
{
    // Build a synthetic PS4/FreeBSD amd64 ucontext_t with mcontext_t at offset 0x40.
    std::uint8_t uctx[0x200] = {};
    auto put64 = [&](std::size_t off, std::uint64_t val)
    { std::memcpy(uctx + 0x40 + off, &val, sizeof(val)); };
    put64(0x38, 0x1111);            // rax
    put64(0x08, 0x2222);            // rdi
    put64(0xa0, 0x401234);          // rip
    put64(0xb8, 0x7fff00100000ull); // rsp
    put64(0x48, 0x7fff00100080ull); // rbp

    const CrashRegisters regs = read_freebsd_ucontext(uctx, 0x7fff000f0000ull, 0x7fff00110000ull);
    EXPECT_EQ(regs.ip, 0x401234u);
    EXPECT_EQ(regs.sp, 0x7fff00100000u);
    EXPECT_EQ(regs.bp, 0x7fff00100080u);
    EXPECT_EQ(regs.general[0], 0x1111u); // rax
    EXPECT_EQ(regs.general[5], 0x2222u); // rdi

#ifndef _WIN32
    // MinGW lacks siginfo_t. Keep the register checks above on every host.
    auto format_with = [&](const void *info) -> std::string
    {
        int fds[2] = {-1, -1};
        EXPECT_EQ(::pipe(fds), 0);
        yt::log::write_crash_record_for_test(fds[1], SIGSEGV, info, regs.ip, regs.sp, regs.bp,
                                             regs.general, "frame");
        ::close(fds[1]);
        char buf[1024] = {};
        const ssize_t n = ::read(fds[0], buf, sizeof(buf) - 1);
        ::close(fds[0]);
        return n > 0 ? std::string(buf, static_cast<std::size_t>(n)) : std::string{};
    };

    // 1. Modern SA_SIGINFO calling convention: info is a real siginfo_t*.
    siginfo_t si{};
    si.si_signo = SIGSEGV;
    si.si_addr = reinterpret_cast<void *>(0xdeadbeefULL);
    const std::string modern = format_with(&si);
    EXPECT_NE(modern.find("CRASH signal=0xb"), std::string::npos) << modern;
    EXPECT_NE(modern.find("address=0xdeadbeef"), std::string::npos) << modern;
    EXPECT_NE(modern.find("at 0x401234"), std::string::npos) << modern;
    EXPECT_NE(modern.find("rax=0x1111"), std::string::npos) << modern;

    // 2. Legacy BSD calling convention: info is a small trap code (1), must not fault at 0x19!
    const void *legacy_code = reinterpret_cast<const void *>(std::uintptr_t{1});
    EXPECT_FALSE(is_siginfo_pointer(legacy_code));
    const std::string legacy = format_with(legacy_code);
    EXPECT_NE(legacy.find("CRASH signal=0xb"), std::string::npos) << legacy;
    EXPECT_NE(legacy.find("code=0x1"), std::string::npos) << legacy;
    EXPECT_EQ(legacy.find("address="), std::string::npos) << legacy;
    EXPECT_NE(legacy.find("at 0x401234"), std::string::npos) << legacy;
#endif
}

// Faithful model of OpenOrbis libc++abi's InitByteGlobalMutex guard state machine
// (disassembled from build/ps4/GoldenNote-PS4.elf: __cxa_guard_acquire / release / abort).
struct LibcxxAbiGuard
{
    static constexpr std::uint8_t kComplete = 0x01;
    static constexpr std::uint8_t kPending = 0x02;
    static constexpr std::uint8_t kWaiting = 0x04;

    enum class AcquireResult
    {
        already_initialized,
        acquired,
        recursive_abort,
    };

    std::mutex mu;
    std::condition_variable cv;
    std::uint8_t init_byte = 0;
    std::uint32_t owner_tid = 0;

    AcquireResult acquire(const std::function<std::uint32_t()> &tid_fn)
    {
        std::unique_lock<std::mutex> lock(mu);
        if ((init_byte & kComplete) != 0)
            return AcquireResult::already_initialized;
        const std::uint32_t self = tid_fn();
        while ((init_byte & kPending) != 0)
        {
            if (owner_tid == self)
                return AcquireResult::recursive_abort;
            init_byte |= kWaiting;
            cv.wait(lock);
            if ((init_byte & kComplete) != 0)
                return AcquireResult::already_initialized;
        }
        init_byte = kPending;
        owner_tid = self;
        return AcquireResult::acquired;
    }

    void release()
    {
        bool wake = false;
        {
            std::lock_guard<std::mutex> lock(mu);
            wake = (init_byte & kWaiting) != 0;
            init_byte = kComplete;
            owner_tid = 0;
        }
        if (wake)
            cv.notify_all();
    }

    void abort_init()
    {
        bool wake = false;
        {
            std::lock_guard<std::mutex> lock(mu);
            wake = (init_byte & kWaiting) != 0;
            init_byte = 0;
            owner_tid = 0;
        }
        if (wake)
            cv.notify_all();
    }
};

TEST(Ps4CxaGuard, EqualThreadIdsAbortWhileDistinctThreadIdsPass)
{
    // 1. Broken OpenOrbis syscall(SYS_gettid) stub: returns -1 (0xffffffff) for every thread.
    // Two threads racing on one slow static initializer trigger recursive_abort.
    {
        LibcxxAbiGuard guard;
        auto broken_tid = []() -> std::uint32_t { return static_cast<std::uint32_t>(-1); };
        std::atomic<bool> t1_inside{false};
        std::atomic<bool> t1_release{false};
        std::atomic<int> aborts{0};

        std::thread t1(
            [&]()
            {
                ASSERT_EQ(guard.acquire(broken_tid), LibcxxAbiGuard::AcquireResult::acquired);
                t1_inside.store(true, std::memory_order_release);
                while (!t1_release.load(std::memory_order_acquire))
                    std::this_thread::sleep_for(std::chrono::milliseconds(1));
                guard.release();
            });
        while (!t1_inside.load(std::memory_order_acquire))
            std::this_thread::sleep_for(std::chrono::milliseconds(1));

        std::thread t2(
            [&]()
            {
                if (guard.acquire(broken_tid) == LibcxxAbiGuard::AcquireResult::recursive_abort)
                    aborts.fetch_add(1, std::memory_order_relaxed);
            });
        t2.join();
        t1_release.store(true, std::memory_order_release);
        t1.join();
        EXPECT_EQ(aborts.load(), 1);
    }

    // 2. Fixed thread IDs (distinct non-zero 32-bit ID per thread): 8 threads race on one slow
    // initializer; exactly 1 initializes, 7 wait cleanly, 0 aborts.
    {
        LibcxxAbiGuard guard;
        constexpr int kThreads = 8;
        std::atomic<int> ready{0};
        std::atomic<bool> go{false};
        std::atomic<int> inits{0};
        std::atomic<int> aborts{0};
        std::vector<std::thread> workers;
        for (int i = 0; i < kThreads; ++i)
        {
            const std::uint32_t tid = 100001u + static_cast<std::uint32_t>(i);
            workers.emplace_back(
                [&, tid]()
                {
                    ready.fetch_add(1, std::memory_order_release);
                    while (!go.load(std::memory_order_acquire))
                        std::this_thread::sleep_for(std::chrono::milliseconds(1));
                    const auto res = guard.acquire([tid]() { return tid; });
                    if (res == LibcxxAbiGuard::AcquireResult::acquired)
                    {
                        std::this_thread::sleep_for(std::chrono::milliseconds(40));
                        inits.fetch_add(1, std::memory_order_relaxed);
                        guard.release();
                    }
                    else if (res == LibcxxAbiGuard::AcquireResult::recursive_abort)
                    {
                        aborts.fetch_add(1, std::memory_order_relaxed);
                    }
                });
        }
        while (ready.load(std::memory_order_acquire) < kThreads)
            std::this_thread::sleep_for(std::chrono::milliseconds(1));
        go.store(true, std::memory_order_release);
        for (auto &w : workers)
            w.join();
        EXPECT_EQ(inits.load(), 1);
        EXPECT_EQ(aborts.load(), 0);
    }

    // 3. Genuine same-thread recursion is still detected, and abort_init wakes a waiter to retry.
    {
        LibcxxAbiGuard guard;
        auto tid1 = []() -> std::uint32_t { return 100001u; };
        auto tid2 = []() -> std::uint32_t { return 100002u; };
        ASSERT_EQ(guard.acquire(tid1), LibcxxAbiGuard::AcquireResult::acquired);
        EXPECT_EQ(guard.acquire(tid1), LibcxxAbiGuard::AcquireResult::recursive_abort);

        std::atomic<bool> t2_done{false};
        std::thread t2(
            [&]()
            {
                ASSERT_EQ(guard.acquire(tid2), LibcxxAbiGuard::AcquireResult::acquired);
                guard.release();
                t2_done.store(true, std::memory_order_release);
            });
        std::this_thread::sleep_for(std::chrono::milliseconds(10));
        guard.abort_init();
        t2.join();
        EXPECT_TRUE(t2_done.load());
        EXPECT_EQ(guard.acquire(tid1), LibcxxAbiGuard::AcquireResult::already_initialized);
    }
}

} // namespace
} // namespace hui::ps4
