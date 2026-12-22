// GoldenNote - The Microphones screen and the calibration with controller input, a simulated room
// and up to four made-up phones.
// Copyright (C) 2026 GoldenNote contributors
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once
#include "fake_room.hpp"
#include "song_setup_snapshots.hpp"
#include "app/screens.hpp"
#include <chrono>
#include <cstdio>

namespace hui::host
{
struct MadeUpPhone
{
    int delay = 300;
    float level = -20;
    bool noisy = false, deaf = false, off = false;
};

inline bool calibrate(app::App &game, FakeRoom &room, auto capture)
{
    using Clock = std::chrono::steady_clock;
    auto &c = app::SetupSnapshots::context(game);
    auto &voice = *c.voice;
    game.set_mixer(room.mixer);
    game.set_mic(&room);
    net::ServerStatus status;
    status.state = net::ServerState::running;
    std::array<MadeUpPhone, 4> phones{{{353, -20}, {180, -27}, {291, -14}, {412, -33}}};
    const auto join = [&](int i)
    {
        auto &p = status.phones[i];
        p.used = p.connected = true;
        ++p.generation;
        p.frames = 1;
        p.last_seen_ns = INT64_MAX / 2;
        p.db = phones[i].level;
        p.saved_ms = -1;
        voice.sync(status);
    };

    double total = 0, peak = 0;
    int frames = 0;
    unsigned rng = 5;
    std::int64_t click = -10000000;
    bool ok = true;
    const auto expect = [&](bool right, const char *what)
    {
        if (!right)
            std::fprintf(stderr, "Microphones: %s: failed\n", what);
        ok &= right;
    };
    auto tick = [&](Direction direction = Direction::none, uint32_t buttons = 0)
    {
        InputFrame in;
        in.connected = true;
        in.nav = direction;
        in.pressed = buttons;
        const auto start = room.now_us() - 700;
        const int before = room.clicks;
        room.advance();
        if (before != room.clicks)
            click = start;
        for (int i = 0; i < 4; ++i)
            for (int j = 0; j < 16 && status.phones[i].connected && !phones[i].off; ++j)
            {
                rng = rng * 1664525u + 1013904223u;
                const auto us = start + j * 1000 - 200000;
                const auto since = (us - click) / 1000 - phones[i].delay;
                const bool heard = since >= 0 && since < 5 && !phones[i].deaf && room.tv;
                const float noise = .0001f + .0001f * float(rng >> 16) / 65536;
                voice.take_reading({i, status.phones[i].generation, us,
                                    phones[i].noisy ? .01f
                                    : heard         ? .02f
                                                    : noise,
                                    heard && !phones[i].noisy ? .96f : .1f});
            }
        const bool measuring = c.voice->has_listener();
        const auto began = Clock::now();
        game.update(in, .016f);
        if (measuring)
        {
            game.rehearse();
            double us = std::chrono::duration<double, std::micro>(Clock::now() - began).count();
            total += us;
            peak = std::max(peak, us);
            ++frames;
        }
    };
    auto wait = [&](int n)
    {
        while (n-- > 0)
            tick();
    };
    auto press = [&](Action action) { tick(Direction::none, action_bit(action)); };
    auto confirm = [&] { press(Action::confirm); };
    auto go = [&](Direction direction, int times = 1)
    {
        while (times-- > 0)
            tick(direction);
    };
    auto snap = [&](const std::string &name)
    {
        wait(25);
        capture(game, name);
    };
    // Through a whole series, or until everybody has failed.
    auto measure = [&](auto during)
    {
        confirm();
        room.clicks = 0;
        for (int i = 0; i < 1000 && c.voice->has_listener(); ++i)
        {
            during(i);
            tick();
        }
        // Phones alone need no listener: wait for the last click's answers.
        for (int quiet = 0, seen = room.clicks; quiet < 100; ++quiet)
        {
            tick();
            if (seen != room.clicks)
                quiet = 0;
            seen = room.clicks;
        }
    };
    auto run = [&] { measure([](int) {}); };
    auto delay = [&](int source) { return voice.delay(source, game.settings().round_trip_ms); };
    auto near = [&](int source, int ms) { return std::abs(delay(source) - ms) <= 3; };

    // ---- the controller alone, from Settings ----
    game.show(app::kSettingsScreen);
    go(Direction::down, 6);
    confirm();
    total = peak = 0;
    frames = 0;
    snap("mics-no-phone");
    room.silent = 4;
    snap("mics-no-phone-muted");
    confirm();
    snap("calibrate-controller-muted");
    confirm();
    snap("calibrate-controller-muted-result");
    room.silent = 0;
    wait(5);
    measure(
        [&](int i)
        {
            if (i == 320)
                snap("calibrate-controller-during");
        });
    expect(near(-1, 287) && game.settings().measured, "the controller alone");
    snap("calibrate-controller-result");
    go(Direction::up);
    go(Direction::right);
    expect(game.settings().round_trip_ms == 292, "5 ms more");
    snap("calibrate-controller-by-hand");
    for (int i = 0; i < 120; ++i)
        tick(Direction::left);
    expect(delay(-1) == Settings::kMinDelay, "the least");
    for (int i = 0; i < 180; ++i)
        tick(Direction::right);
    expect(delay(-1) == Settings::kMaxDelay, "the most");
    press(Action::west);
    expect(game.settings().round_trip_ms == 280 && !game.settings().measured, "reset");
    room.output = false;
    tick();
    measure([](int) {});
    snap("calibrate-controller-no-output");
    room.output = true;
    for (auto [what, name] :
         {std::pair{&room.tv, "silent"}, {&room.talking, "noisy"}, {&room.variable, "unsteady"}})
    {
        *what = !*what;
        run();
        snap(std::string("calibrate-controller-") + name);
        *what = !*what;
        expect(!game.settings().measured, name);
    }
    confirm(); // leaves
    confirm();
    confirm();
    wait(20);
    expect(voice.has_listener(), "measuring");
    press(Action::back);
    expect(!voice.has_listener(), "stopped by Circle");
    press(Action::back);
    press(Action::back);
    press(Action::back);

    // ---- one phone, from Home ----
    game.show(app::kHomeScreen);
    go(Direction::down, 2);
    confirm();
    join(0);
    go(Direction::up, 5);
    go(Direction::down);
    snap("mics-one-phone");
    confirm();
    snap("calibrate-phone-ready");
    run();
    expect(near(0, 353) && !game.settings().measured, "one phone");
    snap("calibrate-phone-result");
    confirm(); // Done
    snap("mics-one-calibrated");

    // ---- four phones ----
    for (int i : {1, 2, 3})
        join(i);
    snap("mics-four");
    go(Direction::right, 2);
    expect(voice.source(2) == 0 && voice.source(0) == 2 && voice.source(1) == 1, "swapped");
    snap("mics-four-swapped");
    go(Direction::left, 2);
    go(Direction::up);
    go(Direction::left, 4); // the controller: from nobody to Singer 1
    expect(voice.source(0) == -1 && voice.singer(0) < 0 && voice.singer(1) == 1, "the controller");
    go(Direction::right, 4);
    expect(voice.source(0) == 0 && voice.singer(-1) < 0, "and back");
    go(Direction::down, 5);
    snap("mics-four-button");
    confirm();
    snap("calibrate-all-ready");
    measure(
        [&](int i)
        {
            if (i == 400)
                snap("calibrate-all-during");
        });
    expect(near(-1, 287) && near(0, 353) && near(1, 180) && near(2, 291) && near(3, 412), "all");
    snap("calibrate-all-result");
    confirm();
    snap("mics-four-calibrated");

    // ---- some fail ----
    confirm();
    phones[0].noisy = phones[2].deaf = true;
    phones[3].delay = 640;
    const auto kept = delay(0);
    measure(
        [&](int i)
        {
            if (i == 300)
            {
                status.phones[1].connected = false;
                voice.sync(status);
            }
            if (i == 420)
                snap("calibrate-mixed-during");
        });
    expect(delay(0) == kept && near(1, 180) && near(2, 291) && near(3, 640) && near(-1, 287),
           "the bad ones keep theirs");
    snap("calibrate-mixed-result");
    phones[0].noisy = false;
    phones[0].delay = 360;
    run(); // the focus is on the first bad one
    expect(near(0, 360), "one again");
    snap("calibrate-mixed-repeated");
    press(Action::back);

    // ---- everything at its longest ----
    room.silent = 4;
    status.phones[2].frames = 0;
    voice.sync(status);
    voice.save(1, 800);
    go(Direction::up, 5);
    go(Direction::left);
    snap("mics-longest");
    voice.forget(3);
    confirm();
    press(Action::back);
    go(Direction::down, 5);
    confirm();
    phones[2].off = true;
    run();
    snap("calibrate-longest");
    press(Action::back);
    press(Action::back);

    std::fprintf(
        stderr, "Calibration update + draw lists (%d frames): mean %.1f us, max %.1f us, flow %s\n",
        frames, total / std::max(1, frames), peak, ok ? "ok" : "failed");
    return ok && !game.listening();
}
} // namespace hui::host
