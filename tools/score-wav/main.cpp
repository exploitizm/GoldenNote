// GoldenNote - Host tool: score a WAV recording of a singer against an UltraStar chart.
// Copyright (C) 2026 GoldenNote contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// score-wav <chart.txt> <voice.wav> [--track N] [--difficulty easy|normal|hard]
//           [--offset-ms N] [--channel N]
//     Runs the WAV (48 kHz, 16/24-bit, mono or stereo) through the pitch detector and the
//     scorer and prints the score, every phrase's accuracy and every note's sung share.
//     The WAV's first sample is song time 0 (the start of the song's audio); --offset-ms is
//     added to every frame time, like the calibration offset in the game.
// score-wav --bench
//     Times the scorer alone on synthetic frames. Build with tools/build-score-wav.sh (-O2).

#include "audio/wav.hpp"
#include "karaoke/chart.hpp"
#include "karaoke/pitch.hpp"
#include "karaoke/scoring.hpp"

#include <algorithm>
#include <charconv>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <fstream>
#include <iterator>
#include <random>
#include <string>
#include <vector>

namespace
{

std::string fixed(double value, int precision)
{
    char text[64];
    const auto result =
        std::to_chars(text, text + sizeof(text), value, std::chars_format::fixed, precision);
    return std::string(text, result.ptr);
}

bool parse_int(const char *text, long &out)
{
    const char *end = text + std::strlen(text);
    const auto result = std::from_chars(text, end, out);
    return result.ec == std::errc() && result.ptr == end;
}

bool read_file(const char *path, std::string &out)
{
    std::ifstream file(path, std::ios::binary);
    if (!file)
    {
        return false;
    }
    out.assign(std::istreambuf_iterator<char>(file), std::istreambuf_iterator<char>());
    return true;
}

int usage()
{
    std::fprintf(stderr, "usage: score-wav <chart.txt> <voice.wav> [--track N] "
                         "[--difficulty easy|normal|hard] [--offset-ms N] [--channel N]\n"
                         "       score-wav --bench\n");
    return 2;
}

int bench()
{
    // A 10-minute chart of 600 notes and 120 000 noisy frames, scored ten times.
    std::string text = "#TITLE:Bench\n#ARTIST:Bench\n#BPM:150\n#GAP:1000\n";
    for (int i = 0; i < 600; ++i)
    {
        text += ": " + std::to_string(i * 10) + " 8 " + std::to_string(i % 13) + " x\n";
        if (i % 8 == 7)
        {
            text += "- " + std::to_string(i * 10 + 9) + "\n";
        }
    }
    text += "E\n";
    const karaoke::Chart chart = karaoke::parse_chart(text);
    const karaoke::PreparedSong song = karaoke::prepare_song(chart, 0, karaoke::Difficulty::Normal);
    std::mt19937 rng(1);
    std::uniform_real_distribution<float> unit(0.0f, 1.0f);
    std::vector<karaoke::PitchFrame> frames(120000);
    for (std::size_t i = 0; i < frames.size(); ++i)
    {
        frames[i].t_s = 0.005 * static_cast<double>(i);
        frames[i].hz = 150.0f + 300.0f * unit(rng);
        frames[i].voiced = unit(rng) < 0.8f;
        frames[i].confidence = unit(rng);
        frames[i].rms_db = -60.0f + 50.0f * unit(rng);
    }
    double best = 1e30;
    long sink = 0;
    for (int run = 0; run < 10; ++run)
    {
        const auto start = std::chrono::steady_clock::now();
        karaoke::Scorer scorer(song);
        for (const auto &frame : frames)
        {
            scorer.push(frame, 0.0);
            sink += scorer.running_score();
        }
        scorer.finish();
        sink += scorer.result().score;
        best = std::min(
            best, std::chrono::duration<double>(std::chrono::steady_clock::now() - start).count());
    }
    const double per_second = static_cast<double>(frames.size()) / best;
    std::printf("frames_per_s,us_per_frame,core_percent_at_200_fps,checksum\n%s,%s,%s,%ld\n",
                fixed(per_second, 0).c_str(), fixed(1e6 / per_second, 4).c_str(),
                fixed(100.0 * 200.0 / per_second, 5).c_str(), sink);
    return 0;
}

} // namespace

