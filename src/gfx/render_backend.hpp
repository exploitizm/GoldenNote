// youtube-tv - What the app needs from a renderer, the same over every backend.
// Copyright (C) 2026 BlackBearReloaded
// SPDX-License-Identifier: GPL-3.0-or-later
//
// Two backends implement this: gfx::Renderer (OpenGL, the host preview and the
// console's ps5-opengl rollback) and ps5::AgcRenderer (the console's own AGC
// library, src/platform/ps5/agc/). Screens never see either: they build
// DrawLists and ask for textures through TextureHost.

#pragma once

#include "gfx/backdrop_spec.hpp"
#include "gfx/draw_list.hpp"
#include "gfx/font.hpp"

#include <cstddef>
#include <cstdint>

namespace hui::gfx
{

// One decoded picture as the player hands it over: NV12 (y and uv, both
// `pitch` bytes a row; 0 means `width`) or RGBA (top row first). The planes
// are only valid during the set_video() call: backends copy what they keep.
struct VideoPicture
{
    const std::uint8_t *y = nullptr;
    const std::uint8_t *uv = nullptr;
    int pitch = 0;
    const std::uint8_t *rgba = nullptr;
    int width = 0;
    int height = 0;
    bool bt709 = true;
    bool full_range = false;

    bool nv12() const
    {
        return y != nullptr && uv != nullptr;
    }
};

// Texture handles are opaque: 0 is "none", font handles are
// kFontHandleBase | slot (see draw_list.hpp), anything else is the backend's.
class TextureHost
{
  public:
    virtual ~TextureHost() = default;

    virtual std::uint32_t create_font_texture(const Font &font) = 0;
    // RGBA8, straight alpha, top row first. 0 on failure.
    virtual std::uint32_t create_texture(int width, int height, const std::uint8_t *rgba) = 0;
    // Replaces every pixel of a texture made by create_texture at that size.
    virtual void update_texture(std::uint32_t texture, int width, int height,
                                const std::uint8_t *rgba) = 0;
    // Frees a texture once the GPU can no longer be reading it.
    virtual void release_texture(std::uint32_t texture) = 0;

    // The newest video picture. Returns the handle that DrawList::image draws
    // it with (kFullUv over the picture's rectangle), 0 when it cannot be
    // shown. The handle stays valid, showing the last picture, until
    // clear_video().
    virtual std::uint32_t set_video(const VideoPicture &picture) = 0;
    // Drops the video picture and whatever storage held it.
    virtual void clear_video() = 0;
};

// A frame is a short list of layers drawn back to front:
//   backdrop(spec)   a procedural full-screen layer (BackdropMode::none: nothing)
//   draw(list)       a DrawList of shapes, text, images and the video
//   glass()          (GL only) blurs what is queued into glass_texture()
// queued between begin() and the backend's present.
class RenderBackend : public TextureHost
{
  public:
    virtual void begin() = 0;
    virtual void backdrop(const BackdropSpec &spec, float opacity = 1.0f) = 0;
    virtual void draw(const DrawList &list) = 0;
    virtual void glass() = 0;
    virtual std::uint32_t glass_texture() const = 0;

    virtual std::size_t last_draw_calls() const = 0;
    virtual std::size_t last_instances() const = 0;
};

} // namespace hui::gfx
