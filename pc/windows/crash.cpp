// GoldenNote - The crash record of src/yt/log.cpp on Windows.
// Copyright (C) 2026 GoldenNote contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// Same facts, same rule: numbers and fixed names only, never memory contents, and no minidump
// (it could hold a voice or the sign-in). "+0x..." is relative to the program, "name.dll+0x..."
// to a library that was loaded by the time the log was opened. With the symbols that
// tools/build-windows.sh keeps outside the package, add the program's usual address:
//
//   addr2line -Cfpie dist/windows/symbols/GoldenNote.debug 0x140001234

#if defined(_WIN32)
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <psapi.h>

#include <algorithm>
#include <atomic>
#include <csignal>
#include <cstdint>
#include <cstring>
#include <io.h>

namespace yt::log
{
namespace
{
constexpr int kMaxThreads = 16;
constexpr int kMaxModules = 160;
constexpr DWORD kAbort = 0xE0000006; // our own number for abort()

struct ThreadSlot
{
    std::atomic<bool> taken{false};
    std::atomic<const char *> name{nullptr}; // null until the rest is filled in
    DWORD thread = 0;
    std::uintptr_t low = 0, high = 0; // the stack
};

struct Module
{
    char name[40];
    std::uintptr_t first, last;
};

ThreadSlot threads[kMaxThreads];
Module modules[kMaxModules];
int module_count = 0;
std::atomic<HANDLE> crash_file{INVALID_HANDLE_VALUE};
LPTOP_LEVEL_EXCEPTION_FILTER previous_filter = nullptr;
void (*previous_abort)(int) = SIG_DFL;

// Text built without the C library: nothing here may lock or allocate.
struct Record
{
    char text[2048];
    DWORD size = 0;