int main(int argc, char **argv)
{
    if (argc == 2 && std::strcmp(argv[1], "--bench") == 0)
    {
        return bench();
    }
    const char *chart_path = nullptr;
    const char *wav_path = nullptr;
    long track = 0;
    long channel = 0;
    long offset_ms = 0;
    karaoke::Difficulty difficulty = karaoke::Difficulty::Normal;
    for (int i = 1; i < argc; ++i)
    {
        const bool has_value = i + 1 < argc;
        if (std::strcmp(argv[i], "--track") == 0 && has_value && parse_int(argv[i + 1], track))
        {
            ++i;
        }
        else if (std::strcmp(argv[i], "--channel") == 0 && has_value &&
                 parse_int(argv[i + 1], channel))
        {
            ++i;
        }
        else if (std::strcmp(argv[i], "--offset-ms") == 0 && has_value &&
                 parse_int(argv[i + 1], offset_ms))
        {
            ++i;
        }
        else if (std::strcmp(argv[i], "--difficulty") == 0 && has_value)
        {
            const std::string value = argv[++i];
            if (value == "easy")
            {
                difficulty = karaoke::Difficulty::Easy;
            }
            else if (value == "normal")
            {
                difficulty = karaoke::Difficulty::Normal;
            }
            else if (value == "hard")
            {
                difficulty = karaoke::Difficulty::Hard;
            }
            else
            {
                return usage();
            }
        }
        else if (argv[i][0] != '-' && chart_path == nullptr)
        {
            chart_path = argv[i];
        }
        else if (argv[i][0] != '-' && wav_path == nullptr)
        {
            wav_path = argv[i];
        }
        else
        {
            return usage();
        }
    }
    if (chart_path == nullptr || wav_path == nullptr || channel < 0 || channel > 1 || track < 0)
    {
        return usage();
    }

    std::string chart_bytes;
    std::string wav_bytes;
    if (!read_file(chart_path, chart_bytes) || !read_file(wav_path, wav_bytes))
    {
        std::fprintf(stderr, "score-wav: cannot open %s\n",
                     chart_bytes.empty() ? chart_path : wav_path);
        return 1;
    }
    const karaoke::Chart chart = karaoke::parse_chart(chart_bytes);
    if (chart.has_fatal())
    {
        std::fprintf(stderr, "score-wav: %s cannot be played\n", chart_path);
        return 1;
    }
    if (static_cast<std::size_t>(track) >= chart.tracks.size())
    {
        std::fprintf(stderr, "score-wav: the chart has %zu track(s)\n", chart.tracks.size());
        return 1;
    }
    const auto wav = hui::audio::decode_wav(wav_bytes);
    if (!wav.ok())
    {
        std::fprintf(stderr, "score-wav: %s: %s\n", wav_path, wav.error.c_str());
        return 1;
    }
    std::vector<float> mono(wav.frames);
    for (std::size_t i = 0; i < wav.frames; ++i)
    {
        mono[i] = wav.samples[2 * i + static_cast<std::size_t>(channel)];
    }

    const karaoke::PreparedSong song =
        karaoke::prepare_song(chart, static_cast<std::size_t>(track), difficulty);
    karaoke::PitchDetector detector(karaoke::PitchConfig{});
    karaoke::Scorer scorer(song);
    const double offset_s = static_cast<double>(offset_ms) / 1000.0;
    karaoke::PitchFrame frame;
    for (std::size_t at = 0; at < mono.size(); at += 256)
    {
        detector.push(mono.data() + at, std::min<std::size_t>(256, mono.size() - at));
        while (detector.pop(frame))
        {
            scorer.push(frame, offset_s);
        }
    }
    scorer.finish();
    const karaoke::ScoreResult result = scorer.result();

    const karaoke::Track &source = chart.tracks[static_cast<std::size_t>(track)];
    std::printf("phrase,line,accuracy,bonus,word\n");
    for (const auto &phrase : scorer.finished_phrases())
    {
        std::printf("%zu,%zu,%s,%s,%s\n", phrase.phrase, phrase.line,
                    fixed(phrase.accuracy, 3).c_str(), fixed(phrase.bonus, 1).c_str(),
                    std::string(karaoke::phrase_word(phrase.accuracy, song.config)).c_str());
    }
    std::printf("\nnote,line,start_s,end_s,type,pitch,points,share,hit_stretches,text\n");
    for (std::size_t i = 0; i < song.notes.size(); ++i)
    {
        const auto &note = song.notes[i];
        if (!note.scored)
        {
            continue;
        }
        static const char *const types[] = {"normal", "golden", "freestyle", "rap", "golden-rap"};
        std::printf("%zu,%zu,%s,%s,%s,%d,%s,%s,%zu,\"%s\"\n", i, note.line,
                    fixed(note.start_s, 3).c_str(), fixed(note.end_s, 3).c_str(),
                    types[static_cast<int>(note.type)], note.chart_pitch,
                    fixed(note.points, 1).c_str(), fixed(scorer.note_share(i), 3).c_str(),
                    scorer.hits(i).size(), source.lines[note.line].notes[note.index].text.c_str());
    }
    std::printf("\nscore,exact,note_points,bonus_points,rating,scorable\n%d,%s,%s,%s,%s,%d\n",
                result.score, fixed(result.exact, 2).c_str(), fixed(result.note_points, 2).c_str(),
                fixed(result.bonus_points, 2).c_str(),
                std::string(karaoke::rating_word(result.score, song.config)).c_str(),
                result.scorable ? 1 : 0);
    if (wav.frames <
        static_cast<std::size_t>(48000.0 * (song.notes.empty() ? 0.0 : song.notes.back().end_s)))
    {
        std::fprintf(stderr, "score-wav: note: the recording ends before the last note\n");
    }
    return 0;
}
