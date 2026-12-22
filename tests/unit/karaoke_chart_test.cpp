// GoldenNote - Host tests for the UltraStar chart parser and beat timing.
// Copyright (C) 2026 GoldenNote contributors
// SPDX-License-Identifier: GPL-3.0-or-later

#include "karaoke/chart.hpp"
#include "karaoke/timing.hpp"

#include <gtest/gtest.h>

#include <algorithm>
#include <fstream>
#include <iterator>
#include <string>
#include <string_view>

#ifndef HUI_SOURCE_DIR
#define HUI_SOURCE_DIR "."
#endif

namespace
{

using karaoke::Chart;
using karaoke::Diagnostic;
using karaoke::Line;
using karaoke::Note;
using karaoke::NoteType;
using karaoke::Severity;

std::string read_fixture(const std::string &name)
{
    const std::string path = std::string(HUI_SOURCE_DIR) + "/tests/fixtures/charts/" + name;
    std::ifstream in(path, std::ios::binary);
    EXPECT_TRUE(in.good()) << "missing fixture " << path;
    return std::string(std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>());
}

Chart load(const std::string &name)
{
    return karaoke::parse_chart(read_fixture(name));
}

bool has_diag(const Chart &chart, int line, Severity severity)
{
    return std::any_of(chart.diagnostics.begin(), chart.diagnostics.end(), [&](const Diagnostic &d)
                       { return d.line == line && d.severity == severity; });
}

int count_at_least(const Chart &chart, Severity severity)
{
    const auto at_least = [&](const Diagnostic &d)
    { return static_cast<int>(d.severity) >= static_cast<int>(severity); };
    return static_cast<int>(
        std::count_if(chart.diagnostics.begin(), chart.diagnostics.end(), at_least));
}

std::string dump(const Chart &chart)
{
    std::string out;
    for (const Diagnostic &d : chart.diagnostics)
    {
        out += std::to_string(d.line) + ":" + std::to_string(static_cast<int>(d.severity)) + " " +
               d.message + "\n";
    }
    return out;
}

const Note &note(const Chart &chart, std::size_t track, std::size_t line, std::size_t index)
{
    return chart.tracks.at(track).lines.at(line).notes.at(index);
}

// A minimal valid chart body, for inline tests.
constexpr std::string_view kTiny = "#TITLE:T\n#ARTIST:A\n#BPM:100\n: 0 1 0 la\nE\n";

} // namespace

// ---------------------------------------------------------------------------------------------
// Headers

TEST(KaraokeChart, ParsesTypedHeadersCaseInsensitively)
{
    const Chart chart = load("basic_all_types.txt");
    EXPECT_EQ(chart.title, "Paper Lanterns");
    EXPECT_EQ(chart.artist, "The Placeholder Band");
    EXPECT_EQ(chart.language, "English"); // written as #language
    ASSERT_TRUE(chart.year.has_value());  // written as #Year
    EXPECT_EQ(*chart.year, 2024);
    EXPECT_EQ(chart.creator, "fixture-writer");
    ASSERT_TRUE(chart.bpm.has_value());
    EXPECT_DOUBLE_EQ(*chart.bpm, 300.0);
    EXPECT_DOUBLE_EQ(chart.gap_ms, 1000.0);
    EXPECT_FALSE(chart.relative);
    ASSERT_NE(chart.header("LANGUAGE"), nullptr);
    EXPECT_EQ(*chart.header("Language"), "English");
    EXPECT_EQ(chart.header("NOPE"), nullptr);
    EXPECT_FALSE(chart.has_fatal()) << dump(chart);
}

