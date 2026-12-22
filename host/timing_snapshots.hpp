// GoldenNote - The lyrics timing in Settings and in the pause menu, with controller input.
// Copyright (C) 2026 GoldenNote contributors
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once
#include "fake_room.hpp"
#include "fake_song_video.hpp"
#include "app/app.hpp"
#include "app/screens.hpp"
#include <cstdio>

namespace hui::host
{
// Settings > Lyrics timing with a click from the real mixer.
inline bool timing_in_settings(app::App &game, FakeRoom &room, auto capture)
{
    game.set_mixer(room.mixer);
    game.set_mic(&room);
    bool ok = true;
    const auto expect = [&](bool right, const char *what)
    {
        if (!right)
            std::fprintf(stderr, "Lyrics timing in Settings: %s: failed\n", what);
        ok &= right;
    };
    const auto tick = [&](Direction nav = Direction::none, std::uint32_t pressed = 0)
    {
        InputFrame in;
        in.connected = true;
        in.nav = nav;
        in.pressed = pressed;
        room.advance();
        game.update(in, .016f);
    };
    const auto press = [&](Action a) { tick(Direction::none, action_bit(a)); };
    const auto wait = [&](int frames)
    {
        while (frames-- > 0)
            tick();
    };
    const auto &set = game.settings();
    game.show(app::kSettingsScreen);
    for (int i = 0; i < 7; ++i)
        tick(Direction::down);
    wait(60);
    capture(game, "settings-timing");
    room.clicks = 0;
    press(Action::confirm);
    wait(125); // two clicks, the third is due at frame 125
    capture(game, "settings-timing-click");
    wait(30);
    capture(game, "settings-timing-between");
    for (int i = 0; i < 12; ++i)
        tick(Direction::left);
    expect(set.lyrics_ms == -120 && set.lyrics_set, "earlier");
    wait(1);
    capture(game, "settings-timing-earlier");
    for (int i = 0; i < 80; ++i)
        tick(Direction::right);
    expect(set.lyrics_ms == 300, "the most");
    capture(game, "settings-timing-most");
    press(Action::west);
    expect(set.lyrics_ms == 0 && !set.lyrics_set, "reset");
    tick(Direction::down);
    expect(room.mixer.active_voices() >= 0, "still open");
    press(Action::back);
    wait(130);
    tick();
    room.clicks = 0;
    wait(130);
    expect(room.clicks == 0, "quiet afterwards");
    press(Action::confirm);
    room.output = false;
    wait(140);
    capture(game, "settings-timing-no-sound");
    room.output = true;
    game.show(app::kHomeScreen); // leaving the screen ends the click too
    wait(2);
    room.clicks = 0;
    wait(130);
    expect(room.clicks == 0, "quiet after leaving");
    game.set_mic(nullptr);
    return ok;
}

// The pause menu's, in a song that is playing. Leaves it playing, with the value it had.
inline bool timing_in_pause(app::App &game, FakeSongVideo &video, auto tick, auto capture)
{
    bool ok = true;
    const auto expect = [&](bool right, const char *what)
    {
        if (!right)
            std::fprintf(stderr, "Lyrics timing while singing: %s: failed\n", what);
        ok &= right;
    };
    const auto press = [&](Action a) { tick(action_bit(a), Direction::none); };
    const auto &set = game.settings();
    const int before = set.lyrics_ms;
    press(Action::menu);
    tick(0, Direction::down);
    tick(0, Direction::down);
    expect(video.paused, "paused");
    capture(game, "sing-timing-menu");
    tick(0, Direction::left);
    expect(!video.paused && set.lyrics_ms == before - 10, "a step, and the song runs on");
    tick(0, Direction::left);
    capture(game, "sing-timing-earlier");
    for (int i = 0; i < 480; ++i)
        tick(0, Direction::none);
    expect(!video.paused, "still running after 7.7 s");
    tick(0, Direction::right);
    for (int i = 0; i < 480; ++i)
        tick(0, Direction::none);
    expect(!video.paused, "each step starts the time again");
    for (int i = 0; i < 40; ++i)
        tick(0, Direction::none);
    expect(video.paused, "and then it stops");
    tick(0, Direction::right);
    expect(!video.paused && set.lyrics_ms == before, "back where it was");
    tick(0, Direction::right);
    capture(game, "sing-timing-later");
    tick(0, Direction::left);
    press(Action::confirm);
    expect(video.paused, "done: the menu again, and the song waits");
    press(Action::confirm);
    expect(!video.paused, "opened with the button");
    press(Action::back);
    expect(video.paused, "closed with the other");
    press(Action::back);
    expect(!video.paused && set.lyrics_ms == before, "singing again");
    return ok;
}
} // namespace hui::host
