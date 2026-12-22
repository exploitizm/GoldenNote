// GoldenNote - OpenOrbis (Linux-derived) to PS4 (FreeBSD 9) kernel constant translations.
// Copyright (C) 2026 GoldenNote contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// OpenOrbis' headers keep Linux numbers for signals, signal flags, sigprocmask, sigaltstack,
// socket MSG_* flags, and several IP/TCP socket options, while libkernel expects FreeBSD 9
// values directly. Pure functions here so tests/unit/ps4_plan_test.cpp verifies every mapping.

#pragma once

#include <cstdint>

namespace hui::ps4
{

// OpenOrbis (Linux) signal number -> FreeBSD 9 / PS4 kernel signal number.
constexpr int kernel_signal(int oo_sig)
{
    switch (oo_sig)
    {
    case 7:
        return 10; // SIGBUS (7 is SIGEMT on FreeBSD)
    case 10:
        return 30; // SIGUSR1
    case 12:
        return 31; // SIGUSR2
    case 17:
        return 20; // SIGCHLD
    case 18:
        return 19; // SIGCONT
    case 19:
        return 17; // SIGSTOP
    case 20:
        return 18; // SIGTSTP
    case 23:
        return 16; // SIGURG
    case 29:
        return 23; // SIGIO
    case 31:
        return 12; // SIGSYS
    default:
        return oo_sig;
    }
}

// FreeBSD 9 / PS4 kernel signal number -> OpenOrbis (Linux) signal number.
constexpr int user_signal(int fb_sig)
{
    switch (fb_sig)
    {
    case 10:
        return 7; // SIGBUS
    case 30:
        return 10; // SIGUSR1
    case 31:
        return 12; // SIGUSR2
    case 20:
        return 17; // SIGCHLD
    case 19:
        return 18; // SIGCONT
    case 17:
        return 19; // SIGSTOP
    case 18:
        return 20; // SIGTSTP
    case 16:
        return 23; // SIGURG
    case 23:
        return 29; // SIGIO
    case 12:
        return 31; // SIGSYS
    default:
        return fb_sig;
    }
}

// OpenOrbis (Linux) sigaction.sa_flags -> FreeBSD 9 / PS4 sa_flags.
constexpr int kernel_sa_flags(int oo_flags)
{
    const auto bits = static_cast<std::uint32_t>(oo_flags);
    std::uint32_t out = 0;
    if ((bits & 0x00000001u) != 0)
        out |= 0x0008u; // SA_NOCLDSTOP
    if ((bits & 0x00000002u) != 0)
        out |= 0x0020u; // SA_NOCLDWAIT
    if ((bits & 0x00000004u) != 0)
        out |= 0x0040u; // SA_SIGINFO
    if ((bits & 0x08000000u) != 0)
        out |= 0x0001u; // SA_ONSTACK
    if ((bits & 0x10000000u) != 0)
        out |= 0x0002u; // SA_RESTART
    if ((bits & 0x40000000u) != 0)
        out |= 0x0010u; // SA_NODEFER
    if ((bits & 0x80000000u) != 0)
        out |= 0x0004u; // SA_RESETHAND
    return static_cast<int>(out);
}

// FreeBSD 9 / PS4 sigaction.sa_flags -> OpenOrbis (Linux) sa_flags.
constexpr int user_sa_flags(int fb_flags)
{
    const auto bits = static_cast<std::uint32_t>(fb_flags);
    std::uint32_t out = 0;
    if ((bits & 0x0008u) != 0)
        out |= 0x00000001u; // SA_NOCLDSTOP
    if ((bits & 0x0020u) != 0)
        out |= 0x00000002u; // SA_NOCLDWAIT
    if ((bits & 0x0040u) != 0)
        out |= 0x00000004u; // SA_SIGINFO
    if ((bits & 0x0001u) != 0)
        out |= 0x08000000u; // SA_ONSTACK
    if ((bits & 0x0002u) != 0)
        out |= 0x10000000u; // SA_RESTART
    if ((bits & 0x0010u) != 0)
        out |= 0x40000000u; // SA_NODEFER
    if ((bits & 0x0004u) != 0)
        out |= 0x80000000u; // SA_RESETHAND
    return static_cast<int>(out);
}

// OpenOrbis (Linux) sigprocmask/pthread_sigmask how (0/1/2) -> FreeBSD 9 (1/2/3).
constexpr int kernel_sigmask_how(int oo_how)
{
    switch (oo_how)
    {
    case 0:
        return 1; // SIG_BLOCK
    case 1:
        return 2; // SIG_UNBLOCK
    case 2:
        return 3; // SIG_SETMASK
    default:
        return oo_how;
    }
}

// OpenOrbis (Linux) sigaltstack ss_flags <-> FreeBSD 9 ss_flags (SS_DISABLE: 2 <-> 4).
constexpr int kernel_ss_flags(int oo_flags)
{
    int out = oo_flags & 1; // SS_ONSTACK = 1 in both
    if ((oo_flags & 2) != 0)
        out |= 4; // SS_DISABLE
    return out;
}

constexpr int user_ss_flags(int fb_flags)
{
    int out = fb_flags & 1; // SS_ONSTACK = 1 in both
    if ((fb_flags & 4) != 0)
        out |= 2; // SS_DISABLE
    return out;
}

// OpenOrbis (Linux) send/recv MSG_* flags -> FreeBSD 9 / PS4 MSG_* flags.
constexpr int kernel_msg_flags(int oo_flags)
{
    const auto bits = static_cast<std::uint32_t>(oo_flags);
    // Low 3 bits match: MSG_OOB (0x1), MSG_PEEK (0x2), MSG_DONTROUTE (0x4).
    std::uint32_t out = bits & 0x7u;
    if ((bits & 0x0008u) != 0)
        out |= 0x0020u; // MSG_CTRUNC
    if ((bits & 0x0020u) != 0)
        out |= 0x0010u; // MSG_TRUNC
    if ((bits & 0x0040u) != 0)
        out |= 0x0080u; // MSG_DONTWAIT (0x40 is MSG_WAITALL on FreeBSD!)
    if ((bits & 0x0080u) != 0)
        out |= 0x0008u; // MSG_EOR
    if ((bits & 0x0100u) != 0)
        out |= 0x0040u; // MSG_WAITALL
    if ((bits & 0x4000u) != 0)
        out |= 0x20000u; // MSG_NOSIGNAL
    return static_cast<int>(out);
}

// OpenOrbis (Linux) getsockopt/setsockopt option name -> FreeBSD 9 / PS4 option name.
// SOL_SOCKET (0xffff) and SO_* already match FreeBSD; IPPROTO_TCP (6), IPPROTO_IP (0),
// and IPPROTO_IPV6 (41) have several Linux numbers in OpenOrbis' headers.
constexpr int kernel_sockopt(int level, int oo_opt)
{
    if (level == 6) // IPPROTO_TCP
    {
        switch (oo_opt)
        {
        case 4:
            return 0x100; // TCP_KEEPIDLE
        case 5:
            return 0x200; // TCP_KEEPINTVL
        case 6:
            return 0x400; // TCP_KEEPCNT
        default:
            return oo_opt;
        }
    }
    if (level == 0) // IPPROTO_IP
    {
        switch (oo_opt)
        {
        case 2:
            return 4; // IP_TTL
        case 32:
            return 9; // IP_MULTICAST_IF
        case 33:
            return 10; // IP_MULTICAST_TTL
        case 35:
            return 12; // IP_ADD_MEMBERSHIP
        default:
            return oo_opt;
        }
    }
    if (level == 41) // IPPROTO_IPV6
    {
        if (oo_opt == 26)
            return 27; // IPV6_V6ONLY
    }
    return oo_opt;
}

// FreeBSD 9 SO_NOSIGPIPE (missing from OpenOrbis' sys/socket.h).
inline constexpr int kFreeBsdSoNoSigpipe = 0x0800;

} // namespace hui::ps4
