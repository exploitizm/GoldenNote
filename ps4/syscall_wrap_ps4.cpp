// GoldenNote - Linker wrappers translating OpenOrbis' Linux constants to PS4's FreeBSD 9 kernel.
// Copyright (C) 2026 GoldenNote contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// Like ps4/clock_ps4.cpp, these --wrap functions sit in front of libkernel so our own code and
// every prebuilt archive (libcurl, FFmpeg, OpenSSL, libc++, libc) pass FreeBSD 9 constants.

#include "kernel_numbers.hpp"
#include "yt/log.hpp"

#include <atomic>
#include <cerrno>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <netinet/in.h>
#include <netinet/tcp.h>
#include <pthread.h>
#include <signal.h>
#include <sys/socket.h>
#include <sys/syscall.h>

// Stop the build if an OpenOrbis update ever changes any of the constants we translate.
static_assert(SIGBUS == 7 && SIGSEGV == 11 && SIGPIPE == 13 && SIGUSR1 == 10 && SIGUSR2 == 12,
              "OpenOrbis signal numbers changed");
static_assert(SA_NOCLDSTOP == 1 && SA_NOCLDWAIT == 2 && SA_SIGINFO == 4 &&
                  SA_ONSTACK == 0x08000000 && SA_RESTART == 0x10000000 &&
                  SA_NODEFER == 0x40000000 &&
                  static_cast<std::uint32_t>(SA_RESETHAND) == 0x80000000u,
              "OpenOrbis SA_* flags changed");
static_assert(SIG_BLOCK == 0 && SIG_UNBLOCK == 1 && SIG_SETMASK == 2,
              "OpenOrbis SIG_BLOCK/UNBLOCK/SETMASK changed");
static_assert(SS_ONSTACK == 1 && SS_DISABLE == 2 && offsetof(stack_t, ss_flags) == 8 &&
                  offsetof(stack_t, ss_size) == 16 && sizeof(stack_t) == 24,
              "OpenOrbis stack_t / SS_* changed");
static_assert(MSG_OOB == 1 && MSG_PEEK == 2 && MSG_DONTROUTE == 4 && MSG_CTRUNC == 8 &&
                  MSG_TRUNC == 0x20 && MSG_DONTWAIT == 0x40 && MSG_EOR == 0x80 &&
                  MSG_WAITALL == 0x100 && MSG_NOSIGNAL == 0x4000,
              "OpenOrbis MSG_* flags changed");
static_assert(TCP_KEEPIDLE == 4 && TCP_KEEPINTVL == 5 && TCP_KEEPCNT == 6 && IP_TTL == 2 &&
                  IPV6_V6ONLY == 26,
              "OpenOrbis IP/TCP sockopt numbers changed");
static_assert(SYS_gettid == 20, "OpenOrbis SYS_gettid changed");

