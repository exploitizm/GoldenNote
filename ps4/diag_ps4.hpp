// GoldenNote - PS4 on-screen diagnostic build (PS4_DIAG=1).
// Copyright (C) 2026 GoldenNote contributors
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

#include "display_piglet.hpp"
#include "gles2_renderer.hpp"
#include "platform/ps5/audio_out.hpp"
#include "platform/ps5/pad.hpp"
#include "ui/fonts.hpp"

namespace hui::ps4
{

// Runs a live single-screen diagnostic showing modules, graphics, heap, folders,
// songs found, certificate list, HTTPS, sound, controller, phone server, and frame time.
void run_diagnostics(DisplayPiglet &display, Gles2Renderer &renderer, const ui::Fonts &fonts,
                     ps5::Pad &pad, ps5::AudioOut &audio_out, const char *data_root,
                     const char *log_path);

} // namespace hui::ps4
