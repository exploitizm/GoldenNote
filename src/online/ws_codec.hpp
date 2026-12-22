// GoldenNote - RFC 6455 client-side WebSocket handshake and frame codec.
// Copyright (C) 2026 GoldenNote contributors
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

#include "online/protocol.hpp"

#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace hui::online
{

inline constexpr std::size_t kMaxWsHandshakeResponseBytes = 16384;
inline constexpr std::size_t kMaxWsControlPayloadBytes = 125;

enum class WsOpcode : std::uint8_t
{
    continuation = 0x0,
    text = 0x1,
    binary = 0x2,
    close = 0x8,
    ping = 0x9,
    pong = 0xA,
};

struct ParsedWsUrl
{
    bool secure = false;
    std::string host;        // bare host or [ipv6]
    std::uint16_t port = 0;  // 80 or 443 when omitted
    std::string host_header; // host or host:port
    std::string target;      // path[?query], always starts with '/'
    std::string connect_url; // http://... or https://... for CURLOPT_URL + CONNECT_ONLY
};

// Parses a ws:// or wss:// URL for a client-side HTTP/1.1 Upgrade handshake.
// Rejects control characters, spaces, fragments, userinfo, and invalid ports.
std::optional<ParsedWsUrl> parse_ws_url(std::string_view url);

// Base64-encodes 16 random bytes into the 24-character Sec-WebSocket-Key value.
std::string make_ws_key(const std::array<std::uint8_t, 16> &random_bytes);

// Computes the RFC 6455 Sec-WebSocket-Accept value for `ws_key`.
std::string compute_ws_accept(std::string_view ws_key);

// Builds an HTTP/1.1 WebSocket Upgrade request without Origin or Sec-WebSocket-Extensions.
// Returns empty string if any caller header contains CR/LF or invalid characters.
std::string
build_ws_handshake_request(const ParsedWsUrl &url, std::string_view ws_key,
                           const std::vector<std::pair<std::string, std::string>> &headers);

enum class WsHandshakeStatus
{
    incomplete,     // waiting for "\r\n\r\n"
    ok,             // HTTP 101 Switching Protocols with valid Upgrade, Connection, Accept
    rejected,       // valid HTTP response with status != 101
    protocol_error, // malformed HTTP, bad Accept key, unexpected extension, or oversized head
};

struct WsHandshakeResponse
{
    WsHandshakeStatus status = WsHandshakeStatus::incomplete;
    long http_status = 0;
    std::string room_error;     // X-Room-Error header if present (capped at 64 bytes)
    int retry_after_s = 0;      // Retry-After header if present (0..86400)
    std::size_t head_bytes = 0; // offset right after "\r\n\r\n" (remainder is first frame data)
    std::string error;
};

// Parses an HTTP/1.1 Upgrade response head and verifies Sec-WebSocket-Accept against
// `expected_accept`. Bytes after `head_bytes` belong to the WebSocket frame stream.
WsHandshakeResponse parse_ws_handshake_response(std::string_view buffer,
                                                std::string_view expected_accept);

// Encodes one masked client-to-server WebSocket frame (FIN=1, RSV=0, MASK=1).
// Returns empty vector if a control frame exceeds 125 bytes.
std::vector<std::uint8_t> encode_ws_client_frame(WsOpcode opcode, std::string_view payload,
                                                 const std::array<std::uint8_t, 4> &mask);

// Encodes a 2-byte big-endian RFC 6455 close status code.
std::string encode_ws_close_payload(std::uint16_t code);

enum class WsDecodedKind
{
    need_more,
    text,
    binary,
    ping,
    pong,
    close,
    error,
};

struct WsDecodedEvent
{
    WsDecodedKind kind = WsDecodedKind::need_more;
    std::string payload;
    int close_code = 0;
    std::string error;
};

// Streaming RFC 6455 server-to-client frame decoder.
// Enforces unmasked server frames, RSV=0, unfragmented control frames <= 125 bytes,
// interleaved control frames during fragmented messages, and `max_message_bytes`.
class WsFrameDecoder
{
  public:
    explicit WsFrameDecoder(std::size_t max_message_bytes = kMaxServerMessageBytes);

    void reset();

    // Appends raw bytes from the wire. Returns false if the decoder is already in an error
    // state or the internal buffer would exceed safe bounds.
    bool feed(const std::uint8_t *data, std::size_t len);
    bool feed(std::string_view data);

    // Pops the next decoded event or returns `need_more`.
    WsDecodedEvent next();

    bool has_error() const
    {
        return failed_;
    }

  private:
    WsDecodedEvent fail(const char *reason);

    std::size_t max_message_bytes_ = kMaxServerMessageBytes;
    std::vector<std::uint8_t> buf_;
    std::size_t read_pos_ = 0;
    bool in_fragment_ = false;
    WsOpcode frag_opcode_ = WsOpcode::text;
    std::string frag_buf_;
    bool failed_ = false;
    std::string fail_reason_;
};

} // namespace hui::online
