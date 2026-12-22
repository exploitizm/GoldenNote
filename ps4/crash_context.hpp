// GoldenNote - Safe reader for PS4/FreeBSD amd64 crash contexts (ucontext_t / siginfo_t).
// Copyright (C) 2026 GoldenNote contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// Kept platform-neutral so tests/unit/ps4_plan_test.cpp can exercise the PS4 register extraction
// and both calling conventions (SA_SIGINFO vs legacy (signal, code, context)) on the PC.

#pragma once

#include <cstddef>
#include <cstdint>
#include <cstring>

namespace hui::ps4
{

struct CrashRegisters
{
    std::uintptr_t ip = 0;
    std::uintptr_t sp = 0;
    std::uintptr_t bp = 0;
    // rax rbx rcx rdx rsi rdi r8..r15
    std::uintptr_t general[14] = {};
};

// On FreeBSD/PS4, a handler registered without FreeBSD's SA_SIGINFO (0x40) is invoked as
// handler(int sig, int code, struct sigcontext *ctx). A small integer like 1 is a trap code,
// not a siginfo_t*; dereferencing it faults at 1 + offsetof(siginfo_t, si_addr) = 0x19.
inline bool is_siginfo_pointer(const void *info)
{
    return reinterpret_cast<std::uintptr_t>(info) >= 0x10000u;
}

// FreeBSD amd64 mcontext_t sits at offset 0x40 inside ucontext_t (0x10 in some SDK headers).
inline CrashRegisters read_freebsd_ucontext(const void *context, std::uintptr_t stack_low,
                                            std::uintptr_t stack_high)
{
    CrashRegisters out;
    if (context == nullptr)
        return out;
    const auto *bytes = static_cast<const char *>(context);
    auto read_u64 = [](const char *base, std::size_t off) -> std::uintptr_t
    {
        std::uintptr_t v = 0;
        std::memcpy(&v, base + off, sizeof(v));
        return v;
    };
    const char *mc = bytes + 0x40;
    if (stack_low != 0 && stack_high > stack_low)
    {
        static constexpr std::size_t kOffsets[2] = {0x40u, 0x10u};
        for (const std::size_t offset : kOffsets)
        {
            const std::uintptr_t sp = read_u64(bytes + offset, 0xb8);
            if (sp + 65536 >= stack_low && sp <= stack_high)
            {
                mc = bytes + offset;
                break;
            }
        }
    }
    const std::uintptr_t all[14] = {
        read_u64(mc, 0x38), // rax
        read_u64(mc, 0x40), // rbx
        read_u64(mc, 0x20), // rcx
        read_u64(mc, 0x18), // rdx
        read_u64(mc, 0x10), // rsi
        read_u64(mc, 0x08), // rdi
        read_u64(mc, 0x28), // r8
        read_u64(mc, 0x30), // r9
        read_u64(mc, 0x50), // r10
        read_u64(mc, 0x58), // r11
        read_u64(mc, 0x60), // r12
        read_u64(mc, 0x68), // r13
        read_u64(mc, 0x70), // r14
        read_u64(mc, 0x78), // r15
    };
    for (int i = 0; i < 14; ++i)
        out.general[i] = all[i];
    out.ip = read_u64(mc, 0xa0);
    out.sp = read_u64(mc, 0xb8);
    out.bp = read_u64(mc, 0x48);
    return out;
}

} // namespace hui::ps4
