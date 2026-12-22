// ps5-homebrew-ui - Frame composition: backdrops, draw lists and frosted glass.
// Copyright (C) 2026 BlackBearReloaded
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

#include "gfx/backdrop.hpp"
#include "gfx/canvas.hpp"
#include "gfx/draw_list.hpp"
#include "gfx/gl_batch.hpp"
#include "gfx/render_backend.hpp"

#include <array>
#include <cstddef>
#include <cstdint>
#include <vector>

namespace hui::gfx
{

// Composes one frame from a short list of layers, drawn back to front:
//
//   backdrop(spec)   a procedural full-screen shader (or a post overlay)
//   draw(list)       a DrawList of shapes, text and images
//   glass()          blurs everything queued so far into glass_texture(), so
//                    that later lists can draw frosted panels over it
//
// The glass copy is made by replaying the earlier layers into a small
// off-screen canvas and blurring that, so it costs nothing on frames that do
// not ask for it and never reads the display surface back.
//
// This is the OpenGL backend of gfx::RenderBackend: the host preview, and the
// console's ps5-opengl path (kept as the rollback to the AGC renderer).
class Renderer final : public RenderBackend
{
  public:
    Renderer() = default;
    Renderer(const Renderer &) = delete;
    Renderer &operator=(const Renderer &) = delete;
    ~Renderer() override;

    bool init();
    void release();

    GlBatch &batch()
    {
        return batch_;
    }
    Backdrop &backdrops()
    {
        return backdrop_;
    }
    // The texture later lists pass to DrawList::glass(). The name is stable
    // from init() on; its contents are those of the last frame that queued
    // glass().
    std::uint32_t glass_texture() const override
    {
        return glass_a_.texture();
    }

    // ---- TextureHost ----
    std::uint32_t create_font_texture(const Font &font) override
    {
        return batch_.create_font_texture(font);
    }
    std::uint32_t create_texture(int width, int height, const std::uint8_t *rgba) override
    {
        return batch_.create_texture(width, height, rgba);
    }
    void update_texture(std::uint32_t texture, int width, int height,
                        const std::uint8_t *rgba) override
    {
        batch_.update_texture(texture, width, height, rgba);
    }
    void release_texture(std::uint32_t texture) override;
    std::uint32_t set_video(const VideoPicture &picture) override;
    void clear_video() override;

    // ---- queue a frame ----
    void begin() override;
    void backdrop(const BackdropSpec &spec, float opacity = 1.0f) override;
    void draw(const DrawList &list) override;
    void glass() override;

    // Draws the queued layers into framebuffer (0 is the display). The
    // virtual size is the coordinate space of the lists.
    void present(GLuint framebuffer, int width, int height, float virtual_width = kVirtualWidth,
                 float virtual_height = kVirtualHeight);

    std::size_t last_draw_calls() const override
    {
        return draw_calls_;
    }
    std::size_t last_instances() const override
    {
        return instances_;
    }

  private:
    enum class Kind : std::uint8_t
    {
        backdrop,
        list,
        glass,
    };
    struct Layer
    {
        Kind kind = Kind::list;
        BackdropSpec spec;
        float opacity = 1.0f;
        const DrawList *list = nullptr;
    };

    void play(const Layer &layer, int width, int height, float virtual_width, float virtual_height);
    void capture_glass(std::size_t layers, float virtual_width, float virtual_height);

    GlBatch batch_;
    Backdrop backdrop_;
    Canvas glass_a_;
    Canvas glass_b_;
    GLuint blur_program_ = 0;
    GLuint blur_vao_ = 0;
    std::vector<Layer> layers_;
    // The video picture: three textures (NV12 through a texture buffer, or
    // RGBA), rotated so the GPU can finish reading the earlier pictures.
    std::array<GLuint, 3> video_textures_{};
    std::array<GLuint, 3> video_buffers_{};
    std::size_t next_video_ = 0;
    int video_width_ = 0;
    int video_height_ = 0;
    bool video_nv12_ = false;
    std::size_t draw_calls_ = 0;
    std::size_t instances_ = 0;
};

} // namespace hui::gfx
