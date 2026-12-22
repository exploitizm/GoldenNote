// GoldenNote - UltraStar chart parser: decoding, headers, notes, phrases, voices.
// Copyright (C) 2026 GoldenNote contributors
// SPDX-License-Identifier: GPL-3.0-or-later

#include "karaoke/chart.hpp"

#include <algorithm>
#include <charconv>
#include <climits>
#include <cmath>
#include <cstdint>
#include <system_error>

namespace karaoke
{
namespace
{

bool is_space(char c)
{
    return c == ' ' || c == '\t' || c == '\v' || c == '\f';
}

std::string_view trim(std::string_view s)
{
    while (!s.empty() && is_space(s.front()))
    {
        s.remove_prefix(1);
    }
    while (!s.empty() && is_space(s.back()))
    {
        s.remove_suffix(1);
    }
    return s;
}

char ascii_upper(char c)
{
    return (c >= 'a' && c <= 'z') ? static_cast<char>(c - 'a' + 'A') : c;
}

bool iequals(std::string_view a, std::string_view b)
{
    if (a.size() != b.size())
    {
        return false;
    }
    for (std::size_t i = 0; i < a.size(); ++i)
    {
        if (ascii_upper(a[i]) != ascii_upper(b[i]))
        {
            return false;
        }
    }
    return true;
}

std::string upper(std::string_view s)
{
    std::string out(s);
    for (char &c : out)
    {
        c = ascii_upper(c);
    }
    return out;
}

// ---------------------------------------------------------------------------------------------
// Text decoding

bool is_valid_utf8(std::string_view s)
{
    std::size_t i = 0;
    while (i < s.size())
    {
        const auto b0 = static_cast<unsigned char>(s[i]);
        if (b0 < 0x80)
        {
            ++i;
            continue;
        }
        std::size_t extra = 0;
        std::uint32_t cp = 0;
        std::uint32_t min = 0;
        if ((b0 & 0xE0) == 0xC0)
        {
            extra = 1;
            cp = b0 & 0x1F;
            min = 0x80;
        }
        else if ((b0 & 0xF0) == 0xE0)
        {
            extra = 2;
            cp = b0 & 0x0F;
            min = 0x800;
        }
        else if ((b0 & 0xF8) == 0xF0)
        {
            extra = 3;
            cp = b0 & 0x07;
            min = 0x10000;
        }
        else
        {
            return false;
        }
        if (s.size() - i <= extra)
        {
            return false;
        }
        for (std::size_t k = 1; k <= extra; ++k)
        {
            const auto b = static_cast<unsigned char>(s[i + k]);
            if ((b & 0xC0) != 0x80)
            {
                return false;
            }
            cp = (cp << 6) | (b & 0x3F);
        }
        if (cp < min || cp > 0x10FFFF || (cp >= 0xD800 && cp <= 0xDFFF))
        {
            return false;
        }
        i += extra + 1;
    }
    return true;
}

void append_utf8(std::string &out, std::uint32_t cp)
{
    if (cp < 0x80)
    {
        out.push_back(static_cast<char>(cp));
    }
    else if (cp < 0x800)
    {
        out.push_back(static_cast<char>(0xC0 | (cp >> 6)));
        out.push_back(static_cast<char>(0x80 | (cp & 0x3F)));
    }
    else
    {
        out.push_back(static_cast<char>(0xE0 | (cp >> 12)));
        out.push_back(static_cast<char>(0x80 | ((cp >> 6) & 0x3F)));
        out.push_back(static_cast<char>(0x80 | (cp & 0x3F)));
    }
}

// CP1252 0x80..0x9F. The five unassigned bytes map to the C1 control of the same value,
// which is what Latin-1 would give, so plain Latin-1 files decode the same way.
constexpr std::uint16_t kCp1252High[32] = {
    0x20AC, 0x0081, 0x201A, 0x0192, 0x201E, 0x2026, 0x2020, 0x2021, 0x02C6, 0x2030, 0x0160,
    0x2039, 0x0152, 0x008D, 0x017D, 0x008F, 0x0090, 0x2018, 0x2019, 0x201C, 0x201D, 0x2022,
    0x2013, 0x2014, 0x02DC, 0x2122, 0x0161, 0x203A, 0x0153, 0x009D, 0x017E, 0x0178,
};

std::string cp1252_to_utf8(std::string_view s)
{
    std::string out;
    out.reserve(s.size() + s.size() / 4);
    for (char c : s)
    {
        const auto b = static_cast<unsigned char>(c);
        if (b >= 0x80 && b <= 0x9F)
        {
            append_utf8(out, kCp1252High[b - 0x80]);
        }
        else
        {
            append_utf8(out, b);
        }
    }
    return out;
}

bool has_non_ascii(std::string_view s)
{
    return std::any_of(s.begin(), s.end(),
                       [](char c) { return static_cast<unsigned char>(c) >= 0x80; });
}

// ---------------------------------------------------------------------------------------------
// Numbers

// Reads a (possibly negative) decimal integer at pos; pos moves past it on success.
bool read_int(std::string_view s, std::size_t &pos, int &out)
{
    const char *first = s.data() + pos;
    const char *last = s.data() + s.size();
    const auto result = std::from_chars(first, last, out);
    if (result.ec != std::errc() || result.ptr == first)
    {
        return false;
    }
    pos = static_cast<std::size_t>(result.ptr - s.data());
    return true;
}

std::size_t skip_spaces(std::string_view s, std::size_t pos)
{
    while (pos < s.size() && is_space(s[pos]))
    {
        ++pos;
    }
    return pos;
}

bool only_spaces_from(std::string_view s, std::size_t pos)
{
    return skip_spaces(s, pos) == s.size();
}

// Beat arithmetic on hostile input must not overflow int.
bool checked_add(int a, int b, int &out)
{
    const long long sum = static_cast<long long>(a) + b;
    if (sum < INT_MIN || sum > INT_MAX)
    {
        return false;
    }
    out = static_cast<int>(sum);
    return true;
}

// ---------------------------------------------------------------------------------------------
// Body parsing state

constexpr int kVoices = 9;

struct VoiceState
{
    std::vector<Line> lines;
    Line open;
    bool used = false;
};

struct Parser
{
    explicit Parser(Chart &target) : chart(target)
    {
    }

