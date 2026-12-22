// GoldenNote - PS4 WebSocket transport over libcurl CURLOPT_CONNECT_ONLY = 1.
// Copyright (C) 2026 GoldenNote contributors
// SPDX-License-Identifier: GPL-3.0-or-later

#include "online/ws.hpp"

#include "ca_bundle.hpp"
#include "online/ws_connect_only.hpp"

namespace hui::online
{

std::unique_ptr<WsConnection> make_ws_connection()
{
    ConnectOnlyWsConfig cfg;
    if (const char *ca = hui::ps4::ca_bundle_path(); ca != nullptr)
        cfg.ca_bundle_path = ca;
    cfg.require_ca_bundle = true;
    return make_connect_only_ws_connection(std::move(cfg));
}

} // namespace hui::online
