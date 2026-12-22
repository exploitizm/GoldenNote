// GoldenNote - WebSocket transport interface (implemented with libcurl on PC and PS5).
// Copyright (C) 2026 GoldenNote contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// Ownership rule (T-040): one dedicated worker thread owns every WsConnection instance
// from connect() through close(). The frame thread never touches it.

#pragma once

#include <atomic>
#include <cstdint>
#include <memory>
#include <string>
#include <utility>
#include <vector>

namespace hui::online
{

struct WsOpenResult
{
    bool ok = false;
    long http_status = 0;
    std::string room_error;    // X-Room-Error header if present
    int retry_after_s = 0;     // Retry-After header if present
    std::string transport_err; // "timeout", "tls", "connect", "aborted", ...
};

enum class WsPollKind
{
    none,    // no frame ready yet (timeout)
    message, // complete text frame in `text`
    closed,  // peer sent close frame or EOF (`close_code` set, 0 if unclean)
    error,   // transport fault
};

struct WsEvent
{
    WsPollKind kind = WsPollKind::none;
    std::string text;
    int close_code = 0;
    std::string error;
};

class WsConnection
{
  public:
    virtual ~WsConnection() = default;

    // Opens a WebSocket connection. Checks `abort` periodically so shutdown takes < 1 s.
    virtual WsOpenResult connect(const std::string &url,
                                 const std::vector<std::pair<std::string, std::string>> &headers,
                                 const std::atomic<bool> &abort) = 0;

    // Sends one complete text frame (handles partial sends internally).
    virtual bool send_text(const std::string &text, const std::atomic<bool> &abort) = 0;

    // Waits up to `timeout_ms` for an incoming frame; reassembles fragmented text frames.
    virtual WsEvent poll(int timeout_ms, const std::atomic<bool> &abort) = 0;

    // Sends a close frame (best-effort) and closes the underlying socket.
    virtual void close() = 0;
};

// Platform factory (host/ws_host.cpp on PC/tests, src/platform/ps5/ws_curl.cpp on PS5).
std::unique_ptr<WsConnection> make_ws_connection();

} // namespace hui::online
