// GoldenNote - Thread-safe PS4 heap allocator over sceLibcMspace (avoids musl's 2.5 GiB bug).
// Copyright (C) 2026 GoldenNote contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// The heap must stay out of the memory that Piglet needs. A title like ours has about 255 MiB
// of flexible memory, where Piglet keeps textures, and 768 MiB of direct memory for the rest of
// its buffers. The heap therefore comes from the system's flexible memory, a pool of its own,
// else from the direct memory. That titles like ours may use that pool is known from the PS4
// port of Ship of Harkinian (docs/TECHNICAL.md there). No code of its heap is used here: that
// part of the port has no licence of its own.

#include "heap_ps4.hpp"

#include "kernel_ps4.hpp"

#include <atomic>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <errno.h>
#include <iterator>

extern "C"
{
    int sceKernelUsleep(unsigned int microseconds);
    void *sceLibcMspaceCreate(const char *name, void *base, std::size_t capacity, int flag);
    void *sceLibcMspaceMalloc(void *msp, std::size_t size);
    void *sceLibcMspaceCalloc(void *msp, std::size_t nelem, std::size_t size);
    void *sceLibcMspaceRealloc(void *msp, void *ptr, std::size_t size);
    void *sceLibcMspaceMemalign(void *msp, std::size_t boundary, std::size_t size);
    int sceLibcMspaceFree(void *msp, void *ptr);
}

namespace
{

// 0 = uninitialized, 1 = initializing, 2 = ready (or failed).
std::atomic<int> g_init_state{0};
void *g_mspace = nullptr;
constinit hui::ps4::HeapReport g_report; // written once, before the state is 2
std::atomic<std::uint64_t> g_oom_count{0};

void note_oom()
{
    if (g_oom_count.fetch_add(1, std::memory_order_relaxed) == 0)
        ps4_debug_out(0, "[PS4] WARNING: GoldenNoteHeap out of memory\n");
}

constexpr std::size_t kMiB = std::size_t{1024} * 1024;
constexpr std::int32_t kReadWrite = 3;
constexpr std::int32_t kFixed = 0x10;
constexpr std::size_t kPage = 0x4000;
constexpr std::size_t kDirectAlignment = 2 * kMiB;

void *map_system(std::size_t size, std::int32_t *error)
{
    void *address = nullptr;
    *error = ps4_reserve_range(&address, size, 0, kPage);
    if (*error != 0 || address == nullptr)
        return nullptr;
    void *const reserved = address;
    *error = ps4_map_system_flexible(&address, size, kReadWrite, kFixed, "GoldenNoteHeap");
    if (*error == 0)
        return address;
    (void)ps4_unmap(reserved, size);
    return nullptr;
}

void *map_direct(std::size_t size, std::int32_t *error)
{
    // The last part only, or not at all: in the middle it would cut Piglet's block in two.
    const auto end = static_cast<std::int64_t>(ps4_direct_memory_size());
    const std::int64_t begin = end - static_cast<std::int64_t>(size);
    std::int64_t physical = 0;
    *error = ps4_allocate_direct(begin, end, size, kDirectAlignment, 0, &physical);
    if (*error != 0)
        return nullptr;
    void *address = nullptr;
    *error = ps4_map_direct(&address, size, kReadWrite, 0, physical, kDirectAlignment);
    if (*error != 0)
        (void)ps4_release_direct(physical, size);
    return *error == 0 ? address : nullptr;
}

void *map_flexible(std::size_t size, std::int32_t *error)
{
    void *address = nullptr;
    *error = ps4_map_flexible(&address, size, kReadWrite, 0, "GoldenNoteHeap");
    return *error == 0 ? address : nullptr;
}

// No allocation and no log in here: both need the heap.
void create_heap()
{
    using hui::ps4::HeapKind;
    static constexpr struct
    {
        HeapKind kind;
        std::size_t mib;
    } kTries[] = {
        {HeapKind::system, 256}, {HeapKind::system, 192},   {HeapKind::direct, 256},
        {HeapKind::direct, 192}, {HeapKind::flexible, 128}, {HeapKind::flexible, 96},
    };
    static_assert(std::size(kTries) == hui::ps4::HeapReport::kMaxTries);
    for (const auto &attempt : kTries)
    {
        const std::size_t size = attempt.mib * kMiB;
        std::int32_t error = 0;
        void *const memory = attempt.kind == HeapKind::system   ? map_system(size, &error)
                             : attempt.kind == HeapKind::direct ? map_direct(size, &error)
                                                                : map_flexible(size, &error);
        g_report.tries[g_report.count++] = {attempt.kind, size, error};
        if (memory == nullptr)
            continue;
        g_mspace = sceLibcMspaceCreate("GoldenNoteHeap", memory, size, 0);
        if (g_mspace == nullptr)
            continue;
        g_report.kind = attempt.kind;
        g_report.capacity = size;
        return;
    }
}

void *ensure_mspace()
{
    if (g_init_state.load(std::memory_order_acquire) == 2)
        return g_mspace;

    int expected = 0;
    if (g_init_state.compare_exchange_strong(expected, 1, std::memory_order_acq_rel))
    {
        create_heap();
        if (g_mspace == nullptr)
            ps4_debug_out(0, "[PS4] FATAL: failed to create GoldenNoteHeap mspace\n");
        g_init_state.store(2, std::memory_order_release);
        return g_mspace;
    }

    // Another thread is initializing the mspace; wait without calling pthread_mutex (which
    // could recurse into malloc).
    while (g_init_state.load(std::memory_order_acquire) != 2)
        sceKernelUsleep(100);
    return g_mspace;
}

} // namespace

