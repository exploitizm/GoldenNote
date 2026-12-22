// youtube-tv - The app's own log file.
// Copyright (C) 2026 BlackBearReloaded
// SPDX-License-Identifier: GPL-3.0-or-later
//
// On the console the standard streams are hard to reach, so the app keeps its
// own line log in the title's storage (/download0/hui/dev/yt.log), which a PC
// can read over FTP as
// /mnt/sandbox/PPSA99361_000/download0/hui/dev/yt.log while the app runs.
// Every stage of a video request writes one line, and the last lines stay in
// memory so the player screen can show them: a failure has to be visible on
// the television, not only in a file.
//
// The crash record: a fatal signal writes its number, the address, the thread's
// role, the registers and the likely return addresses to the same file, then
// puts the previous handler back and returns, so that the instruction faults
// again and the system (or a sanitizer) reports it as if we had not been there.
// Only numbers and the role names are written, never memory contents. "+0x..."
// is relative to the image; with the ELF file of the same build:
//
//   console:  llvm-symbolizer-18 -Cfpie build/llvm-pie.elf 0x1234 0x5678
//   PC:       llvm-symbolizer-18 -Cfpie build/pc/GoldenNote 0x1234
//   Windows:  pc/windows/crash.cpp has the same record, and how to read it

#include "yt/log.hpp"

#include <pthread.h>
#include <time.h>
#include <unistd.h>
#if !defined(_WIN32)
#include <signal.h>
#include <sys/ucontext.h>
#endif
#ifdef __FreeBSD__
#include <pthread_np.h>
#endif
#if defined(__PS4__)
// OpenOrbis' <pthread.h> shows it with _GNU_SOURCE only.
extern "C" int pthread_attr_get_np(pthread_t thread, pthread_attr_t *attributes);
#include "../../ps4/crash_context.hpp"
#endif

#include <algorithm>
#include <atomic>
#include <cerrno>
#include <chrono>
#include <cstdint>
#include <cstring>
#include <cstdarg>
#include <cstdio>
#include <mutex>
#include <string>
#include <vector>

