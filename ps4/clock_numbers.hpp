// GoldenNote - The PS4 kernel's numbers for the clocks that OpenOrbis' headers name.
// Copyright (C) 2026 GoldenNote contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// OpenOrbis' <time.h> has Linux' numbers; the PS4's kernel has FreeBSD's. There 1 is the
// processor time the program has used, and the steady clock is 4. This header knows neither
// set from a system header, so that the PC can test it.

#pragma once

namespace hui::ps4
{

constexpr int kNoSuchClock = -1;

// The kernel's number for a number from OpenOrbis' <time.h>, or kNoSuchClock.
constexpr int kernel_clock(int header_clock)
{
    switch (header_clock)
    {
    case 0: // CLOCK_REALTIME
        return 0;
    case 1: // CLOCK_MONOTONIC
        return 4;
    case 2: // CLOCK_PROCESS_CPUTIME_ID
        return 15;
    case 3: // CLOCK_THREAD_CPUTIME_ID
        return 14;
    case 4: // CLOCK_MONOTONIC_RAW
        return 4;
    case 5: // CLOCK_REALTIME_COARSE
        return 10;
    case 6: // CLOCK_MONOTONIC_COARSE
        return 12;
    case 7: // CLOCK_BOOTTIME
        return 4;
    case 8: // CLOCK_REALTIME_ALARM
        return 0;
    case 9: // CLOCK_BOOTTIME_ALARM
        return 4;
    default: // CLOCK_SGI_CYCLE, CLOCK_TAI and anything made up
        return kNoSuchClock;
    }
}

} // namespace hui::ps4
