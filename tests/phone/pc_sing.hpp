// GoldenNote - Headless PC run with the game clock, TLS server and a synthetic chart.
// Writes to `fd`: the link, the moment the song starts (us), "away" when the first phone is
// missed, three scores, whether it came back, the number of calibration readings, and the link
// after switching the server off and on again.
// PHONE_HOME is the address to use and PHONE_PORT the first of six ports, so that several of
// these can run on one PC.
// Copyright (C) 2026 GoldenNote contributors
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once
#include "app/sing_session.hpp"
#include "audio/round_trip.hpp"
#include <arpa/inet.h>
#include <atomic>
#include <cstdio>
#include <cstdlib>
#include <thread>
#include <unistd.h>

namespace hui::pc
{
// No test needs this long, also not on a busy PC; it only ends one that hangs.
constexpr std::int64_t kGiveUpNs = 120000000000LL;

inline net::ServerConfig loopback()
{
    net::ServerConfig config;
    config.page_root = "assets/phone";
    // The game itself passes no log; the test looks for secrets in everything there could be.
    config.log = [](const char *line) { std::fprintf(stderr, "%s\n", line); };
    if (std::getenv("PHONE_LAN")) // the PC's own address instead, as in the game
        return config;
    config.find_address = []()
    {
        net::AddressSearch a;
        a.found = true;
        const char *home = std::getenv("PHONE_HOME");
        in_addr address{};
        if (home == nullptr || inet_pton(AF_INET, home, &address) != 1)
            address.s_addr = htonl(INADDR_LOOPBACK);
        a.chosen = {"test", ntohl(address.s_addr), 0xff000000};
        return a;
    };
    if (const char *port = std::getenv("PHONE_PORT"))
        for (std::size_t i = 0; i < config.port_count; ++i)
            config.ports[i] = static_cast<std::uint16_t>(std::atoi(port) + int(i));
    return config;
}

// Four phones calibrated in one go: the real server, mixer and measurement, with a thread that
// takes the place of the console's audio output. Writes the link, "click <us>" for every
// click as it leaves, and at the end "<phone> <state> <ms> <clicks that agree>" for each.
inline int calibration_test(int fd)
{
    audio::VoiceInput voice;
    voice.start_phones(loopback());
    audio::Mixer mixer;
    std::atomic<bool> stop{false};
    std::thread output(
        [&]
        {
            std::int16_t block[512];
            std::int64_t next = net::monotonic_ns();
            for (; !stop; next += 256 * 1000000000LL / 48000)
            {
                mixer.render(block, 256);
                const std::int64_t now = net::monotonic_ns();
                mixer.submitted(now / 1000);
                if (block[0] != 0) // the click starts with its block
                    dprintf(fd, "click %lld\n", static_cast<long long>(now / 1000));
                if (next > now)
                    std::this_thread::sleep_for(std::chrono::nanoseconds(next - now));
            }
        });
    audio::RoundTrip test;
    const auto deadline = net::monotonic_ns() + kGiveUpNs;
    bool sent = false, started = false;
    while (net::monotonic_ns() < deadline && (!started || test.running()))
    {
        std::this_thread::sleep_for(std::chrono::milliseconds(16));
        voice.poll();
        const auto &status = voice.phones();
        if (!sent && status.state == net::ServerState::running)
        {
            dprintf(fd, "%s\n", status.link);
            sent = true;
        }
        bool ready = true;
        for (const auto &phone : status.phones)
            ready &= phone.connected && phone.frames;
        if (!started && ready)
        {
            constexpr int all[] = {0, 1, 2, 3};
            test.start(voice, &mixer, all);
            started = true;
        }
        test.update();
    }
    for (const auto &r : test.results())
        dprintf(fd, "%d %d %d %d\n", r.source, int(r.state), r.delay_ms, r.good);
    dprintf(fd, "done\n");
    stop = true;
    output.join();
    std::this_thread::sleep_for(std::chrono::milliseconds(500)); // the phones hang up first
    voice.stop_phones(true);
    return 0;
}

// Four phones sing a duet, each with another delay: the link, the moment the song starts (us),
// "away" when the second phone is missed, then the four scores and whether it came back.
inline int crowd_test(int fd)
{
    audio::VoiceInput voice;
    voice.start_phones(loopback());
    voice.set_listening(true);
    app::Parts parts;
    for (size_t i = 0; i < parts.size(); ++i)
        parts[i] = {true, i % 2};
    app::SingSession song(::karaoke::parse_chart("#BPM:120\n#GAP:500\n#END:4800\n"
                                                 "P1\n: 0 6 9 One\n- 7\n: 8 6 12 two\n- 15\n"
                                                 ": 16 6 7 three\n- 23\n: 24 6 9 four\n"
                                                 "P2\n: 0 6 4 One\n- 7\n: 8 6 2 two\n- 15\n"
                                                 ": 16 6 5 three\n- 23\n: 24 6 0 four\nE\n"),
                          parts);
    app::BleedInputs bleed;
    const auto deadline = net::monotonic_ns() + kGiveUpNs;
    bool sent = false, away = false, back = false;
    std::int64_t start = 0;
    while (net::monotonic_ns() < deadline && !song.finished)
    {
        std::this_thread::sleep_for(std::chrono::milliseconds(10));
        voice.poll();
        const auto &status = voice.phones();
        if (!sent && status.state == net::ServerState::running)
        {
            dprintf(fd, "%s\n", status.link);
            sent = true;
        }
        const auto now = net::monotonic_ns() / 1000;
        if (!start)
        {
            bool ready = true;
            for (const auto &phone : status.phones)
                ready &= phone.connected && phone.frames;
            if (!ready)
                continue;
            constexpr int delays[] = {120, 280, 200, 350}; // as in pc_sing.py
            for (int i = 0; i < 4; ++i)
                voice.save(i, delays[i]);
            start = now;
            voice.hold_places(true);
            dprintf(fd, "%lld\n", static_cast<long long>(start));
        }
        if (!status.phones[1].connected)
        {
            if (!away)
                dprintf(fd, "away\n");
            away = true;
        }
        else if (away)
            back = true;
        std::array<app::VoiceBatch, app::kMaxSingers> batches{};
        for (size_t i = 0; i < batches.size(); ++i)
        {
            const auto src = voice.source(i);
            batches[i] = {voice.state(i), voice.frames(i), src, voice.generation(src),
                          voice.delay(src, 280)};
        }
        song.update(now, double(now - start) * 1e-6, true, false, batches, &bleed);
    }
    if (song.finished)
        for (const auto &s : song.singers)
            dprintf(fd, "%d\n", s.scorer->result().score);
    dprintf(fd, "%d\n", int(back));
    voice.stop_phones(true);
    return song.finished ? 0 : 1;
}

inline int phone_test(int fd)
{
    if (std::getenv("PHONE_CROWD"))
        return crowd_test(fd);
    const net::ServerConfig config = loopback();
    audio::VoiceInput voice;
    voice.start_phones(config);
    voice.set_listening(true);
    app::SingSession song(
        ::karaoke::parse_chart("#BPM:120\n#GAP:500\n#END:4500\n: 0 32 9 Light\nE\n"),
        {app::Part{true}, app::Part{true}, app::Part{true}});
    app::BleedInputs bleed;
    auto deadline = net::monotonic_ns() + kGiveUpNs;
    bool sent = false, away = false, back = false;
    std::int64_t start = 0;
    std::size_t tones = 0;
    while (net::monotonic_ns() < deadline)
    {
        std::this_thread::sleep_for(std::chrono::milliseconds(10));
        voice.poll();
        auto &status = voice.phones();
        if (!sent && status.state == net::ServerState::running)
        {
            dprintf(fd, "%s\n", status.link);
            sent = true;
        }
        auto now = net::monotonic_ns() / 1000;
        if (!start)
        {
            if (!status.phones[1].frames)
                continue;
            start = now;
            voice.hold_places(true); // as the karaoke screen does
            dprintf(fd, "%lld\n", static_cast<long long>(start));
        }
        if (!status.phones[0].connected)
        {
            if (!away)
                dprintf(fd, "away\n");
            away = true;
        }
        else if (away)
            back = true;
        tones += voice.tones().size();
        voice.measure(now - start < 3000000 ? 1u << 3 : 0);
        std::array<app::VoiceBatch, app::kMaxSingers> batches{};
        for (size_t i = 0; i < batches.size(); ++i)
        {
            auto src = voice.source(i);
            batches[i] = {voice.state(i), voice.frames(i), src, voice.generation(src),
                          voice.delay(src, 280)};
        }
        song.update(now, (now - start) * 1e-6, true, false, batches, &bleed);
        if (song.finished)
        {
            for (auto &s : song.singers)
                if (s.scorer)
                    dprintf(fd, "%d\n", s.scorer->result().score);
            dprintf(fd, "%d\n%zu\n", int(back), tones);
            break;
        }
    }
    voice.stop_phones();
    voice.start_phones(config);
    voice.stop_phones();
    voice.start_phones(config);
    while (net::monotonic_ns() < deadline)
    {
        std::this_thread::sleep_for(std::chrono::milliseconds(10));
        voice.poll();
        if (voice.phones().state != net::ServerState::running)
            continue;
        dprintf(fd, "%s\n", voice.phones().link);
        voice.stop_phones(true);
        return 0;
    }
    return 1;
}
} // namespace hui::pc
