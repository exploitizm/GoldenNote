// GoldenNote - The few declarations of libkernel that the PS4 start-up code needs, for the PC.
// Copyright (C) 2026 GoldenNote contributors
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

#include <cstddef>
#include <cstdint>

using OrbisKernelModule = std::int32_t;

struct OrbisKernelModuleSegmentInfo
{
    void *address;
    std::uint32_t size;
    std::int32_t prot;
};

struct OrbisKernelModuleInfo
{
    std::size_t size;
    char name[256];
    OrbisKernelModuleSegmentInfo segmentInfo[4];
    std::uint32_t segmentCount;
    std::uint8_t fingerprint[20];
};

constexpr int NotificationRequest = 0;

struct OrbisNotificationRequest
{
    std::int32_t type;
    std::int32_t targetId;
    unsigned char useIconImageUri;
    char message[1024];
    char iconUri[1024];
};

extern "C"
{
    const char *sceKernelGetFsSandboxRandomWord();
    std::int32_t sceKernelGetModuleList(OrbisKernelModule *handles, std::size_t size,
                                        std::size_t *count);
    std::int32_t sceKernelGetModuleInfo(OrbisKernelModule handle, OrbisKernelModuleInfo *info);
    std::int32_t sceKernelDlsym(std::int32_t handle, const char *name, void **address);
    std::int32_t sceKernelSendNotificationRequest(std::int32_t device,
                                                  OrbisNotificationRequest *request,
                                                  std::size_t size, std::int32_t blocking);
    std::int32_t sceKernelStopUnloadModule(OrbisKernelModule handle, std::size_t arguments,
                                           const void *argument, std::uint32_t flags, void *options,
                                           std::int32_t *result);
}