TEST(KaraokeChart, AllKaraokeStyleHeadersWithDecimalCommas)
{
    const Chart chart = load("allkaraoke_style.txt");
    ASSERT_TRUE(chart.bpm.has_value());
    EXPECT_DOUBLE_EQ(*chart.bpm, 210.56);
    EXPECT_DOUBLE_EQ(chart.gap_ms, 22071.739130434784);
    EXPECT_DOUBLE_EQ(chart.videogap_s, 8.0);
    ASSERT_TRUE(chart.preview_start_s.has_value());
    EXPECT_DOUBLE_EQ(*chart.preview_start_s, 12.5);
    EXPECT_EQ(chart.video, "v=XXfakeID000");
    EXPECT_EQ(chart.youtube_id, "XXfakeID000");
    EXPECT_EQ(chart.allkaraoke_id, "fixture-0001");
    ASSERT_TRUE(chart.allkaraoke_duration_s.has_value());
    EXPECT_DOUBLE_EQ(*chart.allkaraoke_duration_s, 213.0);
    ASSERT_TRUE(chart.allkaraoke_volume.has_value());
    EXPECT_DOUBLE_EQ(*chart.allkaraoke_volume, 0.75);
    EXPECT_EQ(chart.singers[0], "Solo Voice");
    // Unknown headers are kept, in order, untouched.
    ASSERT_NE(chart.header("ALLKARAOKE_REALBPM"), nullptr);
    EXPECT_EQ(*chart.header("allkaraoke_realbpm"), "105");
    EXPECT_EQ(*chart.header("ALLKARAOKE_LASTUPDATE"), "2026-01-01T00:00:00.000Z");
    EXPECT_EQ(chart.headers.front().first, "ARTIST");
    EXPECT_EQ(chart.headers.at(1).first, "TITLE");
    EXPECT_EQ(chart.headers.size(), 23u);
    EXPECT_EQ(chart.tracks.size(), 1u);
    EXPECT_EQ(note(chart, 0, 0, 0).pitch, 62);
    EXPECT_EQ(count_at_least(chart, Severity::Warning), 0) << dump(chart);
}

TEST(KaraokeChart, RemainingTypedHeaders)
{
    const Chart chart = karaoke::parse_chart(
        "#TITLE:T\n#ARTIST:A\n#BPM:100\n#START:1,5\n#END:678000\n#VIDEOGAP:-2.25\n"
        "#ENCODING:UTF8\n#DUETSINGERP1:Old One\n#DUETSINGERP2:Old Two\n#P2:New Two\n"
        "#RELATIVE:no\n#  GAP  :  250  \n: 0 1 0 la\nE\n");
    ASSERT_TRUE(chart.start_s.has_value());
    EXPECT_DOUBLE_EQ(*chart.start_s, 1.5);
    ASSERT_TRUE(chart.end_ms.has_value());
    EXPECT_DOUBLE_EQ(*chart.end_ms, 678000.0);
    EXPECT_DOUBLE_EQ(chart.videogap_s, -2.25);
    EXPECT_EQ(chart.encoding, "UTF8");
    EXPECT_EQ(chart.singers[0], "Old One");
    EXPECT_EQ(chart.singers[1], "New Two"); // #P2 wins over #DUETSINGERP2
    EXPECT_FALSE(chart.relative);
    EXPECT_DOUBLE_EQ(chart.gap_ms, 250.0); // whitespace around key and value ignored
    EXPECT_EQ(chart.headers.at(11).first, "GAP");
}

TEST(KaraokeChart, EmptyHeaderValueCountsAsAbsent)
{
    const Chart chart =
        karaoke::parse_chart("#TITLE:T\n#ARTIST:A\n#BPM:100\n#GAP:\n: 0 1 0 la\nE\n");
    EXPECT_DOUBLE_EQ(chart.gap_ms, 0.0);
    ASSERT_NE(chart.header("GAP"), nullptr);
    EXPECT_EQ(*chart.header("GAP"), "");
    EXPECT_EQ(count_at_least(chart, Severity::Warning), 0) << dump(chart);
}

