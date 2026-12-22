// GoldenNote - OpenGL ES 2.0 (Piglet) implementation of RenderBackend for PS4.
// Copyright (C) 2026 GoldenNote contributors
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

#include "gfx/render_backend.hpp"

#include <GLES2/gl2.h>

#include <array>
#include <cstddef>
#include <cstdint>
#include <vector>

namespace hui::ps4
{

class Gles2Renderer final : public gfx::RenderBackend
{
  public:
    Gles2Renderer() = default;
    Gles2Renderer(const Gles2Renderer &) = delete;
    Gles2Renderer &operator=(const Gles2Renderer &) = delete;
    ~Gles2Renderer() override;

    bool init(const char *shader_skip_path = nullptr);
    void release();
    bool has_backdrop() const
    {
        return backdrop_prog_ != 0;
    }
    bool has_blur() const
    {
        return blur_prog_ != 0 && glass_fbo_[0] != 0;
    }

    // gfx::TextureHost
    std::uint32_t create_font_texture(const gfx::Font &font) override;
    std::uint32_t create_texture(int width, int height, const std::uint8_t *rgba) override;
    void update_texture(std::uint32_t texture, int width, int height,
                        const std::uint8_t *rgba) override;
    void release_texture(std::uint32_t texture) override;
    std::uint32_t set_video(const gfx::VideoPicture &picture) override;
    void clear_video() override;

    // gfx::RenderBackend
    void begin() override;
    void backdrop(const gfx::BackdropSpec &spec, float opacity = 1.0f) override;
    void draw(const gfx::DrawList &list) override;
    void glass() override;
    std::uint32_t glass_texture() const override
    {
        return glass_tex_[0];
    }

    std::size_t last_draw_calls() const override
    {
        return last_draw_calls_;
    }
    std::size_t last_instances() const override
    {
        return last_instances_;
    }

    // Executes all queued layers into target_fbo (default 0 = backbuffer, size w x h).
    void present(int width, int height, GLuint target_fbo = 0);

  private:
    struct Layer
    {
        enum class Kind : std::uint8_t
        {
            backdrop,
            draw_list,
            glass,
        };
        Kind kind = Kind::backdrop;
        gfx::BackdropSpec backdrop;
        float opacity = 1.0f;
        const gfx::DrawList *list = nullptr;
    };

    struct QuadVertex
    {
        float corner[2];
        float rect[4];
        float top[4];
        float bottom[4];
        float border[4];
        float params[4];
        float extra[4];
    };

    struct VideoSlot
    {
        GLuint y_tex = 0;
        GLuint uv_tex = 0;
        GLuint rgba_tex = 0;
    };

    static GLuint compile_shader(const char *label, GLenum stage, const char *source);
    static GLuint link_program(const char *label, GLuint vs, GLuint fs);

    bool init_quad_program();
    bool init_mesh_program();
    bool init_backdrop_program();
    bool init_blur_program();
    bool init_glass_targets();

    void render_backdrop(const gfx::BackdropSpec &spec, float opacity, int width, int height);
    void render_list(const gfx::DrawList &list, int width, int height);
    void render_glass(std::size_t up_to_layer);

    // Programs
    GLuint quad_prog_ = 0;
    GLint quad_u_viewport_ = -1;
    GLint quad_u_surface_ = -1;
    GLint quad_u_texture_ = -1;
    GLint quad_u_fonts_[gfx::kFontSlots] = {-1, -1, -1, -1, -1, -1};
    GLint quad_u_nv12_ = -1;
    GLint quad_u_video_y_ = -1;
    GLint quad_u_video_uv_ = -1;
    GLint quad_u_yuv_ = -1;

    GLuint mesh_prog_ = 0;
    GLint mesh_u_viewport_ = -1;
    GLint mesh_u_surface_ = -1;

    GLuint backdrop_prog_ = 0;
    GLint backdrop_u_resolution_ = -1;
    GLint backdrop_u_time_ = -1;
    GLint backdrop_u_mode_ = -1;
    GLint backdrop_u_colors_ = -1;
    GLint backdrop_u_opacity_ = -1;
    std::uint32_t logged_unknown_modes_ = 0;

    GLuint blur_prog_ = 0;
    GLint blur_u_texture_ = -1;
    GLint blur_u_step_ = -1;

    // Buffers
    GLuint quad_vbo_ = 0;
    GLuint quad_ibo_ = 0;
    GLuint mesh_vbo_ = 0;
    GLuint fullscreen_vbo_ = 0;
    std::vector<QuadVertex> quad_vertices_;
    std::vector<std::uint16_t> quad_indices_;

    // Font atlases (bound to texture units 1..6)
    std::array<GLuint, gfx::kFontSlots> font_textures_{};
    std::uint32_t next_font_slot_ = 0;

    // Video double-buffer
    std::array<VideoSlot, 2> video_slots_{};
    std::size_t next_video_ = 0;
    int video_width_ = 0;
    int video_height_ = 0;
    bool video_nv12_ = false;
    bool video_bt709_ = true;
    bool video_full_range_ = false;
    GLuint active_video_handle_ = 0;
    std::size_t active_video_slot_ = 0;
    std::vector<std::uint8_t> video_scratch_;

    // Frosted glass FBO pair (480x270)
    GLuint glass_fbo_[2] = {0, 0};
    GLuint glass_tex_[2] = {0, 0};

    // Frame queue & stats
    std::vector<Layer> layers_;
    std::size_t last_draw_calls_ = 0;
    std::size_t last_instances_ = 0;
};

} // namespace hui::ps4
