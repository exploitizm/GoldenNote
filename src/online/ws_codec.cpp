// GoldenNote - RFC 6455 client-side WebSocket handshake and frame codec.
// Copyright (C) 2026 GoldenNote contributors
// SPDX-License-Identifier: GPL-3.0-or-later

#include "online/ws_codec.hpp"

#include <algorithm>
#include <cctype>
#include <cstring>

namespace hui::online
{

namespace
{

constexpr std::string_view kWsGuid = "258EAFA5-E914-47DA-95CA-C5AB0DC85B11";

char to_lower_ascii(char c) noexcept
{
    return (c >= 'A' && c <= 'Z') ? static_cast<char>(c - 'A' + 'a') : c;
}

bool iequals(std::string_view a, std::string_view b) noexcept
{
    if (a.size() != b.size())
        return false;
    for (std::size_t i = 0; i < a.size(); ++i)
    {
        if (to_lower_ascii(a[i]) != to_lower_ascii(b[i]))
            return false;
    }
    return true;
}

std::string_view trim_ows(std::string_view s) noexcept
{
    while (!s.empty() && (s.front() == ' ' || s.front() == '\t'))
        s.remove_prefix(1);
    while (!s.empty() && (s.back() == ' ' || s.back() == '\t'))
        s.remove_suffix(1);
    return s;
}

bool token_list_contains(std::string_view list, std::string_view token) noexcept
{
    std::size_t start = 0;
    while (start <= list.size())
    {
        const std::size_t comma = list.find(',', start);
        const std::size_t end = (comma == std::string_view::npos) ? list.size() : comma;
        if (iequals(trim_ows(list.substr(start, end - start)), token))
            return true;
        if (comma == std::string_view::npos)
            break;
        start = comma + 1;
    }
    return false;
}

bool is_header_token_char(char c) noexcept
{
    const unsigned char u = static_cast<unsigned char>(c);
    if ((u >= '0' && u <= '9') || (u >= 'A' && u <= 'Z') || (u >= 'a' && u <= 'z'))
        return true;
    constexpr std::string_view kExtra = "!#$%&'*+-.^_`|~";
    return kExtra.find(c) != std::string_view::npos;
}

bool is_valid_header_name(std::string_view s) noexcept
{
    if (s.empty())
        return false;
    for (char c : s)
    {
        if (!is_header_token_char(c))
            return false;
    }
    return true;
}

bool is_valid_header_value(std::string_view s) noexcept
{
    for (char c : s)
    {
        const unsigned char u = static_cast<unsigned char>(c);
        if ((u < 0x20 && c != '\t') || u == 0x7f)
            return false;
    }
    return true;
}

std::string base64_encode(const std::uint8_t *data, std::size_t len)
{
    static constexpr char kAlphabet[] =
        "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
    std::string out;
    out.reserve(((len + 2) / 3) * 4);
    std::size_t i = 0;
    while (i + 3 <= len)
    {
        const std::uint32_t v = (static_cast<std::uint32_t>(data[i]) << 16) |
                                (static_cast<std::uint32_t>(data[i + 1]) << 8) |
                                static_cast<std::uint32_t>(data[i + 2]);
        out.push_back(kAlphabet[(v >> 18) & 0x3f]);
        out.push_back(kAlphabet[(v >> 12) & 0x3f]);
        out.push_back(kAlphabet[(v >> 6) & 0x3f]);
        out.push_back(kAlphabet[v & 0x3f]);
        i += 3;
    }
    const std::size_t rem = len - i;
    if (rem == 1)
    {
        const std::uint32_t v = static_cast<std::uint32_t>(data[i]) << 16;
        out.push_back(kAlphabet[(v >> 18) & 0x3f]);
        out.push_back(kAlphabet[(v >> 12) & 0x3f]);
        out.push_back('=');
        out.push_back('=');
    }
    else if (rem == 2)
    {
        const std::uint32_t v = (static_cast<std::uint32_t>(data[i]) << 16) |
                                (static_cast<std::uint32_t>(data[i + 1]) << 8);
        out.push_back(kAlphabet[(v >> 18) & 0x3f]);
        out.push_back(kAlphabet[(v >> 12) & 0x3f]);
        out.push_back(kAlphabet[(v >> 6) & 0x3f]);
        out.push_back('=');
    }
    return out;
}

std::uint32_t rotl32(std::uint32_t x, unsigned int n) noexcept
{
    return (x << n) | (x >> (32u - n));
}

// Self-contained FIPS 180-4 SHA-1 for RFC 6455 Sec-WebSocket-Accept only.
std::array<std::uint8_t, 20> sha1_digest(std::string_view input)
{
    std::uint32_t h0 = 0x67452301u;
    std::uint32_t h1 = 0xEFCDAB89u;
    std::uint32_t h2 = 0x98BADCFEu;
    std::uint32_t h3 = 0x10325476u;
    std::uint32_t h4 = 0xC3D2E1F0u;

    const std::uint64_t bit_len = static_cast<std::uint64_t>(input.size()) * 8u;
    std::vector<std::uint8_t> msg(input.size());
    if (!input.empty())
        std::memcpy(msg.data(), input.data(), input.size());
    msg.push_back(0x80u);
    while ((msg.size() % 64u) != 56u)
        msg.push_back(0x00u);
    for (int shift = 56; shift >= 0; shift -= 8)
        msg.push_back(static_cast<std::uint8_t>((bit_len >> shift) & 0xffu));

    for (std::size_t off = 0; off < msg.size(); off += 64u)
    {
        std::uint32_t w[80];
        for (int i = 0; i < 16; ++i)
        {
            const std::size_t p = off + static_cast<std::size_t>(i) * 4u;
            w[i] = (static_cast<std::uint32_t>(msg[p]) << 24) |
                   (static_cast<std::uint32_t>(msg[p + 1]) << 16) |
                   (static_cast<std::uint32_t>(msg[p + 2]) << 8) |
                   static_cast<std::uint32_t>(msg[p + 3]);
        }
        for (int i = 16; i < 80; ++i)
            w[i] = rotl32(w[i - 3] ^ w[i - 8] ^ w[i - 14] ^ w[i - 16], 1u);

        std::uint32_t a = h0;
        std::uint32_t b = h1;
        std::uint32_t c = h2;
        std::uint32_t d = h3;
        std::uint32_t e = h4;

        for (int i = 0; i < 80; ++i)
        {
            std::uint32_t f = 0;
            std::uint32_t k = 0;
            if (i < 20)
            {
                f = (b & c) | ((~b) & d);
                k = 0x5A827999u;
            }
            else if (i < 40)
            {
                f = b ^ c ^ d;
                k = 0x6ED9EBA1u;
            }
            else if (i < 60)
            {
                f = (b & c) | (b & d) | (c & d);
                k = 0x8F1BBCDCu;
            }
            else
            {
                f = b ^ c ^ d;
                k = 0xCA62C1D6u;
            }
            const std::uint32_t temp = rotl32(a, 5u) + f + e + k + w[i];
            e = d;
            d = c;
            c = rotl32(b, 30u);
            b = a;
            a = temp;
        }
        h0 += a;
        h1 += b;
        h2 += c;
        h3 += d;
        h4 += e;
    }

    std::array<std::uint8_t, 20> out{};
    const std::uint32_t h[5] = {h0, h1, h2, h3, h4};
    for (int i = 0; i < 5; ++i)
    {
        out[static_cast<std::size_t>(i) * 4u + 0u] =
            static_cast<std::uint8_t>((h[i] >> 24) & 0xffu);
        out[static_cast<std::size_t>(i) * 4u + 1u] =
            static_cast<std::uint8_t>((h[i] >> 16) & 0xffu);
        out[static_cast<std::size_t>(i) * 4u + 2u] = static_cast<std::uint8_t>((h[i] >> 8) & 0xffu);
        out[static_cast<std::size_t>(i) * 4u + 3u] = static_cast<std::uint8_t>(h[i] & 0xffu);
    }
    return out;
}

bool is_control_opcode(std::uint8_t op) noexcept
{
    return (op & 0x08u) != 0;
}

bool is_known_opcode(std::uint8_t op) noexcept
{
    return op == 0x0u || op == 0x1u || op == 0x2u || op == 0x8u || op == 0x9u || op == 0xAu;
}

} // namespace

std::optional<ParsedWsUrl> parse_ws_url(std::string_view url)
{
    if (url.empty() || url.size() > 1024)
        return std::nullopt;

    bool secure = false;
    std::string_view rest;
    if (url.starts_with("wss://"))
    {
        secure = true;
        rest = url.substr(6);
    }
    else if (url.starts_with("ws://"))
    {
        secure = false;
        rest = url.substr(5);
    }
    else
    {
        return std::nullopt;
    }

    if (rest.empty())
        return std::nullopt;

    for (char c : rest)
    {
        const unsigned char u = static_cast<unsigned char>(c);
        if (u <= 0x20 || u >= 0x7f || c == '#' || c == '@')
            return std::nullopt;
    }

    const std::size_t slash = rest.find('/');
    const std::size_t query = rest.find('?');
    std::size_t auth_end = rest.size();
    if (slash != std::string_view::npos)
        auth_end = std::min(auth_end, slash);
    if (query != std::string_view::npos)
        auth_end = std::min(auth_end, query);

    const std::string_view authority = rest.substr(0, auth_end);
    const std::string_view path_and_query = rest.substr(auth_end);
    if (authority.empty())
        return std::nullopt;

    std::string_view host;
    std::string_view port_str;
    if (authority.front() == '[')
    {
        const std::size_t close = authority.find(']');
        if (close == std::string_view::npos || close <= 1)
            return std::nullopt;
        host = authority.substr(0, close + 1);
        if (close + 1 < authority.size())
        {
            if (authority[close + 1] != ':')
                return std::nullopt;
            port_str = authority.substr(close + 2);
            if (port_str.empty())
                return std::nullopt;
        }
    }
    else
    {
        const std::size_t colon = authority.find(':');
        if (colon == std::string_view::npos)
        {
            host = authority;
        }
        else
        {
            host = authority.substr(0, colon);
            port_str = authority.substr(colon + 1);
            if (port_str.empty() || port_str.find(':') != std::string_view::npos)
                return std::nullopt;
        }
    }

    if (host.empty())
        return std::nullopt;

    const std::uint16_t default_port = secure ? 443u : 80u;
    std::uint16_t port = default_port;
    if (!port_str.empty())
    {
        unsigned int val = 0;
        if (port_str.size() > 5)
            return std::nullopt;
        for (char c : port_str)
        {
            if (c < '0' || c > '9')
                return std::nullopt;
            val = val * 10u + static_cast<unsigned int>(c - '0');
        }
        if (val == 0 || val > 65535u)
            return std::nullopt;
        port = static_cast<std::uint16_t>(val);
    }

    ParsedWsUrl out;
    out.secure = secure;
    out.host = std::string(host);
    out.port = port;
    out.host_header = out.host;
    if (port != default_port)
        out.host_header += ":" + std::to_string(port);

    if (path_and_query.empty())
        out.target = "/";
    else if (path_and_query.front() == '?')
        out.target = "/" + std::string(path_and_query);
    else
        out.target = std::string(path_and_query);

    out.connect_url = (secure ? "https://" : "http://") + out.host_header + "/";
    return out;
}

std::string make_ws_key(const std::array<std::uint8_t, 16> &random_bytes)
{
    return base64_encode(random_bytes.data(), random_bytes.size());
}

std::string compute_ws_accept(std::string_view ws_key)
{
    std::string combined;
    combined.reserve(ws_key.size() + kWsGuid.size());
    combined.append(ws_key);
    combined.append(kWsGuid);
    const std::array<std::uint8_t, 20> digest = sha1_digest(combined);
    return base64_encode(digest.data(), digest.size());
}

std::string
build_ws_handshake_request(const ParsedWsUrl &url, std::string_view ws_key,
                           const std::vector<std::pair<std::string, std::string>> &headers)
{
    if (url.target.empty() || url.host_header.empty() || ws_key.empty() ||
        !is_valid_header_value(ws_key))
        return {};

    std::string req;
    req.reserve(256 + headers.size() * 48);
    req += "GET ";
    req += url.target;
    req += " HTTP/1.1\r\n";
    req += "Host: ";
    req += url.host_header;
    req += "\r\n";
    req += "Upgrade: websocket\r\n";
    req += "Connection: Upgrade\r\n";
    req += "Sec-WebSocket-Key: ";
    req += ws_key;
    req += "\r\n";
    req += "Sec-WebSocket-Version: 13\r\n";

    for (const auto &[k, v] : headers)
    {
        if (!is_valid_header_name(k) || !is_valid_header_value(v))
            return {};
        // Never send Origin (server/PROTOCOL.md) or Sec-WebSocket-Extensions (no compression)
        // or duplicate mandatory handshake headers.
        if (iequals(k, "Origin") || iequals(k, "Host") || iequals(k, "Upgrade") ||
            iequals(k, "Connection") || iequals(k, "Sec-WebSocket-Key") ||
            iequals(k, "Sec-WebSocket-Version") || iequals(k, "Sec-WebSocket-Extensions"))
            continue;
        req += k;
        req += ": ";
        req += v;
        req += "\r\n";
    }
    req += "\r\n";
    return req;
}

WsHandshakeResponse parse_ws_handshake_response(std::string_view buffer,
                                                std::string_view expected_accept)
{
    WsHandshakeResponse res;
    const std::size_t end_pos = buffer.find("\r\n\r\n");
    if (end_pos == std::string_view::npos)
    {
        if (buffer.size() >= kMaxWsHandshakeResponseBytes)
        {
            res.status = WsHandshakeStatus::protocol_error;
            res.error = "handshake header too large";
            return res;
        }
        res.status = WsHandshakeStatus::incomplete;
        return res;
    }

    const std::size_t head_bytes = end_pos + 4;
    if (head_bytes > kMaxWsHandshakeResponseBytes)
    {
        res.status = WsHandshakeStatus::protocol_error;
        res.error = "handshake header too large";
        return res;
    }
    res.head_bytes = head_bytes;

    const std::string_view head = buffer.substr(0, end_pos);
    const std::size_t first_crlf = head.find("\r\n");
    const std::string_view status_line =
        (first_crlf == std::string_view::npos) ? head : head.substr(0, first_crlf);

    // Expect "HTTP/1.1 NNN..." (or "HTTP/1.0 NNN..." for proxy error responses).
    const bool is_http11 = status_line.starts_with("HTTP/1.1 ");
    const bool is_http10 = status_line.starts_with("HTTP/1.0 ");
    if ((!is_http11 && !is_http10) || status_line.size() < 12)
    {
        res.status = WsHandshakeStatus::protocol_error;
        res.error = "bad status line";
        return res;
    }
    const char d0 = status_line[9];
    const char d1 = status_line[10];
    const char d2 = status_line[11];
    if (d0 < '1' || d0 > '5' || d1 < '0' || d1 > '9' || d2 < '0' || d2 > '9')
    {
        res.status = WsHandshakeStatus::protocol_error;
        res.error = "bad status code";
        return res;
    }
    if (status_line.size() > 12 && status_line[12] != ' ')
    {
        res.status = WsHandshakeStatus::protocol_error;
        res.error = "bad status line";
        return res;
    }
    res.http_status = (d0 - '0') * 100 + (d1 - '0') * 10 + (d2 - '0');

    bool has_upgrade_ws = false;
    bool has_conn_upgrade = false;
    bool has_accept = false;
    bool duplicate_accept = false;
    std::string_view accept_val;
    bool has_extensions = false;

    if (first_crlf != std::string_view::npos)
    {
        std::size_t pos = first_crlf + 2;
        while (pos < head.size())
        {
            const std::size_t next = head.find("\r\n", pos);
            const std::string_view line =
                (next == std::string_view::npos) ? head.substr(pos) : head.substr(pos, next - pos);
            if (!line.empty())
            {
                const std::size_t colon = line.find(':');
                if (colon == std::string_view::npos || colon == 0)
                {
                    res.status = WsHandshakeStatus::protocol_error;
                    res.error = "malformed header";
                    return res;
                }
                const std::string_view name = trim_ows(line.substr(0, colon));
                const std::string_view val = trim_ows(line.substr(colon + 1));

                if (iequals(name, "X-Room-Error"))
                {
                    res.room_error.assign(val.data(), std::min<std::size_t>(val.size(), 64));
                }
                else if (iequals(name, "Retry-After"))
                {
                    int secs = 0;
                    for (char c : val)
                    {
                        if (c < '0' || c > '9')
                        {
                            secs = 0;
                            break;
                        }
                        secs = std::min(86400, secs * 10 + (c - '0'));
                    }
                    res.retry_after_s = secs;
                }
                else if (iequals(name, "Upgrade"))
                {
                    if (token_list_contains(val, "websocket"))
                        has_upgrade_ws = true;
                }
                else if (iequals(name, "Connection"))
                {
                    if (token_list_contains(val, "upgrade"))
                        has_conn_upgrade = true;
                }
                else if (iequals(name, "Sec-WebSocket-Accept"))
                {
                    if (has_accept)
                        duplicate_accept = true;
                    has_accept = true;
                    accept_val = val;
                }
                else if (iequals(name, "Sec-WebSocket-Extensions"))
                {
                    if (!val.empty())
                        has_extensions = true;
                }
            }
            if (next == std::string_view::npos)
                break;
            pos = next + 2;
        }
    }

    if (res.http_status != 101)
    {
        res.status = WsHandshakeStatus::rejected;
        return res;
    }

    if (!is_http11)
    {
        res.status = WsHandshakeStatus::protocol_error;
        res.error = "upgrade requires HTTP/1.1";
        return res;
    }
    if (!has_upgrade_ws || !has_conn_upgrade)
    {
        res.status = WsHandshakeStatus::protocol_error;
        res.error = "missing upgrade headers";
        return res;
    }
    if (!has_accept || duplicate_accept || accept_val != expected_accept)
    {
        res.status = WsHandshakeStatus::protocol_error;
        res.error = "bad Sec-WebSocket-Accept";
        return res;
    }
    if (has_extensions)
    {
        res.status = WsHandshakeStatus::protocol_error;
        res.error = "unexpected Sec-WebSocket-Extensions";
        return res;
    }

    res.status = WsHandshakeStatus::ok;
    return res;
}

std::vector<std::uint8_t> encode_ws_client_frame(WsOpcode opcode, std::string_view payload,
                                                 const std::array<std::uint8_t, 4> &mask)
{
    const std::uint8_t op = static_cast<std::uint8_t>(opcode) & 0x0fu;
    if (is_control_opcode(op) && payload.size() > kMaxWsControlPayloadBytes)
        return {};

    std::size_t hdr_len = 2 + 4;
    if (payload.size() >= 126 && payload.size() <= 65535)
        hdr_len += 2;
    else if (payload.size() > 65535)
        hdr_len += 8;

    std::vector<std::uint8_t> out;
    out.reserve(hdr_len + payload.size());
    out.push_back(static_cast<std::uint8_t>(0x80u | op));

    if (payload.size() < 126)
    {
        out.push_back(static_cast<std::uint8_t>(0x80u | payload.size()));
    }
    else if (payload.size() <= 65535)
    {
        out.push_back(static_cast<std::uint8_t>(0x80u | 126u));
        out.push_back(static_cast<std::uint8_t>((payload.size() >> 8) & 0xffu));
        out.push_back(static_cast<std::uint8_t>(payload.size() & 0xffu));
    }
    else
    {
        out.push_back(static_cast<std::uint8_t>(0x80u | 127u));
        const std::uint64_t len64 = static_cast<std::uint64_t>(payload.size());
        for (int shift = 56; shift >= 0; shift -= 8)
            out.push_back(static_cast<std::uint8_t>((len64 >> shift) & 0xffu));
    }

    out.insert(out.end(), mask.begin(), mask.end());
    for (std::size_t i = 0; i < payload.size(); ++i)
    {
        out.push_back(
            static_cast<std::uint8_t>(static_cast<std::uint8_t>(payload[i]) ^ mask[i & 3u]));
    }
    return out;
}

std::string encode_ws_close_payload(std::uint16_t code)
{
    std::string out(2, '\0');
    out[0] = static_cast<char>((code >> 8) & 0xffu);
    out[1] = static_cast<char>(code & 0xffu);
    return out;
}

WsFrameDecoder::WsFrameDecoder(std::size_t max_message_bytes)
    : max_message_bytes_(max_message_bytes)
{
}

void WsFrameDecoder::reset()
{
    buf_.clear();
    read_pos_ = 0;
    in_fragment_ = false;
    frag_opcode_ = WsOpcode::text;
    frag_buf_.clear();
    failed_ = false;
    fail_reason_.clear();
}

WsDecodedEvent WsFrameDecoder::fail(const char *reason)
{
    failed_ = true;
    fail_reason_ = reason;
    buf_.clear();
    read_pos_ = 0;
    frag_buf_.clear();
    in_fragment_ = false;
    WsDecodedEvent ev;
    ev.kind = WsDecodedKind::error;
    ev.error = fail_reason_;
    return ev;
}

bool WsFrameDecoder::feed(const std::uint8_t *data, std::size_t len)
{
    if (failed_)
        return false;
    if (len == 0)
        return true;
    if (data == nullptr)
        return false;

    if (read_pos_ > 0 && (read_pos_ >= 4096 || read_pos_ == buf_.size()))
    {
        buf_.erase(buf_.begin(), buf_.begin() + static_cast<std::ptrdiff_t>(read_pos_));
        read_pos_ = 0;
    }

    const std::size_t unread = buf_.size() - read_pos_;
    const std::size_t cap = std::max<std::size_t>(max_message_bytes_ * 2 + 1024, 16384);
    if (unread + len > cap)
    {
        (void)fail("receive buffer overflow");
        return false;
    }

    buf_.insert(buf_.end(), data, data + len);
    return true;
}

bool WsFrameDecoder::feed(std::string_view data)
{
    return feed(reinterpret_cast<const std::uint8_t *>(data.data()), data.size());
}

WsDecodedEvent WsFrameDecoder::next()
{
    if (failed_)
    {
        WsDecodedEvent ev;
        ev.kind = WsDecodedKind::error;
        ev.error = fail_reason_;
        return ev;
    }

    for (;;)
    {
        const std::size_t avail = buf_.size() - read_pos_;
        if (avail < 2)
        {
            if (read_pos_ == buf_.size())
            {
                buf_.clear();
                read_pos_ = 0;
            }
            return WsDecodedEvent{};
        }

        const std::uint8_t *p = buf_.data() + read_pos_;
        const std::uint8_t b0 = p[0];
        const std::uint8_t b1 = p[1];

        const bool fin = (b0 & 0x80u) != 0;
        const std::uint8_t rsv = b0 & 0x70u;
        const std::uint8_t op = b0 & 0x0fu;
        const bool masked = (b1 & 0x80u) != 0;
        const std::uint8_t len7 = b1 & 0x7fu;

        if (rsv != 0)
            return fail("reserved bits set");
        if (masked)
            return fail("masked server frame");
        if (!is_known_opcode(op))
            return fail("unknown opcode");

        const bool control = is_control_opcode(op);
        if (control)
        {
            if (!fin)
                return fail("fragmented control frame");
            if (len7 > kMaxWsControlPayloadBytes)
                return fail("control frame too long");
        }
        else
        {
            if (op == static_cast<std::uint8_t>(WsOpcode::continuation))
            {
                if (!in_fragment_)
                    return fail("unexpected continuation frame");
            }
            else
            {
                if (in_fragment_)
                    return fail("data frame during fragmented message");
            }
        }

        std::size_t header_len = 2;
        std::uint64_t payload_len = len7;
        if (len7 == 126)
        {
            if (avail < 4)
                return WsDecodedEvent{};
            payload_len =
                (static_cast<std::uint64_t>(p[2]) << 8) | static_cast<std::uint64_t>(p[3]);
            header_len = 4;
        }
        else if (len7 == 127)
        {
            if (avail < 10)
                return WsDecodedEvent{};
            if ((p[2] & 0x80u) != 0)
                return fail("invalid 64-bit frame length");
            payload_len = 0;
            for (int i = 0; i < 8; ++i)
                payload_len = (payload_len << 8) | static_cast<std::uint64_t>(p[2 + i]);
            header_len = 10;
        }

        if (!control)
        {
            const std::uint64_t accumulated =
                in_fragment_ ? static_cast<std::uint64_t>(frag_buf_.size()) : 0u;
            if (payload_len > max_message_bytes_ || accumulated + payload_len > max_message_bytes_)
                return fail("oversized frame");
        }

        const std::size_t frame_payload_len = static_cast<std::size_t>(payload_len);
        if (avail < header_len + frame_payload_len)
            return WsDecodedEvent{};

        const char *payload_ptr = reinterpret_cast<const char *>(p + header_len);
        read_pos_ += header_len + frame_payload_len;

        if (control)
        {
            WsDecodedEvent ev;
            if (op == static_cast<std::uint8_t>(WsOpcode::ping))
            {
                ev.kind = WsDecodedKind::ping;
                ev.payload.assign(payload_ptr, frame_payload_len);
                return ev;
            }
            if (op == static_cast<std::uint8_t>(WsOpcode::pong))
            {
                ev.kind = WsDecodedKind::pong;
                ev.payload.assign(payload_ptr, frame_payload_len);
                return ev;
            }
            // Close frame (0x8).
            if (frame_payload_len == 1)
                return fail("invalid close payload length");
            ev.kind = WsDecodedKind::close;
            if (frame_payload_len >= 2)
            {
                ev.close_code =
                    (static_cast<int>(static_cast<unsigned char>(payload_ptr[0])) << 8) |
                    static_cast<int>(static_cast<unsigned char>(payload_ptr[1]));
                if (frame_payload_len > 2)
                    ev.payload.assign(payload_ptr + 2, frame_payload_len - 2);
            }
            return ev;
        }

        // Data frame: text, binary, or continuation.
        if (!in_fragment_)
        {
            const WsOpcode data_op = static_cast<WsOpcode>(op);
            if (fin)
            {
                WsDecodedEvent ev;
                ev.kind =
                    (data_op == WsOpcode::binary) ? WsDecodedKind::binary : WsDecodedKind::text;
                ev.payload.assign(payload_ptr, frame_payload_len);
                return ev;
            }
            in_fragment_ = true;
            frag_opcode_ = data_op;
            frag_buf_.assign(payload_ptr, frame_payload_len);
            continue;
        }

        frag_buf_.append(payload_ptr, frame_payload_len);
        if (fin)
        {
            WsDecodedEvent ev;
            ev.kind =
                (frag_opcode_ == WsOpcode::binary) ? WsDecodedKind::binary : WsDecodedKind::text;
            ev.payload = std::move(frag_buf_);
            frag_buf_.clear();
            in_fragment_ = false;
            return ev;
        }
    }
}

} // namespace hui::online
