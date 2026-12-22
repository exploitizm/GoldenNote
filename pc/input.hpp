// GoldenNote - Keep quick taps between frames and use SDL's gamepad layout.
// Copyright (C) 2026 GoldenNote contributors
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once
#include "core/input.hpp"
#include "ui/glyphs.hpp"
#include <SDL3/SDL.h>
#include <vector>
#include <array>

namespace hui::pc
{
class Controls
{
  public:
    ~Controls()
    {
        SDL_CloseGamepad(pad_);
    }
    InputTracker tracker;
    bool quit = false;
    bool devices_changed = false;

    InputFrame poll(SDL_Window *window, std::uint64_t now, bool browser = false,
                    bool singing = false)
    {
        if (window && SDL_TextInputActive(window) != browser)
        {
            if (browser)
                SDL_StartTextInput(window);
            else
                SDL_StopTextInput(window);
        }
        bool lost_focus = false;
        Pointer mouse;
        std::string edits;
        std::uint32_t extra = 0;
        auto point = [&](float x, float y)
        {
            if (!window)
                return;
            int w, h, ww, wh;
            if (SDL_GetWindowSizeInPixels(window, &w, &h) && SDL_GetWindowSize(window, &ww, &wh))
                mouse.locate(x, y, w, h, ww, wh);
            desktop_ = true;
            ui::set_prompts(ui::Prompts::keyboard);
            last_move_ = now;
        };
        devices_changed = false;
        samples_.clear();
        SDL_Event e;
        while (SDL_PollEvent(&e))
        {
            switch (e.type)
            {
            case SDL_EVENT_MOUSE_MOTION:
                if (!mouse.click && (e.motion.xrel || e.motion.yrel))
                {
                    point(e.motion.x, e.motion.y);
                    mouse.moved = true;
                    mouse.drag = e.motion.state & SDL_BUTTON_LMASK;
                }
                break;
            case SDL_EVENT_MOUSE_BUTTON_DOWN:
                if (!mouse.click)
                {
                    point(e.button.x, e.button.y);
                    if (e.button.button == SDL_BUTTON_LEFT)
                        mouse.click = true;
                    if (e.button.button == SDL_BUTTON_RIGHT)
                        extra |= action_bit(Action::back);
                }
                break;
            case SDL_EVENT_MOUSE_WHEEL:
                point(e.wheel.mouse_x, e.wheel.mouse_y);
                if (e.wheel.y)
                    mouse.wheel = (e.wheel.y > 0 ? 1 : -1) *
                                  (e.wheel.direction == SDL_MOUSEWHEEL_FLIPPED ? -1 : 1);
                break;
            case SDL_EVENT_TEXT_INPUT:
                if (browser)
                {
                    desktop_ = true;
                    ui::set_prompts(ui::Prompts::keyboard);
                    edits += e.text.text;
                }
                break;
            case SDL_EVENT_QUIT:
            case SDL_EVENT_WINDOW_CLOSE_REQUESTED:
                quit = true;
                break;
            case SDL_EVENT_AUDIO_DEVICE_ADDED:
            case SDL_EVENT_AUDIO_DEVICE_REMOVED:
                devices_changed |= e.adevice.recording;
                break;
            case SDL_EVENT_GAMEPAD_ADDED:
                pads_.push_back(e.gdevice.which);
                if (!pad_)
                    open_pad();
                break;
            case SDL_EVENT_GAMEPAD_REMOVED:
                std::erase(pads_, e.gdevice.which);
                if (pad_ && pad_id_ == e.gdevice.which)
                {
                    SDL_CloseGamepad(pad_);
                    pad_ = nullptr;
                    buttons_.fill(false);
                    sample(now);
                    open_pad();
                    desktop_ = !pad_;
                    ui::set_prompts(pad_ ? pad_prompts() : ui::Prompts::keyboard);
                }
                break;
            case SDL_EVENT_GAMEPAD_BUTTON_DOWN:
            case SDL_EVENT_GAMEPAD_BUTTON_UP:
                if (pad_ && pad_id_ == e.gbutton.which && e.gbutton.button < buttons_.size())
                {
                    if (e.gbutton.down)
                    {
                        desktop_ = false;
                        ui::set_prompts(pad_prompts());
                    }
                    buttons_[e.gbutton.button] = e.gbutton.down;
                    sample(now);
                }
                break;
            case SDL_EVENT_GAMEPAD_AXIS_MOTION:
                if (pad_ && pad_id_ == e.gaxis.which &&
                    (e.gaxis.value < -16384 || e.gaxis.value > 16384))
                {
                    desktop_ = false;
                    ui::set_prompts(pad_prompts());
                }
                break;
            case SDL_EVENT_WINDOW_FOCUS_LOST:
                lost_focus = true;
                keys_.fill(false);
                break;
            case SDL_EVENT_KEY_DOWN:
            case SDL_EVENT_KEY_UP:
                if (e.key.down)
                {
                    desktop_ = true;
                    ui::set_prompts(ui::Prompts::keyboard);
                }
                if (browser && e.key.down)
                {
                    bool ctrl = (e.key.mod & SDL_KMOD_CTRL) && !(e.key.mod & SDL_KMOD_ALT);
                    if (e.key.key == SDLK_BACKSPACE)
                        edits += ctrl ? '\x17' : '\b';
                    if (ctrl && e.key.key == SDLK_A)
                        edits += '\1';
                    if (ctrl && e.key.key == SDLK_V && !e.key.repeat)
                    {
                        char *s = SDL_GetClipboardText();
                        if (s)
                        {
                            for (char *p = s; *p && edits.size() < 4096; ++p)
                                edits += static_cast<unsigned char>(*p) < 32 ? ' ' : *p;
                            SDL_free(s);
                        }
                    }
                    if (!e.key.repeat && e.key.key == SDLK_F3)
                        extra |= action_bit(Action::north);
                    if (!e.key.repeat && e.key.key == SDLK_F4)
                        extra |= action_bit(Action::west);
                }
                if (!e.key.repeat && e.key.down && e.key.key == SDLK_F2)
                    extra |= action_bit(Action::r3);
                if (browser && e.key.down &&
                    (e.key.key == SDLK_T || e.key.key == SDLK_Q || e.key.key == SDLK_SPACE ||
                     e.key.key == SDLK_BACKSPACE))
                    break;
                if (e.key.repeat)
                    break;
                if (e.key.key == SDLK_F11 && e.key.down)
                    SDL_SetWindowFullscreen(window,
                                            !(SDL_GetWindowFlags(window) & SDL_WINDOW_FULLSCREEN));
                for (size_t i = 0; i < std::size(bindings_); ++i)
                    if (bindings_[i].key && bindings_[i].key == e.key.key)
                    {
                        if (e.key.down)
                            ui::set_prompts(ui::Prompts::keyboard);
                        keys_[i] = e.key.down;
                    }
                sample(now);
                break;
            }
        }
        // Reconcile held buttons on connection or focus changes after replaying taps in order.
        if (pad_)
            for (auto binding : bindings_)
                if (binding.button != SDL_GAMEPAD_BUTTON_INVALID)
                    buttons_[binding.button] = SDL_GetGamepadButton(pad_, binding.button);
        sample(now);
        auto frame = tracker.update(samples_, now);
        frame.focus_lost |= lost_focus;
        frame.pointer = mouse;
        frame.desktop = desktop_;
        frame.edits = std::move(edits);
        frame.pressed |= extra;
        if (window)
        {
            bool visible = !singing || now - last_move_ < 2500000;
            if (visible != SDL_CursorVisible())
            {
                if (visible)
                    SDL_ShowCursor();
                else
                    SDL_HideCursor();
            }
        }
        return frame;
    }

