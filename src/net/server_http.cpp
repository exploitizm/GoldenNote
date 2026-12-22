// GoldenNote - Phone Host: what the server says to a phone: the page, the clock, the notes.
// Copyright (C) 2026 GoldenNote contributors
// SPDX-License-Identifier: GPL-3.0-or-later

#include "net/server.hpp"

#include <cstdio>
#include <cstring>

#include <openssl/evp.h>

namespace hui::net
{
namespace
{
constexpr std::int64_t kSecond = 1'000'000'000;
constexpr std::string_view kText = "text/plain";
constexpr std::string_view kJson = "application/json";

constexpr std::uint8_t kOpText = 1;
constexpr std::uint8_t kOpClose = 8;
constexpr std::uint8_t kOpPong = 10;

// WebSocket close codes: the standard ones, and two of ours.
constexpr std::uint16_t kCloseProtocol = 1002;
constexpr std::uint16_t kClosePolicy = 1008;
constexpr std::uint16_t kCloseRefused = 4001;
constexpr std::uint16_t kCloseReplaced = 4002;

const char *reason(int code) noexcept
{
    switch (code)
    {
    case 101:
        return "Switching Protocols";
    case 200:
        return "OK";
    case 400:
        return "Bad Request";
    case 403:
        return "Forbidden";
    case 404:
        return "Not Found";
    case 405:
        return "Method Not Allowed";
    case 409:
        return "Conflict";
    case 410:
        return "Gone";
    case 413:
        return "Content Too Large";
    case 415:
        return "Unsupported Media Type";
    case 417:
        return "Expectation Failed";
    case 429:
        return "Too Many Requests";
    default:
        return "Error";
    }
}

// "/" as typed, or with a code as in the QR code. The page reads the code itself; a wrong
// one is noticed when it joins, and the page can then say so.
bool is_page(std::string_view target) noexcept
{
    if (target == "/")
        return true;
    constexpr std::string_view start = "/?c=";
    if (target.size() != start.size() + kCodeLength ||
        !same_ignoring_case({target.data(), start.size()}, start))
        return false;
    for (std::size_t i = start.size(); i < target.size(); ++i)
    {
        // Typed from the screen, small letters are fine too.
        const char c = target[i];
        if ((c < 'A' || c > 'Z') && (c < 'a' || c > 'z') && (c < '0' || c > '9'))
            return false;
    }
    return true;
}

bool is_json(std::string_view type) noexcept
{
    const std::size_t end = type.find(';');
    while (!type.empty() && (type.size() > end || type.back() == ' '))
        type.remove_suffix(1);
    return same_ignoring_case(type, kJson);
}

const char *join_error(int result) noexcept
{
    static const char *const texts[] = {"", "{\"error\":\"code\"}", "{\"error\":\"wait\"}",
                                        "{\"error\":\"full\"}"};
    return texts[result];
}
} // namespace

void Server::answer(Connection &c, int code, std::string_view type, std::string_view body,
                    bool copy_body) noexcept
{
    // The page may load nothing and talk to nobody but this server. It is never kept, so the
    // next start's page is always the current one.
    const int length = std::snprintf(
        c.out.data(), c.out.size(),
        "HTTP/1.1 %d %s\r\n"
        "Content-Type: %.*s%s\r\n"
        "Content-Length: %zu\r\n"
        "Cache-Control: no-store\r\n"
        "X-Content-Type-Options: nosniff\r\n"
        "Referrer-Policy: no-referrer\r\n"
        "Content-Security-Policy: default-src 'self'; img-src 'self' data:; object-src 'none'; "
        "base-uri 'none'; form-action 'none'; frame-ancestors 'none'; connect-src 'self' wss://%s"
        "\r\n%s\r\n",
        code, reason(code), static_cast<int>(type.size()), type.data(),
        type == "image/png" ? "" : "; charset=utf-8", body.size(), host_,
        c.close_after ? "Connection: close\r\n" : "");
    c.out_size = static_cast<std::size_t>(length); // at most about 600 of 2048
    c.out_sent = 0;
    c.body = {};
    if (!copy_body)
        c.body = body;
    else if (body.size() <= c.out.size() - c.out_size)
    {
        std::memcpy(c.out.data() + c.out_size, body.data(), body.size());
        c.out_size += body.size();
    }
    c.deadline_ns = monotonic_ns() + 15 * kSecond;
}

void Server::refuse(Connection &c, int code) noexcept
{
    ++now_.counters.bad_requests;
    c.close_after = true;
    answer(c, code, kText, reason(code), false);
}

bool Server::do_http(Connection &c, std::int64_t now_ns) noexcept
{
    if (c.call || output_waiting(c) || c.in_size == 0)
        return false;
    if (!c.active)
    {
        // The whole request has to arrive in this time, however many pieces it comes in.
        c.active = true;
        c.deadline_ns = now_ns + 8 * kSecond;
    }
    const std::string_view input{c.in.data(), c.in_size};
    HttpHead head;
    const Parse parsed = parse_head(input, head);
    if (parsed == Parse::incomplete)
        return false;
    const auto stop = [&](int code)
    {
        refuse(c, code);
        c.in_size = 0;
        return true;
    };
    // The Host check also keeps out web pages elsewhere that point a name of theirs at us.
    if (parsed == Parse::bad || head.host != host_ || head.transfer_encoding)
        return stop(400);
    if (head.expect)
        return stop(417);
    const bool is_post = head.method == "POST";
    if (!is_post && head.method != "GET")
        return stop(405);
    if ((is_post || head.target == "/wss") && head.origin != origin_)
        return stop(403);
    std::string_view body;
    if (is_post)
    {
        if (head.target != "/join" && head.target != "/post" &&
            !head.target.starts_with("/party?c="))
            return stop(404);
        if (!head.has_length || head.length > kMaxMessage)
            return stop(413);
        if (!is_json(head.content_type))
            return stop(415);
        if (input.size() < head.bytes + head.length)
            return false;
        body = {input.data() + head.bytes, head.length};
    }
    else if (head.has_length)
        return stop(400);

    if (!guests_.get(c.address, now_ns).requests.take(now_ns))
        return stop(429);
    ++now_.counters.requests;
    const std::size_t used = head.bytes + body.size();
    if (is_post)
        post(c, head, body, now_ns);
    else
        get(c, head, now_ns);
    consume(c, used);
    return true;
}

void Server::get(Connection &c, const HttpHead &head, std::int64_t now_ns) noexcept
{
    if (head.target == "/clock")
    {
        char text[32];
        const std::size_t size = format_ms(text, sizeof(text), monotonic_ns());
        answer(c, 200, kText, {text, size}, true);
        return;
    }
    if (head.target == "/wss")
    {
        upgrade(c, head, now_ns);
        return;
    }
    const bool page = is_page(head.target);
    const std::string_view path = page ? std::string_view{"/"} : head.target;
    for (std::size_t i = 0; i < config_.file_count; ++i)
    {
        const PageFile &file = config_.files[i];
        if (file.path != path)
            continue;
        if (page)
        {
            ++now_.counters.pages;
            log_event("page opened by .%u", static_cast<unsigned>(c.address & 0xff));
        }
        answer(c, 200, file.type, file.body, false);
        return;
    }
    ++now_.counters.bad_requests;
    answer(c, 404, kText, reason(404), false);
}

Server::Join Server::try_join(const Message &message, std::uint32_t address, bool by_post,
                              std::int64_t now_ns, int &phone) noexcept
{
    Guests::Guest &guest = guests_.get(address, now_ns);
    if (!guest.may_try_code(now_ns))
        return Join::blocked;
    if (!same_code(message.code, code_))
    {
        ++now_.counters.wrong_codes;
        guest.wrong_code(now_ns);
        log_event("wrong code from .%u", static_cast<unsigned>(address & 0xff));
        return Join::wrong_code;
    }
    phone = phones_.join(message.id, message.seq, static_cast<std::uint8_t>(address & 0xff),
                         by_post, now_ns, message.saved_ms, hold_.load());
    if (phone < 0)
    {
        ++now_.counters.full;
        log_event("no place left for .%u", static_cast<unsigned>(address & 0xff));
        return Join::full;
    }
    publish();
    log_event("singer %d joined from .%u by %s", phone + 1, static_cast<unsigned>(address & 0xff),
              by_post ? "POST" : "WebSocket");
    // A phone that woke up connects again long before its old connection is seen to be dead.
    for (Connection &other : connections_)
    {
        if (other.stage == Stage::websocket && other.phone == phone)
        {
            other.phone = -1;
            ws_close(other, kCloseReplaced, now_ns);
            serve(other, now_ns); // nothing else would send it
        }
    }
    return Join::ok;
}

void Server::post(Connection &c, const HttpHead &head, std::string_view body,
                  std::int64_t now_ns) noexcept
{
    if (head.target.starts_with("/party?c="))
    {
        auto code = head.target.substr(9);
        char supplied[kCodeLength + 1] = {};
        auto &guest = guests_.get(c.address, now_ns);
        if (code.size() == kCodeLength)
            std::memcpy(supplied, code.data(), kCodeLength);
        if (!guest.may_try_code(now_ns) || !same_code(supplied, code_))
        {
            guest.wrong_code(now_ns);
            refuse(c, 403);
            return;
        }
        if (!config_.companion)
            answer(c, 200, kJson, "{}", false);
        else if (!(c.call = config_.companion->submit(body)))
            refuse(c, 429);
        return;
    }
    Message message;
    const bool joining = head.target == "/join";
    if (!parse_message(body, message) || !message.has_code || !message.has_id ||
        !(joining ? message.is_join() && message.note_count == 0 : message.is_batch()))
    {
        ++now_.counters.bad_messages;
        refuse(c, 400);
        return;
    }
    int phone = -1;
    if (joining)
    {
        const Join result = try_join(message, c.address, true, now_ns, phone);
        if (result != Join::ok)
        {
            answer(c,
                   result == Join::blocked ? 429
                   : result == Join::full  ? 409
                                           : 403,
                   kJson, join_error(static_cast<int>(result)), true);
            return;
        }
    }
    else
    {
        // Every batch shows the code again: there is no connection that could remember it.
        Guests::Guest &guest = guests_.get(c.address, now_ns);
        if (!guest.may_try_code(now_ns) || !same_code(message.code, code_))
        {
            ++now_.counters.wrong_codes;
            guest.wrong_code(now_ns);
            answer(c, 403, kJson, join_error(static_cast<int>(Join::wrong_code)), true);
            return;
        }
        phone = phones_.find(message.id);
        if (phone < 0 || !phones_.stats(phone).by_post || !phones_.stats(phone).connected)
        {
            answer(c, 410, kJson, "{\"error\":\"join\"}", true);
            return;
        }
        if (receive(phone, message, now_ns) == BatchResult::wrong_time)
        {
            answer(c, 409, kJson, "{\"error\":\"clock\"}", true);
            return;
        }
    }
    char text[128];
    const int length = reply(text, sizeof(text), phone);
    answer(c, 200, kJson, {text, static_cast<std::size_t>(length)}, true);
}

void Server::upgrade(Connection &c, const HttpHead &head, std::int64_t now_ns) noexcept
{
    if (!same_ignoring_case(head.upgrade, "websocket") || !list_has(head.connection, "upgrade") ||
        head.websocket_version != "13" || !valid_websocket_key(head.websocket_key))
    {
        refuse(c, 400);
        return;
    }
    // RFC 6455: proves to the browser that the answer is not a stale or foreign one.
    char text[24 + 36];
    std::memcpy(text, head.websocket_key.data(), 24);
    std::memcpy(text + 24, "258EAFA5-E914-47DA-95CA-C5AB0DC85B11", 36);
    unsigned char digest[EVP_MAX_MD_SIZE];
    unsigned char accept[EVP_MAX_MD_SIZE * 2];
    if (EVP_Digest(text, sizeof(text), digest, nullptr, EVP_sha1(), nullptr) != 1 ||
        EVP_EncodeBlock(accept, digest, 20) != 28)
    {
        refuse(c, 400);
        return;
    }
    const int length = std::snprintf(c.out.data(), c.out.size(),
                                     "HTTP/1.1 101 %s\r\nUpgrade: websocket\r\n"
                                     "Connection: Upgrade\r\nSec-WebSocket-Accept: %s\r\n\r\n",
                                     reason(101), reinterpret_cast<const char *>(accept));
    c.out_size = static_cast<std::size_t>(length);
    c.out_sent = 0;
    c.body = {};
    c.stage = Stage::websocket;
    c.deadline_ns = now_ns + 8 * kSecond; // to show the code
    ++now_.counters.websockets;
}

// ---------------------------------------------------------------------------
// WebSocket

// False when the buffer is full, which only a phone that doesn't read can cause.
bool Server::ws_send(Connection &c, std::uint8_t kind, std::string_view payload) noexcept
{
    if (payload.size() > 125 || c.out_size + 2 + payload.size() > c.out.size())
        return false;
    c.out[c.out_size++] = static_cast<char>(0x80 | kind);
    c.out[c.out_size++] = static_cast<char>(payload.size());
    if (!payload.empty())
        std::memcpy(c.out.data() + c.out_size, payload.data(), payload.size());
    c.out_size += payload.size();
    return true;
}

void Server::ws_close(Connection &c, std::uint16_t code, std::int64_t now_ns) noexcept
{
    const char payload[2] = {static_cast<char>(code >> 8), static_cast<char>(code & 0xff)};
    c.close_after = true;
    c.in_size = 0;
    if (!ws_send(c, kOpClose, {payload, 2}))
        finish(c, now_ns);
    else if (c.deadline_ns > now_ns + 2 * kSecond)
        c.deadline_ns = now_ns + 2 * kSecond;
}

bool Server::do_websocket(Connection &c, std::int64_t now_ns) noexcept
{
    bool moved = false;
    while (c.stage == Stage::websocket && !c.close_after && c.in_size != 0)
    {
        auto *bytes = reinterpret_cast<std::uint8_t *>(c.in.data());
        WsFrame frame;
        const Parse parsed = parse_ws_frame(bytes, c.in_size, frame);
        if (parsed == Parse::incomplete)
            break;
        moved = true;
        if (parsed == Parse::bad || !c.messages.take(now_ns))
        {
            ++now_.counters.bad_messages;
            ws_close(c, parsed == Parse::bad ? kCloseProtocol : kClosePolicy, now_ns);
            break;
        }
        std::uint8_t *payload = bytes + frame.header_bytes;
        ws_unmask(payload, frame.payload_bytes, frame.mask);
        const std::string_view text{reinterpret_cast<const char *>(payload), frame.payload_bytes};
        if (c.phone >= 0)
            c.deadline_ns = now_ns + 15 * kSecond;
        switch (frame.kind)
        {
        case WsFrame::Kind::text:
            on_message(c, text, now_ns);
            break;
        case WsFrame::Kind::close:
            ws_close(c, 1000, now_ns);
            break;
        case WsFrame::Kind::ping:
            if (!ws_send(c, kOpPong, text))
                finish(c, now_ns);
            break;
        case WsFrame::Kind::pong:
            break;
        }
        if (c.stage == Stage::websocket && !c.close_after)
            consume(c, frame.header_bytes + frame.payload_bytes);
    }
    return moved;
}

void Server::on_message(Connection &c, std::string_view text, std::int64_t now_ns) noexcept
{
    Message message;
    const bool good = parse_message(text, message) &&
                      (c.phone < 0 ? message.is_join() && message.note_count == 0
                                   : message.is_batch() && !message.has_code && !message.has_id);
    if (!good)
    {
        ++now_.counters.bad_messages;
        ws_close(c, kClosePolicy, now_ns);
        return;
    }
    if (c.phone >= 0)
    {
        if (receive(c.phone, message, now_ns) == BatchResult::wrong_time && !output_waiting(c))
            (void)ws_send(c, kOpText, "{\"error\":\"clock\"}");
        return;
    }
    int phone = -1;
    const Join result = try_join(message, c.address, false, now_ns, phone);
    if (result != Join::ok)
    {
        (void)ws_send(c, kOpText, join_error(static_cast<int>(result)));
        ws_close(c, kCloseRefused, now_ns);
        return;
    }
    c.phone = phone;
    c.next_ping_ns = now_ns; // the first one tells the page its number
    c.deadline_ns = now_ns + 15 * kSecond;
}
} // namespace hui::net
