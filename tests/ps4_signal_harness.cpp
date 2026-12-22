// GoldenNote - Calls ps4/syscall_wrap_ps4.cpp on the PC with a made-up kernel.
// Copyright (C) 2026 GoldenNote contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// tests/test_ps4_signals.py links this with the wrappers, built for the PS4 with OpenOrbis'
// headers. No header for signals here: the PC's numbers are the ones under test.

#include "core/settings.hpp"

#include <cstdio>

namespace
{
int g_sent = -1;
}

namespace yt::log
{
void line(const char *, ...)
{
}
} // namespace yt::log

extern "C"
{
    int scePthreadGetthreadid()
    {
        return 1;
    }
    int __real_raise(int sig)
    {
        g_sent = sig;
        return 0;
    }
    int __real_kill(int, int sig)
    {
        g_sent = sig;
        return 0;
    }
    int __real_pthread_kill(void *, int sig)
    {
        g_sent = sig;
        return 0;
    }
    int __real_sigaction(int sig, const void *, void *)
    {
        g_sent = sig;
        return 0;
    }
#define UNUSED(name)                                                                               \
    long __real_##name()                                                                           \
    {                                                                                              \
        return -1;                                                                                 \
    }
    UNUSED(sigaltstack)
    UNUSED(pthread_sigmask)
    UNUSED(sendto)
    UNUSED(recvfrom)
    UNUSED(sendmsg)
    UNUSED(recvmsg)
    UNUSED(setsockopt)
    UNUSED(getsockopt)

    int __wrap_raise(int sig);
    int __wrap_kill(int pid, int sig);
    int __wrap_pthread_kill(void *thread, int sig);
    int __wrap_sigaction(int sig, const void *act, void *old);
}

// One line per signal: what was asked for, and what raise, kill, pthread_kill and sigaction
// passed on. Then what a PS4 starts with, for a new file and for one from before version 11.
int main()
{
    for (int sig = 0; sig < 32; ++sig)
    {
        std::printf("%d", sig);
        __wrap_raise(sig);
        std::printf(" %d", g_sent);
        __wrap_kill(1, sig);
        std::printf(" %d", g_sent);
        __wrap_pthread_kill(nullptr, sig);
        std::printf(" %d", g_sent);
        __wrap_sigaction(sig, nullptr, nullptr);
        std::printf(" %d\n", g_sent);
    }
    const auto old = [](int ms, bool measured)
    {
        hui::Settings before, after;
        before.round_trip_ms = ms;
        before.measured = measured;
        auto bytes = hui::encode_settings(before);
        bytes.resize(bytes.size() - 9);
        bytes[0] = 10;
        if (!hui::decode_settings(bytes, &after))
            return hui::Settings{.music_volume = -1};
        return after;
    };
    const hui::Settings fresh;
    std::printf("fresh %d %d\n", fresh.round_trip_ms, fresh.lyrics_ms);
    std::printf("never calibrated %d %d\n", old(280, false).round_trip_ms,
                old(280, false).lyrics_ms);
    std::printf("calibrated %d %d\n", old(280, true).round_trip_ms, old(203, true).round_trip_ms);
    hui::Settings set, again;
    set.lyrics_ms = 0;
    set.lyrics_set = true;
    hui::decode_settings(hui::encode_settings(set), &again);
    std::printf("set by the user %d\n", again.lyrics_ms);
    return 0;
}
