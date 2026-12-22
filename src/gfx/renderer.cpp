// ps5-homebrew-ui - Frame composition: backdrops, draw lists and frosted glass.
// Copyright (C) 2026 BlackBearReloaded
// SPDX-License-Identifier: GPL-3.0-or-later

#include "gfx/renderer.hpp"

#include "gfx/gl_program.hpp"

namespace hui::gfx
{

namespace
{

// The glass copy is small on purpose: the blur hides the resolution, and a
// 480x270 target keeps both the replay and the blur passes cheap at 4K.
constexpr int kGlassWidth = 480;
constexpr int kGlassHeight = 270;

constexpr const char *kBlurVertex = R"(
out vec2 v_uv;
void main()
{
    vec2 p = vec2(float((gl_VertexID << 1) & 2), float(gl_VertexID & 2));
    v_uv = p;
    gl_Position = vec4(p * 2.0 - 1.0, 0.0, 1.0);
}
)";

// Nine-tap Gaussian from five bilinear fetches (weights after Rakos).
constexpr const char *kBlurFragment = R"(
layout(location = 0) uniform sampler2D u_texture;
layout(location = 1) uniform vec2 u_step;
in vec2 v_uv;
out vec4 frag_color;
void main()
{
    vec4 c = texture(u_texture, v_uv) * 0.227027;
    c += (texture(u_texture, v_uv + u_step * 1.384615) +
          texture(u_texture, v_uv - u_step * 1.384615)) * 0.316216;
    c += (texture(u_texture, v_uv + u_step * 3.230769) +
          texture(u_texture, v_uv - u_step * 3.230769)) * 0.070270;
    frag_color = vec4(c.rgb, 1.0);
}
)";

} // namespace

Renderer::~Renderer()
{
    release();
}

bool Renderer::init()
{
    if (!batch_.init() || !backdrop_.init())
        return false;
    blur_program_ = build_program("blur", kBlurVertex, kBlurFragment);
    if (blur_program_ == 0)
        return false;
    glGenVertexArrays(1, &blur_vao_);
    return glass_a_.create(kGlassWidth, kGlassHeight, 1) &&
           glass_b_.create(kGlassWidth, kGlassHeight, 1);
}

void Renderer::release()
{
    clear_video();
    if (blur_vao_ != 0)
        glDeleteVertexArrays(1, &blur_vao_);
    if (blur_program_ != 0)
        glDeleteProgram(blur_program_);
    blur_vao_ = blur_program_ = 0;
    glass_a_.destroy();
    glass_b_.destroy();
    backdrop_.release();
    batch_.release();
}

void Renderer::release_texture(std::uint32_t texture)
{
    if (texture == 0 || is_font_handle(texture))
        return;
    const GLuint name = texture;
    glDeleteTextures(1, &name);
}

std::uint32_t Renderer::set_video(const VideoPicture &picture)
{
    const bool nv12 = picture.nv12();
    if ((!nv12 && picture.rgba == nullptr) || picture.width <= 0 || picture.height <= 0)
        return 0;
    if (video_width_ != picture.width || video_height_ != picture.height || video_nv12_ != nv12)
        clear_video();
    GLuint &texture = video_textures_[next_video_];
    if (nv12)
    {
        GLuint &buffer = video_buffers_[next_video_];
        if (texture == 0)
        {
            glGenTextures(1, &texture);
            glGenBuffers(1, &buffer);
        }
        // Both planes in one upload, straight from the player's storage (a
        // Videodec2 slot keeps its row padding and the coded rows between the
        // planes; the shader indexes past it).
        const int pitch = picture.pitch > 0 ? picture.pitch : picture.width;
        const std::size_t uv_offset = static_cast<std::size_t>(picture.uv - picture.y);
        const std::size_t bytes =
            uv_offset + static_cast<std::size_t>(pitch) * ((picture.height + 1) / 2);
        batch_.update_video_buffer(texture, buffer, picture.y, bytes);
        batch_.set_video_buffer(texture, picture.width, picture.height, pitch,
                                static_cast<int>(uv_offset), picture.bt709, picture.full_range);
    }
    else if (texture == 0)
        texture = batch_.create_texture(picture.width, picture.height, picture.rgba);
    else
        batch_.update_texture(texture, picture.width, picture.height, picture.rgba);
    const std::uint32_t shown = texture;
    next_video_ = (next_video_ + 1) % video_textures_.size();
    video_width_ = picture.width;
    video_height_ = picture.height;
    video_nv12_ = nv12;
    return shown;
}

