// GoldenNote - Drive the SDL shell through a short offline performance.
// Copyright (C) 2026 GoldenNote contributors
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once
#include "results_snapshots.hpp"
#include <SDL3/SDL.h>

namespace hui::pc
{
struct Smoke
{
    host::FakeSongVideo video;
    bool finished = false;
    unsigned stage = 0;
    int browser_step = 0;
    bool step(app::App &game, float dt, SDL_Window *window)
    {
        using namespace app;
        auto on = [&](size_t index) { return ResultsSnapshots::on(game, index); };
        auto tap = [](SDL_Keycode key)
        {
            SDL_Event event{};
            event.type = SDL_EVENT_KEY_DOWN;
            event.key.key = key;
            event.key.down = true;
            SDL_PushEvent(&event);
            event.type = SDL_EVENT_KEY_UP;
            event.key.down = false;
            SDL_PushEvent(&event);
        };
        auto click = [&](float x, float y)
        {
            int w, h;
            if (!SDL_GetWindowSize(window, &w, &h))
                return false;
            const float scale = std::min(w / 1920.f, h / 1080.f);
            SDL_Event e{};
            e.type = SDL_EVENT_MOUSE_BUTTON_DOWN;
            e.button.x = w * .5f + (x - 960) * scale;
            e.button.y = h * .5f + (y - 540) * scale;
            e.button.down = true;
            e.button.button = SDL_BUTTON_LEFT;
            if (!SDL_PushEvent(&e))
                return false;
            e.type = SDL_EVENT_MOUSE_BUTTON_UP;
            e.button.down = false;
            return SDL_PushEvent(&e);
        };
        if (!game.song_library().scanned())
            return true;
        if (video.opened && !video.paused)
        {
            video.state = Playback::ready;
            video.clock_s += dt;
        }
        switch (stage)
        {
        case 0:
            if (!on(kHomeScreen))
                return false;
            break;
        case 1:
            if (!on(kSongBrowserScreen))
                return false;
            switch (browser_step++)
            {
            case 0:
                return true; // Let the browser lay out the first row.
            case 1:
            {
                SDL_Event text{};
                text.type = SDL_EVENT_TEXT_INPUT;
                text.text.text = "t q";
                return SDL_PushEvent(&text);
            }
            case 2:
                return click(774, 110); // Clear the search.
            case 3:
                return click(135, 260); // Heart only.
            default:
                ++stage;
                return click(265, 326);
            }
        case 2:
            if (!on(kSongSetupScreen))
                return false;
            ++stage;
            return click(1360, 900);
        case 3:
            if (!on(kKaraokeScreen) || !video.opened)
                return false;
            if (video.clock_s < .25)
                return true;
            tap(SDLK_SPACE);
            ++stage;
            return true;
        case 4:
            if (!video.paused)
                return false;
            tap(SDLK_DOWN);
            ++stage;
            return true;
        case 5:
            break;
        case 6:
            if (video.paused || video.clock_s > .1)
                return false;
            ++stage;
            return true;
        case 7:
            if (on(kKaraokeScreen))
                return true;
            if (!on(kResultsScreen) || ResultsSnapshots::results(game).singers.empty())
                return false;
            ResultsSnapshots::change_before_exit(game);
            tap(SDLK_ESCAPE);
            ++stage;
            return true;
        default:
            if (!on(kSongBrowserScreen))
                return false;
            SDL_Event quit{};
            quit.type = SDL_EVENT_QUIT;
            finished = SDL_PushEvent(&quit);
            return finished;
        }
        tap(SDLK_RETURN);
        ++stage;
        return true;
    }
};
} // namespace hui::pc
