/*
 * ps5-native-app-boilerplate - Minimal target C++ allocation runtime.
 * Copyright (C) 2026 BlackBearReloaded
 * SPDX-License-Identifier: GPL-3.0-or-later
 *
 * Bridges standard C++ allocation operators to the clean-room libc module
 * without introducing exceptions, RTTI, or the complete libc++ runtime.
 */

#include <cstddef>
#include <cstdio>
#include <new>
#include <unistd.h>

extern "C"
{
    void *malloc(std::size_t size);
    void free(void *address);
    int posix_memalign(void **address, std::size_t alignment, std::size_t size);
    void hui_heap_stats(std::size_t *live, std::size_t *peak, std::size_t *blocks,
                        std::size_t *failures) __attribute__((weak));
}

namespace
{
[[nodiscard]] void *allocate(std::size_t size) noexcept
{
    return malloc(size == 0 ? 1 : size);
}

[[nodiscard]] void *allocate_aligned(std::size_t size, std::size_t alignment) noexcept
{
    void *address = nullptr;
    if (alignment < sizeof(void *))
        alignment = sizeof(void *);
    if ((alignment & (alignment - 1)) != 0)
        return nullptr;
    return posix_memalign(&address, alignment, size == 0 ? 1 : size) == 0 ? address : nullptr;
}

[[noreturn]] void allocation_failure(std::size_t size) noexcept
{
    std::size_t live = 0, peak = 0, blocks = 0, failures = 0;
    if (hui_heap_stats != nullptr)
        hui_heap_stats(&live, &peak, &blocks, &failures);
    char message[256];
    const int length = std::snprintf(
        message, sizeof(message),
        "[HUI] allocation failed: requested=%zu live=%zu peak=%zu blocks=%zu failures=%zu\n", size,
        live, peak, blocks, failures);
    if (length > 0)
        (void)write(STDERR_FILENO, message,
                    static_cast<std::size_t>(length) < sizeof(message)
                        ? static_cast<std::size_t>(length)
                        : sizeof(message) - 1);
    __builtin_trap();
}
} // namespace

extern "C" __attribute__((noinline, visibility("hidden"))) bool
ps5ObserveOwnedAllocation(const void *address) noexcept
{
    __asm__ volatile("" : : "r"(address) : "memory");
    return address != nullptr;
}

void *operator new(std::size_t size)
{
    if (void *address = allocate(size))
        return address;
    allocation_failure(size);
}

void *operator new[](std::size_t size)
{
    return ::operator new(size);
}

void *operator new(std::size_t size, const std::nothrow_t &) noexcept
{
    return allocate(size);
}

void *operator new[](std::size_t size, const std::nothrow_t &) noexcept
{
    return allocate(size);
}

void *operator new(std::size_t size, std::align_val_t alignment)
{
    if (void *address = allocate_aligned(size, static_cast<std::size_t>(alignment)))
        return address;
    allocation_failure(size);
}

void *operator new[](std::size_t size, std::align_val_t alignment)
{
    return ::operator new(size, alignment);
}

void *operator new(std::size_t size, std::align_val_t alignment, const std::nothrow_t &) noexcept
{
    return allocate_aligned(size, static_cast<std::size_t>(alignment));
}

void *operator new[](std::size_t size, std::align_val_t alignment, const std::nothrow_t &) noexcept
{
    return allocate_aligned(size, static_cast<std::size_t>(alignment));
}

void operator delete(void *address) noexcept
{
    free(address);
}

void operator delete[](void *address) noexcept
{
    free(address);
}

void operator delete(void *address, std::size_t) noexcept
{
    free(address);
}

void operator delete[](void *address, std::size_t) noexcept
{
    free(address);
}

void operator delete(void *address, std::align_val_t) noexcept
{
    free(address);
}

void operator delete[](void *address, std::align_val_t) noexcept
{
    free(address);
}

void operator delete(void *address, std::size_t, std::align_val_t) noexcept
{
    free(address);
}

void operator delete[](void *address, std::size_t, std::align_val_t) noexcept
{
    free(address);
}

void operator delete(void *address, const std::nothrow_t &) noexcept
{
    free(address);
}

void operator delete[](void *address, const std::nothrow_t &) noexcept
{
    free(address);
}

void operator delete(void *address, std::align_val_t, const std::nothrow_t &) noexcept
{
    free(address);
}

void operator delete[](void *address, std::align_val_t, const std::nothrow_t &) noexcept
{
    free(address);
}
