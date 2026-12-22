// GoldenNote - Phone Host: which address on the home network is ours.
// Copyright (C) 2026 GoldenNote contributors
// SPDX-License-Identifier: GPL-3.0-or-later

#include "net/address.hpp"

#include <cerrno>
#include <cstdio>
#include <sys/types.h>

#if !defined(_WIN32)
#include <arpa/inet.h>
#include <ifaddrs.h>
#include <net/if.h>
#include <netinet/in.h>
#include <sys/socket.h>
#include <unistd.h>
#endif

namespace hui::net
{
#if defined(_WIN32)
// pc/windows/network.cpp: the first answer may be a VPN there, and the list is full of virtual
// adapters (WSL, Hyper-V), so both questions are asked together.
void ask_windows(AddressSearch &search) noexcept;
#endif

namespace
{
constexpr std::uint32_t kMask24 = 0xffffff00;

#if !defined(_WIN32)
void ask_route(AddressSearch &search) noexcept
{
    const int descriptor = socket(AF_INET, SOCK_DGRAM, 0);
    if (descriptor < 0)
    {
        search.route_error = errno;
        return;
    }
    sockaddr_in far{};
    far.sin_family = AF_INET;
    far.sin_port = htons(9);
    far.sin_addr.s_addr = htonl(0xc0000201); // 192.0.2.1, reserved for documentation
    sockaddr_in own{};
    socklen_t length = sizeof(own);
    if (connect(descriptor, reinterpret_cast<const sockaddr *>(&far), sizeof(far)) != 0 ||
        getsockname(descriptor, reinterpret_cast<sockaddr *>(&own), &length) != 0)
        search.route_error = errno;
    else
        search.route_address = ntohl(own.sin_addr.s_addr);
    close(descriptor);
}

void ask_list(AddressSearch &search) noexcept
{
    ifaddrs *list = nullptr;
    if (getifaddrs(&list) != 0)
    {
        search.list_error = errno != 0 ? errno : -1;
        return;
    }
    for (const ifaddrs *entry = list; entry != nullptr; entry = entry->ifa_next)
    {
        if (entry->ifa_addr == nullptr || entry->ifa_addr->sa_family != AF_INET ||
            entry->ifa_netmask == nullptr || (entry->ifa_flags & IFF_UP) == 0 ||
            (entry->ifa_flags & IFF_LOOPBACK) != 0)
            continue;
        const auto *address = reinterpret_cast<const sockaddr_in *>(entry->ifa_addr);
        const auto *mask = reinterpret_cast<const sockaddr_in *>(entry->ifa_netmask);
        Interface found;
        found.address = ntohl(address->sin_addr.s_addr);
        found.mask = ntohl(mask->sin_addr.s_addr);
        if (!is_home_address(found.address) || search.count == kMaxInterfaces)
            continue;
        std::snprintf(found.name, sizeof(found.name), "%s",
                      entry->ifa_name != nullptr ? entry->ifa_name : "?");
        search.interfaces[search.count++] = found;
    }
    freeifaddrs(list);
}
#endif
} // namespace

bool is_home_address(std::uint32_t address) noexcept
{
    return (address >> 24) == 10 || (address >> 20) == 0xac1 || (address >> 16) == 0xc0a8;
}

bool same_subnet(const Interface &interface, std::uint32_t address) noexcept
{
    return (interface.address & interface.mask) == (address & interface.mask);
}

void choose_interface(AddressSearch &search) noexcept
{
    search.found = false;
    for (unsigned i = 0; i < search.count && !search.found; ++i)
    {
        if (search.interfaces[i].address == search.route_address)
        {
            search.chosen = search.interfaces[i];
            search.found = true;
        }
    }
    if (!search.found && is_home_address(search.route_address))
    {
        // No list, or the address isn't in it: home networks are /24 nearly always.
        search.chosen = {"route", search.route_address, kMask24};
        search.mask_guessed = true;
        search.found = true;
    }
    if (!search.found && search.count > 0)
    {
        // No way to the internet, but a home network: that is all the game needs.
        search.chosen = search.interfaces[0];
        search.found = true;
    }
    // A mask wider than the private range it lies in (or none) would let strangers in.
    if (search.found && (search.chosen.mask < 0xff000000 ||
                         ((~search.chosen.mask + 1) & ~search.chosen.mask) != 0 ||
                         !is_home_address(search.chosen.address & search.chosen.mask) ||
                         !is_home_address(search.chosen.address | ~search.chosen.mask)))
    {
        search.chosen.mask = kMask24;
        search.mask_guessed = true;
    }
}

AddressSearch find_address() noexcept
{
    AddressSearch search;
#if defined(_WIN32)
    ask_windows(search);
#else
    ask_route(search);
    ask_list(search);
#endif
    choose_interface(search);
    return search;
}

void format_address(char *out, std::uint32_t address) noexcept
{
    std::snprintf(out, 16, "%u.%u.%u.%u", address >> 24, address >> 16 & 0xff, address >> 8 & 0xff,
                  address & 0xff);
}
} // namespace hui::net
