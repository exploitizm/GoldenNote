// GoldenNote - PS4 kernel calls whose declarations in OpenOrbis' headers are missing or wrong.
// Copyright (C) 2026 GoldenNote contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// The headers declare some results as values instead of pointers, and some calls without any
// parameter. Other names in front of the same symbols keep both declarations apart.

#pragma once

#include <cstddef>
#include <cstdint>

extern "C"
{
    // prot 3: the processor reads and writes. flags 0x10: at the address given.
    std::int32_t
    ps4_map_system_flexible(void **address, std::size_t size, std::int32_t prot, std::int32_t flags,
                            const char *name) __asm__("sceKernelMapNamedSystemFlexibleMemory");
    std::int32_t ps4_map_flexible(void **address, std::size_t size, std::int32_t prot,
                                  std::int32_t flags,
                                  const char *name) __asm__("sceKernelMapNamedFlexibleMemory");
    std::int32_t ps4_reserve_range(void **address, std::size_t size, std::int32_t flags,
                                   std::size_t alignment) __asm__("sceKernelReserveVirtualRange");
    std::int32_t ps4_unmap(void *address, std::size_t size) __asm__("sceKernelMunmap");
    std::size_t ps4_direct_memory_size() __asm__("sceKernelGetDirectMemorySize");
    std::int32_t
    ps4_allocate_direct(std::int64_t from, std::int64_t to, std::size_t size, std::size_t alignment,
                        std::int32_t type,
                        std::int64_t *physical) __asm__("sceKernelAllocateDirectMemory");
    std::int32_t ps4_map_direct(void **address, std::size_t size, std::int32_t prot,
                                std::int32_t flags, std::int64_t physical,
                                std::size_t alignment) __asm__("sceKernelMapDirectMemory");
    std::int32_t ps4_release_direct(std::int64_t physical,
                                    std::size_t size) __asm__("sceKernelReleaseDirectMemory");
    // The largest free block between the two addresses.
    std::int32_t ps4_free_direct(std::int64_t from, std::int64_t to, std::size_t alignment,
                                 std::int64_t *physical,
                                 std::size_t *size) __asm__("sceKernelAvailableDirectMemorySize");
    std::int32_t
    ps4_free_flexible(std::size_t *size) __asm__("sceKernelAvailableFlexibleMemorySize");
    std::int32_t ps4_load_module(const char *path, std::size_t arguments, const void *argument,
                                 std::uint32_t flags, const void *options,
                                 std::int32_t *result) __asm__("sceKernelLoadStartModule");
    std::int32_t ps4_unload_module(std::int32_t handle, std::size_t arguments, const void *argument,
                                   std::uint32_t flags, const void *options,
                                   std::int32_t *result) __asm__("sceKernelStopUnloadModule");
    std::int32_t ps4_debug_out(std::int32_t channel,
                               const char *text) __asm__("sceKernelDebugOutText");
}
