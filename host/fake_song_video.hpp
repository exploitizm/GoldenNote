// GoldenNote - A video controlled by the host test clock.
// Copyright (C) 2026 GoldenNote contributors
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once
#include "app/song_video.hpp"
namespace hui::host
{
struct FakeSongVideo final : app::SongVideo
{
    bool paused = false, opened = false;
    int opens = 0, closes = 0, cap = 0;
    std::string video_id;
    void open(const std::string &id, double start, int height_cap = 0) override
    {
        ++opens;
        cap = height_cap;
        video_id = id;
        opened = true;
        paused = false;
        clock_s = start;
        state = app::Playback::loading;
        detail = "Opening video";
    }
    void update() override
    {
    }
    void pause(bool on) override
    {
        paused = on;
    }
    void seek(double t) override
    {
        state = app::Playback::ready;
        clock_s = t;
    }
    void close() override
    {
        ++closes;
        opened = false;
    }
};
} // namespace hui::host
