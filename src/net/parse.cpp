// GoldenNote - Phone Host: readers for what a phone sends: HTTP heads, WebSocket frames, messages.
// Copyright (C) 2026 GoldenNote contributors
// SPDX-License-Identifier: GPL-3.0-or-later

#include "net/parse.hpp"
#include "core/settings.hpp"

#include <cstdio>

namespace hui::net
{
namespace
{
char lower(char c) noexcept
{
    return c >= 'A' && c <= 'Z' ? static_cast<char>(c - 'A' + 'a') : c;
}

bool digit(char c) noexcept
{
    return c >= '0' && c <= '9';
}

// RFC 9110 "token", for header names and methods.
bool token_character(char c) noexcept
{
    if (digit(c) || (lower(c) >= 'a' && lower(c) <= 'z'))
        return true;
    for (const char other : std::string_view{"!#$%&'*+-.^_`|~"})
    {
        if (c == other)
            return true;
    }
    return false;
}

std::string_view part(std::string_view text, std::size_t from, std::size_t to) noexcept
{
    return {text.data() + from, to - from};
}

std::string_view trim(std::string_view text) noexcept
{
    std::size_t from = 0;
    std::size_t to = text.size();
    while (from < to && (text[from] == ' ' || text[from] == '\t'))
        ++from;
    while (to > from && (text[to - 1] == ' ' || text[to - 1] == '\t'))
        --to;
    return part(text, from, to);
}

bool parse_request_line(std::string_view line, HttpHead &head) noexcept
{
    std::size_t first = 0;
    while (first < line.size() && token_character(line[first]))
        ++first;
    if (first == 0 || first >= line.size() || line[first] != ' ')
        return false;
    std::size_t second = first + 1;
    while (second < line.size() && line[second] > ' ' && line[second] < 0x7f)
        ++second;
    if (second == first + 1 || second >= line.size() || line[second] != ' ')
        return false;
    head.method = part(line, 0, first);
    head.target = part(line, first + 1, second);
    return part(line, second + 1, line.size()) == "HTTP/1.1";
}

bool parse_header(std::string_view line, HttpHead &head) noexcept
{
    std::size_t colon = 0;
    while (colon < line.size() && token_character(line[colon]))
        ++colon;
    if (colon == 0 || colon >= line.size() || line[colon] != ':')
        return false; // also refuses folded lines and a space before the colon
    const std::string_view name = part(line, 0, colon);
    const std::string_view value = trim(part(line, colon + 1, line.size()));
    for (const char c : value)
    {
        if ((static_cast<unsigned char>(c) < ' ' && c != '\t') || c == 0x7f)
            return false;
    }

    struct Wanted
    {
        std::string_view name;
        std::string_view *value;
    };
    const Wanted wanted[] = {
        {"host", &head.host},
        {"origin", &head.origin},
        {"upgrade", &head.upgrade},
        {"connection", &head.connection},
        {"sec-websocket-key", &head.websocket_key},
        {"sec-websocket-version", &head.websocket_version},
        {"content-type", &head.content_type},
    };
    for (const Wanted &entry : wanted)
    {
        if (!same_ignoring_case(name, entry.name))
            continue;
        // A second one, or an empty one, could be read in two ways.
        if (entry.value->data() != nullptr || value.empty())
            return false;
        *entry.value = value;
        return true;
    }
    if (same_ignoring_case(name, "content-length"))
    {
        if (head.has_length || value.empty() || value.size() > 9)
            return false;
        head.has_length = true;
        for (const char c : value)
        {
            if (!digit(c))
                return false;
            head.length = head.length * 10 + static_cast<std::size_t>(c - '0');
        }
    }
    else if (same_ignoring_case(name, "transfer-encoding"))
        head.transfer_encoding = true;
    else if (same_ignoring_case(name, "expect"))
        head.expect = true;
    return true;
}

// Reads the JSON subset of parse_message.
class Reader
{
  public:
    explicit Reader(std::string_view text) noexcept : text_{text}
    {
    }

    // Skips white space, then takes `c` if it is next.
    bool take(char c) noexcept
    {
        space();
        if (at_ >= text_.size() || text_[at_] != c)
            return false;
        ++at_;
        return true;
    }

    bool finished() noexcept
    {
        space();
        return at_ == text_.size();
    }

    // Printable ASCII without escapes; everything our page sends fits.
    bool string(std::string_view &out) noexcept
    {
        if (!take('"'))
            return false;
        const std::size_t from = at_;
        while (at_ < text_.size() && text_[at_] != '"')
        {
            const char c = text_[at_];
            if (c < ' ' || c >= 0x7f || c == '\\')
                return false;
            ++at_;
        }
        if (at_ >= text_.size())
            return false;
        out = part(text_, from, at_);
        ++at_;
        return true;
    }

