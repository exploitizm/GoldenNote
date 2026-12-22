// GoldenNote - PS4 Piglet EGL + OpenGL ES 2.0 display wrapper.
// Copyright (C) 2026 GoldenNote contributors
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

#include "graphics_plan.hpp"

#include <cstdint>
#include <orbis/Pigletv2VSH.h>
#include <string>

namespace hui::ps4
{

class DisplayPiglet
{
  public:
    DisplayPiglet() = default;
    DisplayPiglet(const DisplayPiglet &) = delete;
    DisplayPiglet &operator=(const DisplayPiglet &) = delete;
    ~DisplayPiglet();

    // On failure everything stays as it is: cleaning up behind a half-started Piglet could crash
    // before the message is out, and the program ends anyway.
    bool open(int width = 1920, int height = 1080);
    // Shows the picture and waits until the next one is due.
    bool swap();
    void close();

    int width() const
    {
        return width_;
    }
    int height() const
    {
        return height_;
    }
    std::int32_t piglet_handle() const
    {
        return piglet_mod_;
    }
    std::int32_t shacc_handle() const
    {
        return shacc_mod_;
    }
    const std::string &last_error() const
    {
        return last_error_;
    }
    // "configuration 1, modules from /data/...".
    const std::string &set_up() const
    {
        return set_up_;
    }
    const std::string &renderer_name() const
    {
        return renderer_name_;
    }

  private:
    bool load_modules();
    bool start_display(int width, int height);
    bool choose_config(EGLConfig *config);
    void log_limits();
    bool fail(const char *message);

    GraphicsOverrides overrides_;
    std::int64_t next_frame_us_ = 0;
    std::uint64_t swaps_ = 0;
    bool swap_failed_ = false;

    std::int32_t piglet_mod_ = -1;
    std::int32_t shacc_mod_ = -1;
    EGLDisplay display_ = EGL_NO_DISPLAY;
    EGLSurface surface_ = EGL_NO_SURFACE;
    EGLContext context_ = EGL_NO_CONTEXT;
    int width_ = 0;
    int height_ = 0;
    std::string last_error_;
    std::string module_folder_;
    std::string set_up_;
    std::string renderer_name_;
};

} // namespace hui::ps4
