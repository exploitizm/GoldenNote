// youtube-tv - The whole app on the console's own graphics library (AGC).
// Copyright (C) 2026 BlackBearReloaded
// SPDX-License-Identifier: GPL-3.0-or-later
//
// gfx::RenderBackend over EVO-PLAYER-PS5's AGC runtime (third_party/evo_agc):
// the runtime owns sceAgc and sceVideoOut and renders at the panel's own
// resolution; draw lists go through the ui_sdf pipeline (ui_batch.hpp), the
// video picture through EVO's NV12 pipelines. No EGL is opened in a run that
// uses this: the console panics on a second sceVideoOut open, so main()
// decides between this and ps5-opengl before anything opens the display.
//
// This header carries no EVO or sceAgc types, so main.cpp builds with the
// app's own flags.

#pragma once

#include "gfx/render_backend.hpp"

#include <cstddef>
#include <cstdint>
#include <memory>
#include <vector>

namespace hui::ps5
{

// Which renderer this run uses, from the flag files in the app folder
// (/data/homebrew/<title>/ over FTP, /app0/ to the app; switchable with the
// app closed) or /download0/hui/dev/. Logs what it found and chose.
enum class RendererChoice
{
    opengl,
    agc,
};
RendererChoice choose_renderer();

class AgcRenderer final : public gfx::RenderBackend
{
  public:
    AgcRenderer();
    ~AgcRenderer() override;
    AgcRenderer(const AgcRenderer &) = delete;
    AgcRenderer &operator=(const AgcRenderer &) = delete;

    // Starts the AGC runtime (it opens the display at the panel's own
    // resolution) and the UI batch. False when either failed.
    bool init();
    int width() const;
    int height() const;

    // ---- TextureHost ----
    std::uint32_t create_font_texture(const gfx::Font &font) override;
    std::uint32_t create_texture(int width, int height, const std::uint8_t *rgba) override;
    void update_texture(std::uint32_t texture, int width, int height,
                        const std::uint8_t *rgba) override;
    void release_texture(std::uint32_t texture) override;
    std::uint32_t set_video(const gfx::VideoPicture &picture) override;
    void clear_video() override;

    // ---- RenderBackend ----
    void begin() override;
    void backdrop(const gfx::BackdropSpec &spec, float opacity = 1.0f) override;
    void draw(const gfx::DrawList &list) override;
    void glass() override;
    std::uint32_t glass_texture() const override
    {
        return 0;
    }
    std::size_t last_draw_calls() const override;
    std::size_t last_instances() const override;

    // Draws the queued layers into the back buffer and flips it (vsync paced).
    void present();
    // The frame on screen, box-filtered to width x height, RGBA top row first
    // (tour pictures). Waits for the GPU; only for captures.
    bool capture(int width, int height, std::vector<std::uint8_t> *rgba);

  private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

} // namespace hui::ps5