namespace yt::log
{
#if !defined(_WIN32)
// GCC 16 gives these linker symbols internal names inside an anonymous namespace.
// The image's first byte and the end of its code, from the linker.
extern "C" __attribute__((visibility("hidden"))) const char __executable_start[];
#ifdef __FreeBSD__
extern "C" __attribute__((visibility("hidden"))) const char __eh_frame_hdr_start[];
#else
extern "C" const char etext[];
#endif
#endif

namespace
{

const auto started = std::chrono::steady_clock::now();

// A diagnosis file, not a data store: past this size the next open starts a new
// one. The old one is kept once: a crash is fetched after the next start.
constexpr long kMaxBytes = 256 * 1024;
// Lines kept in memory for the on-screen tail.
constexpr std::size_t kRecent = 16;

std::mutex &mutex()
{
    static std::mutex instance;
    return instance;
}

std::FILE *&file()
{
    static std::FILE *instance = nullptr;
    return instance;
}

std::string &log_path()
{
    static std::string instance;
    return instance;
}

std::vector<std::string> &recent_lines()
{
    static std::vector<std::string> instance;
    return instance;
}

#if !defined(_WIN32)
// ---- crash record ------------------------------------------------------------

#ifdef __FreeBSD__
const char *const kCodeEnd = __eh_frame_hdr_start; // tooling/native/ps5-pie.ld
#else
const char *const kCodeEnd = etext;
#endif

constexpr int kFatalSignals[] = {SIGSEGV, SIGBUS, SIGILL, SIGFPE, SIGABRT};
constexpr int kFatalCount = 5;
constexpr int kMaxThreads = 16;
constexpr std::size_t kSignalStack = 32 * 1024;

struct ThreadSlot
{
    std::atomic<bool> taken{false};
    std::atomic<const char *> name{nullptr}; // null until the rest is filled in
    pthread_t thread{};
    std::uintptr_t low = 0, high = 0; // the stack
    stack_t previous{};
    bool own_signal_stack = false;
    std::size_t painted = 0;
};

ThreadSlot threads[kMaxThreads];
// A thread that ran out of stack has nowhere else to run the handler.
alignas(16) char signal_stacks[kMaxThreads][kSignalStack];
struct sigaction previous_actions[kFatalCount];
std::atomic<int> crash_file{-1};
int frame_slot = -1; // the thread that opened the log

#if PREVIEW_STRESS || STACK_METER
constexpr std::uint64_t kPaint = 0xA5C35A3CA5C35A3Cull;

// Fills the stack that is still unused; what is gone at the end was used.
__attribute__((noinline, no_sanitize("address", "thread"))) std::size_t
paint_stack(std::uintptr_t low)
{
    volatile char here = 0;
    const std::uintptr_t stop = reinterpret_cast<std::uintptr_t>(&here) - 4096;
    for (std::uintptr_t at = low; at + 8 <= stop; at += 8)
        *reinterpret_cast<volatile std::uint64_t *>(at) = kPaint;
    return stop > low ? stop - low : 0;
}

__attribute__((noinline, no_sanitize("address", "thread"))) std::size_t
unused_stack(std::uintptr_t low, std::size_t painted)
{
    std::size_t clean = 0;
    while (clean + 8 <= painted &&
           *reinterpret_cast<volatile std::uint64_t *>(low + clean) == kPaint)
        clean += 8;
    return clean;
}
#endif

int enter_thread(const char *name, bool measure)
{
    int index = 0;
    while (index < kMaxThreads && threads[index].taken.exchange(true))
        ++index;
    if (index == kMaxThreads)
        return -1; // the record then says "unnamed"
    ThreadSlot &slot = threads[index];
    slot.thread = pthread_self();
    slot.low = slot.high = 0;
    slot.painted = 0;
    pthread_attr_t attributes;
#if defined(__FreeBSD__) || defined(__PS4__)
    const bool known = pthread_attr_init(&attributes) == 0;
    const bool read = known && pthread_attr_get_np(slot.thread, &attributes) == 0;
#else
    const bool known = pthread_getattr_np(slot.thread, &attributes) == 0;
    const bool read = known;
#endif
    void *base = nullptr;
    std::size_t size = 0;
    if (read && pthread_attr_getstack(&attributes, &base, &size) == 0 && base != nullptr)
    {
        slot.low = reinterpret_cast<std::uintptr_t>(base);
        slot.high = slot.low + size;
    }
    if (known)
        pthread_attr_destroy(&attributes);

    // Someone else's signal stack (a sanitizer's) stays.
    slot.own_signal_stack = false;
    if (sigaltstack(nullptr, &slot.previous) == 0 && (slot.previous.ss_flags & SS_DISABLE) != 0)
    {
        stack_t stack{};
        stack.ss_sp = signal_stacks[index];
        stack.ss_size = kSignalStack;
        slot.own_signal_stack = sigaltstack(&stack, nullptr) == 0;
    }
#if PREVIEW_STRESS || STACK_METER
    if (measure && slot.low != 0)
        slot.painted = paint_stack(slot.low);
#else
    (void)measure;
#endif
    slot.name.store(name, std::memory_order_release);
    return index;
}

void leave_thread(int index)
{
    if (index < 0)
        return;
    ThreadSlot &slot = threads[index];
#if PREVIEW_STRESS || STACK_METER
    if (slot.painted != 0)
        line("stack: %s used %zu of %zu KB", slot.name.load(),
             (slot.high - slot.low - unused_stack(slot.low, slot.painted)) / 1024,
             (slot.high - slot.low) / 1024);
#endif
    slot.name.store(nullptr);
    if (slot.own_signal_stack)
    {
        stack_t off{};
        off.ss_flags = SS_DISABLE;
        off.ss_size = kSignalStack;
        (void)sigaltstack(&off, nullptr);
    }
    slot.taken.store(false);
}

// Text built without the C library: nothing here may lock or allocate.
struct Record
{
    char text[1536];
    std::size_t size = 0;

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
    // A code address as "+offset", anything else as it is.
    Record &code(std::uintptr_t address)
    {
        const auto first = reinterpret_cast<std::uintptr_t>(__executable_start);
        if (address >= first && address < reinterpret_cast<std::uintptr_t>(kCodeEnd))
            return add("+").hex(address - first);
        return hex(address);
    }
    void flush(int file)
    {
        std::size_t done = 0;
        while (done < size)
        {
            const ssize_t written = ::write(file, text + done, size - done);
            if (written <= 0)
                break;
            done += static_cast<std::size_t>(written);
        }
        size = 0;
    }
};

struct Registers
{
    std::uintptr_t ip = 0, sp = 0, bp = 0;
    // rax rbx rcx rdx rsi rdi r8..r15
    std::uintptr_t general[14] = {};
};
constexpr const char *kRegisterNames[14] = {
    " rax=", " rbx=", " rcx=", " rdx=", " rsi=", " rdi=", " r8=",
    " r9=",  " r10=", " r11=", " r12=", " r13=", " r14=", " r15="};

Registers read_registers(const void *context, const ThreadSlot *slot)
{
    Registers out;
#ifdef __FreeBSD__
    // The SDK's header puts the machine context right after the signal mask
    // (0x10); the PS4's kernel had 0x30 more bytes there. Take the place whose
    // stack pointer belongs to this thread.
    const auto *bytes = static_cast<const char *>(context);
    const mcontext_t *machine = reinterpret_cast<const mcontext_t *>(bytes + 0x40);
    for (const std::size_t offset : {0x40u, 0x10u})
    {
        const auto *candidate = reinterpret_cast<const mcontext_t *>(bytes + offset);
        const auto sp = static_cast<std::uintptr_t>(candidate->mc_rsp);
        if (slot != nullptr && sp + 65536 >= slot->low && sp <= slot->high)
        {
            machine = candidate;
            break;
        }
    }
    const mcontext_t &m = *machine;
    const __register_t all[] = {m.mc_rax, m.mc_rbx, m.mc_rcx, m.mc_rdx, m.mc_rsi,
                                m.mc_rdi, m.mc_r8,  m.mc_r9,  m.mc_r10, m.mc_r11,
                                m.mc_r12, m.mc_r13, m.mc_r14, m.mc_r15};
    out.ip = static_cast<std::uintptr_t>(m.mc_rip);
    out.sp = static_cast<std::uintptr_t>(m.mc_rsp);
    out.bp = static_cast<std::uintptr_t>(m.mc_rbp);
#elif defined(__PS4__)
    const hui::ps4::CrashRegisters cr = hui::ps4::read_freebsd_ucontext(
        context, slot != nullptr ? slot->low : 0, slot != nullptr ? slot->high : 0);
    const std::uintptr_t *const all = cr.general;
    out.ip = cr.ip;
    out.sp = cr.sp;
    out.bp = cr.bp;
#else
    (void)slot;
    if (context == nullptr)
        return out;
    const greg_t *g = static_cast<const ucontext_t *>(context)->uc_mcontext.gregs;
    const greg_t all[] = {g[REG_RAX], g[REG_RBX], g[REG_RCX], g[REG_RDX], g[REG_RSI],
                          g[REG_RDI], g[REG_R8],  g[REG_R9],  g[REG_R10], g[REG_R11],
                          g[REG_R12], g[REG_R13], g[REG_R14], g[REG_R15]};
    out.ip = static_cast<std::uintptr_t>(g[REG_RIP]);
    out.sp = static_cast<std::uintptr_t>(g[REG_RSP]);
    out.bp = static_cast<std::uintptr_t>(g[REG_RBP]);
#endif
    for (int i = 0; i < 14; ++i)
        out.general[i] = static_cast<std::uintptr_t>(all[i]);
    return out;
}

__attribute__((no_sanitize("address", "thread", "undefined"))) void
write_crash_record(int file, int number, const siginfo_t *info, const Registers &r,
                   const ThreadSlot *slot, const char *role)
{
    Record record;
    record.add("[ytv] CRASH signal=").hex(static_cast<std::uintptr_t>(number));
    // A legacy 3-arg BSD handler receives (signal, code, context), where the second argument is
    // a small trap code (e.g. 1) rather than a siginfo_t*. Never dereference a low integer.
    const auto info_bits = reinterpret_cast<std::uintptr_t>(info);
    if (info_bits >= 0x10000u)
        record.add(" address=").hex(reinterpret_cast<std::uintptr_t>(info->si_addr));
    else
        record.add(" code=").hex(info_bits);
    record.add(" thread=").add(role != nullptr ? role : "unnamed");
    record.add(" at ").code(r.ip);
    record.add(" image=").hex(reinterpret_cast<std::uintptr_t>(__executable_start)).add("\n");
    record.add("[ytv] CRASH rsp=").hex(r.sp).add(" rbp=").hex(r.bp);
    if (slot != nullptr)
        record.add(" stack=").hex(slot->low).add("..").hex(slot->high);
    for (int i = 0; i < 14; ++i)
        record.add(kRegisterNames[i]).hex(r.general[i]);
    record.add("\n");
    // Written before the stack is looked at: that could fault itself.
    record.flush(file);

    // The build has no frame pointers everywhere, so every word on the stack
    // that points into the code is listed, the newest first. Some are left over
    // from earlier calls. The code itself is not readable on the console.
    if (slot != nullptr && r.sp >= slot->low && r.sp < slot->high)
    {
        record.add("[ytv] CRASH returns");
        const auto first = reinterpret_cast<std::uintptr_t>(__executable_start);
        const auto last = reinterpret_cast<std::uintptr_t>(kCodeEnd);
        const std::uintptr_t end = std::min<std::uintptr_t>(slot->high, r.sp + 16384);
        int found = 0;
        for (std::uintptr_t at = (r.sp + 7) & ~std::uintptr_t{7}; at + 8 <= end && found < 32;
             at += 8)
        {
            const std::uintptr_t word = *reinterpret_cast<const volatile std::uintptr_t *>(at);
            if (word <= first || word >= last)
                continue;
            record.add(" ").code(word);
            ++found;
        }
        record.add("\n");
        record.flush(file);
    }
}

__attribute__((no_sanitize("address", "thread", "undefined"))) void
on_fatal(int number, siginfo_t *info, void *context)
{
    const int saved_errno = errno;
    for (int i = 0; i < kFatalCount; ++i)
        if (kFatalSignals[i] == number)
            (void)sigaction(number, &previous_actions[i], nullptr);

    static std::atomic<int> state{0}; // 1 writing, 2 done
    int expected = 0;
    const int file = crash_file.load();
    if (file < 0 || !state.compare_exchange_strong(expected, 1))
    {
        // Two threads can die of the same damage: let the first one finish.
        for (int i = 0; i < 50 && state.load() == 1; ++i)
        {
            const timespec pause{0, 10'000'000};
            (void)nanosleep(&pause, nullptr);
        }
        errno = saved_errno;
        return;
    }

    const ThreadSlot *slot = nullptr;
    for (const ThreadSlot &candidate : threads)
        if (candidate.name.load(std::memory_order_acquire) != nullptr &&
            pthread_equal(candidate.thread, pthread_self()) != 0)
            slot = &candidate;
    const char *const role = slot != nullptr ? slot->name.load() : nullptr;
    const Registers r = context != nullptr ? read_registers(context, slot) : Registers{};
    write_crash_record(file, number, info, r, slot, role);
    state.store(2);
    errno = saved_errno;
}

void catch_crashes(int file)
{
    crash_file.store(file);
    struct sigaction action
    {
    };
#if defined(__PS4__)
    action.__sa_handler.__sa_sigaction = on_fatal;
    action.sa_flags = SA_SIGINFO | SA_ONSTACK;
#else
    action.sa_sigaction = on_fatal;
    action.sa_flags = SA_SIGINFO | SA_ONSTACK;
#endif
    sigemptyset(&action.sa_mask);
    for (int i = 0; i < kFatalCount; ++i)
        (void)sigaction(kFatalSignals[i], &action, &previous_actions[i]);
}

void release_crashes()
{
    for (int i = 0; i < kFatalCount; ++i)
        (void)sigaction(kFatalSignals[i], &previous_actions[i], nullptr);
    crash_file.store(-1);
}
#else
int frame_slot = -1;
#endif

} // namespace

#if defined(_WIN32)
// pc/windows/crash.cpp
int enter_thread(const char *name, bool measure);
void leave_thread(int index);
void catch_crashes(int file);
void release_crashes();
#endif

ThreadRole::ThreadRole(const char *name, bool measure) : slot_(enter_thread(name, measure))
{
}

ThreadRole::~ThreadRole()
{
    leave_thread(slot_);
}

long long milliseconds()
{
    return std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() -
                                                                 started)
        .count();
}

