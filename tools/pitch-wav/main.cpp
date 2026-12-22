// GoldenNote - Host tool: run the YIN pitch detector over a WAV file and print a CSV.
// Copyright (C) 2026 GoldenNote contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// pitch-wav <file.wav> [--channel N] [--decimation D] [--window N] [--hop N]
//     Reads a 48 kHz 16- or 24-bit PCM WAV (mono or stereo; --channel picks 0 or 1) and
//     prints t_s,hz,midi,confidence,rms_db,voiced, one line per frame.
// pitch-wav --bench
//     Times 60 s of a synthetic voice-like tone through several configurations and prints
//     microseconds of CPU per second of audio. Build with tools/build-pitch-wav.sh (-O2).

#include "audio/wav.hpp"
#include "karaoke/pitch.hpp"

#include <algorithm>
#include <charconv>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <iterator>
#include <string>
#include <vector>

namespace
{

constexpr double kPi = 3.14159265358979323846;

// Locale-free fixed-point formatting.
std::string fixed(double value, int precision)
{
    char text[64];
    const auto result =
        std::to_chars(text, text + sizeof(text), value, std::chars_format::fixed, precision);
    return std::string(text, result.ptr);
}

bool parse_size(const char *text, std::size_t &out)
{
    const char *end = text + std::strlen(text);
    const auto result = std::from_chars(text, end, out);
    return result.ec == std::errc() && result.ptr == end;
}

int usage()
{
    std::fprintf(stderr, "usage: pitch-wav <file.wav> [--channel N] [--decimation D] "
                         "[--window N] [--hop N]\n"
                         "       pitch-wav --bench\n");
    return 2;
}

int bench()
{
    const int rate = 48000;
    const double seconds = 60.0;
    // Voice-like tone (weak fundamental), gliding 110-440 Hz over 10 s so every lag is used.
    const double harmonics[] = {0.15, 1.0, 0.8, 0.5, 0.35, 0.2, 0.1};
    std::vector<float> samples(static_cast<std::size_t>(seconds * rate));
    double phase = 0.0;
    for (std::size_t i = 0; i < samples.size(); ++i)
    {
        const double t = static_cast<double>(i) / rate;
        const double f = 220.0 * std::exp2(std::sin(2.0 * kPi * 0.1 * t));
        double v = 0.0;
        for (std::size_t k = 0; k < std::size(harmonics); ++k)
        {
            v += harmonics[k] * std::sin(static_cast<double>(k + 1) * phase);
        }
        samples[i] = static_cast<float>(0.15 * v);
        phase = std::fmod(phase + 2.0 * kPi * f / rate, 2.0 * kPi);
    }

    struct Case
    {
        int decimation;
        std::size_t window;
    };
    const Case cases[] = {{1, 1536}, {1, 2048}, {2, 1536}, {2, 2048}, {3, 1536}, {3, 2048}};
    std::printf("decimation,analysis_hz,window,hop,lag_max_hz,latency_ms,us_per_audio_s,"
                "core_percent,voiced_frames,frames\n");
    for (const Case &c : cases)
    {
        karaoke::PitchConfig config;
        config.decimation = c.decimation;
        config.window = c.window;
        karaoke::PitchDetector detector(config);
        std::size_t voiced = 0;
        std::size_t frames = 0;
        double best = 1e30;
        // Best of three runs, to keep scheduler noise out of the number.
        for (int run = 0; run < 3; ++run)
        {
            detector.reset();
            voiced = 0;
            frames = 0;
            const auto start = std::chrono::steady_clock::now();
            for (std::size_t at = 0; at < samples.size(); at += 256)
            {
                detector.push(samples.data() + at, std::min<std::size_t>(256, samples.size() - at));
                karaoke::PitchFrame frame;
                while (detector.pop(frame))
                {
                    ++frames;
                    voiced += frame.voiced ? 1 : 0;
                }
            }
            best = std::min(
                best,
                std::chrono::duration<double>(std::chrono::steady_clock::now() - start).count());
        }
        const double us = best / seconds * 1e6;
        std::printf("%d,%s,%zu,%zu,%s,%s,%s,%s,%zu,%zu\n", c.decimation,
                    fixed(detector.analysis_rate(), 0).c_str(), detector.config().window,
                    detector.config().hop, fixed(config.min_hz, 0).c_str(),
                    fixed(detector.latency_s() * 1000.0, 2).c_str(), fixed(us, 1).c_str(),
                    fixed(us / 1e4, 3).c_str(), voiced, frames);
    }
    return 0;
}

} // namespace