namespace
{

// FreeBSD 9 amd64 stack_t has ss_size before ss_flags (opposite of musl/Linux).
struct FreeBsdStackT
{
    void *ss_sp;
    std::size_t ss_size;
    int ss_flags;
    int pad;
};
static_assert(sizeof(FreeBsdStackT) == 24 && offsetof(FreeBsdStackT, ss_size) == 8 &&
                  offsetof(FreeBsdStackT, ss_flags) == 16,
              "FreeBsdStackT layout");

void translate_sigset_to_kernel(const sigset_t &in, sigset_t *out)
{
    std::uint32_t src[4] = {};
    std::uint32_t dst[4] = {};
    std::memcpy(src, &in, sizeof(src));
    for (int sig = 1; sig <= 128; ++sig)
    {
        const int idx = (sig - 1) / 32;
        const std::uint32_t bit = std::uint32_t{1} << ((sig - 1) % 32);
        if ((src[idx] & bit) == 0)
            continue;
        const int ksig = hui::ps4::kernel_signal(sig);
        if (ksig >= 1 && ksig <= 128)
            dst[(ksig - 1) / 32] |= std::uint32_t{1} << ((ksig - 1) % 32);
    }
    std::memcpy(out, dst, sizeof(dst));
}

void translate_sigset_to_user(const sigset_t &in, sigset_t *out)
{
    std::uint32_t src[4] = {};
    std::uint32_t dst[4] = {};
    std::memcpy(src, &in, sizeof(src));
    for (int ksig = 1; ksig <= 128; ++ksig)
    {
        const int idx = (ksig - 1) / 32;
        const std::uint32_t bit = std::uint32_t{1} << ((ksig - 1) % 32);
        if ((src[idx] & bit) == 0)
            continue;
        const int usig = hui::ps4::user_signal(ksig);
        if (usig >= 1 && usig <= 128)
            dst[(usig - 1) / 32] |= std::uint32_t{1} << ((usig - 1) % 32);
    }
    std::memcpy(out, dst, sizeof(dst));
}

// Lock-free one-shot table so each unimplemented syscall number is logged at most once
// without touching a mutex or a function-local static (this runs inside __cxa_guard_acquire).
std::atomic<long> g_logged_syscalls[16]{};

void log_unimplemented_syscall_once(long number)
{
    // Encode as number + 1 so 0 remains the empty sentinel.
    const long key = number >= 0 ? number + 1 : number;
    for (std::atomic<long> &slot : g_logged_syscalls)
    {
        long cur = slot.load(std::memory_order_relaxed);
        if (cur == key)
            return;
        if (cur == 0 && slot.compare_exchange_strong(cur, key, std::memory_order_relaxed))
        {
            yt::log::line("ps4: unimplemented syscall(%ld) -> ENOSYS", number);
            return;
        }
    }
}

} // namespace