    Record &add(const char *words)
    {
        while (*words != '\0' && size < sizeof(text))
            text[size++] = *words++;
        return *this;
    }
    Record &hex(std::uintptr_t value)
    {
        add("0x");
        int shift = 60;
        while (shift > 0 && (value >> shift) == 0)
            shift -= 4;
        for (; shift >= 0 && size < sizeof(text); shift -= 4)
            text[size++] = "0123456789abcdef"[(value >> shift) & 15];
        return *this;
    }
    Record &code(std::uintptr_t address)
    {
        for (int i = 0; i < module_count; ++i)
            if (address >= modules[i].first && address < modules[i].last)
                return add(i == 0 ? "" : modules[i].name).add("+").hex(address - modules[i].first);
        return hex(address);
    }
    void flush(HANDLE file)
    {
        DWORD written = 0;
        (void)WriteFile(file, text, size, &written, nullptr);
        size = 0;
    }
};

void list_modules()
{
    HMODULE all[kMaxModules];
    DWORD bytes = 0;
    module_count = 0;
    if (EnumProcessModules(GetCurrentProcess(), all, sizeof(all), &bytes) == 0)
        return;
    const int count = std::min<int>(kMaxModules, static_cast<int>(bytes / sizeof(HMODULE)));
    for (int i = 0; i < count; ++i) // the program itself comes first
    {
        MODULEINFO info{};
        Module &module = modules[module_count];
        if (GetModuleInformation(GetCurrentProcess(), all[i], &info, sizeof(info)) == 0)
            continue;
        if (GetModuleBaseNameA(GetCurrentProcess(), all[i], module.name, sizeof(module.name)) == 0)
            std::memcpy(module.name, "?", 2);
        module.first = reinterpret_cast<std::uintptr_t>(info.lpBaseOfDll);
        module.last = module.first + info.SizeOfImage;
        ++module_count;
    }
}

void record_crash(DWORD cause, std::uintptr_t address, const CONTEXT &r)
{
    static std::atomic<int> state{0}; // 1 writing, 2 done
    int expected = 0;
    const HANDLE file = crash_file.load();
    if (file == INVALID_HANDLE_VALUE || !state.compare_exchange_strong(expected, 1))
    {
        // Two threads can die of the same damage: let the first one finish.
        for (int i = 0; i < 50 && state.load() == 1; ++i)
            Sleep(10);
        return;
    }
    const DWORD self = GetCurrentThreadId();
    const ThreadSlot *slot = nullptr;
    for (const ThreadSlot &candidate : threads)
        if (candidate.name.load(std::memory_order_acquire) != nullptr && candidate.thread == self)
            slot = &candidate;
    const char *const role = slot != nullptr ? slot->name.load() : nullptr;

    // Not on the stack: after a stack overflow there is little of it left.
    static Record record;
    record.add("[ytv] CRASH code=").hex(cause).add(" address=").hex(address);
    record.add(" thread=").add(role != nullptr ? role : "unnamed").add(" at ").code(r.Rip);
    record.add(" image=").hex(module_count > 0 ? modules[0].first : 0).add("\r\n");
    record.add("[ytv] CRASH rsp=").hex(r.Rsp).add(" rbp=").hex(r.Rbp);
    if (slot != nullptr)
        record.add(" stack=").hex(slot->low).add("..").hex(slot->high);
    const struct
    {
        const char *name;
        DWORD64 value;
    } registers[] = {{" rax=", r.Rax}, {" rbx=", r.Rbx}, {" rcx=", r.Rcx}, {" rdx=", r.Rdx},
                     {" rsi=", r.Rsi}, {" rdi=", r.Rdi}, {" r8=", r.R8},   {" r9=", r.R9},
                     {" r10=", r.R10}, {" r11=", r.R11}, {" r12=", r.R12}, {" r13=", r.R13},
                     {" r14=", r.R14}, {" r15=", r.R15}};
    for (const auto &each : registers)
        record.add(each.name).hex(each.value);
    record.add("\r\n");
    // Written before the stack is looked at: that could fault itself.
    record.flush(file);

    // Every word on the stack that points into the code, the newest first; some are left over
    // from earlier calls.
    const auto *stack = reinterpret_cast<const NT_TIB *>(NtCurrentTeb());
    const auto high = reinterpret_cast<std::uintptr_t>(stack->StackBase);
    const auto low = reinterpret_cast<std::uintptr_t>(stack->StackLimit);
    if (r.Rsp >= low && r.Rsp < high && module_count > 0)
    {
        record.add("[ytv] CRASH returns");
        const std::uintptr_t end = std::min<std::uintptr_t>(high, r.Rsp + 16384);
        int found = 0;
        for (std::uintptr_t at = (r.Rsp + 7) & ~std::uintptr_t{7}; at + 8 <= end && found < 32;
             at += 8)
        {
            const std::uintptr_t word = *reinterpret_cast<const volatile std::uintptr_t *>(at);
            for (int i = 0; i < module_count; ++i)
                if (word > modules[i].first && word < modules[i].last)
                {
                    record.add(" ").code(word);
                    ++found;
                    break;
                }
        }
        record.add("\r\n");
        record.flush(file);
    }
    (void)FlushFileBuffers(file);
    state.store(2);
}

// Ends the program here: going on to Windows' own error report would write a dump of the
// memory and offer to send it away.
LONG WINAPI on_exception(EXCEPTION_POINTERS *info)
{
    const EXCEPTION_RECORD &e = *info->ExceptionRecord;
    const bool access = (e.ExceptionCode == EXCEPTION_ACCESS_VIOLATION ||
                         e.ExceptionCode == EXCEPTION_IN_PAGE_ERROR) &&
                        e.NumberParameters >= 2;
    record_crash(e.ExceptionCode,
                 access ? e.ExceptionInformation[1]
                        : reinterpret_cast<std::uintptr_t>(e.ExceptionAddress),
                 *info->ContextRecord);
    TerminateProcess(GetCurrentProcess(), e.ExceptionCode);
    return EXCEPTION_EXECUTE_HANDLER;
}

void on_abort(int)
{
    CONTEXT context;
    RtlCaptureContext(&context);
    record_crash(kAbort, 0, context);
    TerminateProcess(GetCurrentProcess(), kAbort);
}
} // namespace

int enter_thread(const char *name, bool)
{
    int index = 0;
    while (index < kMaxThreads && threads[index].taken.exchange(true))
        ++index;
    if (index == kMaxThreads)
        return -1; // the record then says "unnamed"
    ThreadSlot &slot = threads[index];
    slot.thread = GetCurrentThreadId();
    ULONG_PTR low = 0, high = 0;
    GetCurrentThreadStackLimits(&low, &high);
    slot.low = low;
    slot.high = high;
    // Room for the handler when the stack runs out.
    ULONG reserve = 32 * 1024;
    (void)SetThreadStackGuarantee(&reserve);
    slot.name.store(name, std::memory_order_release);
    return index;
}

void leave_thread(int index)
{
    if (index < 0)
        return;
    threads[index].name.store(nullptr);
    threads[index].taken.store(false);
}

void catch_crashes(int file)
{
    list_modules();
    crash_file.store(reinterpret_cast<HANDLE>(_get_osfhandle(file)));
    previous_filter = SetUnhandledExceptionFilter(on_exception);
    previous_abort = std::signal(SIGABRT, on_abort);
}

void release_crashes()
{
    (void)SetUnhandledExceptionFilter(previous_filter);
    (void)std::signal(SIGABRT, previous_abort);
    crash_file.store(INVALID_HANDLE_VALUE);
}
} // namespace yt::log
#endif