    // At most 12 digits before and 6 after the point, so that a double holds it exactly
    // enough; no exponent, no infinity, no NaN.
    bool number(double &out) noexcept
    {
        space();
        bool negative = false;
        if (at_ < text_.size() && text_[at_] == '-')
        {
            negative = true;
            ++at_;
        }
        std::int64_t whole = 0;
        std::size_t digits = 0;
        const std::size_t from = at_;
        for (; at_ < text_.size() && digit(text_[at_]); ++at_, ++digits)
        {
            if (digits == 12)
                return false;
            whole = whole * 10 + (text_[at_] - '0');
        }
        if (digits == 0 || (digits > 1 && text_[from] == '0'))
            return false;
        double value = static_cast<double>(whole);
        if (at_ < text_.size() && text_[at_] == '.')
        {
            ++at_;
            std::int64_t fraction = 0;
            double scale = 1;
            for (digits = 0; at_ < text_.size() && digit(text_[at_]); ++at_, ++digits)
            {
                if (digits == 6)
                    return false;
                fraction = fraction * 10 + (text_[at_] - '0');
                scale *= 10;
            }
            if (digits == 0)
                return false;
            value += static_cast<double>(fraction) / scale;
        }
        out = negative ? -value : value;
        return true;
    }

  private:
    void space() noexcept
    {
        while (at_ < text_.size() && (text_[at_] == ' ' || text_[at_] == '\t' ||
                                      text_[at_] == '\n' || text_[at_] == '\r'))
            ++at_;
    }