void open(const char *path)
{
    if (path == nullptr || path[0] == '\0')
        return;
    std::lock_guard<std::mutex> lock(mutex());
    if (file() != nullptr)
        return;

    long size = 0;
    if (std::FILE *existing = std::fopen(path, "rb"))
    {
        std::fseek(existing, 0, SEEK_END);
        size = std::ftell(existing);
        std::fclose(existing);
    }
    if (size > kMaxBytes)
    {
        const std::string previous = std::string(path) + ".prev";
        std::remove(previous.c_str());
        if (std::rename(path, previous.c_str()) != 0)
            std::remove(path);
    }
    file() = std::fopen(path, "a");
    if (file() == nullptr)
        return;
    log_path() = path;
    frame_slot = enter_thread("frame", false);
    catch_crashes(fileno(file()));
}

void dump(const char *name, const std::string &body)
{
    std::string target;
    {
        std::lock_guard<std::mutex> lock(mutex());
        if (file() == nullptr || name == nullptr)
            return;
        const std::size_t slash = log_path().rfind('/');
        target = log_path().substr(0, slash == std::string::npos ? 0 : slash + 1) + name;
    }
    if (std::FILE *out = std::fopen(target.c_str(), "wb"))
    {
        std::fwrite(body.data(), 1, body.size(), out);
        std::fclose(out);
    }
}