TEST(KaraokeChart, ParseDecimalIsLocaleIndependentAndStrict)
{
    EXPECT_DOUBLE_EQ(*karaoke::parse_decimal("210,56"), 210.56);
    EXPECT_DOUBLE_EQ(*karaoke::parse_decimal("210.56"), 210.56);
    EXPECT_DOUBLE_EQ(*karaoke::parse_decimal(" 42 "), 42.0);
    EXPECT_DOUBLE_EQ(*karaoke::parse_decimal("-8,5"), -8.5);
    EXPECT_DOUBLE_EQ(*karaoke::parse_decimal("+3"), 3.0);
    EXPECT_DOUBLE_EQ(*karaoke::parse_decimal("0,05"), 0.05);
    EXPECT_DOUBLE_EQ(*karaoke::parse_decimal(".5"), 0.5);
    EXPECT_DOUBLE_EQ(*karaoke::parse_decimal("7."), 7.0);
    EXPECT_DOUBLE_EQ(*karaoke::parse_decimal("1,5e3"), 1500.0);
    EXPECT_DOUBLE_EQ(*karaoke::parse_decimal("25E-2"), 0.25);
    EXPECT_DOUBLE_EQ(*karaoke::parse_decimal("22071,739130434784"), 22071.739130434784);
    EXPECT_DOUBLE_EQ(*karaoke::parse_decimal("000123.4500"), 123.45);
    EXPECT_DOUBLE_EQ(*karaoke::parse_decimal("12345678901234567890123"), 1.2345678901234568e22);
    EXPECT_DOUBLE_EQ(*karaoke::parse_decimal("1e-400"), 0.0);
    EXPECT_FALSE(karaoke::parse_decimal("1e400").has_value());
    EXPECT_FALSE(karaoke::parse_decimal("1e").has_value());
    EXPECT_FALSE(karaoke::parse_decimal("-").has_value());
    EXPECT_FALSE(karaoke::parse_decimal("--5").has_value());
    EXPECT_FALSE(karaoke::parse_decimal(",").has_value());
    EXPECT_FALSE(karaoke::parse_decimal("").has_value());
    EXPECT_FALSE(karaoke::parse_decimal("abc").has_value());
    EXPECT_FALSE(karaoke::parse_decimal("1,2,3").has_value());
    EXPECT_FALSE(karaoke::parse_decimal("1.2,3").has_value());
    EXPECT_FALSE(karaoke::parse_decimal("12ms").has_value());
    EXPECT_FALSE(karaoke::parse_decimal("inf").has_value());
    EXPECT_FALSE(karaoke::parse_decimal("nan").has_value());
}

TEST(KaraokeChart, ExtractsYouTubeIdOnlyFromAValidVParameter)
{
    EXPECT_EQ(karaoke::extract_youtube_id("v=XXfakeID000"), "XXfakeID000");
    EXPECT_EQ(karaoke::extract_youtube_id("v=XXfakeID000,co=cover.jpg"), "XXfakeID000");
    EXPECT_EQ(karaoke::extract_youtube_id("https://www.youtube.com/watch?v=Ab-_0123456&t=4"),
              "Ab-_0123456");
    EXPECT_EQ(karaoke::extract_youtube_id("song.mp4"), "");
    EXPECT_EQ(karaoke::extract_youtube_id("v=short"), "");
    EXPECT_EQ(karaoke::extract_youtube_id("v=XXfakeID0001"), ""); // 12 characters
    EXPECT_EQ(karaoke::extract_youtube_id("nav=XXfakeID000"), "");
}

// ---------------------------------------------------------------------------------------------
// Body

TEST(KaraokeChart, EveryNoteTypeAndSyllableSpacing)
{
    const Chart chart = load("basic_all_types.txt");
    ASSERT_EQ(chart.tracks.size(), 1u);
    const auto &lines = chart.tracks[0].lines;
    ASSERT_EQ(lines.size(), 3u);
    ASSERT_EQ(lines[0].notes.size(), 3u);
    ASSERT_EQ(lines[1].notes.size(), 6u);
    ASSERT_EQ(lines[2].notes.size(), 1u);

    EXPECT_EQ(lines[0].notes[0].type, NoteType::Normal);
    EXPECT_EQ(lines[0].notes[2].type, NoteType::Golden);
    EXPECT_EQ(lines[1].notes[0].type, NoteType::Freestyle);
    EXPECT_EQ(lines[1].notes[1].type, NoteType::Rap);
    EXPECT_EQ(lines[1].notes[2].type, NoteType::RapGolden);

    // Syllables keep their spaces; '~' continuation is kept as written.
    EXPECT_EQ(lines[0].notes[0].text, "Lan");
    EXPECT_EQ(lines[0].notes[1].text, "terns");
    EXPECT_EQ(lines[0].notes[2].text, " glow");
    EXPECT_EQ(lines[1].notes[0].text, "Hey,");
    EXPECT_EQ(lines[1].notes[1].text, " tick");
    EXPECT_EQ(lines[1].notes[4].text, "~");
    EXPECT_EQ(lines[1].notes[5].text, "~ne");

    const Note &golden = lines[0].notes[2];
    EXPECT_EQ(golden.start_beat, 8);
    EXPECT_EQ(golden.length, 8);
    EXPECT_EQ(golden.pitch, 4);
    EXPECT_EQ(golden.end_beat(), 16);
    EXPECT_EQ(golden.source_line, 11);
    EXPECT_EQ(lines[2].notes[0].pitch, -2);
}