extern "C"
{
    int scePthreadGetthreadid(void);
    int __real_sigaction(int sig, const struct sigaction *act, struct sigaction *oact);
    int __real_sigaltstack(const void *ss, void *oss);
    int __real_raise(int sig);
    int __real_kill(pid_t pid, int sig);
    int __real_pthread_kill(pthread_t thread, int sig);
    int __real_pthread_sigmask(int how, const sigset_t *set, sigset_t *oset);
    ssize_t __real_sendto(int fd, const void *buf, std::size_t len, int flags,
                          const struct sockaddr *addr, socklen_t addrlen);
    ssize_t __real_recvfrom(int fd, void *buf, std::size_t len, int flags, struct sockaddr *addr,
                            socklen_t *addrlen);
    ssize_t __real_sendmsg(int fd, const struct msghdr *msg, int flags);
    ssize_t __real_recvmsg(int fd, struct msghdr *msg, int flags);
    int __real_setsockopt(int fd, int level, int optname, const void *optval, socklen_t optlen);
    int __real_getsockopt(int fd, int level, int optname, void *optval, socklen_t *optlen);

    int __wrap_sigaction(int sig, const struct sigaction *act, struct sigaction *oact)
    {
        struct sigaction kact
        {
        };
        const struct sigaction *kact_ptr = nullptr;
        if (act != nullptr)
        {
            kact = *act;
            kact.sa_flags = hui::ps4::kernel_sa_flags(act->sa_flags);
            translate_sigset_to_kernel(act->sa_mask, &kact.sa_mask);
            kact_ptr = &kact;
        }
        struct sigaction koact
        {
        };
        const int rc = __real_sigaction(hui::ps4::kernel_signal(sig), kact_ptr,
                                        oact != nullptr ? &koact : nullptr);
        if (rc == 0 && oact != nullptr)
        {
            *oact = koact;
            oact->sa_flags = hui::ps4::user_sa_flags(koact.sa_flags);
            translate_sigset_to_user(koact.sa_mask, &oact->sa_mask);
        }
        return rc;
    }

    int __wrap_sigaltstack(const stack_t *ss, stack_t *oss)
    {
        FreeBsdStackT kss{};
        const FreeBsdStackT *kss_ptr = nullptr;
        if (ss != nullptr)
        {
            kss.ss_sp = ss->ss_sp;
            kss.ss_size = ss->ss_size;
            kss.ss_flags = hui::ps4::kernel_ss_flags(ss->ss_flags);
            kss_ptr = &kss;
        }
        FreeBsdStackT koss{};
        const int rc = __real_sigaltstack(kss_ptr, oss != nullptr ? &koss : nullptr);
        if (rc == 0 && oss != nullptr)
        {
            oss->ss_sp = koss.ss_sp;
            oss->ss_size = koss.ss_size;
            oss->ss_flags = hui::ps4::user_ss_flags(koss.ss_flags);
        }
        return rc;
    }

    // Sent with the numbers that handlers are registered with. libc's abort() comes through here
    // too; SIGABRT is 6 on both sides. 0 only asks whether the receiver is there.
    int __wrap_raise(int sig)
    {
        return __real_raise(hui::ps4::kernel_signal(sig));
    }

    int __wrap_kill(pid_t pid, int sig)
    {
        return __real_kill(pid, hui::ps4::kernel_signal(sig));
    }

    int __wrap_pthread_kill(pthread_t thread, int sig)
    {
        return __real_pthread_kill(thread, hui::ps4::kernel_signal(sig));
    }

    int __wrap_pthread_sigmask(int how, const sigset_t *set, sigset_t *oset)
    {
        sigset_t kset{};
        const sigset_t *kset_ptr = nullptr;
        if (set != nullptr)
        {
            translate_sigset_to_kernel(*set, &kset);
            kset_ptr = &kset;
        }
        sigset_t koset{};
        const int rc = __real_pthread_sigmask(hui::ps4::kernel_sigmask_how(how), kset_ptr,
                                              oset != nullptr ? &koset : nullptr);
        if (rc == 0 && oset != nullptr)
            translate_sigset_to_user(koset, oset);
        return rc;
    }

    ssize_t __wrap_sendto(int fd, const void *buf, std::size_t len, int flags,
                          const struct sockaddr *addr, socklen_t addrlen)
    {
        return __real_sendto(fd, buf, len, hui::ps4::kernel_msg_flags(flags), addr, addrlen);
    }

    ssize_t __wrap_recvfrom(int fd, void *buf, std::size_t len, int flags, struct sockaddr *addr,
                            socklen_t *addrlen)
    {
        return __real_recvfrom(fd, buf, len, hui::ps4::kernel_msg_flags(flags), addr, addrlen);
    }

    ssize_t __wrap_sendmsg(int fd, const struct msghdr *msg, int flags)
    {
        return __real_sendmsg(fd, msg, hui::ps4::kernel_msg_flags(flags));
    }

    ssize_t __wrap_recvmsg(int fd, struct msghdr *msg, int flags)
    {
        return __real_recvmsg(fd, msg, hui::ps4::kernel_msg_flags(flags));
    }

    int __wrap_setsockopt(int fd, int level, int optname, const void *optval, socklen_t optlen)
    {
        return __real_setsockopt(fd, level, hui::ps4::kernel_sockopt(level, optname), optval,
                                 optlen);
    }

    int __wrap_getsockopt(int fd, int level, int optname, void *optval, socklen_t *optlen)
    {
        return __real_getsockopt(fd, level, hui::ps4::kernel_sockopt(level, optname), optval,
                                 optlen);
    }

    // OpenOrbis libc.a implements syscall() as an empty ENOSYS stub returning -1.
    // libc++abi's PlatformThreadID() calls syscall(SYS_gettid) inside __cxa_guard_acquire,
    // so returning -1 makes every thread look identical and aborts with "recursive initialization"
    // whenever two threads initialize a function-local static concurrently.
    long __wrap_syscall(long number, ...)
    {
        if (number == SYS_gettid)
        {
            const int tid = scePthreadGetthreadid();
            return tid > 0 ? static_cast<long>(tid) : 1L;
        }
        log_unimplemented_syscall_once(number);
        errno = ENOSYS;
        return -1L;
    }
}
