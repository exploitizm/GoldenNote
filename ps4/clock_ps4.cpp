// GoldenNote - One place that gives every caller on the PS4 the clock it asked for.
// Copyright (C) 2026 GoldenNote contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// clock_gettime() is not in OpenOrbis' C library: every call goes to the system's kernel
// library with the number from the header, which means another clock there (clock_numbers.hpp).
// The linker turns all calls into ours (--wrap in tools/build-ps4.sh), also those in the
// ready-made libraries: libc++'s steady_clock, FFmpeg, curl and OpenSSL.

#include "clock_numbers.hpp"

#include <cerrno>
#include <cstdint>
#include <pthread.h>
#include <time.h>

static_assert(CLOCK_REALTIME == 0 && CLOCK_MONOTONIC == 1 && CLOCK_PROCESS_CPUTIME_ID == 2 &&
                  CLOCK_THREAD_CPUTIME_ID == 3 && CLOCK_MONOTONIC_RAW == 4 &&
                  CLOCK_REALTIME_COARSE == 5 && CLOCK_MONOTONIC_COARSE == 6 && CLOCK_BOOTTIME == 7,
              "OpenOrbis' clock numbers changed: look at clock_numbers.hpp again");

extern "C"
{
    int __real_clock_gettime(clockid_t clock, timespec *time);
    int __real_clock_getres(clockid_t clock, timespec *resolution);
    int __real_pthread_condattr_setclock(pthread_condattr_t *attributes, clockid_t clock);

    int __wrap_clock_gettime(clockid_t clock, timespec *time)
    {
        const int number = hui::ps4::kernel_clock(clock);
        if (number == hui::ps4::kNoSuchClock)
        {
            errno = EINVAL;
            return -1;
        }
        return __real_clock_gettime(number, time);
    }

    int __wrap_clock_getres(clockid_t clock, timespec *resolution)
    {
        const int number = hui::ps4::kernel_clock(clock);
        if (number == hui::ps4::kNoSuchClock)
        {
            errno = EINVAL;
            return -1;
        }
        return __real_clock_getres(number, resolution);
    }

    // Nothing in the game asks for another clock than the wall clock here (2026-12): a wait
    // with a wrong number would never end, so it is right from the start.
    int __wrap_pthread_condattr_setclock(pthread_condattr_t *attributes, clockid_t clock)
    {
        const int number = hui::ps4::kernel_clock(clock);
        return number == hui::ps4::kNoSuchClock
                   ? EINVAL
                   : __real_pthread_condattr_setclock(attributes, number);
    }

    // OpenOrbis' version ignores the clock and TIMER_ABSTIME: "until" would be "for".
    int __wrap_clock_nanosleep(clockid_t clock, int flags, const timespec *request,
                               timespec *remaining)
    {
        if ((flags & TIMER_ABSTIME) == 0)
            return nanosleep(request, remaining) == 0 ? 0 : errno;
        for (;;)
        {
            timespec now{};
            if (__wrap_clock_gettime(clock, &now) != 0)
                return errno;
            const std::int64_t left =
                (static_cast<std::int64_t>(request->tv_sec) - now.tv_sec) * 1000000000 +
                (request->tv_nsec - now.tv_nsec);
            if (left <= 0)
                return 0;
            const timespec pause{static_cast<time_t>(left / 1000000000),
                                 static_cast<long>(left % 1000000000)};
            if (nanosleep(&pause, nullptr) != 0 && errno != EINTR)
                return errno;
        }
    }
}
