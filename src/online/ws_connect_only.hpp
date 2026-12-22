// GoldenNote - RFC 6455 WebSocket transport over libcurl CURLOPT_CONNECT_ONLY = 1.
// Copyright (C) 2026 GoldenNote contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// Used on PS4 (OpenOrbis libcurl 7.80.0 has no curl_ws_* API) and tested on Linux/PC
// alongside the default curl_ws_* transport.

#pragma once

#include "online/ws.hpp"

#include <memory>
#include <string>

namespace hui::online
{

struct ConnectOnlyWsConfig
{
    // If non-empty, passed to CURLOPT_CAINFO (with CURLOPT_CAPATH cleared).
    std::string ca_bundle_path;
    // When true, wss:// connections refuse immediately if ca_bundle_path is empty.
    bool require_ca_bundle = false;
};

#if !defined(__PROSPERO__) && !defined(_WIN32)
// Creates a WebSocket connection using libcurl CURLOPT_CONNECT_ONLY = 1 +
// curl_easy_send / curl_easy_recv + src/online/ws_codec.*.
std::unique_ptr<WsConnection> make_connect_only_ws_connection(ConnectOnlyWsConfig config = {});
#endif

} // namespace hui::online