TEST(KaraokeChart, LineBreaksAndIgnoresEverythingAfterE)
{
    const Chart chart = load("basic_all_types.txt");
    const auto &lines = chart.tracks.at(0).lines;
    ASSERT_EQ(lines.size(), 3u);
    EXPECT_EQ(lines[0].break_beat, 18);
    EXPECT_EQ(lines[1].break_beat, 42);
    EXPECT_FALSE(lines[2].break_beat.has_value());
    EXPECT_EQ(lines[0].start_beat(), 0);
    EXPECT_EQ(lines[0].end_beat(), 16);
    EXPECT_EQ(lines[1].start_beat(), 20);
    EXPECT_EQ(lines[1].end_beat(), 40);
    EXPECT_EQ(chart.note_count(), 10u); // the note after E is not read
    EXPECT_EQ(count_at_least(chart, Severity::Warning), 0) << dump(chart);
}

TEST(KaraokeChart, TrailingSpacesKeptOnSyllablesAndToleratedElsewhere)
{
    const Chart chart = karaoke::parse_chart("#TITLE:T  \n#BPM:100 \n: 0 1 0 word \n"
                                             ": 1 1 0  next\t\n- 3   \nP1  \n: 4 1 0 x\nE  \n");
    EXPECT_EQ(chart.title, "T");
    ASSERT_EQ(chart.tracks.size(), 1u);
    EXPECT_EQ(note(chart, 0, 0, 0).text, "word ");
    EXPECT_EQ(note(chart, 0, 0, 1).text, " next\t");
    EXPECT_EQ(chart.tracks[0].lines.size(), 2u);
    EXPECT_EQ(count_at_least(chart, Severity::Warning), 0) << dump(chart);
}

TEST(KaraokeChart, RelativeModeBecomesAbsoluteBeats)
{
    const Chart chart = load("relative.txt");
    EXPECT_TRUE(chart.relative);
    const auto &lines = chart.tracks.at(0).lines;
    ASSERT_EQ(lines.size(), 3u);
    EXPECT_EQ(lines[0].notes[0].start_beat, 0);
    EXPECT_EQ(lines[0].notes[1].start_beat, 4);
    EXPECT_EQ(lines[0].break_beat, 10);
    EXPECT_EQ(lines[1].notes[0].start_beat, 12);
    EXPECT_EQ(lines[1].notes[1].start_beat, 16);
    EXPECT_EQ(lines[1].break_beat, 22);
    EXPECT_EQ(lines[2].notes[0].start_beat, 22);
    EXPECT_EQ(lines[2].notes[0].end_beat(), 30);
    EXPECT_EQ(count_at_least(chart, Severity::Warning), 0) << dump(chart);
}

TEST(KaraokeChart, RelativeBreakWithoutOffsetWarns)
{
    const Chart chart =
        karaoke::parse_chart("#TITLE:T\n#BPM:100\n#RELATIVE:YES\n: 0 2 0 a\n- 4\n: 0 2 0 b\nE\n");
    EXPECT_TRUE(has_diag(chart, 5, Severity::Warning)) << dump(chart);
    EXPECT_EQ(note(chart, 0, 1, 0).start_beat, 4);
}

TEST(KaraokeChart, AbsoluteBreakWithTwoNumbersWarnsAndKeepsFirst)
{
    const Chart chart =
        karaoke::parse_chart("#TITLE:T\n#BPM:100\n: 0 2 0 a\n- 4 6\n: 8 2 0 b\nE\n");
    EXPECT_TRUE(has_diag(chart, 4, Severity::Warning)) << dump(chart);
    EXPECT_EQ(chart.tracks.at(0).lines.at(0).break_beat, 4);
    EXPECT_EQ(note(chart, 0, 1, 0).start_beat, 8);
}