    Chart &chart;
    std::array<VoiceState, kVoices> voices{};
    // Relative-mode offset per voice-change marker. The spec gives each voice its own rel;
    // P3 ("both", see below) gets its own as well since it is its own marker. The unversioned
    // spec says rel starts at the #GAP value, but GAP is milliseconds and rel is beats, and
    // GAP is applied again when beats become seconds, so rel starts at 0 (see the report).
    std::array<int, kVoices + 1> rel{};
    int marker = 1;              // number of the last Pn marker (1 when there was none)
    std::vector<int> targets{0}; // voice indices the current section writes to
    bool saw_voice_change = false;
    bool body_started = false;
    std::array<std::string, kVoices> p_names{};
    std::array<std::string, kVoices> duet_names{};
    std::vector<std::string> seen_keys;

    void diag(int line, Severity severity, std::string message)
    {
        chart.diagnostics.push_back(Diagnostic{line, severity, std::move(message)});
    }

    void header_line(int lineno, std::string_view text);
    void apply_header(int lineno, const std::string &key, const std::string &value);
    void voice_change(int lineno, std::string_view rest);
    void phrase_end(int lineno, std::string_view rest);
    bool note_line(int lineno, std::string_view line, std::size_t type_pos, bool known_type);
    void finish();
};

void Parser::header_line(int lineno, std::string_view text)
{
    // text starts after '#'.
    const std::size_t colon = text.find(':');
    std::string key;
    std::string value;
    if (colon == std::string_view::npos)
    {
        key = std::string(trim(text));
        diag(lineno, Severity::Warning, "header #" + key + " has no ':'; value taken as empty");
    }
    else
    {
        key = std::string(trim(text.substr(0, colon)));
        value = std::string(trim(text.substr(colon + 1)));
    }
    if (key.empty())
    {
        diag(lineno, Severity::Error, "header line without a key ignored");
        return;
    }
    if (body_started)
    {
        diag(lineno, Severity::Warning, "header #" + key + " after the first note; applied anyway");
    }
    chart.headers.emplace_back(key, value);
    if (value.empty())
    {
        // The spec: an empty value is the same as the header being absent.
        return;
    }
    const std::string ukey = upper(key);
    if (std::find(seen_keys.begin(), seen_keys.end(), ukey) != seen_keys.end())
    {
        diag(lineno, Severity::Info, "header #" + ukey + " repeated; the last one wins");
    }
    else
    {
        seen_keys.push_back(ukey);
    }
    apply_header(lineno, ukey, value);
}

void Parser::apply_header(int lineno, const std::string &key, const std::string &value)
{
    const auto decimal = [&](std::optional<double> &field)
    {
        const auto parsed = parse_decimal(value);
        if (!parsed)
        {
            diag(lineno, Severity::Warning, "#" + key + ":" + value + " is not a number; ignored");
            return;
        }
        field = parsed;
    };

    if (key == "TITLE")
    {
        chart.title = value;
    }
    else if (key == "ARTIST")
    {
        chart.artist = value;
    }
    else if (key == "LANGUAGE")
    {
        chart.language = value;
    }
    else if (key == "CREATOR")
    {
        chart.creator = value;
    }
    else if (key == "ENCODING")
    {
        chart.encoding = value;
    }
    else if (key == "ALLKARAOKE_ID")
    {
        chart.allkaraoke_id = value;
    }
    else if (key == "VIDEO")
    {
        chart.video = value;
        chart.youtube_id = extract_youtube_id(value);
    }
    else if (key == "YEAR")
    {
        int year = 0;
        std::size_t pos = 0;
        if (read_int(value, pos, year) && pos == value.size() && year > 0)
        {
            chart.year = year;
        }
        else
        {
            diag(lineno, Severity::Warning, "#YEAR:" + value + " is not a year; ignored");
        }
    }
    else if (key == "BPM")
    {
        std::optional<double> bpm;
        decimal(bpm);
        if (bpm && *bpm <= 0.0)
        {
            diag(lineno, Severity::Warning, "#BPM must be positive; ignored");
            bpm.reset();
        }
        if (bpm)
        {
            chart.bpm = bpm;
        }
    }
    else if (key == "GAP" || key == "VIDEOGAP")
    {
        std::optional<double> v;
        decimal(v);
        if (v)
        {
            (key == "GAP" ? chart.gap_ms : chart.videogap_s) = *v;
        }
    }
    else if (key == "START")
    {
        decimal(chart.start_s);
    }
    else if (key == "END")
    {
        decimal(chart.end_ms);
    }
    else if (key == "PREVIEWSTART")
    {
        decimal(chart.preview_start_s);
    }
    else if (key == "ALLKARAOKE_DURATION")
    {
        decimal(chart.allkaraoke_duration_s);
    }
    else if (key == "ALLKARAOKE_VOLUME")
    {
        decimal(chart.allkaraoke_volume);
    }
    else if (key == "RELATIVE")
    {
        if (iequals(value, "yes"))
        {
            chart.relative = true;
        }
        else if (iequals(value, "no"))
        {
            chart.relative = false;
        }
        else
        {
            diag(lineno, Severity::Warning, "#RELATIVE:" + value + " is not yes/no; taken as no");
            chart.relative = false;
        }
    }
    else if (key.size() == 2 && key[0] == 'P' && key[1] >= '1' && key[1] <= '9')
    {
        p_names[static_cast<std::size_t>(key[1] - '1')] = value;
    }
    else if (key.size() == 12 && key.compare(0, 11, "DUETSINGERP") == 0 && key[11] >= '1' &&
             key[11] <= '9')
    {
        duet_names[static_cast<std::size_t>(key[11] - '1')] = value;
    }
}

void Parser::voice_change(int lineno, std::string_view rest)
{
    // rest starts after 'P'. Older files write "P 1", so spaces before the digit are allowed.
    const std::size_t pos = skip_spaces(rest, 0);
    const bool digit = pos < rest.size() && rest[pos] >= '1' && rest[pos] <= '9';
    if (!digit || !only_spaces_from(rest, pos + 1))
    {
        diag(lineno, Severity::Error, "voice change must be P1..P9; line ignored");
        return;
    }
    const int n = rest[pos] - '0';
    saw_voice_change = true;
    marker = n;
    // The task contract (and older duet files) use P3 for "both singers": its notes go to
    // voice 1 and voice 2. The v1 spec instead treats P3 as a third voice; see the report.
    if (n == 3)
    {
        targets = {0, 1};
    }
    else
    {
        targets = {n - 1};
    }
}

void Parser::phrase_end(int lineno, std::string_view rest)
{
    // rest starts after '-'.
    std::size_t pos = skip_spaces(rest, 0);
    int beat = 0;
    if (!read_int(rest, pos, beat))
    {
        diag(lineno, Severity::Error, "end-of-phrase '-' without a beat; line ignored");
        return;
    }
    pos = skip_spaces(rest, pos);
    int second = 0;
    const bool has_second = pos < rest.size() && read_int(rest, pos, second);
    if (!only_spaces_from(rest, pos))
    {
        diag(lineno, Severity::Warning, "extra text after end-of-phrase ignored");
    }
    body_started = true;

    const std::size_t m = static_cast<std::size_t>(marker);
    int absolute = beat;
    if (chart.relative)
    {
        if (!has_second)
        {
            // The spec requires "- <beat> <offset>" in relative mode. Without the offset the
            // next phrase most likely restarts at the marker, so advance rel to it.
            diag(lineno, Severity::Warning,
                 "relative end-of-phrase without its second number; next line taken to "
                 "start at the marker");
            second = beat;
        }
        int next_rel = 0;
        if (!checked_add(rel[m], beat, absolute) || !checked_add(rel[m], second, next_rel))
        {
            diag(lineno, Severity::Error, "end-of-phrase beat out of range; line ignored");
            return;
        }
        rel[m] = next_rel;
    }
    else if (has_second)
    {
        diag(lineno, Severity::Warning,
             "end-of-phrase has a second number but #RELATIVE is not yes; it is ignored");
    }

    for (const int v : targets)
    {
        VoiceState &voice = voices[static_cast<std::size_t>(v)];
        if (voice.open.notes.empty())
        {
            // Covers a marker before the first note and repeated markers (spec: MAY ignore).
            diag(lineno, Severity::Info, "end-of-phrase with no notes before it ignored");
            continue;
        }
        if (absolute < voice.open.notes.back().start_beat)
        {
            diag(lineno, Severity::Warning, "end-of-phrase lies before the last note's start");
        }
        voice.open.break_beat = absolute;
        voice.lines.push_back(std::move(voice.open));
        voice.open = Line{};
    }
}

bool Parser::note_line(int lineno, std::string_view line, std::size_t type_pos, bool known_type)
{
    NoteType type = NoteType::Freestyle;
    switch (line[type_pos])
    {
    case ':':
        type = NoteType::Normal;
        break;
    case '*':
        type = NoteType::Golden;
        break;
    case 'F':
        type = NoteType::Freestyle;
        break;
    case 'R':
        type = NoteType::Rap;
        break;
    case 'G':
        type = NoteType::RapGolden;
        break;
    default:
        break;
    }

    std::size_t pos = type_pos + 1;
    if (!known_type && (pos >= line.size() || !is_space(line[pos])))
    {
        return false;
    }
    int start = 0;
    int length = 0;
    int pitch = 0;
    pos = skip_spaces(line, pos);
    if (!read_int(line, pos, start))
    {
        return false;
    }
    std::size_t next = skip_spaces(line, pos);
    if (next == pos || !read_int(line, next, length))
    {
        return false;
    }
    pos = next;
    next = skip_spaces(line, pos);
    if (next == pos || !read_int(line, next, pitch))
    {
        return false;
    }
    pos = next;

    std::string text;
    if (pos < line.size())
    {
        if (!is_space(line[pos]))
        {
            return false; // e.g. "12x" as pitch
        }
        // Exactly one separator; the rest, spaces included, is the syllable.
        text = std::string(line.substr(pos + 1));
    }
    if (text.empty())
    {
        diag(lineno, Severity::Warning, "note has no syllable text");
    }
    if (!known_type)
    {
        diag(lineno, Severity::Warning,
             std::string("unknown note type '") + line[type_pos] + "' read as freestyle");
    }
    if (length < 0)
    {
        diag(lineno, Severity::Error, "note has a negative length; line ignored");
        return true;
    }
    if (length == 0)
    {
        diag(lineno, Severity::Warning, "note has zero length");
    }
    if (start < 0)
    {
        diag(lineno, Severity::Warning, "note starts at a negative beat");
    }
    int absolute = start;
    int end = 0;
    if ((chart.relative && !checked_add(rel[static_cast<std::size_t>(marker)], start, absolute)) ||
        !checked_add(absolute, length, end))
    {
        diag(lineno, Severity::Error, "note beat out of range; line ignored");
        return true;
    }
    body_started = true;
    for (const int v : targets)
    {
        VoiceState &voice = voices[static_cast<std::size_t>(v)];
        voice.used = true;
        const Note *previous = nullptr;
        if (!voice.open.notes.empty())
        {
            previous = &voice.open.notes.back();
        }
        else if (!voice.lines.empty())
        {
            previous = &voice.lines.back().notes.back();
        }
        if (previous != nullptr && absolute < previous->start_beat && targets.size() == 1)
        {
            diag(lineno, Severity::Warning, "note starts before the previous note");
        }
        voice.open.notes.push_back(Note{type, absolute, length, pitch, text, lineno});
    }
    return true;
}

void Parser::finish()
{
    for (int v = 0; v < kVoices; ++v)
    {
        const auto i = static_cast<std::size_t>(v);
        chart.singers[i] = p_names[i].empty() ? duet_names[i] : p_names[i];
        VoiceState &voice = voices[i];
        if (!voice.open.notes.empty())
        {
            voice.lines.push_back(std::move(voice.open));
        }
        if (voice.lines.empty())
        {
            continue;
        }
        // P3 sections can append phrases out of order to voices 1 and 2.
        std::stable_sort(voice.lines.begin(), voice.lines.end(), [](const Line &a, const Line &b)
                         { return a.start_beat() < b.start_beat(); });
        Track track;
        track.voice = v + 1;
        track.singer = chart.singers[i];
        track.lines = std::move(voice.lines);
        chart.tracks.push_back(std::move(track));
    }
    if (!chart.bpm)
    {
        diag(0, Severity::Fatal, "The file has no tempo (#BPM)");
    }
    if (chart.note_count() == 0)
    {
        diag(0, Severity::Fatal, "The file has no notes");
    }
}

} // namespace

// ---------------------------------------------------------------------------------------------

int Line::start_beat() const
{
    int best = INT_MAX;
    for (const Note &n : notes)
    {
        best = std::min(best, n.start_beat);
    }
    return notes.empty() ? 0 : best;
}

int Line::end_beat() const
{
    int best = INT_MIN;
    for (const Note &n : notes)
    {
        best = std::max(best, n.end_beat());
    }
    return notes.empty() ? 0 : best;
}

const std::string *Chart::header(std::string_view key) const
{
    for (auto it = headers.rbegin(); it != headers.rend(); ++it)
    {
        if (iequals(it->first, key))
        {
            return &it->second;
        }
    }
    return nullptr;
}

bool Chart::has_fatal() const
{
    return std::any_of(diagnostics.begin(), diagnostics.end(),
                       [](const Diagnostic &d) { return d.severity == Severity::Fatal; });
}

std::size_t Chart::note_count() const
{
    std::size_t n = 0;
    for (const Track &t : tracks)
    {
        for (const Line &l : t.lines)
        {
            n += l.notes.size();
        }
    }
    return n;
}

std::optional<double> parse_decimal(std::string_view text)
{
    // Hand-rolled because strtod depends on the C locale and the console's libc++ has no
    // floating-point std::from_chars. Up to 19 significant digits are kept; the result is
    // exact when they fit in 53 bits and the scale is within 1e22, and at most a few ulps off
    // otherwise, which is far below a millisecond for any chart value.
    static constexpr double kPow10[] = {1e0,  1e1,  1e2,  1e3,  1e4,  1e5,  1e6,  1e7,
                                        1e8,  1e9,  1e10, 1e11, 1e12, 1e13, 1e14, 1e15,
                                        1e16, 1e17, 1e18, 1e19, 1e20, 1e21, 1e22};
    std::string_view s = trim(text);
    bool negative = false;
    if (!s.empty() && (s.front() == '+' || s.front() == '-'))
    {
        negative = s.front() == '-';
        s.remove_prefix(1);
    }
    std::uint64_t mantissa = 0;
    int kept = 0;
    int exponent = 0;
    bool any_digit = false;
    bool seen_separator = false;
    std::size_t i = 0;
    for (; i < s.size(); ++i)
    {
        const char c = s[i];
        if (c >= '0' && c <= '9')
        {
            any_digit = true;
            if (kept < 19)
            {
                mantissa = mantissa * 10 + static_cast<std::uint64_t>(c - '0');
                if (mantissa != 0)
                {
                    ++kept;
                }
                if (seen_separator)
                {
                    --exponent;
                }
            }
            else if (!seen_separator)
            {
                ++exponent; // integer digit beyond the kept precision
            }
        }
        else if ((c == '.' || c == ',') && !seen_separator)
        {
            seen_separator = true;
        }
        else
        {
            break;
        }
    }
    if (!any_digit)
    {
        return std::nullopt;
    }
    if (i < s.size() && (s[i] == 'e' || s[i] == 'E'))
    {
        ++i;
        bool exp_negative = false;
        if (i < s.size() && (s[i] == '+' || s[i] == '-'))
        {
            exp_negative = s[i] == '-';
            ++i;
        }
        int e = 0;
        bool exp_digit = false;
        for (; i < s.size() && s[i] >= '0' && s[i] <= '9'; ++i)
        {
            exp_digit = true;
            e = std::min(e * 10 + (s[i] - '0'), 9999);
        }
        if (!exp_digit)
        {
            return std::nullopt;
        }
        exponent += exp_negative ? -e : e;
    }
    if (i != s.size())
    {
        return std::nullopt;
    }
    double value = static_cast<double>(mantissa);
    if (mantissa != 0)
    {
        while (exponent > 22)
        {
            value *= kPow10[22];
            exponent -= 22;
        }
        while (exponent < -22)
        {
            value /= kPow10[22];
            exponent += 22;
        }
        value = exponent >= 0 ? value * kPow10[exponent] : value / kPow10[-exponent];
    }
    if (!std::isfinite(value))
    {
        return std::nullopt;
    }
    return negative ? -value : value;
}

std::string extract_youtube_id(std::string_view video)
{
    const auto is_id_char = [](char c)
    {
        return (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') ||
               c == '-' || c == '_';
    };
    std::size_t from = 0;
    while (true)
    {
        const std::size_t at = video.find("v=", from);
        if (at == std::string_view::npos)
        {
            return {};
        }
        from = at + 1;
        if (at > 0)
        {
            const char before = video[at - 1];
            if (before != ',' && before != '?' && before != '&' && before != ';' &&
                !is_space(before))
            {
                continue;
            }
        }
        std::size_t end = at + 2;
        while (end < video.size() && is_id_char(video[end]))
        {
            ++end;
        }
        if (end - (at + 2) == 11)
        {
            return std::string(video.substr(at + 2, 11));
        }
    }
}

Chart parse_chart(std::string_view bytes)
{
    Chart chart;
    Parser parser(chart);

    if (bytes.size() >= 3 && bytes.substr(0, 3) == "\xEF\xBB\xBF")
    {
        bytes.remove_prefix(3);
        parser.diag(1, Severity::Info, "UTF-8 byte order mark ignored");
    }
    std::string decoded;
    if (is_valid_utf8(bytes))
    {
        decoded = std::string(bytes);
    }
    else
    {
        decoded = cp1252_to_utf8(bytes);
        chart.decoded_from = "CP1252";
    }
    const std::string_view text(decoded);

    int lineno = 0;
    bool ended = false;
    std::size_t pos = 0;
    while (pos < text.size() && !ended)
    {
        std::size_t eol = text.find_first_of("\r\n", pos);
        if (eol == std::string_view::npos)
        {
            eol = text.size();
        }
        const std::string_view line = text.substr(pos, eol - pos);
        pos = eol;
        if (pos < text.size())
        {
            pos += (text[pos] == '\r' && pos + 1 < text.size() && text[pos + 1] == '\n') ? 2 : 1;
        }
        ++lineno;

        const std::size_t lead = skip_spaces(line, 0);
        if (lead == line.size())
        {
            continue; // empty or whitespace-only line
        }
        const char c = line[lead];
        const std::string_view rest = line.substr(lead + 1);
        if (c == '#')
        {
            parser.header_line(lineno, rest);
        }
        else if (c == 'E' && only_spaces_from(rest, 0))
        {
            ended = true;
        }
        else if (c == 'P' &&
                 (rest.empty() || is_space(rest[0]) || (rest[0] >= '0' && rest[0] <= '9')))
        {
            parser.voice_change(lineno, rest);
        }
        else if (c == 'B' && !rest.empty() && is_space(rest[0]))
        {
            size_t at = skip_spaces(rest, 0);
            int beat = 0;
            auto bpm = read_int(rest, at, beat) ? parse_decimal(rest.substr(at)) : std::nullopt;
            if (bpm && *bpm > 0 && beat >= 0)
                chart.tempos.push_back({beat, *bpm, 0});
            else
                parser.diag(lineno, Severity::Warning, "Invalid tempo change ignored");
        }
        else if (c == '-')
        {
            parser.phrase_end(lineno, rest);
        }
        else
        {
            const bool known = c == ':' || c == '*' || c == 'F' || c == 'R' || c == 'G';
            if (!parser.note_line(lineno, line, lead, known))
            {
                if (known)
                {
                    parser.diag(lineno, Severity::Error,
                                "malformed note: expected '<type> <start> <length> <pitch> "
                                "<text>'; line ignored");
                }
                else
                {
                    parser.diag(lineno, Severity::Error, "unrecognised line ignored");
                }
            }
        }
    }
    if (!ended)
    {
        parser.diag(lineno, Severity::Info, "no 'E' end marker; read to the end of the file");
    }

    // Encoding notes. The decision above is by validity only: a valid UTF-8 file stays
    // UTF-8 whatever #ENCODING says, since many files kept a stale CP1252 header after being
    // re-saved as UTF-8.
    const bool says_cp = iequals(chart.encoding, "CP1252") || iequals(chart.encoding, "CP1250");
    if (chart.decoded_from == "CP1252")
    {
        if (iequals(chart.encoding, "CP1250"))
        {
            parser.diag(0, Severity::Warning,
                        "#ENCODING:CP1250 is not supported; the bytes were read as CP1252");
        }
        else if (!says_cp)
        {
            parser.diag(0, Severity::Warning, "the file is not valid UTF-8; read as CP1252");
        }
    }
    else if (says_cp && has_non_ascii(bytes))
    {
        parser.diag(0, Severity::Warning,
                    "#ENCODING:" + chart.encoding +
                        " but the bytes are valid UTF-8; read as UTF-8");
    }

    parser.finish();
    if (chart.bpm && !chart.tempos.empty())
    {
        std::stable_sort(chart.tempos.begin(), chart.tempos.end(),
                         [](auto &a, auto &b) { return a.beat < b.beat; });
        Chart::Tempo prev{0, *chart.bpm, 0};
        for (auto &t : chart.tempos)
        {
            t.seconds = prev.seconds + (t.beat - prev.beat) * 15. / prev.bpm;
            prev = t;
        }
    }
    return chart;
}

} // namespace karaoke
