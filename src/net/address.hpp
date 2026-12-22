// GoldenNote - Phone Host: which address on the home network is ours.
// Copyright (C) 2026 GoldenNote contributors
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

#include <cstdint>

namespace hui::net
{
// IPv4, host byte order.
struct Interface
{
    char name[16] = {};
    std::uint32_t address = 0;
    std::uint32_t mask = 0;
};

constexpr unsigned kMaxInterfaces = 8;

struct AddressSearch
{
    // What each step answered, for the log: 0 or the errno.
    int route_error = 0;
    int list_error = 0;
    std::uint32_t route_address = 0; // the address the system would send from
    unsigned count = 0;              // private IPv4 interfaces that are up
    Interface interfaces[kMaxInterfaces];
    bool found = false;
    bool mask_guessed = false;
    Interface chosen;
};

// Private home-network ranges (RFC 1918), and loopback when a test allows it.
bool is_home_address(std::uint32_t address) noexcept;
bool same_subnet(const Interface &interface, std::uint32_t address) noexcept;

// Picks from what the two questions below answered; separate so that it can be tested.
void choose_interface(AddressSearch &search) noexcept;

// Asks the system twice: which address it would send from (a UDP socket that is "connected"
// to a documentation address; nothing is ever sent), and for the list of interfaces, which
// also has the subnet. With cable and Wi-Fi both up the first answer decides.
AddressSearch find_address() noexcept;

// "10.0.1.20"; `out` needs 16 bytes.
void format_address(char *out, std::uint32_t address) noexcept;
} // namespace hui::net