TEST(KaraokeChart, DuetVoicesAndBothSection)
{
    const Chart chart = load("duet.txt");
    ASSERT_TRUE(chart.is_duet());
    ASSERT_EQ(chart.tracks.size(), 2u);
    const auto &p1 = chart.tracks[0];
    const auto &p2 = chart.tracks[1];
    EXPECT_EQ(p1.voice, 1);
    EXPECT_EQ(p2.voice, 2);
    EXPECT_EQ(p1.singer, "Ada");
    EXPECT_EQ(p2.singer, "Bo");

    // Each voice: its own two lines, then the P3 ("both") line.
    ASSERT_EQ(p1.lines.size(), 3u);
    ASSERT_EQ(p2.lines.size(), 3u);
    EXPECT_EQ(p1.lines[0].notes[0].text, "Pour");
    EXPECT_EQ(p1.lines[1].notes[0].text, "tea");
    EXPECT_EQ(p2.lines[0].notes[0].text, "Steam");
    EXPECT_EQ(p2.lines[1].notes[0].text, "hiss");
    EXPECT_EQ(p1.lines[2].notes[0].text, "Both");
    EXPECT_EQ(p2.lines[2].notes[0].text, "Both");
    EXPECT_EQ(p2.lines[2].notes[1].start_beat, 44);
    EXPECT_EQ(chart.note_count(), 10u);
    EXPECT_EQ(count_at_least(chart, Severity::Warning), 0) << dump(chart);
}

TEST(KaraokeChart, VoiceChangeWithSpaceAndNoMarkersMeansOneVoice)
{
    const Chart spaced =
        karaoke::parse_chart("#TITLE:T\n#BPM:100\nP 1\n: 0 1 0 a\nP 2\n: 0 1 0 b\nE\n");
    EXPECT_EQ(spaced.tracks.size(), 2u) << dump(spaced);

    const Chart single = karaoke::parse_chart(std::string(kTiny));
    ASSERT_EQ(single.tracks.size(), 1u);
    EXPECT_EQ(single.tracks[0].voice, 1);
    EXPECT_FALSE(single.is_duet());
}

// ---------------------------------------------------------------------------------------------
// Text encodings

TEST(KaraokeChart, Utf8WithBom)
{
    const Chart chart = load("bom_utf8.txt");
    EXPECT_EQ(chart.decoded_from, "UTF-8");
    EXPECT_EQ(chart.title, "\xC3\x9Cn\xC3\xAF"
                           "code Fixture"); // "Ünïcode Fixture"
    EXPECT_EQ(note(chart, 0, 0, 0).text, "\xE6\x97\xA5\xE6\x9C\xAC");
    EXPECT_EQ(note(chart, 0, 0, 1).text, " gro\xC3\x9F");
    EXPECT_TRUE(has_diag(chart, 1, Severity::Info));
    EXPECT_EQ(count_at_least(chart, Severity::Warning), 0) << dump(chart);
}

TEST(KaraokeChart, CrlfAndLoneCrLineEnds)
{
    const Chart crlf = karaoke::parse_chart(
        "#TITLE:Crlf\r\n#BPM:100\r\n: 0 1 0  a\r\n- 2\r\n\r\n: 3 1 0 b\r\nE\r\n");
    EXPECT_EQ(crlf.title, "Crlf");
    ASSERT_EQ(crlf.tracks.size(), 1u);
    EXPECT_EQ(note(crlf, 0, 0, 0).text, " a"); // no '\r' left in the syllable
    EXPECT_EQ(note(crlf, 0, 1, 0).source_line, 6);
    EXPECT_EQ(count_at_least(crlf, Severity::Warning), 0) << dump(crlf);

    const Chart cr = karaoke::parse_chart("#TITLE:Cr\r#BPM:100\r: 0 1 0 a\r: 1 1 0 b\rE\r");
    EXPECT_EQ(cr.note_count(), 2u);
    EXPECT_EQ(note(cr, 0, 0, 1).source_line, 4);
}