int main(int argc, char **argv)
{
    if (argc == 2 && std::strcmp(argv[1], "--bench") == 0)
    {
        return bench();
    }
    if (argc < 2)
    {
        return usage();
    }
    const char *path = nullptr;
    std::size_t channel = 0;
    karaoke::PitchConfig config;
    for (int i = 1; i < argc; ++i)
    {
        const bool has_value = i + 1 < argc;
        std::size_t value = 0;
        if (std::strcmp(argv[i], "--channel") == 0 && has_value && parse_size(argv[i + 1], value))
        {
            channel = value;
            ++i;
        }
        else if (std::strcmp(argv[i], "--decimation") == 0 && has_value &&
                 parse_size(argv[i + 1], value) && value >= 1 && value <= 8)
        {
            config.decimation = static_cast<int>(value);
            ++i;
        }
        else if (std::strcmp(argv[i], "--window") == 0 && has_value &&
                 parse_size(argv[i + 1], value))
        {
            config.window = value;
            ++i;
        }
        else if (std::strcmp(argv[i], "--hop") == 0 && has_value && parse_size(argv[i + 1], value))
        {
            config.hop = value;
            ++i;
        }
        else if (argv[i][0] != '-' && path == nullptr)
        {
            path = argv[i];
        }
        else
        {
            return usage();
        }
    }
    if (path == nullptr)
    {
        return usage();
    }
    if (channel > 1)
    {
        std::fprintf(stderr, "pitch-wav: --channel must be 0 or 1\n");
        return 2;
    }

    std::ifstream file(path, std::ios::binary);
    if (!file)
    {
        std::fprintf(stderr, "pitch-wav: cannot open %s\n", path);
        return 1;
    }
    const std::string data((std::istreambuf_iterator<char>(file)),
                           std::istreambuf_iterator<char>());
    // decode_wav gives interleaved stereo; a mono file is duplicated to both channels.
    const auto wav = hui::audio::decode_wav(data);
    if (!wav.ok())
    {
        std::fprintf(stderr, "pitch-wav: %s: %s\n", path, wav.error.c_str());
        return 1;
    }
    std::vector<float> mono(wav.frames);
    for (std::size_t i = 0; i < wav.frames; ++i)
    {
        mono[i] = wav.samples[2 * i + channel];
    }

    karaoke::PitchDetector detector(config);
    std::fprintf(stderr,
                 "pitch-wav: %zu frames at 48000 Hz, analysis %s Hz, window %zu, hop %zu, "
                 "latency %s ms\n",
                 wav.frames, fixed(detector.analysis_rate(), 0).c_str(), detector.config().window,
                 detector.config().hop, fixed(detector.latency_s() * 1000.0, 2).c_str());
    std::printf("t_s,hz,midi,confidence,rms_db,voiced\n");
    for (std::size_t at = 0; at < mono.size(); at += 256)
    {
        detector.push(mono.data() + at, std::min<std::size_t>(256, mono.size() - at));
        karaoke::PitchFrame frame;
        while (detector.pop(frame))
        {
            const double midi = frame.hz > 0.0f ? karaoke::hz_to_midi(frame.hz) : 0.0;
            std::printf("%s,%s,%s,%s,%s,%d\n", fixed(frame.t_s, 4).c_str(),
                        fixed(frame.hz, 2).c_str(), fixed(midi, 2).c_str(),
                        fixed(frame.confidence, 3).c_str(), fixed(frame.rms_db, 1).c_str(),
                        frame.voiced ? 1 : 0);
        }
    }
    return 0;
}
