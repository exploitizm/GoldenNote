// GoldenNote - Exercise SDL gamepad event ordering and hot-plugging without hardware.
// Copyright (C) 2026 GoldenNote contributors
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once
#include "../pc/input.hpp"
#include <string_view>

namespace hui::pc
{
inline bool test_controls()
{
    {
        Controls typing;
        typing.poll(nullptr, 1, true);
        for (auto key : {SDLK_T, SDLK_Q, SDLK_SPACE, SDLK_BACKSPACE})
        {
            SDL_Event e{};
            e.type = SDL_EVENT_KEY_DOWN;
            e.key.key = key;
            e.key.down = true;
            SDL_PushEvent(&e);
        }
        SDL_Event commit{};
        commit.type = SDL_EVENT_TEXT_INPUT;
        commit.text.text = "té q";
        SDL_PushEvent(&commit);
        auto frame = typing.poll(nullptr, 2, true);
        if (frame.pressed || frame.held || frame.edits != "\bté q" || !frame.desktop)
            return false;
        // Only write to the private clipboard of the offscreen integration driver.
        const char *driver = SDL_getenv("SDL_VIDEO_DRIVER");
        if (driver && std::string_view(driver) == "offscreen")
        {
            if (!SDL_InitSubSystem(SDL_INIT_VIDEO) || !SDL_GetCurrentVideoDriver() ||
                std::string_view(SDL_GetCurrentVideoDriver()) != "offscreen" ||
                !SDL_SetClipboardText("Été\n東京"))
                return false;
            for (auto key : {SDLK_A, SDLK_V, SDLK_BACKSPACE})
            {
                SDL_Event e{};
                e.type = SDL_EVENT_KEY_DOWN;
                e.key.key = key;
                e.key.down = true;
                e.key.mod = SDL_KMOD_CTRL;
                SDL_PushEvent(&e);
            }
            auto paste = typing.poll(nullptr, 3, true);
            if (paste.pressed || paste.held || paste.edits != "\1Été 東京\x17")
                return false;
        }
    }
    // Ignore connection events from physical gamepads on the test machine.
    SDL_FlushEvent(SDL_EVENT_GAMEPAD_ADDED);
    SDL_VirtualJoystickDesc desc{};
    SDL_INIT_INTERFACE(&desc);
    desc.type = SDL_JOYSTICK_TYPE_GAMEPAD;
    desc.nbuttons = SDL_GAMEPAD_BUTTON_COUNT;
    desc.naxes = SDL_GAMEPAD_AXIS_COUNT;
    desc.name = "GoldenNote virtual controller";
    auto first = SDL_AttachVirtualJoystick(&desc);
    auto second = SDL_AttachVirtualJoystick(&desc);
    if (!first || !second)
    {
        SDL_Log("Attach virtual controllers failed: %s", SDL_GetError());
        return false;
    }
    Controls controls;
    controls.poll(nullptr, 1);
    auto tap = [&](SDL_JoystickID id)
    {
        SDL_Event event{};
        event.type = SDL_EVENT_GAMEPAD_BUTTON_DOWN;
        event.gbutton.which = id;
        event.gbutton.button = SDL_GAMEPAD_BUTTON_SOUTH;
        event.gbutton.down = true;
        SDL_PushEvent(&event);
        event.type = SDL_EVENT_GAMEPAD_BUTTON_UP;
        event.gbutton.down = false;
        SDL_PushEvent(&event);
        auto input = controls.poll(nullptr, SDL_GetTicksNS() / 1000);
        return input.is_pressed(Action::confirm) && !input.is_held(Action::confirm) &&
               (input.released & action_bit(Action::confirm)) != 0;
    };
    auto label = [] { return std::string_view(ui::button_name(ui::Button::cross)); };
    if (!tap(first) || label() != "A" || !SDL_DetachVirtualJoystick(first))
    {
        SDL_Log("First controller tap or disconnect failed, prompt %s: %s", label().data(),
                SDL_GetError());
        return false;
    }
    controls.poll(nullptr, SDL_GetTicksNS() / 1000);
    if (!tap(second))
    {
        SDL_Log("Second controller tap failed: %s", SDL_GetError());
        return false;
    }
    SDL_Event key{};
    key.type = SDL_EVENT_KEY_DOWN;
    key.key.key = SDLK_T;
    key.key.down = true;
    SDL_PushEvent(&key);
    const auto input = controls.poll(nullptr, SDL_GetTicksNS() / 1000);
    return input.is_pressed(Action::north) && label() == "Enter" &&
           SDL_DetachVirtualJoystick(second);
}
} // namespace hui::pc
