// GoldenNote - What a fatal signal leaves in the log, and that the log survives it.
// Copyright (C) 2026 GoldenNote contributors
// SPDX-License-Identifier: GPL-3.0-or-later

#include "core/save_file.hpp"
#include "yt/log.hpp"

#include <gtest/gtest.h>
#include <pthread.h>
#include <signal.h>
#include <sys/mman.h>
#include <sys/wait.h>
#include <unistd.h>

#include <cstdio>
#include <cstdlib>
#include <string>

namespace
{
std::string log_path(const char *name)
{
    return testing::TempDir() + "t040-" + name + "-" + std::to_string(getpid()) + ".log";
}

// Runs `crash` in a child with the log open. Returns the log and how it died.
std::string record_of(const char *name, void (*crash)(), int *status)
{
    const std::string path = log_path(name);
    std::remove(path.c_str());
    const pid_t child = fork();
    if (child == 0)
    {
        // The sanitizer's own report follows ours; keep it off the test's output.
        (void)std::freopen("/dev/null", "w", stderr);
        yt::log::open(path.c_str());
        yt::log::line("before");
        crash();
        _exit(0);
    }
    EXPECT_GT(child, 0);
    EXPECT_EQ(waitpid(child, status, 0), child);
    std::string data;
    EXPECT_TRUE(hui::save::read_file(path, &data));
    std::remove(path.c_str());
    return data;
}

void in_thread(void *(*entry)(void *))
{
    pthread_t thread;
    pthread_attr_t attributes;
    pthread_attr_init(&attributes);
    pthread_attr_setstacksize(&attributes, 256 * 1024);
    pthread_create(&thread, &attributes, entry, nullptr);
    pthread_join(thread, nullptr);
}

char *guarded_page()
{
    void *page = mmap(nullptr, 4096, PROT_NONE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
    return static_cast<char *>(page);
}

__attribute__((noinline, no_sanitize("address"))) void bad_read()
{
    // A token on the stack and in a register's reach must not get into the log.
    volatile char token[] = "ya29.SECRET-token";
    volatile char *page = guarded_page();
    token[0] = page[0x123];
}

__attribute__((noinline, no_sanitize("address"))) int bottomless(int depth)
{
    volatile char frame[512] = {};
    frame[depth % 512] = 1;
    // Never reached: the stack is gone long before.
    return depth < 0 ? 0 : bottomless(depth + 1) + frame[0];
}

TEST(CrashRecord, BadReadInAThread)
{
    int status = 0;
    const std::string log = record_of(
        "read",
        []
        {
            in_thread(
                [](void *) -> void *
                {
                    const yt::log::ThreadRole role("reader");
                    bad_read();
                    return nullptr;
                });
        },
        &status);
    EXPECT_FALSE(WIFEXITED(status) && WEXITSTATUS(status) == 0) << "the system still ends it";
    EXPECT_NE(log.find("before\n[ytv] CRASH signal=0xb address=0x"), std::string::npos) << log;
    EXPECT_NE(log.find("123 thread=reader at +0x"), std::string::npos) << log;
    EXPECT_NE(log.find("\n[ytv] CRASH rsp=0x"), std::string::npos) << log;
    EXPECT_NE(log.find("\n[ytv] CRASH returns +0x"), std::string::npos) << log;
    EXPECT_EQ(log.find("SECRET"), std::string::npos);
    // Numbers and names only.
    const auto record = log.substr(log.find("[ytv] CRASH"));
    EXPECT_EQ(record.find_first_not_of("abcdefghijklmnopqrstuvwxyzCRASH0123456789[]=+. \n"),
              std::string::npos)
        << record;
}

TEST(CrashRecord, Abort)
{
    int status = 0;
    const std::string log = record_of("abort", [] { std::abort(); }, &status);
    EXPECT_TRUE(WIFSIGNALED(status) && WTERMSIG(status) == SIGABRT) << status;
    EXPECT_NE(log.find("[ytv] CRASH signal=0x6 "), std::string::npos) << log;
    EXPECT_NE(log.find(" thread=frame "), std::string::npos) << log;
    EXPECT_NE(log.find("[ytv] CRASH returns +0x"), std::string::npos) << log;
}

TEST(CrashRecord, StackOverflow)
{
    int status = 0;
    const std::string log = record_of(
        "overflow",
        []
        {
            in_thread(
                [](void *) -> void *
                {
                    const yt::log::ThreadRole role("service");
                    return reinterpret_cast<void *>(static_cast<std::intptr_t>(bottomless(0)));
                });
        },
        &status);
    EXPECT_FALSE(WIFEXITED(status) && WEXITSTATUS(status) == 0);
    EXPECT_NE(log.find("CRASH signal=0x"), std::string::npos) << log;
    EXPECT_NE(log.find(" thread=service "), std::string::npos) << log;
}

TEST(CrashRecord, ClosingTheLogGivesTheHandlersBack)
{
    struct sigaction before
    {
    }, during{}, after{};
    sigaction(SIGSEGV, nullptr, &before);
    const std::string path = log_path("handlers");
    yt::log::open(path.c_str());
    sigaction(SIGSEGV, nullptr, &during);
    yt::log::close();
    sigaction(SIGSEGV, nullptr, &after);
    std::remove(path.c_str());
    EXPECT_NE(before.sa_sigaction, during.sa_sigaction);
    EXPECT_EQ(before.sa_sigaction, after.sa_sigaction);
}

TEST(CrashRecord, AFullLogIsKeptForOneMoreStart)
{
    const std::string path = log_path("rotate"), previous = path + ".prev";
    std::remove(previous.c_str());
    {
        std::FILE *file = std::fopen(path.c_str(), "w");
        ASSERT_NE(file, nullptr);
        for (int i = 0; i < 300 * 1024 / 16; ++i)
            std::fputs("line of 15 char\n", file);
        std::fputs("[ytv] CRASH the last words\n", file);
        std::fclose(file);
    }
    yt::log::open(path.c_str());
    yt::log::line("a new start");
    yt::log::close();
    std::string now, old;
    ASSERT_TRUE(hui::save::read_file(path, &now));
    ASSERT_TRUE(hui::save::read_file(previous, &old));
    EXPECT_NE(now.find("a new start"), std::string::npos);
    EXPECT_LT(now.size(), 200u);
    EXPECT_NE(old.find("the last words"), std::string::npos);
    std::remove(path.c_str());
    std::remove(previous.c_str());
}
} // namespace
