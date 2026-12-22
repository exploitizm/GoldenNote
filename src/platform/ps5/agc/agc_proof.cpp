// youtube-tv - Phase-1 proof of the native AGC renderer.
// Copyright (C) 2026 BlackBearReloaded
// SPDX-License-Identifier: GPL-3.0-or-later

#include "platform/ps5/agc/agc_proof.hpp"

#include "core/save_file.hpp"
#include "gfx/draw_list.hpp"
#include "gfx/font.hpp"
#include "platform/ps5/system.hpp"
#include "ui/fonts.hpp"

#include "hui_agc_batch.hpp"

extern "C"
{
#include "evo_agc_runtime.h"
}

#include <unistd.h>

#include <cmath>
#include <cstdio>
#include <cstdint>
#include <string>

namespace hui::ps5
{

namespace
{

// The app folder (/data/homebrew/<title>/agc_proof over FTP) can be switched
// with the app closed; download0 only while it runs.
constexpr const char *kFlag = "/app0/agc_proof";
constexpr const char *kFlagDev = "/download0/hui/dev/agc_proof";
constexpr const char *kFont = "/app0/assets/fonts/google-sans-medium.huifont";

} // namespace

bool agc_proof_requested()
{
    // fopen, not access(): the app's clean-room libc answered access() with
    // "missing" for a flag file that was there (console, 2026-11-28).
    const auto exists = [](const char *path)
    {
        std::FILE *file = std::fopen(path, "rb");
        if (file == nullptr)
            return false;
        std::fclose(file);
        return true;
    };
    const bool app = exists(kFlag);
    const bool dev = exists(kFlagDev);
    sys::log("[YTV] agc proof flag: %s=%d %s=%d", kFlag, app ? 1 : 0, kFlagDev, dev ? 1 : 0);
    return app || dev;
}

void run_agc_proof()
{
    sys::log("[YTV] agc proof: starting (flag %s)", kFlag);
    const int init = evo_agc_runtime_init(1920, 1080, 0);
    int width = 0;
    int height = 0;
    evo_agc_runtime_get_size(&width, &height);
    sys::log("[YTV] agc proof: runtime init=%d active=%d size=%dx%d", init,
             evo_agc_runtime_is_active(), width, height);
    if (init != 0 || !evo_agc_runtime_is_active() || width <= 0 || height <= 0)
        return;
    sys::hide_splash_screen();

    evo::hui_agc::AgcBatch batch;
    const bool batch_ok = batch.init();
    sys::log("[YTV] agc proof: ui_sdf batch init=%d", batch_ok ? 1 : 0);

    gfx::Font font;
    ui::FontRef font_ref;
    std::string data;
    if (save::read_file(kFont, &data) && font.load(data))
    {
        font_ref.font = &font;
        font_ref.texture = batch.create_font_texture(font);
    }
    sys::log("[YTV] agc proof: font texture=%u", font_ref.texture);

    gfx::DrawList list;
    std::uint64_t frame = 0;
    std::int64_t last_log = sys::monotonic_us();
    std::uint64_t logged_frames = 0;
    for (;;)
    {
        const float t = static_cast<float>(frame) / 60.0f;
        list.clear();
        list.gradient_rect({0.0f, 0.0f, gfx::kVirtualWidth, gfx::kVirtualHeight}, 0.0f,
                           gfx::Color::rgb(0x0f1b3d), gfx::Color::rgb(0x050608));
        list.rounded_rect({160.0f, 160.0f, 760.0f, 420.0f}, 36.0f, gfx::Color::rgb(0x1f6feb));
        list.bordered_rect({1000.0f, 160.0f, 760.0f, 420.0f}, 36.0f, gfx::Color::rgb(0x161b22),
                           6.0f, gfx::Color::rgb(0xf5a524));
        // Something that moves, so a frozen frame is obvious.
        const float x = 960.0f + 640.0f * std::sin(t * 1.5f);
        list.circle(x, 760.0f, 70.0f, gfx::Color::rgb(0xe5484d));
        list.ring(960.0f, 760.0f, 150.0f, 10.0f, gfx::Color::rgb(0x3fb950));
        if (font_ref.texture != 0)
        {
            ui::text(list, font_ref, "AGC renderer: phase 1", 960.0f, 980.0f, 56.0f,
                     gfx::Color::rgb(0xffffff), gfx::Align::center);
            ui::text(list, font_ref, "frame " + std::to_string(frame), 540.0f, 400.0f, 48.0f,
                     gfx::Color::rgb(0xffffff), gfx::Align::center);
        }

        evo_agc_runtime_frame_begin();
        if (batch_ok)
            batch.draw(list, gfx::fit_viewport(width, height), width, height);
        evo_agc_runtime_present();
        ++frame;

        const std::int64_t now = sys::monotonic_us();
        if (now - last_log >= 2'000'000)
        {
            const double seconds = static_cast<double>(now - last_log) / 1.0e6;
            sys::log("[YTV] agc proof: %.1f fps, frame %llu, %zu shapes",
                     static_cast<double>(frame - logged_frames) / seconds,
                     static_cast<unsigned long long>(frame), list.instances().size());
            last_log = now;
            logged_frames = frame;
        }
    }
}

} // namespace hui::ps5
