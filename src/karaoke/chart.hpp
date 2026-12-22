// GoldenNote - UltraStar chart data model and tolerant parser.
// Copyright (C) 2026 GoldenNote contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// Reference: the UltraStar file format specification (https://usdx.eu/format/, and the
// versioned documents in github.com/UltraStar-Deluxe/format, which define relative mode).
// The parser never throws and never rejects a file outright: it returns what it could read
// plus a list of line-numbered diagnostics. Only a missing BPM or a chart without notes is
// fatal, because nothing can be timed or sung then.

#pragma once

#include <array>
#include <cstddef>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace karaoke
{

enum class NoteType
{
    Normal,    // ':'
    Golden,    // '*'
    Freestyle, // 'F' - never scored
    Rap,       // 'R' - timing only, pitch ignored
    RapGolden, // 'G'
};

struct Note
{
    NoteType type = NoteType::Normal;
    int start_beat = 0; // absolute beat (relative mode already resolved)
    int length = 0;     // in beats
    int pitch = 0;      // as written in the chart; see pitch_to_hz() in timing.hpp
    // The syllable exactly as written: leading/trailing spaces mark word boundaries and a
    // leading '~' continues the previous syllable. Never trimmed.
    std::string text;
    int source_line = 0; // 1-based line in the file

    int end_beat() const
    {
        return start_beat + length;
    }
};

// One phrase (lyrics line): the notes between two end-of-phrase markers.
struct Line
{
    std::vector<Note> notes;
    // Beat of the '-' marker that closed this line; absent for the last line of a track.
    std::optional<int> break_beat;

    int start_beat() const;
    int end_beat() const;
};

// One voice. A chart without voice changes has exactly one track, voice 1.
struct Track
{
    int voice = 1;      // 1..9, the number of the Pn marker
    std::string singer; // from #P1/#P2/... (or #DUETSINGERPn), may be empty
    std::vector<Line> lines;
};

enum class Severity
{
    Info,    // harmless oddity, nothing lost
    Warning, // something was guessed or ignored
    Error,   // a line was dropped
    Fatal,   // the chart cannot be played
};

struct Diagnostic
{
    int line = 0; // 1-based; 0 = the whole file
    Severity severity = Severity::Info;
    std::string message;
};

struct Chart
{
    // Every header in file order, key and value trimmed, key as written (not upper-cased).
    // Values are UTF-8. Look keys up with header().
    std::vector<std::pair<std::string, std::string>> headers;

    std::string title;
    std::string artist;
    std::string language;
    std::optional<int> year;
    std::string creator;
    struct Tempo
    {
        int beat;
        double bpm;
        double seconds;
    };
    std::vector<Tempo> tempos;
    std::optional<double> bpm;     // UltraStar BPM as written (quarter beats per minute)
    double gap_ms = 0.0;           // #GAP, milliseconds from audio start to beat 0
    double videogap_s = 0.0;       // #VIDEOGAP, seconds the video is delayed against the audio
    std::optional<double> start_s; // #START, seconds into the audio
    std::optional<double> end_ms;  // #END, milliseconds into the audio
    bool relative = false;         // #RELATIVE:yes
    std::string video;             // #VIDEO raw value
    std::string youtube_id;        // 11-character ID from a "v=<id>" in #VIDEO, else empty
    std::optional<double> preview_start_s;
    std::string encoding; // #ENCODING raw value
    // Singer names for voices 1..9 (index 0 = #P1). #P1/#P2 win over #DUETSINGERP1/2.
    std::array<std::string, 9> singers;
    std::string allkaraoke_id;
    std::optional<double> allkaraoke_duration_s;
    std::optional<double> allkaraoke_volume;

    // Which encoding the bytes were decoded from: "UTF-8" or "CP1252".
    std::string decoded_from = "UTF-8";

    std::vector<Track> tracks;
    std::vector<Diagnostic> diagnostics;

    // Value of the last header with this key (case-insensitive), or nullptr.
    const std::string *header(std::string_view key) const;
    bool is_duet() const
    {
        return tracks.size() > 1;
    }
    bool has_fatal() const;
    std::size_t note_count() const;
};

// Parses a whole chart file. Accepts UTF-8 with or without BOM, CR/LF/CRLF line ends, and
// falls back to CP1252 (a superset of printable Latin-1) when the bytes are not valid UTF-8.
Chart parse_chart(std::string_view bytes);

// Locale-independent decimal parse accepting '.' or ',' as separator ("210,56").
// Surrounding spaces are allowed; anything else makes it fail.
std::optional<double> parse_decimal(std::string_view text);

// Extracts an 11-character YouTube video ID from a "v=<id>" parameter (as in AllKaraoke's
// "#VIDEO:v=<id>", optionally followed by ",key=value" parts, or in a watch URL).
std::string extract_youtube_id(std::string_view video);

} // namespace karaoke