void close()
{
    std::lock_guard<std::mutex> lock(mutex());
    if (file() == nullptr)
        return;
    release_crashes();
    leave_thread(frame_slot);
    frame_slot = -1;
    std::fclose(file());
    file() = nullptr;
}

bool enabled()
{
    std::lock_guard<std::mutex> lock(mutex());
    return file() != nullptr;
}

void line(const char *format, ...)
{
    char text[1024];
    va_list arguments;
    va_start(arguments, format);
    std::vsnprintf(text, sizeof(text), format, arguments);
    va_end(arguments);

    // Platform diagnostics can include a truncated signed URL. Redact before
    // either destination, and keep untrusted error text on one physical line.
    for (char *p = text; *p; ++p)
        if (*p == '\n' || *p == '\r')
            *p = ' ';
    for (const char *marker : {"://", "Bearer ", "access_token", "refresh_token", "Authorization:"})
        if (char *hit = std::strstr(text, marker))
        {
            while (hit > text && hit[-1] != ' ' && hit[-1] != '=')
                --hit;
            std::snprintf(hit, sizeof(text) - (hit - text), "[redacted]");
        }

    // The tail is kept even when the file could not be opened: the player
    // screen shows it, which is the only diagnosis a television offers.
    std::lock_guard<std::mutex> lock(mutex());
    std::vector<std::string> &lines = recent_lines();
    lines.emplace_back(text);
    while (lines.size() > kRecent)
        lines.erase(lines.begin());

    if (file() == nullptr)
        return;
    std::fprintf(file(), "%lld ms [ytv] %s\n", milliseconds(), text);
    std::fflush(file()); // a crash must not lose the last line
}

std::size_t recent(std::string *lines, std::size_t max)
{
    if (lines == nullptr || max == 0)
        return 0;
    std::lock_guard<std::mutex> lock(mutex());
    const std::vector<std::string> &all = recent_lines();
    const std::size_t count = all.size() < max ? all.size() : max;
    for (std::size_t index = 0; index < count; ++index)
        lines[index] = all[all.size() - count + index];
    return count;
}

#if !defined(_WIN32)
// Host unit-test entry point: formats a crash record using the same path as on_fatal().
void write_crash_record_for_test(int fd, int number, const void *info, std::uintptr_t ip,
                                 std::uintptr_t sp, std::uintptr_t bp,
                                 const std::uintptr_t general[14], const char *role)
{
    Registers r;
    r.ip = ip;
    r.sp = sp;
    r.bp = bp;
    if (general != nullptr)
        for (int i = 0; i < 14; ++i)
            r.general[i] = general[i];
    write_crash_record(fd, number, static_cast<const siginfo_t *>(info), r, nullptr, role);
}
#endif

} // namespace yt::log