TEST(KaraokeChart, Latin1FallbackConvertsToUtf8)
{
    const Chart chart = load("latin1.txt");
    EXPECT_EQ(chart.decoded_from, "CP1252");
    EXPECT_EQ(chart.title, "Caf\xC3\xA9 Cr\xC3\xA8me");
    EXPECT_EQ(chart.artist, "Fixture Se\xC3\xB1or");
    EXPECT_EQ(note(chart, 0, 0, 1).text, "f\xC3\xA9");
    EXPECT_EQ(note(chart, 0, 1, 0).text, "\xC3\x9C"
                                         "ber");
    EXPECT_EQ(note(chart, 0, 1, 1).text, " ma\xC3\xB1"
                                         "ana");
    // Not valid UTF-8 and no #ENCODING: decoded, with a file-level warning.
    EXPECT_TRUE(has_diag(chart, 0, Severity::Warning)) << dump(chart);
    EXPECT_FALSE(chart.has_fatal());
}

TEST(KaraokeChart, Cp1252HeaderAndSpecialBytes)
{
    // 0x80 is the euro sign and 0x93/0x94 curly quotes in CP1252.
    const Chart chart = karaoke::parse_chart("#ENCODING:CP1252\n#TITLE:\x80"
                                             "5 \x93hi\x94\n#BPM:100\n: 0 1 0 \xE9t\xE9\nE\n");
    EXPECT_EQ(chart.decoded_from, "CP1252");
    EXPECT_EQ(chart.title, "\xE2\x82\xAC"
                           "5 \xE2\x80\x9Chi\xE2\x80\x9D");
    EXPECT_EQ(note(chart, 0, 0, 0).text, "\xC3\xA9t\xC3\xA9");
    EXPECT_EQ(count_at_least(chart, Severity::Warning), 0) << dump(chart);

    // A stale #ENCODING:CP1252 on a file that is valid UTF-8: read as UTF-8, with a warning.
    const Chart stale =
        karaoke::parse_chart("#ENCODING:cp1252\n#TITLE:Caf\xC3\xA9\n#BPM:100\n: 0 1 0 a\nE\n");
    EXPECT_EQ(stale.decoded_from, "UTF-8");
    EXPECT_EQ(stale.title, "Caf\xC3\xA9");
    EXPECT_TRUE(has_diag(stale, 0, Severity::Warning)) << dump(stale);
}

// ---------------------------------------------------------------------------------------------
// Errors

TEST(KaraokeChart, BrokenChartGivesLineNumberedDiagnostics)
{
    const Chart chart = load("broken.txt");
    EXPECT_TRUE(has_diag(chart, 3, Severity::Warning)) << dump(chart); // #BPM:abc
    EXPECT_TRUE(has_diag(chart, 4, Severity::Info)) << dump(chart);    // #BPM repeated
    EXPECT_TRUE(has_diag(chart, 5, Severity::Warning)) << dump(chart); // #GAP 500, no colon
    EXPECT_TRUE(has_diag(chart, 7, Severity::Error)) << dump(chart);   // ": 4 x 2 bad"
    EXPECT_TRUE(has_diag(chart, 8, Severity::Error)) << dump(chart);   // "* 8 4"
    EXPECT_TRUE(has_diag(chart, 9, Severity::Warning)) << dump(chart); // unknown type X
    EXPECT_TRUE(has_diag(chart, 10, Severity::Error)) << dump(chart);  // "-" without beat
    EXPECT_TRUE(has_diag(chart, 12, Severity::Info)) << dump(chart);   // repeated "-"
    EXPECT_TRUE(has_diag(chart, 13, Severity::Error)) << dump(chart);  // P0
    EXPECT_TRUE(has_diag(chart, 14, Severity::Error)) << dump(chart);  // negative length
    EXPECT_TRUE(has_diag(chart, 15, Severity::Error)) << dump(chart);  // free text
    EXPECT_TRUE(has_diag(chart, 16, Severity::Info)) << dump(chart);   // no E
    EXPECT_FALSE(has_diag(chart, 6, Severity::Error));
    EXPECT_FALSE(has_diag(chart, 11, Severity::Error));
    EXPECT_FALSE(chart.has_fatal()) << dump(chart);

    // What survived: BPM from line 4, the good notes, X read as freestyle.
    ASSERT_TRUE(chart.bpm.has_value());
    EXPECT_DOUBLE_EQ(*chart.bpm, 180.0);
    ASSERT_EQ(chart.tracks.size(), 1u);
    const auto &lines = chart.tracks[0].lines;
    ASSERT_EQ(lines.size(), 2u);
    ASSERT_EQ(lines[0].notes.size(), 2u);
    EXPECT_EQ(lines[0].notes[1].type, NoteType::Freestyle);
    EXPECT_EQ(lines[0].notes[1].text, "odd");
    EXPECT_EQ(lines[0].break_beat, 16);
    EXPECT_EQ(lines[1].notes.at(0).text, "end");
}

