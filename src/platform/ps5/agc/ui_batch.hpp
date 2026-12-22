// youtube-tv - draws the app's DrawLists through sceAgc.
// Copyright (C) 2026 sainsaji (EVO-PLAYER-PS5)
// Copyright (C) 2026 BlackBearReloaded
// SPDX-License-Identifier: GPL-3.0-or-later

/*
 * ui_batch.hpp - draws the app's DrawLists through sceAgc.
 *
 * ytps5: a copy of EVO-PLAYER-PS5's ui_kit/hui_agc_batch.hpp (GPL-3.0,
 * vendored unchanged in third_party/evo_agc/ui_kit/), renamed and extended
 * with one thing the app needs: a run drawn with the video handle is handed to
 * a VideoDrawer, so the picture lands in its place in the list (under the
 * controls, inside the Shorts frame). Everything else is EVO's code.
 *
 * The kit (third_party/ps5-homebrew-ui) records every shape, glyph and image
 * of a frame into a hui::gfx::DrawList and hands it to an OpenGL backend
 * (gfx/gl_batch.cpp). EVO has no OpenGL: the AGC runtime owns the GPU. This is
 * the same backend for the AGC runtime, drawing through ui_sdf.pipe - the
 * kit's own SDF shader in LLPC form. The host preview keeps the kit's GL
 * backend, so both draw the same list with the same shader.
 *
 * Textures are opaque uint32 handles, as the kit expects: font atlases get the
 * kit's font-slot handles (kFontHandleBase | 1..6), everything else a small
 * index into this batch's table. A released texture is freed a few frames
 * later, once the GPU can no longer be reading it.
 *
 * Main thread only, like the rest of the UI. draw() must run between
 * evo_agc_runtime_frame_begin() and the frame's present.
 */
#ifndef YTPS5_AGC_UI_BATCH_HPP
#define YTPS5_AGC_UI_BATCH_HPP

#include "gfx/draw_list.hpp"
#include "gfx/font.hpp"

#include <cstddef>
#include <cstdint>
#include <vector>

namespace hui::ps5::agc
{

/* Draws the video picture for a run whose texture is the video handle. */
class VideoDrawer
{
  public:
    virtual ~VideoDrawer() = default;
    /* rect is in surface pixels (top-left origin); the clip, when clipped,
     * too. The drawer may change pipeline, blend and scissor (the batch sets
     * its own again afterwards) but must leave the full-surface viewport. */
    virtual void draw_video(const float rect[4], bool clipped, const float clip[4]) = 0;
};

class UiBatch
{
  public:
    UiBatch() = default;
    UiBatch(const UiBatch &) = delete;
    UiBatch &operator=(const UiBatch &) = delete;
    ~UiBatch();

    /* False when the AGC runtime is down or ui_sdf.pipe did not load. */
    bool init();
    void release();
    bool ok() const
    {
        return ok_;
    }

    /* Uploads a font atlas (R8) into the next font slot and returns the kit's
     * slot handle. 0 when all six slots are taken or memory ran out. */
    std::uint32_t create_font_texture(const hui::gfx::Font &font);
    /* Re-uploads a slot's atlas after the font grew (the dynamic fallback
     * font adds glyphs at run time). */
    bool update_font_texture(std::uint32_t handle, const hui::gfx::Font &font);
    /* The same for an atlas that is not a baked Font (the run-time glyph cache). */
    std::uint32_t create_font_atlas(int width, int height, const std::uint8_t *r8);
    bool update_font_atlas(std::uint32_t handle, int width, int height, const std::uint8_t *r8);

    /* RGBA8, straight alpha, top row first: the byte order of EVO's
     * 0xAABBGGRR pixels. 0 on failure. */
    std::uint32_t create_texture(int width, int height, const std::uint8_t *rgba);
    void release_texture(std::uint32_t handle);
    /* Copies a rectangle of RGBA8 rows (src points at the source's top-left
     * pixel of the whole image, src_pitch bytes per row) into an RGBA texture
     * in place. The caller makes sure the GPU is not reading it this frame
     * (the browser view alternates two textures). False on a bad handle. */
    bool update_texture(std::uint32_t handle, int x, int y, int w, int h, const std::uint8_t *src,
                        int src_pitch);

    /* Records the list into the current AGC frame. In a run drawn with
     * video_handle (non-zero), the image instances go to `video` instead of
     * the SDF shader; the run's other shapes and text draw as usual. */
    void draw(const hui::gfx::DrawList &list, const hui::gfx::Viewport &viewport, int surface_width,
              int surface_height, std::uint32_t video_handle = 0, VideoDrawer *video = nullptr);

    /* GPU-visible identity indices 0..65531 (any draw may use them). */
    const std::uint16_t *indices() const
    {
        return indices_;
    }

    std::size_t last_draw_calls() const
    {
        return draw_calls_;
    }

    /* Call once per presented frame: advances the deferred-free queue. */
    void end_frame();

  private:
    struct Texture;

    Texture *make_texture(int width, int height, int bytes_per_pixel, const std::uint8_t *pixels);
    void destroy(Texture *texture);
    const std::uint32_t *descriptor_for(std::uint32_t handle) const;

    bool ok_ = false;
    std::uint16_t *indices_ = nullptr; /* identity 0..kMaxVertices-1, GPU-visible */
    void *indices_base_ = nullptr;
    Texture *white_ = nullptr;
    Texture *fonts_[hui::gfx::kFontSlots] = {};
    std::uint32_t font_count_ = 0;
    std::vector<Texture *> textures_; /* handle - 1 -> texture; nullptr = free */
    struct Pending
    {
        Texture *texture;
        int frames_left;
    };
    std::vector<Pending> pending_free_;
    std::size_t draw_calls_ = 0;
};

} // namespace hui::ps5::agc

#endif /* YTPS5_AGC_UI_BATCH_HPP */