    std::string_view text_;
    std::size_t at_ = 0;
};

bool parse_notes(Reader &reader, Message &message) noexcept
{
    if (!reader.take('['))
        return false;
    do
    {
        if (message.note_count == kMaxNotes)
            return false;
        double time = 0;
        double hz = 0;
        double db = 0;
        if (!reader.take('[') || !reader.number(time) || !reader.take(',') || !reader.number(hz) ||
            !reader.take(',') || !reader.number(db) || !reader.take(']'))
            return false;
        // The detector finds 70 to 1100 Hz; levels are dBFS (T-027's limits).
        if ((hz != 0 && (hz < 50 || hz > 1200)) || db < -120 || db > 30)
            return false;
        message.notes[message.note_count++] = {time, static_cast<float>(hz),
                                               static_cast<float>(db)};
    } while (reader.take(','));
    return reader.take(']');
}

bool parse_id(std::string_view text, std::uint64_t &id) noexcept
{
    if (text.size() != 16)
        return false;
    for (const char c : text)
    {
        if (!digit(c) && (c < 'a' || c > 'f'))
            return false;
        id = id << 4 | static_cast<std::uint64_t>(digit(c) ? c - '0' : c - 'a' + 10);
    }
    return true;
}

bool parse_code(std::string_view text, char (&code)[kCodeLength + 1]) noexcept
{
    if (text.size() != kCodeLength)
        return false;
    for (std::size_t i = 0; i < kCodeLength; ++i)
        code[i] = text[i];
    return true;
}
} // namespace

bool same_ignoring_case(std::string_view a, std::string_view b) noexcept
{
    if (a.size() != b.size())
        return false;
    for (std::size_t i = 0; i < a.size(); ++i)
    {
        if (lower(a[i]) != lower(b[i]))
            return false;
    }
    return true;
}

bool list_has(std::string_view list, std::string_view word) noexcept
{
    std::size_t from = 0;
    for (std::size_t i = 0; i <= list.size(); ++i)
    {
        if (i < list.size() && list[i] != ',')
            continue;
        if (same_ignoring_case(trim(part(list, from, i)), word))
            return true;
        from = i + 1;
    }
    return false;
}

Parse parse_head(std::string_view input, HttpHead &head) noexcept
{
    head = {};
    std::size_t from = 0;
    std::size_t lines = 0;
    for (std::size_t i = 0; i < input.size(); ++i)
    {
        if (i >= kMaxHead)
            return Parse::bad;
        if (input[i] != '\n')
            continue;
        if (i == from || input[i - 1] != '\r')
            return Parse::bad; // a bare line feed
        const std::string_view line = part(input, from, i - 1);
        from = i + 1;
        if (lines++ == 0)
        {
            if (!parse_request_line(line, head))
                return Parse::bad;
        }
        else if (line.empty())
        {
            head.bytes = from;
            return Parse::ok;
        }
        else if (lines > kMaxHeaders + 1 || !parse_header(line, head))
            return Parse::bad;
    }
    return input.size() >= kMaxHead ? Parse::bad : Parse::incomplete;
}

Parse parse_ws_frame(const std::uint8_t *input, std::size_t size, WsFrame &frame) noexcept
{
    if (size < 1)
        return Parse::incomplete;
    const std::uint8_t first = input[0];
    // FIN set, no extension bits, one of four kinds.
    if (first != 0x81 && first != 0x88 && first != 0x89 && first != 0x8a)
        return Parse::bad;
    frame.kind = static_cast<WsFrame::Kind>(first & 0x0f);
    if (size < 2)
        return Parse::incomplete;
    if ((input[1] & 0x80) == 0)
        return Parse::bad; // a browser always masks
    std::size_t length = input[1] & 0x7f;
    std::size_t at = 2;
    if (length == 127)
        return Parse::bad;
    if (length == 126)
    {
        if (frame.kind != WsFrame::Kind::text)
            return Parse::bad;
        if (size < 4)
            return Parse::incomplete;
        length = static_cast<std::size_t>(input[2]) << 8 | input[3];
        at = 4;
        if (length < 126 || length > kMaxMessage)
            return Parse::bad;
    }
    if (size < at + 4)
        return Parse::incomplete;
    for (std::size_t i = 0; i < 4; ++i)
        frame.mask[i] = input[at + i];
    frame.header_bytes = at + 4;
    frame.payload_bytes = length;
    return size < frame.header_bytes + length ? Parse::incomplete : Parse::ok;
}

void ws_unmask(std::uint8_t *payload, std::size_t size, const std::uint8_t mask[4]) noexcept
{
    for (std::size_t i = 0; i < size; ++i)
        payload[i] = static_cast<std::uint8_t>(payload[i] ^ mask[i & 3]);
}

bool parse_message(std::string_view text, Message &message) noexcept
{
    message = {};
    if (text.size() > kMaxMessage)
        return false;
    Reader reader{text};
    if (!reader.take('{'))
        return false;
    do
    {
        std::string_view key;
        std::string_view value;
        double number = 0;
        if (!reader.string(key) || !reader.take(':'))
            return false;
        if (key == "code" && !message.has_code)
            message.has_code = reader.string(value) && parse_code(value, message.code);
        else if (key == "id" && !message.has_id)
            message.has_id = reader.string(value) && parse_id(value, message.id);
        else if (key == "delay" && message.saved_ms < 0)
        {
            if (!reader.number(number) || number < 0 || number > Settings::kMaxDelay ||
                int(number) != number)
                return false;
            message.saved_ms = int(number);
        }
        else if (key == "tones" && !message.tone_count)
        {
            if (!reader.take('['))
                return false;
            do
            {
                double time, power, purity;
                if (message.tone_count == std::size(message.tones) || !reader.take('[') ||
                    !reader.number(time) || !reader.take(',') || !reader.number(power) ||
                    !reader.take(',') || !reader.number(purity) || !reader.take(']') || power < 0 ||
                    power > 1e8 || purity < 0 || purity > 1)
                    return false;
                message.tones[message.tone_count++] = {time, float(power * 1e-8), float(purity)};
            } while (reader.take(','));
            if (!reader.take(']'))
                return false;
        }
        else if (key == "seq" && !message.has_seq)
        {
            if (!reader.number(number) || number < 0 || number > 2e9)
                return false;
            message.seq = static_cast<std::uint32_t>(number);
            message.has_seq = static_cast<double>(message.seq) == number;
        }
        else if (key == "offset" && !message.has_offset)
            message.has_offset = reader.number(message.offset_ms);
        else if (key == "rtt" && !message.has_rtt)
            message.has_rtt = reader.number(message.rtt_ms) && message.rtt_ms >= 0;
        else if (key == "notes" && message.note_count == 0)
        {
            if (!parse_notes(reader, message))
                return false;
            continue;
        }
        else
            return false;
        // Whatever was just read must have been good.
        if ((key == "code" && !message.has_code) || (key == "id" && !message.has_id) ||
            (key == "seq" && !message.has_seq) || (key == "offset" && !message.has_offset) ||
            (key == "rtt" && !message.has_rtt))
            return false;
    } while (reader.take(','));
    return reader.take('}') && reader.finished();
}

bool valid_websocket_key(std::string_view key) noexcept
{
    if (key.size() != 24 || key[22] != '=' || key[23] != '=')
        return false;
    for (std::size_t i = 0; i < 22; ++i)
    {
        const char c = key[i];
        if (!digit(c) && (lower(c) < 'a' || lower(c) > 'z') && c != '+' && c != '/')
            return false;
    }
    // The last character carries two bits of the key; the rest of it must be zero.
    return key[21] == 'A' || key[21] == 'Q' || key[21] == 'g' || key[21] == 'w';
}

std::size_t format_ms(char *out, std::size_t size, std::int64_t nanoseconds) noexcept
{
    const std::int64_t microseconds = nanoseconds / 1000;
    const int length =
        std::snprintf(out, size, "%lld.%03lld", static_cast<long long>(microseconds / 1000),
                      static_cast<long long>(microseconds % 1000));
    return length > 0 && static_cast<std::size_t>(length) < size ? static_cast<std::size_t>(length)
                                                                 : 0;
}
} // namespace hui::net