TEST(KaraokeChart, FatalOnlyForNoBpmOrNoNotes)
{
    const Chart no_bpm = karaoke::parse_chart("#TITLE:T\n: 0 1 0 a\nE\n");
    EXPECT_TRUE(no_bpm.has_fatal());
    EXPECT_TRUE(has_diag(no_bpm, 0, Severity::Fatal));
    EXPECT_EQ(no_bpm.note_count(), 1u); // still returned

    const Chart no_notes = karaoke::parse_chart("#TITLE:T\n#BPM:100\nE\n");
    EXPECT_TRUE(no_notes.has_fatal());

    const Chart zero_bpm = karaoke::parse_chart("#TITLE:T\n#BPM:0\n: 0 1 0 a\nE\n");
    EXPECT_TRUE(zero_bpm.has_fatal());
    EXPECT_TRUE(has_diag(zero_bpm, 2, Severity::Warning));

    const Chart missing_e = karaoke::parse_chart("#TITLE:T\n#BPM:100\n\n   \n: 0 1 0 a\n");
    EXPECT_FALSE(missing_e.has_fatal()) << dump(missing_e);
    EXPECT_TRUE(has_diag(missing_e, 5, Severity::Info));
    EXPECT_EQ(count_at_least(missing_e, Severity::Warning), 0) << dump(missing_e);
}

TEST(KaraokeChart, GarbageInputNeverCrashes)
{
    const std::string inputs[] = {
        "",
        "\xEF\xBB\xBF",
        "\n\n\r\r\n",
        "#",
        "#:",
        ":",
        ": 1",
        ": 1 2",
        ": 1 2 3",
        ": 99999999999999999999 1 1 x",
        "- 999999999999999999999",
        "P",
        "P9",
        "#BPM:1e400\n: 0 1 0 a",
        "#RELATIVE:yes\n- 2147483647 2147483647\n: 2147483647 1 0 x",
        std::string("\0\0\0", 3),
        "\xFF\xFE\x00\x01",
        "E",
    };
    for (const std::string &input : inputs)
    {
        const Chart chart = karaoke::parse_chart(input);
        EXPECT_TRUE(chart.has_fatal()) << "input: " << input;
    }
}

// ---------------------------------------------------------------------------------------------
// Timing

TEST(KaraokeChartTiming, BeatToSecondsAndBack)
{
    const Chart chart = load("basic_all_types.txt"); // BPM 300, GAP 1000 ms
    EXPECT_DOUBLE_EQ(karaoke::beat_duration_s(chart), 0.05);
    EXPECT_NEAR(karaoke::beat_to_seconds(chart, 0), 1.0, 1e-12);
    EXPECT_NEAR(karaoke::beat_to_seconds(chart, 20), 2.0, 1e-12);
    EXPECT_NEAR(karaoke::beat_to_seconds(chart, -20), 0.0, 1e-12);
    EXPECT_NEAR(karaoke::seconds_to_beat(chart, 2.0), 20.0, 1e-9);
    EXPECT_NEAR(karaoke::seconds_to_beat(chart, 1.025), 0.5, 1e-9);
    for (double beat : {0.0, 1.0, 17.25, 123.5, 4000.0})
    {
        EXPECT_NEAR(karaoke::seconds_to_beat(chart, karaoke::beat_to_seconds(chart, beat)), beat,
                    1e-9);
    }
}