void Renderer::clear_video()
{
    batch_.set_video_buffer(0);
    for (GLuint &texture : video_textures_)
    {
        if (texture != 0)
            glDeleteTextures(1, &texture);
        texture = 0;
    }
    for (GLuint &buffer : video_buffers_)
    {
        if (buffer != 0)
            glDeleteBuffers(1, &buffer);
        buffer = 0;
    }
    next_video_ = 0;
    video_width_ = 0;
    video_height_ = 0;
    video_nv12_ = false;
}

void Renderer::begin()
{
    layers_.clear();
}

void Renderer::backdrop(const BackdropSpec &spec, float opacity)
{
    if (spec.mode == BackdropMode::none || opacity <= 0.0f)
        return;
    Layer layer;
    layer.kind = Kind::backdrop;
    layer.spec = spec;
    layer.opacity = opacity;
    layers_.push_back(layer);
}

void Renderer::draw(const DrawList &list)
{
    if (list.empty())
        return;
    Layer layer;
    layer.kind = Kind::list;
    layer.list = &list;
    layers_.push_back(layer);
}

void Renderer::glass()
{
    Layer layer;
    layer.kind = Kind::glass;
    layers_.push_back(layer);
}

void Renderer::play(const Layer &layer, int width, int height, float virtual_width,
                    float virtual_height)
{
    if (layer.kind == Kind::backdrop)
    {
        backdrop_.draw(layer.spec, width, height, layer.opacity);
        ++draw_calls_;
    }
    else if (layer.kind == Kind::list)
    {
        batch_.draw(*layer.list, fit_viewport(width, height, virtual_width, virtual_height), width,
                    height);
        draw_calls_ += batch_.last_draw_calls();
    }
}

void Renderer::capture_glass(std::size_t layers, float virtual_width, float virtual_height)
{
    glass_a_.bind();
    glClearColor(0.0f, 0.0f, 0.0f, 1.0f);
    glClear(GL_COLOR_BUFFER_BIT);
    for (std::size_t i = 0; i < layers; ++i)
        play(layers_[i], kGlassWidth, kGlassHeight, virtual_width, virtual_height);

    // Two rounds of horizontal then vertical blur, the second one wider.
    glDisable(GL_BLEND);
    glDisable(GL_SCISSOR_TEST);
    glUseProgram(blur_program_);
    glUniform1i(0, 0);
    glActiveTexture(GL_TEXTURE0);
    glBindVertexArray(blur_vao_);
    for (float step : {1.0f, 2.2f})
    {
        glass_b_.bind();
        glBindTexture(GL_TEXTURE_2D, glass_a_.texture());
        glUniform2f(1, step / static_cast<float>(kGlassWidth), 0.0f);
        glDrawArrays(GL_TRIANGLES, 0, 3);
        glass_a_.bind();
        glBindTexture(GL_TEXTURE_2D, glass_b_.texture());
        glUniform2f(1, 0.0f, step / static_cast<float>(kGlassHeight));
        glDrawArrays(GL_TRIANGLES, 0, 3);
        draw_calls_ += 2;
    }
    glBindVertexArray(0);
}

void Renderer::present(GLuint framebuffer, int width, int height, float virtual_width,
                       float virtual_height)
{
    draw_calls_ = 0;
    instances_ = 0;
    glBindFramebuffer(GL_FRAMEBUFFER, framebuffer);
    glViewport(0, 0, width, height);
    for (std::size_t i = 0; i < layers_.size(); ++i)
    {
        const Layer &layer = layers_[i];
        if (layer.kind == Kind::glass)
        {
            capture_glass(i, virtual_width, virtual_height);
            glBindFramebuffer(GL_FRAMEBUFFER, framebuffer);
            glViewport(0, 0, width, height);
            continue;
        }
        if (layer.kind == Kind::list)
            instances_ += layer.list->instances().size();
        play(layer, width, height, virtual_width, virtual_height);
    }
}

} // namespace hui::gfx
