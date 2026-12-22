// GoldenNote - Host tests for the chart fingerprint: what makes two charts the same song.
// Copyright (C) 2026 GoldenNote contributors
// SPDX-License-Identifier: GPL-3.0-or-later

#include "karaoke/fingerprint.hpp"
#include "karaoke/library.hpp"
#include "karaoke/scoring.hpp"

#include <gtest/gtest.h>

#include <algorithm>
#include <climits>
#include <cmath>
#include <clocale>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <limits>
#include <map>
#include <string>
#include <vector>

namespace
{

using karaoke::Chart;
using karaoke::chart_fingerprint;
using karaoke::parse_chart;

const std::string kFixtures = std::string(HUI_SOURCE_DIR) + "/tests/fixtures/charts/";

std::string read(const std::string &path)
{
    std::ifstream file(path, std::ios::binary);
    EXPECT_TRUE(file.good()) << path;
    return {std::istreambuf_iterator<char>(file), std::istreambuf_iterator<char>()};
}

std::string print(const std::string &text)
{
    return chart_fingerprint(parse_chart(text));
}

// The text with one part replaced; the part must be there, so a test can't silently compare
// a chart with itself.
std::string with(std::string text, const std::string &from, const std::string &to)
{
    const std::size_t at = text.find(from);
    EXPECT_NE(at, std::string::npos) << from;
    if (at != std::string::npos)
        text.replace(at, from.size(), to);
    return text;
}

std::string all(std::string text, const std::string &from, const std::string &to)
{
    for (std::size_t at = 0; (at = text.find(from, at)) != std::string::npos; at += to.size())
        text.replace(at, from.size(), to);
    return text;
}

const std::string kSong = "#TITLE:Caf\xC3\xA9 Lights\n"
                          "#ARTIST:The Placeholders\n"
                          "#LANGUAGE:English\n"
                          "#VIDEO:v=fakeVid0001\n"
                          "#BPM:210.56\n"
                          "#GAP:1500.5\n"
                          "#VIDEOGAP:1.25\n"
                          "#START:3.5\n"
                          "#END:60000\n"
                          "#ALLKARAOKE_ID:song-1\n"
                          "P1\n"
                          ": 0 4 0 Caf\xC3\xA9\n"
                          "* 4 4 2  lights\n"
                          "- 10\n"
                          ": 12 4 4 are\n"
                          "R 16 2 5  on\n"
                          "- 20\n"
                          ": 24 4 7 now\n"
                          "P2\n"
                          ": 30 4 7 Mine\n"
                          "- 36\n"
                          "F 38 2 0 (hey)\n"
                          "G 40 4 0 too\n"
                          "E\n";

// The published examples. tests/test_fingerprint.py computes them once more in Python.
TEST(Fingerprint, PublishedExamples)
{
    const std::map<std::string, std::string> examples{
        {"e1", "415022c2788a3a754368b1135bfcf994"},
        {"e2", "34e7b3d8b6ef14b1462ee5ce0298c87a"},
        {"e3", "b68a3e2bcd165167654d3381ec3ffa70"},
    };
    const std::string header = read(std::string(HUI_SOURCE_DIR) + "/src/karaoke/fingerprint.hpp");
    for (const auto &[name, expected] : examples)
    {
        EXPECT_EQ(print(read(kFixtures + "fingerprint_" + name + ".txt")), expected) << name;
        EXPECT_NE(header.find(expected), std::string::npos) << "not in the documentation";
    }
}

TEST(Fingerprint, TheByteFormat)
{
    const std::string bytes = karaoke::fingerprint_bytes(
        parse_chart("#VIDEO:v=fakeVid0001\n#BPM:100\n#GAP:-2\n: -1 258 -1 a\nE\n"));
    using namespace std::string_literals;
    EXPECT_EQ(bytes, "PKFP\x01\0\0\0fakeVid0001"s + "\x40\x42\x0f\0\0\0\0\0"s + // 1 000 000
                         "\xfe\xff\xff\xff\xff\xff\xff\xff"s + std::string(8 + 8 + 1 + 8, '\0') +
                         "\x01\0\0\0\x01\0\0\0\x01\0\0\0"s + "\0\xff\xff\xff\xff\x02\x01\0\0\x0b"s);
}

TEST(Fingerprint, TextAndFileFormDoNotMatter)
{
    const std::string expected = print(kSong);
    EXPECT_TRUE(karaoke::is_fingerprint(expected));

    const std::map<std::string, std::string> same{
        {"CRLF", all(kSong, "\n", "\r\n")},
        {"CR", all(kSong, "\n", "\r")},
        {"BOM", "\xEF\xBB\xBF" + kSong},
        {"CP1252", all(kSong, "\xC3\xA9", "\xE9")},
        {"decimal comma",
         with(with(with(with(kSong, "210.56", "210,56"), "1500.5", "1500,5"), "1.25", "1,25"),
              "3.5", "3,5")},
        {"trailing zeros", with(with(kSong, "210.56", "0210.5600"), "60000", "6e4")},
        {"lyrics", with(with(kSong, "lights", "~"), "now", "then and there")},
        {"title", with(kSong, " Lights\n", "\n")},
        {"artist", with(kSong, "The Placeholders", "Somebody Else")},
        {"language", with(kSong, "#LANGUAGE:English\n", "")},
        {"singers", "#P1:Ann\n#P2:Ben\n" + kSong},
        {"AllKaraoke id", with(kSong, "song-1", "song-2")},
        {"other headers", "#COMMENT:x\n#PREVIEWSTART:9\n#YEAR:1999\n#NEW:1\n#MP3:a.mp3\n" + kSong},
        {"video written as an address",
         with(kSong, "v=fakeVid0001", "https://www.youtube.com/watch?v=fakeVid0001&t=3")},
        {"no end marker", with(kSong, "\nE\n", "\n")},
        {"spaces and blank lines",
         with(with(kSong, ": 12 4 4 are", "  :  12  4  4 are"), "P2", "\n\nP 2")},
    };
    for (const auto &[what, text] : same)
        EXPECT_EQ(print(text), expected) << what;
}

TEST(Fingerprint, RelativeBeatsAreTheSameChart)
{
    const std::string absolute = "#VIDEO:v=fakeVid0001\n#BPM:200\n#GAP:2000\n"
                                 ": 0 4 0 a\n: 4 4 2 b\n- 10\n: 12 4 4 c\n- 20\n: 22 8 7 d\nE\n";
    const std::string relative = "#VIDEO:v=fakeVid0001\n#BPM:200\n#GAP:2000\n#RELATIVE:yes\n"
                                 ": 0 4 0 a\n: 4 4 2 b\n- 10 12\n: 0 4 4 c\n- 8 10\n: 0 8 7 d\nE\n";
    EXPECT_EQ(print(absolute), print(relative));
    EXPECT_NE(print(absolute), print(with(relative, "#RELATIVE:yes", "#RELATIVE:no")));
}

TEST(Fingerprint, EverythingThatScoresMakesAnother)
{
    const std::map<std::string, std::string> charts{
        {"the song", kSong},
        {"note moved", with(kSong, ": 12 4", ": 11 4")},
        {"note lengthened", with(kSong, ": 12 4", ": 12 5")},
        {"pitch", with(kSong, ": 12 4 4", ": 12 4 5")},
        {"golden", with(kSong, ": 12 4", "* 12 4")},
        {"rap", with(kSong, ": 12 4", "R 12 4")},
        {"golden rap", with(kSong, ": 12 4", "G 12 4")},
        {"freestyle", with(kSong, ": 12 4", "F 12 4")},
        {"rap note removed", with(kSong, "R 16 2 5  on\n", "")},
        {"phrase end moved to another note",
         with(with(kSong, "- 10\n", ""), ": 12 4 4 are\n", ": 12 4 4 are\n- 16\n")},
        {"phrase end removed", with(kSong, "- 10\n", "")},
        {"phrase end added", with(kSong, "* 4 4", "- 4\n* 4 4")},
        {"GAP", with(kSong, "1500.5", "1501.5")},
        {"BPM", with(kSong, "210.56", "210.57")},
        {"VIDEOGAP", with(kSong, "#VIDEOGAP:1.25", "#VIDEOGAP:1.26")},
        {"no VIDEOGAP", with(kSong, "#VIDEOGAP:1.25\n", "")},
        {"START", with(kSong, "#START:3.5", "#START:3.6")},
        {"no START", with(kSong, "#START:3.5\n", "")},
        {"END", with(kSong, "60000", "60001")},
        {"no END", with(kSong, "#END:60000\n", "")},
        {"video", with(kSong, "fakeVid0001", "fakeVid0002")},
        {"tracks swapped", with(with(with(kSong, "P1\n", "P9\n"), "P2\n", "P1\n"), "P9\n", "P2\n")},
        {"one track", with(kSong, "P2\n", "- 29\n")},
    };
    std::map<std::string, std::string> seen;
    for (const auto &[what, text] : charts)
    {
        const auto [it, fresh] = seen.emplace(print(text), what);
        EXPECT_TRUE(fresh) << what << " equals " << it->second;
    }
}

// What prepare_song() makes of a chart: everything a Scorer reads, without display-only data.
std::vector<double> scored(const Chart &chart)
{
    std::vector<double> out;
    for (std::size_t t = 0; t < chart.tracks.size(); ++t)
    {
        const auto song = karaoke::prepare_song(chart, t, karaoke::Difficulty::Hard);
        out.insert(out.end(), {song.total_weight_time, static_cast<double>(song.phrases.size())});
        for (const auto &note : song.notes)
            if (note.scored)
                out.insert(out.end(),
                           {note.start_s, note.end_s, note.counted_start_s, note.points,
                            static_cast<double>(note.phrase), note.pitched ? 1.0 : 0.0,
                            note.pitched ? std::fmod(note.target_midi + 1200.0, 12.0) : 0.0});
    }
    return out;
}

// Left out on purpose: the same chart to the scorer, so the same fingerprint.
TEST(Fingerprint, WhatTheScorerIgnoresDoesNotMatter)
{
    const std::map<std::string, std::string> same{
        {"phrase end on another beat, between the same notes", with(kSong, "- 10\n", "- 9\n")},
        {"phrase end after the last note", with(kSong, ": 24 4 7 now\n", ": 24 4 7 now\n- 29\n")},
        {"rap pitch", with(kSong, "R 16 2 5", "R 16 2 9")},
        {"an octave", with(kSong, ": 12 4 4", ": 12 4 64")},
        {"an octave below zero", with(kSong, ": 12 4 4", ": 12 4 -8")},
        {"freestyle moved", with(kSong, "F 38 2 0", "F 37 1 3")},
        {"freestyle removed", with(kSong, "F 38 2 0 (hey)\n", "")},
        {"a phrase of freestyle", with(kSong, "- 20\n", "- 20\nF 21 1 0 oh\n- 23\n")},
        {"zero-length note", with(kSong, "- 20\n", ": 18 0 3 ~\n- 20\n")},
        {"voice number", with(kSong, "P2\n", "P4\n")},
    };
    const Chart song = parse_chart(kSong);
    for (const auto &[what, text] : same)
    {
        const Chart other = parse_chart(text);
        EXPECT_EQ(chart_fingerprint(other), chart_fingerprint(song)) << what;
        EXPECT_EQ(scored(other), scored(song)) << what;
    }
}

TEST(Fingerprint, StartIsWhereTheVideoBegins)
{
    const std::string base = "#VIDEO:v=fakeVid0001\n#BPM:200\n: 0 4 0 a\nE\n";
    EXPECT_EQ(print(base), print("#START:0\n" + base));
    EXPECT_EQ(print(base), print("#START:-3\n" + base));
    EXPECT_EQ(print("#VIDEOGAP:-5\n" + base), print("#VIDEOGAP:-5\n#START:5\n" + base));
    // With a VIDEOGAP, starting at 0 of the audio is not the start of the video.
    EXPECT_NE(print("#VIDEOGAP:5\n" + base), print("#VIDEOGAP:5\n#START:0\n" + base));
    // An END of 0 ends the song at once; no END doesn't.
    EXPECT_NE(print(base), print("#END:0\n" + base));
}

TEST(Fingerprint, RoundingIgnoresTheLastBits)
{
    const auto next = [](double v) { return std::nextafter(v, 1e300); };
    const auto before = [](double v) { return std::nextafter(v, -1e300); };
    // Written halves of a step are the worst case: they lie exactly between two steps.
    for (const double value : {0.0005, 1.0005, 2.5, 12.3455, 210.56, 22071.5, 98765.4325, -0.0005,
                               -1.0005, -2.5, -12.3455})
    {
        Chart chart = parse_chart(kSong);
        chart.bpm = std::fabs(value) + 0.00005;
        chart.gap_ms = chart.videogap_s = value;
        chart.start_s = chart.end_ms = value;
        const std::string expected = chart_fingerprint(chart);
        for (const auto &move : {+next, +before})
        {
            Chart other = chart;
            for (int ulps = 0; ulps < 8; ++ulps)
            {
                other.bpm = move(*other.bpm);
                other.gap_ms = move(other.gap_ms);
                other.videogap_s = move(other.videogap_s);
                other.start_s = move(*other.start_s);
                other.end_ms = move(*other.end_ms);
            }
            EXPECT_EQ(chart_fingerprint(other), expected) << value;
        }
    }
    // The same GAP saved with fewer decimals.
    EXPECT_EQ(print(with(kSong, "1500.5", "22071,739130434784")),
              print(with(kSong, "1500.5", "22071.74")));
}

TEST(Fingerprint, ExtremeValuesAreDefined)
{
    Chart chart = parse_chart(kSong);
    for (const double value : {1e300, -1e300, 9.1e15, std::numeric_limits<double>::infinity(),
                               std::numeric_limits<double>::quiet_NaN()})
    {
        chart.bpm = chart.gap_ms = chart.videogap_s = value;
        chart.start_s = chart.end_ms = value;
        EXPECT_TRUE(karaoke::is_fingerprint(chart_fingerprint(chart))) << value;
    }
    chart.tracks[0].lines[0].notes[0].start_beat = INT_MIN;
    chart.tracks[0].lines[0].notes[0].length = INT_MAX;
    chart.tracks[0].lines[0].notes[0].pitch = INT_MIN;
    chart.tracks[0].lines[0].notes[1].pitch = INT_MAX;
    EXPECT_TRUE(karaoke::is_fingerprint(chart_fingerprint(chart)));
    EXPECT_TRUE(karaoke::is_fingerprint(chart_fingerprint(Chart{})));
}

TEST(Fingerprint, LocaleDoesNotMatter)
{
    const std::string expected = print(kSong);
    const std::string old = std::setlocale(LC_ALL, nullptr);
    for (const char *name : {"de_DE.UTF-8", "pl_PL.UTF-8", "fr_FR.UTF-8", "C.UTF-8"})
        if (std::setlocale(LC_ALL, name) != nullptr)
            EXPECT_EQ(print(kSong), expected) << name;
    std::setlocale(LC_ALL, old.c_str());
}

TEST(Fingerprint, TheFixturesAreAllDifferent)
{
    std::map<std::string, std::string> seen;
    for (const auto &entry : std::filesystem::directory_iterator(kFixtures))
    {
        const std::string path = entry.path().string();
        const auto [it, fresh] = seen.emplace(print(read(path)), path);
        EXPECT_TRUE(fresh) << path << " equals " << it->second;
    }
    EXPECT_GE(seen.size(), 10u);
}

TEST(Fingerprint, Recognised)
{
    EXPECT_TRUE(karaoke::is_fingerprint("0123456789abcdef0123456789abcdef"));
    EXPECT_FALSE(karaoke::is_fingerprint(""));
    EXPECT_FALSE(karaoke::is_fingerprint("0123456789abcdef0123456789abcde"));
    EXPECT_FALSE(karaoke::is_fingerprint("0123456789abcdef0123456789abcdef0"));
    EXPECT_FALSE(karaoke::is_fingerprint("0123456789ABCDEF0123456789ABCDEF"));
    EXPECT_FALSE(karaoke::is_fingerprint("0123456789abcdef 123456789abcdef"));
}

} // namespace