TEST(KaraokeChartTiming, NoteAndLineTimes)
{
    const Chart chart = load("basic_all_types.txt");
    const Line &first = chart.tracks.at(0).lines.at(0);
    const Note &golden = first.notes.at(2); // beat 8, length 8
    EXPECT_NEAR(karaoke::note_start_s(chart, golden), 1.4, 1e-12);
    EXPECT_NEAR(karaoke::note_end_s(chart, golden), 1.8, 1e-12);
    EXPECT_NEAR(karaoke::line_start_s(chart, first), 1.0, 1e-12);
    EXPECT_NEAR(karaoke::line_end_s(chart, first), 1.8, 1e-12);
}

TEST(KaraokeChartTiming, DecimalBpmAndGap)
{
    const Chart chart = load("allkaraoke_style.txt"); // BPM 210,56; GAP 22071,739... ms
    const double per_beat = 60.0 / (210.56 * 4.0);
    EXPECT_DOUBLE_EQ(karaoke::beat_duration_s(chart), per_beat);
    EXPECT_NEAR(karaoke::beat_to_seconds(chart, 0), 22.071739130434784, 1e-12);
    EXPECT_NEAR(karaoke::beat_to_seconds(chart, 100), 22.071739130434784 + 100 * per_beat, 1e-12);
    EXPECT_NEAR(karaoke::seconds_to_beat(chart, 30.0), (30.0 - 22.071739130434784) / per_beat,
                1e-9);
}

TEST(KaraokeChartTiming, VideoGapStartAndEnd)
{
    const Chart chart = load("allkaraoke_style.txt"); // VIDEOGAP 8 s
    EXPECT_DOUBLE_EQ(karaoke::audio_to_video_s(chart, 10.0), 2.0);
    EXPECT_DOUBLE_EQ(karaoke::video_to_audio_s(chart, 2.0), 10.0);
    EXPECT_FALSE(karaoke::song_start_s(chart).has_value());
    EXPECT_FALSE(karaoke::song_end_s(chart).has_value());

    const Chart other = karaoke::parse_chart(
        "#TITLE:T\n#BPM:100\n#GAP:500\n#START:1,5\n#END:678000\n#VIDEOGAP:-3\n: 0 1 0 a\nE\n");
    EXPECT_DOUBLE_EQ(*karaoke::song_start_s(other), 1.5);
    EXPECT_DOUBLE_EQ(*karaoke::song_end_s(other), 678.0);
    EXPECT_DOUBLE_EQ(karaoke::audio_to_video_s(other, 0.0), 3.0); // negative: skip 3 s of video
    // #START does not move notes.
    EXPECT_DOUBLE_EQ(karaoke::beat_to_seconds(other, 0), 0.5);
}

TEST(KaraokeChartTiming, NoBpmDoesNotDivideByZero)
{
    const Chart chart = karaoke::parse_chart("#TITLE:T\n#GAP:250\n: 0 1 0 a\nE\n");
    EXPECT_DOUBLE_EQ(karaoke::beat_duration_s(chart), 0.0);
    EXPECT_DOUBLE_EQ(karaoke::beat_to_seconds(chart, 10), 0.25);
    EXPECT_DOUBLE_EQ(karaoke::seconds_to_beat(chart, 3.0), 0.0);
}

TEST(KaraokeChartTiming, PitchToHzFollowsSpec)
{
    // Spec: pitch 0 = C4 = MIDI 60; A4 (pitch 9) = 440 Hz.
    EXPECT_EQ(karaoke::pitch_to_midi(0), 60);
    EXPECT_DOUBLE_EQ(karaoke::pitch_to_hz(9), 440.0);
    EXPECT_NEAR(karaoke::pitch_to_hz(0), 261.6256, 1e-4);
    EXPECT_NEAR(karaoke::pitch_to_hz(5), 349.2282, 1e-4);  // F4
    EXPECT_NEAR(karaoke::pitch_to_hz(-2), 233.0819, 1e-4); // A#3
    EXPECT_DOUBLE_EQ(karaoke::pitch_to_hz(21), 880.0);
    EXPECT_DOUBLE_EQ(karaoke::pitch_to_hz(-3), 220.0);
}
