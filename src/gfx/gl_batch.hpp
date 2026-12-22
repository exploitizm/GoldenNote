// ps5-homebrew-ui - OpenGL backend for the 2D draw list.
// Copyright (C) 2026 BlackBearReloaded
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

#include "gfx/draw_list.hpp"
#include "gfx/font.hpp"

#include <GL/glcorearb.h>

#include <cstddef>
#include <cstdint>

namespace hui::gfx
{

// Draws a DrawList with one instanced program: all instances are uploaded
// once per frame into an orphaned stream buffer, then each run is one
// glDrawArraysInstancedBaseInstance call (triangle lists only).
class GlBatch
{
  public:
    GlBatch() = default;
    GlBatch(const GlBatch &) = delete;
    GlBatch &operator=(const GlBatch &) = delete;
    ~GlBatch();

    bool init();
    // Deletes the programs, vertex arrays and buffers; init() recreates them.
    void release();
    // Uploads a font atlas as a single-level R8 texture and gives it one of
    // the font slots; returns the handle DrawList::text takes. With every
    // slot taken it returns a plain texture name, which also works but starts
    // a new draw call wherever that font is used.
    std::uint32_t create_font_texture(const Font &font);
    // Uploads RGBA8 pixels as a single-level texture; returns its name.
    std::uint32_t create_texture(int width, int height, const std::uint8_t *pixels);
    // Replaces pixels in an existing RGBA8 texture of the same dimensions.
    void update_texture(std::uint32_t texture, int width, int height, const std::uint8_t *pixels);
    // NV12 video through a texture buffer: glBufferData orphaning is the
    // upload path ps5-opengl does not stall on (glTexSubImage2D waits for the
    // GPU, ~33 ms a call). `nv12` points at the luma plane; the chroma plane
    // starts uv_offset bytes later and both use `pitch` bytes per row, so a
    // decoder slot is uploaded in place with its padding.
    void update_video_buffer(GLuint texture, GLuint buffer, const std::uint8_t *nv12,
                             std::size_t bytes);
    void set_video_buffer(GLuint texture, int width = 0, int height = 0, int pitch = 0,
                          int uv_offset = 0, bool bt709 = true, bool full_range = false);

    // Draws into the currently bound framebuffer of the given size.
    void draw(const DrawList &list, const Viewport &viewport, int surface_width,
              int surface_height);

    std::size_t last_draw_calls() const
    {
        return draw_calls_;
    }

  private:
    GLuint program_ = 0;
    GLuint vao_ = 0;
    GLuint buffer_ = 0;
    std::size_t capacity_ = 0; // instances
    GLuint mesh_program_ = 0;
    GLuint mesh_vao_ = 0;
    GLuint mesh_buffer_ = 0;
    std::size_t mesh_capacity_ = 0; // vertices
    std::size_t draw_calls_ = 0;
    GLuint font_textures_[kFontSlots] = {};
    std::uint32_t font_count_ = 0;
    GLuint video_texture_ = 0;
    int video_width_ = 0;
    int video_height_ = 0;
    int video_pitch_ = 0;
    int video_uv_offset_ = 0;
    bool video_bt709_ = true;
    bool video_full_range_ = false;
};

} // namespace hui::gfx
