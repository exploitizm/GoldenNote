// GoldenNote - Which of a Windows PC's network adapters leads to the phones.
// Copyright (C) 2026 GoldenNote contributors
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once
#include <cstdint>

namespace hui::windows
{
struct Adapter
{
    std::uint32_t type = 0; // IANA's number: 6 cable, 71 Wi-Fi
    bool hardware = false;  // a real card, not something a program made
    bool gateway = false;   // has a router
    bool hyper_v = false;   // a virtual switch of Windows, also used by WSL
};

// 0 is best, kNotHome never leads to a phone.
constexpr int kNotHome = 4;

// A VPN is often the way to the internet and calls itself a cable, so the type alone and the
// route say little. What a home network has for certain is a real card; the exception is an
// "external" Hyper-V switch, which takes the card's address over and then has the router.
constexpr int adapter_rank(const Adapter &adapter)
{
    const bool lan = adapter.type == 6 || adapter.type == 71;
    if (!lan)
        return kNotHome;
    if (adapter.hardware)
        return adapter.gateway ? 0 : 2;
    return adapter.hyper_v && adapter.gateway ? 1 : kNotHome;
}
} // namespace hui::windows
