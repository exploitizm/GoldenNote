// GoldenNote - Unit tests for RFC 6455 client-side WebSocket handshake and frame codec.
// Copyright (C) 2026 GoldenNote contributors
// SPDX-License-Identifier: GPL-3.0-or-later

#include "online/ws_codec.hpp"

#include <gtest/gtest.h>

#include <array>
#include <cstdint>
#include <string>
#include <vector>

namespace hui::online
{
namespace
{

std::vector<std::uint8_t> make_server_frame(bool fin, std::uint8_t opcode, std::string_view payload,
                                            std::uint8_t rsv = 0, bool masked = false,
                                            bool force_64bit = false)
{
    std::vector<std::uint8_t> out;
    out.push_back(
        static_cast<std::uint8_t>((fin ? 0x80u : 0x00u) | (rsv & 0x70u) | (opcode & 0x0fu)));
    const std::uint8_t mask_bit = masked ? 0x80u : 0x00u;
    if (force_64bit || payload.size() > 65535)
    {
        out.push_back(static_cast<std::uint8_t>(mask_bit | 127u));
        const std::uint64_t len = static_cast<std::uint64_t>(payload.size());
        for (int shift = 56; shift >= 0; shift -= 8)
            out.push_back(static_cast<std::uint8_t>((len >> shift) & 0xffu));
    }
    else if (payload.size() >= 126)
    {
        out.push_back(static_cast<std::uint8_t>(mask_bit | 126u));
        out.push_back(static_cast<std::uint8_t>((payload.size() >> 8) & 0xffu));
        out.push_back(static_cast<std::uint8_t>(payload.size() & 0xffu));
    }
    else
    {
        out.push_back(static_cast<std::uint8_t>(mask_bit | payload.size()));
    }
    const std::array<std::uint8_t, 4> mask = {0x12, 0x34, 0x56, 0x78};
    if (masked)
        out.insert(out.end(), mask.begin(), mask.end());
    for (std::size_t i = 0; i < payload.size(); ++i)
    {
        std::uint8_t b = static_cast<std::uint8_t>(payload[i]);
        if (masked)
            b ^= mask[i & 3u];
        out.push_back(b);
    }
    return out;
}

TEST(WsCodecTest, ParseWsUrl)
{
    auto u1 = parse_ws_url("wss://rooms.example/v1/create");
    ASSERT_TRUE(u1.has_value());
    EXPECT_TRUE(u1->secure);
    EXPECT_EQ(u1->host, "rooms.example");
    EXPECT_EQ(u1->port, 443);
    EXPECT_EQ(u1->host_header, "rooms.example");
    EXPECT_EQ(u1->target, "/v1/create");
    EXPECT_EQ(u1->connect_url, "https://rooms.example/");

    auto u2 = parse_ws_url("ws://127.0.0.1:8787/v1/join");
    ASSERT_TRUE(u2.has_value());
    EXPECT_FALSE(u2->secure);
    EXPECT_EQ(u2->host, "127.0.0.1");
    EXPECT_EQ(u2->port, 8787);
    EXPECT_EQ(u2->host_header, "127.0.0.1:8787");
    EXPECT_EQ(u2->target, "/v1/join");
    EXPECT_EQ(u2->connect_url, "http://127.0.0.1:8787/");

    auto u3 = parse_ws_url("ws://[::1]:9000");
    ASSERT_TRUE(u3.has_value());
    EXPECT_EQ(u3->host, "[::1]");
    EXPECT_EQ(u3->port, 9000);
    EXPECT_EQ(u3->target, "/");

    EXPECT_FALSE(parse_ws_url("https://example.com/v1").has_value());
    EXPECT_FALSE(parse_ws_url("ws://example.com:0/").has_value());
    EXPECT_FALSE(parse_ws_url("ws://example.com:70000/").has_value());
    EXPECT_FALSE(parse_ws_url("ws://user@example.com/").has_value());
    EXPECT_FALSE(parse_ws_url("ws://example.com/\r\nX: y").has_value());
    EXPECT_FALSE(parse_ws_url("ws://example.com/#frag").has_value());
}

TEST(WsCodecTest, Rfc6455AcceptVector)
{
    // RFC 6455 section 1.3 example vector.
    EXPECT_EQ(compute_ws_accept("dGhlIHNhbXBsZSBub25jZQ=="), "s3pPLMBiTxaQ9kYGzzhZRbK+xOo=");

    const std::array<std::uint8_t, 16> raw = {0x01, 0x02, 0x03, 0x04, 0x05, 0x06, 0x07, 0x08,
                                              0x09, 0x0a, 0x0b, 0x0c, 0x0d, 0x0e, 0x0f, 0x10};
    const std::string key = make_ws_key(raw);
    EXPECT_EQ(key.size(), 24u);
    EXPECT_EQ(key.substr(22), "==");
}

TEST(WsCodecTest, BuildHandshakeRequestOmitsOriginAndExtensions)
{
    auto url = parse_ws_url("wss://rooms.example.com/v1/join");
    ASSERT_TRUE(url.has_value());
    const std::vector<std::pair<std::string, std::string>> headers = {
        {"X-Room-Key", "BCDFG"},
        {"Origin", "https://evil.example"},
        {"Sec-WebSocket-Extensions", "permessage-deflate"},
    };
    const std::string req = build_ws_handshake_request(*url, "dGhlIHNhbXBsZSBub25jZQ==", headers);
    ASSERT_FALSE(req.empty());
    EXPECT_NE(req.find("GET /v1/join HTTP/1.1\r\n"), std::string::npos);
    EXPECT_NE(req.find("Host: rooms.example.com\r\n"), std::string::npos);
    EXPECT_NE(req.find("Upgrade: websocket\r\n"), std::string::npos);
    EXPECT_NE(req.find("Connection: Upgrade\r\n"), std::string::npos);
    EXPECT_NE(req.find("Sec-WebSocket-Key: dGhlIHNhbXBsZSBub25jZQ==\r\n"), std::string::npos);
    EXPECT_NE(req.find("Sec-WebSocket-Version: 13\r\n"), std::string::npos);
    EXPECT_NE(req.find("X-Room-Key: BCDFG\r\n"), std::string::npos);
    EXPECT_EQ(req.find("Origin"), std::string::npos);
    EXPECT_EQ(req.find("Sec-WebSocket-Extensions"), std::string::npos);
    EXPECT_TRUE(req.ends_with("\r\n\r\n"));

    // Reject CR/LF header injection.
    EXPECT_TRUE(
        build_ws_handshake_request(*url, "dGhlIHNhbXBsZSBub25jZQ==", {{"X-Bad", "a\r\nX: b"}})
            .empty());
}

TEST(WsCodecTest, ParseHandshakeResponseValidAndLeftover)
{
    const std::string accept = "s3pPLMBiTxaQ9kYGzzhZRbK+xOo=";
    const std::string head = "HTTP/1.1 101 Switching Protocols\r\n"
                             "upgrade: WebSocket\r\n"
                             "connection: keep-alive, Upgrade\r\n"
                             "sec-websocket-accept: " +
                             accept + "\r\n\r\n";
    const std::string full = head + "\x81\x02hi";

    // Partial bytes must return incomplete.
    for (std::size_t i = 0; i < head.size(); ++i)
    {
        const auto partial = parse_ws_handshake_response(std::string_view(full.data(), i), accept);
        EXPECT_EQ(partial.status, WsHandshakeStatus::incomplete);
    }

    const auto ok = parse_ws_handshake_response(full, accept);
    EXPECT_EQ(ok.status, WsHandshakeStatus::ok);
    EXPECT_EQ(ok.http_status, 101);
    EXPECT_EQ(ok.head_bytes, head.size());

    // Leftover bytes decode as the first WebSocket frame.
    WsFrameDecoder dec;
    ASSERT_TRUE(
        dec.feed(std::string_view(full.data() + ok.head_bytes, full.size() - ok.head_bytes)));
    const auto ev = dec.next();
    EXPECT_EQ(ev.kind, WsDecodedKind::text);
    EXPECT_EQ(ev.payload, "hi");
}

TEST(WsCodecTest, ParseHandshakeRefusalsAndErrors)
{
    const std::string accept = "s3pPLMBiTxaQ9kYGzzhZRbK+xOo=";

    // 404 no_room
    {
        const auto r = parse_ws_handshake_response(
            "HTTP/1.1 404 Not Found\r\nX-Room-Error: no_room\r\n\r\n", accept);
        EXPECT_EQ(r.status, WsHandshakeStatus::rejected);
        EXPECT_EQ(r.http_status, 404);
        EXPECT_EQ(r.room_error, "no_room");
    }
    // 409 busy
    {
        const auto r = parse_ws_handshake_response(
            "HTTP/1.1 409 Conflict\r\nX-Room-Error: busy\r\n\r\n", accept);
        EXPECT_EQ(r.status, WsHandshakeStatus::rejected);
        EXPECT_EQ(r.http_status, 409);
        EXPECT_EQ(r.room_error, "busy");
    }
    // 429 wait + Retry-After
    {
        const auto r = parse_ws_handshake_response(
            "HTTP/1.1 429 Too Many Requests\r\nX-Room-Error: wait\r\nRetry-After: 60\r\n\r\n",
            accept);
        EXPECT_EQ(r.status, WsHandshakeStatus::rejected);
        EXPECT_EQ(r.http_status, 429);
        EXPECT_EQ(r.room_error, "wait");
        EXPECT_EQ(r.retry_after_s, 60);
    }
    // Wrong Sec-WebSocket-Accept
    {
        const auto r = parse_ws_handshake_response(
            "HTTP/1.1 101 Switching Protocols\r\nUpgrade: websocket\r\nConnection: Upgrade\r\n"
            "Sec-WebSocket-Accept: AAAAAAAAAAAAAAAAAAAAAAAAAAA=\r\n\r\n",
            accept);
        EXPECT_EQ(r.status, WsHandshakeStatus::protocol_error);
    }
    // Unexpected extension
    {
        const auto r = parse_ws_handshake_response(
            "HTTP/1.1 101 Switching Protocols\r\nUpgrade: websocket\r\nConnection: Upgrade\r\n"
            "Sec-WebSocket-Accept: " +
                accept + "\r\nSec-WebSocket-Extensions: permessage-deflate\r\n\r\n",
            accept);
        EXPECT_EQ(r.status, WsHandshakeStatus::protocol_error);
    }
    // Oversized head without CRLFCRLF
    {
        const std::string huge(kMaxWsHandshakeResponseBytes + 16, 'A');
        const auto r = parse_ws_handshake_response(huge, accept);
        EXPECT_EQ(r.status, WsHandshakeStatus::protocol_error);
    }
}

TEST(WsCodecTest, EncodeClientFramesAllLengths)
{
    const std::array<std::uint8_t, 4> mask = {0xaa, 0x55, 0x13, 0x37};
    for (std::size_t len : {std::size_t{0}, std::size_t{1}, std::size_t{125}, std::size_t{126},
                            std::size_t{500}, std::size_t{65535}, std::size_t{65536}})
    {
        std::string payload(len, 'x');
        for (std::size_t i = 0; i < len; ++i)
            payload[i] = static_cast<char>('a' + (i % 26));
        const auto wire = encode_ws_client_frame(WsOpcode::text, payload, mask);
        ASSERT_FALSE(wire.empty());
        EXPECT_EQ(wire[0], 0x81u);
        EXPECT_NE(wire[1] & 0x80u, 0u);
        std::size_t hdr = 2;
        if (len < 126)
        {
            EXPECT_EQ(wire[1] & 0x7fu, len);
        }
        else if (len <= 65535)
        {
            EXPECT_EQ(wire[1] & 0x7fu, 126u);
            hdr = 4;
        }
        else
        {
            EXPECT_EQ(wire[1] & 0x7fu, 127u);
            hdr = 10;
        }
        ASSERT_EQ(wire.size(), hdr + 4 + len);
        for (std::size_t i = 0; i < len; ++i)
        {
            const std::uint8_t unmasked = wire[hdr + 4 + i] ^ mask[i & 3u];
            EXPECT_EQ(unmasked, static_cast<std::uint8_t>(payload[i]));
        }
    }

    // Control frames > 125 bytes refused.
    EXPECT_TRUE(encode_ws_client_frame(WsOpcode::ping, std::string(126, 'p'), mask).empty());
    EXPECT_FALSE(encode_ws_client_frame(WsOpcode::ping, std::string(125, 'p'), mask).empty());
}

TEST(WsCodecTest, DecodeFramesInChunksOfEverySize)
{
    const std::string p125(125, 'a');
    const std::string p126(126, 'b');
    const std::string p4096(kMaxServerMessageBytes, 'c');

    std::vector<std::uint8_t> stream;
    auto append = [&](const std::vector<std::uint8_t> &f)
    { stream.insert(stream.end(), f.begin(), f.end()); };

    append(make_server_frame(true, 0x1, ""));
    append(make_server_frame(true, 0x1, p125));
    append(make_server_frame(true, 0x1, p126));
    append(make_server_frame(true, 0x1, "64bit-len", 0, false, true));
    append(make_server_frame(true, 0x1, p4096));
    // Fragmented message with interleaved ping & pong in the middle!
    append(make_server_frame(false, 0x1, "part1-"));
    append(make_server_frame(true, 0x9, "ping-data"));
    append(make_server_frame(false, 0x0, ""));
    append(make_server_frame(true, 0xA, "pong-data"));
    append(make_server_frame(true, 0x0, "part2"));
    append(make_server_frame(true, 0x8, encode_ws_close_payload(4007) + "full"));

    for (std::size_t chunk : {std::size_t{1}, std::size_t{2}, std::size_t{3}, std::size_t{7},
                              std::size_t{19}, std::size_t{64}, std::size_t{512}, stream.size()})
    {
        WsFrameDecoder dec;
        std::vector<WsDecodedEvent> events;
        for (std::size_t off = 0; off < stream.size(); off += chunk)
        {
            const std::size_t take = std::min(chunk, stream.size() - off);
            ASSERT_TRUE(dec.feed(stream.data() + off, take));
            for (;;)
            {
                auto ev = dec.next();
                if (ev.kind == WsDecodedKind::need_more)
                    break;
                events.push_back(std::move(ev));
            }
        }
        ASSERT_EQ(events.size(), 9u) << "chunk=" << chunk;
        EXPECT_EQ(events[0].kind, WsDecodedKind::text);
        EXPECT_EQ(events[0].payload, "");
        EXPECT_EQ(events[1].payload, p125);
        EXPECT_EQ(events[2].payload, p126);
        EXPECT_EQ(events[3].payload, "64bit-len");
        EXPECT_EQ(events[4].payload, p4096);
        EXPECT_EQ(events[5].kind, WsDecodedKind::ping);
        EXPECT_EQ(events[5].payload, "ping-data");
        EXPECT_EQ(events[6].kind, WsDecodedKind::pong);
        EXPECT_EQ(events[6].payload, "pong-data");
        EXPECT_EQ(events[7].kind, WsDecodedKind::text);
        EXPECT_EQ(events[7].payload, "part1-part2");
        EXPECT_EQ(events[8].kind, WsDecodedKind::close);
        EXPECT_EQ(events[8].close_code, 4007);
        EXPECT_EQ(events[8].payload, "full");
    }
}

TEST(WsCodecTest, RejectsMalformedServerFrames)
{
    auto expect_error = [](const std::vector<std::uint8_t> &wire, const char *label)
    {
        WsFrameDecoder dec;
        (void)dec.feed(wire.data(), wire.size());
        const auto ev = dec.next();
        EXPECT_EQ(ev.kind, WsDecodedKind::error) << label;
    };

    // Masked server frame.
    expect_error(make_server_frame(true, 0x1, "hi", 0, true), "masked");
    // Reserved bits RSV1, RSV2, RSV3.
    expect_error(make_server_frame(true, 0x1, "hi", 0x40), "rsv1");
    expect_error(make_server_frame(true, 0x1, "hi", 0x20), "rsv2");
    expect_error(make_server_frame(true, 0x1, "hi", 0x10), "rsv3");
    // Unknown opcodes.
    expect_error(make_server_frame(true, 0x3, ""), "opcode 3");
    expect_error(make_server_frame(true, 0xB, ""), "opcode 11");
    // Fragmented control frame.
    expect_error(make_server_frame(false, 0x9, "p"), "fragmented ping");
    expect_error(make_server_frame(false, 0x8, ""), "fragmented close");
    // Control frame > 125 bytes.
    expect_error(make_server_frame(true, 0x9, std::string(126, 'p')), "long ping");
    // 1-byte close payload.
    expect_error(make_server_frame(true, 0x8, "x"), "1-byte close");
    // Unexpected continuation.
    expect_error(make_server_frame(true, 0x0, "cont"), "orphan continuation");
    // Oversized single frame.
    expect_error(make_server_frame(true, 0x1, std::string(kMaxServerMessageBytes + 1, 'z')),
                 "oversized single");
    // 64-bit length with MSB set.
    expect_error({0x81, 0x7f, 0x80, 0, 0, 0, 0, 0, 0, 1}, "msb set 64-bit");

    // New data frame while fragmented.
    {
        auto f1 = make_server_frame(false, 0x1, "abc");
        auto f2 = make_server_frame(true, 0x1, "def");
        f1.insert(f1.end(), f2.begin(), f2.end());
        expect_error(f1, "nested data frame");
    }
    // Fragmented sum > kMaxServerMessageBytes.
    {
        auto f1 = make_server_frame(false, 0x1, std::string(3000, 'a'));
        auto f2 = make_server_frame(true, 0x0, std::string(1097, 'b'));
        f1.insert(f1.end(), f2.begin(), f2.end());
        expect_error(f1, "oversized fragmented");
    }
}

TEST(WsCodecTest, RandomBytesNeverCrash)
{
    std::uint64_t state = 0x9e3779b97f4a7c15ULL;
    auto next_u8 = [&]() -> std::uint8_t
    {
        state ^= state >> 12;
        state ^= state << 25;
        state ^= state >> 27;
        return static_cast<std::uint8_t>((state * 2685821657736338717ULL) >> 56);
    };

    for (int trial = 0; trial < 2000; ++trial)
    {
        WsFrameDecoder dec;
        const std::size_t len = 1u + (next_u8() % 256u);
        std::vector<std::uint8_t> bytes(len);
        for (std::size_t i = 0; i < len; ++i)
            bytes[i] = next_u8();

        const std::size_t step = 1u + (next_u8() % 17u);
        for (std::size_t off = 0; off < len; off += step)
        {
            const std::size_t take = std::min(step, len - off);
            if (!dec.feed(bytes.data() + off, take))
                break;
            for (int guard = 0; guard < 128; ++guard)
            {
                const auto ev = dec.next();
                if (ev.kind == WsDecodedKind::need_more || ev.kind == WsDecodedKind::error)
                    break;
            }
            if (dec.has_error())
                break;
        }
    }
}

} // namespace
} // namespace hui::online