  private:
    // Remember the ID while attached. A disconnected controller may no longer
    // answer SDL queries by the time its removal reaches the event loop.
    void open_pad()
    {
        for (auto id : pads_)
        {
            pad_ = SDL_OpenGamepad(id);
            if (pad_)
            {
                pad_id_ = id;
                break;
            }
        }
    }

    ui::Prompts pad_prompts() const
    {
        switch (SDL_GetGamepadButtonLabel(pad_, SDL_GAMEPAD_BUTTON_SOUTH))
        {
        case SDL_GAMEPAD_BUTTON_LABEL_CROSS:
            return ui::Prompts::playstation;
        case SDL_GAMEPAD_BUTTON_LABEL_B:
            return ui::Prompts::nintendo;
        default:
            return ui::Prompts::xbox;
        }
    }

    struct Binding
    {
        SDL_Keycode key;
        SDL_GamepadButton button;
        std::uint32_t bit;
    };
    static constexpr Binding bindings_[] = {
        {SDLK_UP, SDL_GAMEPAD_BUTTON_DPAD_UP, pad_bits::kUp},
        {SDLK_DOWN, SDL_GAMEPAD_BUTTON_DPAD_DOWN, pad_bits::kDown},
        {SDLK_LEFT, SDL_GAMEPAD_BUTTON_DPAD_LEFT, pad_bits::kLeft},
        {SDLK_RIGHT, SDL_GAMEPAD_BUTTON_DPAD_RIGHT, pad_bits::kRight},
        {SDLK_RETURN, SDL_GAMEPAD_BUTTON_SOUTH, pad_bits::kCross},
        {SDLK_ESCAPE, SDL_GAMEPAD_BUTTON_EAST, pad_bits::kCircle},
        {SDLK_BACKSPACE, SDL_GAMEPAD_BUTTON_INVALID, pad_bits::kCircle},
        {SDLK_SPACE, SDL_GAMEPAD_BUTTON_START, pad_bits::kOptions},
        {SDLK_T, SDL_GAMEPAD_BUTTON_NORTH, pad_bits::kTriangle},
        {SDLK_Q, SDL_GAMEPAD_BUTTON_WEST, pad_bits::kSquare},
        {SDLK_PAGEUP, SDL_GAMEPAD_BUTTON_LEFT_SHOULDER, pad_bits::kL1},
        {SDLK_PAGEDOWN, SDL_GAMEPAD_BUTTON_RIGHT_SHOULDER, pad_bits::kR1},
        {0, SDL_GAMEPAD_BUTTON_LEFT_STICK, pad_bits::kL3},
        {0, SDL_GAMEPAD_BUTTON_RIGHT_STICK, pad_bits::kR3},
        {0, SDL_GAMEPAD_BUTTON_TOUCHPAD, pad_bits::kTouchpad}};
    void sample(std::uint64_t now)
    {
        PadSample s;
        s.connected = true;
        s.timestamp_us = now;
        for (size_t i = 0; i < std::size(bindings_); ++i)
        {
            auto b = bindings_[i];
            if ((b.key && keys_[i]) ||
                (pad_ && b.button != SDL_GAMEPAD_BUTTON_INVALID && buttons_[b.button]))
                s.buttons |= b.bit;
        }
        if (pad_)
        {
            auto axis = [&](SDL_GamepadAxis a)
            { return (32768 + SDL_GetGamepadAxis(pad_, a)) / 256; };
            s.left_x = axis(SDL_GAMEPAD_AXIS_LEFTX);
            s.left_y = axis(SDL_GAMEPAD_AXIS_LEFTY);
            s.right_x = axis(SDL_GAMEPAD_AXIS_RIGHTX);
            s.right_y = axis(SDL_GAMEPAD_AXIS_RIGHTY);
            s.l2 = SDL_GetGamepadAxis(pad_, SDL_GAMEPAD_AXIS_LEFT_TRIGGER) / 128;
            s.r2 = SDL_GetGamepadAxis(pad_, SDL_GAMEPAD_AXIS_RIGHT_TRIGGER) / 128;
        }
        samples_.push_back(s);
    }
    std::array<bool, SDL_GAMEPAD_BUTTON_COUNT> buttons_{};
    std::vector<SDL_JoystickID> pads_;
    SDL_JoystickID pad_id_ = 0;
    bool desktop_ = true;
    std::uint64_t last_move_ = 0;
    SDL_Gamepad *pad_ = nullptr;
    std::array<bool, std::size(bindings_)> keys_{};
    std::vector<PadSample> samples_;
};
} // namespace hui::pc
