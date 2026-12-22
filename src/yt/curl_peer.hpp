// GoldenNote - privacy-safe connection diagnostics.
// Copyright (C) 2026 GoldenNote contributors
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

#include <curl/curl.h>

#include <cstring>

namespace yt
{
// Report the connected peer, which may be a proxy. Never retain the address.
inline const char *curl_peer_family(CURL *easy)
{
    char *address = nullptr;
    if (!easy || curl_easy_getinfo(easy, CURLINFO_PRIMARY_IP, &address) != CURLE_OK || !address ||
        !*address)
        return "unknown";
    return std::strchr(address, ':') ? "IPv6" : "IPv4";
}
} // namespace yt
