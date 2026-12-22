// GoldenNote - Phone Host: readers for what a phone sends: HTTP heads, WebSocket frames, messages.
// Copyright (C) 2026 GoldenNote contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// Pure functions over bytes already received. Every byte is hostile: anything that is not
// exactly what our page sends through a browser is refused, nothing is repaired or guessed.

#pragma once

#include <cstddef>
#include <cstdint>
#include <string_view>

namespace hui::net
{
constexpr std::size_t kMaxHead = 8192;    // request line and headers
constexpr std::size_t kMaxMessage = 8192; // one POST body or WebSocket message (T-027's limit)
constexpr std::size_t kMaxHeaders = 64;
constexpr std::size_t kMaxNotes = 12; // per batch
constexpr std::size_t kCodeLength = 8;

enum class Parse
{
    incomplete, // so far so good, more bytes needed
    ok,
    bad,
};

// Views into the bytes given to parse_head; empty when the header was absent.
struct HttpHead
{
    std::string_view method;
    std::string_view target;
    std::string_view host;
    std::string_view origin;
    std::string_view upgrade;
    std::string_view connection;
    std::string_view websocket_key;
    std::string_view websocket_version;
    std::string_view content_type;
    bool has_length = false;
    bool transfer_encoding = false;
    bool expect = false;
    std::size_t length = 0; // Content-Length; values over 9 digits are refused
    std::size_t bytes = 0;  // of the head, including the empty line
};
Parse parse_head(std::string_view input, HttpHead &head) noexcept;

// "Upgrade" in "keep-alive, Upgrade", without regard to case.
bool list_has(std::string_view list, std::string_view word) noexcept;
bool same_ignoring_case(std::string_view a, std::string_view b) noexcept;

struct WsFrame
{
    enum class Kind : std::uint8_t
    {
        text = 1,
        close = 8,
        ping = 9,
        pong = 10,
    };
    Kind kind = Kind::text;
    std::size_t header_bytes = 0;
    std::size_t payload_bytes = 0;
    std::uint8_t mask[4] = {};
};
// Only complete (unfragmented), masked frames of at most kMaxMessage bytes. `ok` once the
// whole frame is in `input`; `bad` as early as the header shows it.
Parse parse_ws_frame(const std::uint8_t *input, std::size_t size, WsFrame &frame) noexcept;
void ws_unmask(std::uint8_t *payload, std::size_t size, const std::uint8_t mask[4]) noexcept;

struct Note
{
    double time_ms = 0; // on the phone's own clock
    float hz = 0;       // 0: no pitch
    float db = 0;
};

// One JSON object from our page:
//   {"code":"ABCDEFGH","id":"16 hex digits","seq":0}                      joining
//   {"seq":0,"offset":1.5,"rtt":4.2,"notes":[[time_ms,hz,db], ...]}       a batch
// A POST batch has both parts in one object.
struct Tone
{
    double time_ms;
    float power, purity;
};
struct Message
{
    int saved_ms = -1;
    std::size_t tone_count = 0;
    Tone tones[120]{};
    bool has_code = false;
    bool has_id = false;
    bool has_seq = false;
    bool has_offset = false;
    bool has_rtt = false;
    char code[kCodeLength + 1] = {};
    std::uint64_t id = 0;
    std::uint32_t seq = 0;
    double offset_ms = 0; // add to the phone's clock to get the console's
    double rtt_ms = 0;
    std::size_t note_count = 0;
    Note notes[kMaxNotes];

    [[nodiscard]] bool is_join() const noexcept
    {
        return has_code && has_id && has_seq && !tone_count;
    }
    [[nodiscard]] bool is_batch() const noexcept
    {
        return saved_ms < 0 && has_seq && has_offset && has_rtt && note_count > 0;
    }
};
// Known keys only, each at most once; plain decimal numbers; no escapes. False: refuse it.
bool parse_message(std::string_view text, Message &message) noexcept;

// Base64 of 16 bytes: the only form a Sec-WebSocket-Key may have.
bool valid_websocket_key(std::string_view key) noexcept;

// Milliseconds with three decimals, without the locale or the console's printf of doubles.
std::size_t format_ms(char *out, std::size_t size, std::int64_t nanoseconds) noexcept;
} // namespace hui::net