namespace hui::ps4
{

const HeapReport &heap_report()
{
    (void)ensure_mspace();
    return g_report;
}

std::size_t heap_capacity_bytes()
{
    return heap_report().capacity;
}

const char *heap_kind_name(HeapKind kind)
{
    switch (kind)
    {
    case HeapKind::system:
        return "system flexible memory";
    case HeapKind::direct:
        return "direct memory";
    case HeapKind::flexible:
        return "flexible memory, which Piglet needs";
    case HeapKind::none:
    default:
        return "nowhere";
    }
}

std::uint64_t heap_oom_count()
{
    return g_oom_count.load(std::memory_order_relaxed);
}

void *heap_space()
{
    return ensure_mspace();
}

} // namespace hui::ps4

extern "C"
{

    void *malloc(std::size_t size)
    {
        void *msp = ensure_mspace();
        if (msp == nullptr)
            return nullptr;
        void *p = sceLibcMspaceMalloc(msp, size == 0 ? 1 : size);
        if (p == nullptr)
        {
            note_oom();
            errno = ENOMEM;
        }
        return p;
    }

    void free(void *ptr)
    {
        if (ptr == nullptr || g_mspace == nullptr)
            return;
        sceLibcMspaceFree(g_mspace, ptr);
    }

    void *calloc(std::size_t nmemb, std::size_t size)
    {
        void *msp = ensure_mspace();
        if (msp == nullptr)
            return nullptr;
        void *p = sceLibcMspaceCalloc(msp, nmemb == 0 ? 1 : nmemb, size == 0 ? 1 : size);
        if (p == nullptr)
        {
            note_oom();
            errno = ENOMEM;
        }
        return p;
    }

    void *realloc(void *ptr, std::size_t size)
    {
        if (ptr == nullptr)
            return malloc(size);
        if (size == 0)
        {
            free(ptr);
            return nullptr;
        }
        void *msp = ensure_mspace();
        if (msp == nullptr)
            return nullptr;
        void *p = sceLibcMspaceRealloc(msp, ptr, size);
        if (p == nullptr)
        {
            note_oom();
            errno = ENOMEM;
        }
        return p;
    }

    void *memalign(std::size_t alignment, std::size_t size)
    {
        void *msp = ensure_mspace();
        if (msp == nullptr)
            return nullptr;
        void *p = sceLibcMspaceMemalign(msp, alignment, size == 0 ? 1 : size);
        if (p == nullptr)
        {
            note_oom();
            errno = ENOMEM;
        }
        return p;
    }

    int posix_memalign(void **memptr, std::size_t alignment, std::size_t size)
    {
        if (memptr == nullptr || alignment < sizeof(void *) || (alignment & (alignment - 1)) != 0)
            return EINVAL;
        void *p = memalign(alignment, size);
        if (p == nullptr)
            return ENOMEM;
        *memptr = p;
        return 0;
    }

    void *aligned_alloc(std::size_t alignment, std::size_t size)
    {
        return memalign(alignment, size);
    }

    std::size_t malloc_usable_size(void *ptr)
    {
        // Override musl's malloc_usable_size so nothing reads musl's chunk header from an
        // sceLibcMspace allocation. OpenOrbis' libSceLibcInternal stub does not export
        // sceLibcMspaceMallocUsableSize, so returning 0 is the safe conservative answer.
        (void)ptr;
        return 0;
    }

} // extern "C"
