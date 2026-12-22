// GoldenNote - The system module numbers that the PS4 start-up code needs, for the PC.
// Copyright (C) 2026 GoldenNote contributors
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

#include <cstdint>

enum OrbisSysModuleInternal : std::uint32_t
{
    ORBIS_SYSMODULE_INTERNAL_AUDIOOUT = 0x80000001,
    ORBIS_SYSMODULE_INTERNAL_AUDIOIN = 0x80000002,
    ORBIS_SYSMODULE_INTERNAL_SYSCORE = 0x80000004,
    ORBIS_SYSMODULE_INTERNAL_SYSTEM_SERVICE = 0x80000010,
    ORBIS_SYSMODULE_INTERNAL_USER_SERVICE = 0x80000011,
    ORBIS_SYSMODULE_INTERNAL_NET = 0x8000001C,
    ORBIS_SYSMODULE_INTERNAL_IPMI = 0x8000001D,
    ORBIS_SYSMODULE_INTERNAL_VIDEO_OUT = 0x80000022,
    ORBIS_SYSMODULE_INTERNAL_PAD = 0x80000024,
};

extern "C" std::uint32_t sceSysmoduleLoadModuleInternal(OrbisSysModuleInternal module);
