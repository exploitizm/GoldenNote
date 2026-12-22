// youtube-tv - The whole app on the console's own graphics library (AGC).
// Copyright (C) 2026 BlackBearReloaded
// SPDX-License-Identifier: GPL-3.0-or-later

#include "platform/ps5/agc/agc_renderer.hpp"

#include "platform/ps5/system.hpp"

#include "ui_batch.hpp"

extern "C"
{
#include "evo_agc_runtime.h"
#include "evo_agc_transient_ring.h"
#include "evo_agc_writer.h"
#include "evo_direct_mem.h"
}

#include <emmintrin.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdio>
#include <cstring>

namespace hui::ps5
{

namespace
{

// AGC is the default (verified on the console 2026-11-29); /app0/gl_ui
// forces ps5-opengl, the rollback. agc_ui is still honoured, for a build
// that flips this back.
constexpr bool kAgcByDefault = true;
constexpr const char *kAgcFlags[] = {"/app0/agc_ui", "/download0/hui/dev/agc_ui"};
constexpr const char *kGlFlags[] = {"/app0/gl_ui", "/download0/hui/dev/gl_ui"};

// The handle DrawList::image draws the NV12 picture with; never a texture
// the batch hands out (those count up from 1) or a font slot.
constexpr std::uint32_t kVideoHandle = 0xe0000001u;
// Staging planes for the NV12 picture. A plane written before frame N's
// frame_begin may still be read by frames N-1..N-3, so a fourth buffer is the
// first one that is certainly free when a new picture arrives every frame.
constexpr std::size_t kVideoStages = 4;
constexpr std::uint64_t kFramesInFlight = 4;
// EVO's GPU texture pool (thumbnails, avatars, the QR code, font atlases).
// Its 64 MB default does not hold the app's 72 thumbnails plus four atlases;
// evo_direct_mem_init steps down (128, 96, 64 MB) when this is refused.
constexpr std::size_t kTexturePoolBytes = 256u << 20;

bool file_exists(const char *path)
{
    // fopen, not access(): the app's clean-room libc answered access() with
    // "missing" for a flag file that was there (console, 2026-11-28).
    std::FILE *file = std::fopen(path, "rb");
    if (file == nullptr)
        return false;
    std::fclose(file);
    return true;
}

const char *first_existing(const char *const *paths, std::size_t count)
{
    for (std::size_t i = 0; i < count; ++i)
    {
        if (file_exists(paths[i]))
            return paths[i];
    }
    return nullptr;
}

std::uint32_t align256(std::uint32_t value)
{
    return (value + 255u) & ~255u;
}

// Copies rows with non-temporal stores: they bypass the CPU caches, so the
// GPU reads them without a clflush of every line (12 MB a 4K picture). dst
// and dst_pitch are 16-byte aligned; a row's last bytes below 16 are stored
// normally and flushed.
void stream_rows(std::uint8_t *dst, std::size_t dst_pitch, const std::uint8_t *src,
                 std::size_t src_pitch, std::size_t row_bytes, int rows)
{
    const std::size_t vectors = row_bytes & ~static_cast<std::size_t>(15);
    for (int r = 0; r < rows; ++r)
    {
        std::uint8_t *d = dst + static_cast<std::size_t>(r) * dst_pitch;
        const std::uint8_t *s = src + static_cast<std::size_t>(r) * src_pitch;
        for (std::size_t i = 0; i < vectors; i += 16)
            _mm_stream_si128(reinterpret_cast<__m128i *>(d + i),
                             _mm_loadu_si128(reinterpret_cast<const __m128i *>(s + i)));
        if (vectors < row_bytes)
        {
            std::memcpy(d + vectors, s + vectors, row_bytes - vectors);
            evo_agc_runtime_cache_flush(d + vectors, row_bytes - vectors);
        }
    }
    _mm_sfence();
}

} // namespace

RendererChoice choose_renderer()
{
    const char *agc = first_existing(kAgcFlags, std::size(kAgcFlags));
    const char *gl = first_existing(kGlFlags, std::size(kGlFlags));
    RendererChoice choice = kAgcByDefault ? RendererChoice::agc : RendererChoice::opengl;
    if (gl != nullptr)
        choice = RendererChoice::opengl; // the rollback wins over everything
    else if (agc != nullptr)
        choice = RendererChoice::agc;
    sys::log("[YTV] renderer: %s (default %s, agc flag %s, gl flag %s)",
             choice == RendererChoice::agc ? "agc" : "opengl", kAgcByDefault ? "agc" : "opengl",
             agc != nullptr ? agc : "-", gl != nullptr ? gl : "-");
    return choice;
}

struct AgcRenderer::Impl final : public agc::VideoDrawer
{
    enum class Kind : std::uint8_t
    {
        backdrop,
        list,
    };
    struct Layer
    {
        Kind kind = Kind::list;
        gfx::Color color;
        const gfx::DrawList *list = nullptr;
    };

    // One NV12 picture in GPU-visible memory of its own.
    struct Stage
    {
        void *base = nullptr;
        std::size_t length = 0;
        std::int64_t phys = 0;
        std::uint8_t *y = nullptr;
        std::uint8_t *uv = nullptr;
        std::uint64_t last_used = 0; // frame number + 1 of its last write or draw; 0 never
    };
    struct Retired
    {
        Stage stage;
        std::uint64_t frame;
    };

    agc::UiBatch batch;
    // The video pipelines take a quad as four corners (gl_VertexIndex 0..3)
    // indexed {0, 1, 2, 2, 1, 3}, as EVO's own quad_indices; GPU-visible.
    void *quad_base = nullptr;
    std::uint16_t *quad = nullptr;
    int width = 0;
    int height = 0;
    gfx::Viewport viewport;
    std::vector<Layer> layers;
    gfx::DrawList base;
    gfx::DrawList fill;
    std::size_t draw_calls = 0;
    std::size_t instances = 0;
    std::uint64_t frames = 0;

    // The NV12 picture: stage geometry and the stage on screen.
    std::array<Stage, kVideoStages> stages{};
    std::vector<Retired> retired;
    int video_width = 0;
    int video_height = 0;
    std::uint32_t y_pitch = 0;
    std::uint32_t uv_pitch = 0;
    int current = -1;
    std::size_t next = 0;
    bool bt709 = true;
    bool logged_range = false;
    bool logged_pipe = false;
    bool logged_glass = false;
    // The RGBA picture (software paths that hand RGBA): rotating textures.
    std::array<std::uint32_t, kVideoStages> rgba_textures{};
    std::array<std::uint64_t, kVideoStages> rgba_used{};
    int rgba_width = 0;
    int rgba_height = 0;

    // Per 600 frames: the busiest frame's transient-ring use and draw calls.
    std::size_t ring_peak = 0;
    std::size_t ring_slot_bytes = 0;
    std::size_t draws_peak = 0;
    std::size_t video_pictures = 0;

    void wait_if_in_flight(std::uint64_t last_used)
    {
        if (last_used != 0 && last_used + kFramesInFlight > frames + 1)
            evo_agc_runtime_wait_idle(100);
    }

    void retire_stages()
    {
        for (Stage &stage : stages)
        {
            if (stage.base != nullptr)
                retired.push_back({stage, frames});
            stage = Stage{};
        }
        current = -1;
        next = 0;
        video_width = video_height = 0;
    }

    void free_retired(bool all)
    {
        for (std::size_t i = 0; i < retired.size();)
        {
            if (all || retired[i].frame + kFramesInFlight <= frames)
            {
                evo_direct_mem_unmap_gpu(retired[i].stage.base, retired[i].stage.length,
                                         retired[i].stage.phys);
                retired[i] = retired.back();
                retired.pop_back();
            }
            else
            {
                ++i;
            }
        }
    }

    std::uint32_t stage_nv12(const gfx::VideoPicture &picture)
    {
        const int w = picture.width;
        const int h = picture.height;
        const int cw = (w + 1) / 2;
        const int ch = (h + 1) / 2;
        if (w != video_width || h != video_height)
        {
            retire_stages();
            video_width = w;
            video_height = h;
            y_pitch = align256(static_cast<std::uint32_t>(w));
            uv_pitch = align256(static_cast<std::uint32_t>(cw) * 2u);
        }
        Stage &stage = stages[next];
        if (stage.base == nullptr)
        {
            const std::size_t y_bytes = static_cast<std::size_t>(y_pitch) * h;
            const std::size_t bytes = y_bytes + static_cast<std::size_t>(uv_pitch) * ch;
            stage.base = evo_direct_mem_map_gpu(bytes, &stage.length, &stage.phys);
            if (stage.base == nullptr)
            {
                sys::log("[YTV] agc video: no GPU memory for a %dx%d picture (%zu KB)", w, h,
                         bytes / 1024);
                return 0;
            }
            // map_gpu hands out 2 MB aligned mappings: both planes start on
            // 256 bytes, as a T# needs.
            stage.y = static_cast<std::uint8_t *>(stage.base);
            stage.uv = stage.y + y_bytes;
            sys::log("[YTV] agc video: staging buffer %zu for %dx%d (%zu KB)", next, w, h,
                     stage.length / 1024);
        }
        wait_if_in_flight(stage.last_used);
        const std::size_t src_pitch =
            static_cast<std::size_t>(picture.pitch > 0 ? picture.pitch : w);
        stream_rows(stage.y, y_pitch, picture.y, src_pitch, static_cast<std::size_t>(w), h);
        stream_rows(stage.uv, uv_pitch, picture.uv, src_pitch,
                    std::min(static_cast<std::size_t>(cw) * 2u, src_pitch), ch);
        stage.last_used = frames + 1;
        current = static_cast<int>(next);
        next = (next + 1) % stages.size();
        bt709 = picture.bt709;
        if (picture.full_range && !logged_range)
        {
            logged_range = true;
            sys::log("[YTV] agc video: full-range picture drawn as limited range");
        }
        ++video_pictures;
        return kVideoHandle;
    }

    std::uint32_t stage_rgba(const gfx::VideoPicture &picture)
    {
        if (picture.width != rgba_width || picture.height != rgba_height)
            drop_rgba();
        rgba_width = picture.width;
        rgba_height = picture.height;
        const std::size_t k = next % rgba_textures.size();
        std::uint32_t &texture = rgba_textures[k];
        if (texture == 0)
        {
            texture = batch.create_texture(picture.width, picture.height, picture.rgba);
        }
        else
        {
            wait_if_in_flight(rgba_used[k]);
            batch.update_texture(texture, 0, 0, picture.width, picture.height, picture.rgba,
                                 picture.width * 4);
        }
        rgba_used[k] = frames + 1;
        next = (k + 1) % rgba_textures.size();
        ++video_pictures;
        return texture;
    }

    void drop_rgba()
    {
        for (std::uint32_t &texture : rgba_textures)
        {
            if (texture != 0)
                batch.release_texture(texture); // freed a few frames later
            texture = 0;
        }
        rgba_used.fill(0);
        rgba_width = rgba_height = 0;
    }

    void set_viewport(float x, float y, float w, float h)
    {
        evo_agc_transient_slice_t regs;
        if (evo_agc_transient_ring_alloc(
                evo_agc_runtime_get_transient_ring(), evo_agc_runtime_get_current_slot(),
                12 * sizeof(SceAgcRegister), 16, &regs) != EVO_AGC_TRANSIENT_OK)
        {
            evo_agc_runtime_note_drop(0);
            return;
        }
        evo_agc_writer_set_viewport(evo_agc_runtime_get_current_cb(),
                                    static_cast<SceAgcRegister *>(regs.cpu), x, y, w, h);
    }

    // agc::VideoDrawer: the staged picture into rect through EVO's NV12
    // pipeline (BT.709 or BT.601, limited range). The pipeline fills its
    // viewport, so the viewport is the picture's rectangle for this draw.
    void draw_video(const float rect[4], bool clipped, const float clip[4]) override
    {
        if (current < 0 || quad == nullptr || rect[2] <= 0.0f || rect[3] <= 0.0f)
            return;
        Stage &stage = stages[static_cast<std::size_t>(current)];
        int pipe = bt709 ? EVO_AGC_PIPE_VIDEO_NV12_709 : EVO_AGC_PIPE_VIDEO_NV12;
        evo_agc_user_data_layout_t ud = evo_agc_runtime_get_user_data_layout(pipe);
        if (ud.vs_count == 0 && pipe == EVO_AGC_PIPE_VIDEO_NV12_709)
        {
            pipe = EVO_AGC_PIPE_VIDEO_NV12;
            ud = evo_agc_runtime_get_user_data_layout(pipe);
        }
        if (ud.vs_count == 0 || ud.vs_count > 16 || ud.ps_count > 16 ||
            ud.vs_const_table_dword < 0 || ud.ps_texture_table_dword < 0)
        {
            if (!logged_pipe)
            {
                logged_pipe = true;
                sys::log("[YTV] agc video: NV12 pipeline unavailable (built without "
                         "EVO_AGC_HAVE_VIDEO_PIPES?)");
            }
            return;
        }

        evo_agc_transient_ring_t *ring = evo_agc_runtime_get_transient_ring();
        const std::uint32_t slot = evo_agc_runtime_get_current_slot();
        evo_agc_transient_slice_t constants;
        evo_agc_transient_slice_t constants_desc;
        evo_agc_transient_slice_t textures;
        if (evo_agc_transient_ring_alloc(ring, slot, 32, 16, &constants) != EVO_AGC_TRANSIENT_OK ||
            evo_agc_transient_ring_alloc(ring, slot, 16, 16, &constants_desc) !=
                EVO_AGC_TRANSIENT_OK ||
            evo_agc_transient_ring_alloc(ring, slot, 96, 16, &textures) != EVO_AGC_TRANSIENT_OK)
        {
            evo_agc_runtime_note_drop(0);
            return;
        }
        // VideoConstants: crop (the planes hold exactly the picture), scale
        // (1: fill the viewport), and Deep Blacks off (knee 0 bypasses it).
        const float values[8] = {1.0f, 1.0f, 1.0f, 1.0f, 0.0f, 0.0f, 0.0f, 0.0f};
        std::memcpy(constants.cpu, values, sizeof(values));
        evo_agc_build_constant_vsharp(static_cast<std::uint32_t *>(constants_desc.cpu),
                                      constants.gpu_addr, sizeof(values));

        auto *desc = static_cast<std::uint32_t *>(textures.cpu);
        std::memset(desc, 0, 96);
        const auto uv_w = static_cast<std::uint32_t>((video_width + 1) / 2);
        const auto uv_h = static_cast<std::uint32_t>((video_height + 1) / 2);
        const int r0 = evo_agc_build_tsharp_r8(desc + 0, reinterpret_cast<std::uintptr_t>(stage.y),
                                               static_cast<std::uint32_t>(video_width),
                                               static_cast<std::uint32_t>(video_height), y_pitch);
        evo_agc_build_ssharp(desc + 8, 1, 1);
        const int r1 = evo_agc_build_tsharp_rg8(
            desc + 12, reinterpret_cast<std::uintptr_t>(stage.uv), uv_w, uv_h, uv_pitch);
        evo_agc_build_ssharp(desc + 20, 1, 1);
        if (r0 != 0 || r1 != 0)
        {
            evo_agc_runtime_note_drop(1);
            return;
        }

        evo_agc_runtime_bind_pipeline(pipe);
        evo_agc_runtime_set_blend(EVO_AGC_BLEND_NONE);
        if (clipped)
        {
            const float x0 = std::floor(clip[0]);
            const float y0 = std::floor(clip[1]);
            const float x1 = std::ceil(clip[0] + clip[2]);
            const float y1 = std::ceil(clip[1] + clip[3]);
            evo_agc_runtime_set_scissor(static_cast<int>(x0), static_cast<int>(y0),
                                        static_cast<int>(std::max(0.0f, x1 - x0)),
                                        static_cast<int>(std::max(0.0f, y1 - y0)));
        }
        else
        {
            evo_agc_runtime_set_scissor(0, 0, width, height);
        }
        set_viewport(rect[0], rect[1], rect[2], rect[3]);

        SceAgcCommandBuffer *cb = evo_agc_runtime_get_current_cb();
        std::uint32_t vs_user[16] = {0};
        vs_user[ud.vs_const_table_dword] = static_cast<std::uint32_t>(constants_desc.gpu_addr);
        evo_agc_writer_set_user_data_gs(cb, vs_user, ud.vs_count);
        std::uint32_t ps_user[16] = {0};
        ps_user[ud.ps_texture_table_dword] = static_cast<std::uint32_t>(textures.gpu_addr);
        evo_agc_writer_set_user_data_ps(cb, ps_user, ud.ps_count);
        evo_agc_writer_draw_index_modifier(cb, 6, quad,
                                           evo_agc_runtime_get_pipe_draw_modifier(pipe));
        evo_agc_runtime_note_draw();

        set_viewport(0.0f, 0.0f, static_cast<float>(width), static_cast<float>(height));
        stage.last_used = frames + 1;
    }
};

AgcRenderer::AgcRenderer() : impl_(std::make_unique<Impl>())
{
}

AgcRenderer::~AgcRenderer()
{
    if (impl_ != nullptr && evo_agc_runtime_is_active())
    {
        evo_agc_runtime_wait_idle(500);
        impl_->retire_stages();
        impl_->free_retired(true);
        impl_->batch.release();
        if (impl_->quad_base != nullptr)
            evo_direct_mem_free(impl_->quad_base);
    }
}

bool AgcRenderer::init()
{
    Impl &m = *impl_;
    // The runtime picks the panel's own mode (3840x2160 on a 4K output); the
    // size passed here is only its fallback.
    const int rc = evo_agc_runtime_init(1920, 1080, 0);
    evo_agc_runtime_get_size(&m.width, &m.height);
    sys::log("[YTV] agc: runtime init=%d active=%d size=%dx%d", rc, evo_agc_runtime_is_active(),
             m.width, m.height);
    if (rc != 0 || !evo_agc_runtime_is_active() || m.width <= 0 || m.height <= 0)
        return false;
    // Every frame draws an opaque full-screen base first (present()), so the
    // runtime's CPU clear of the back buffer (a streamed 33 MB fill a frame at
    // 4K) is not needed: player mode skips it for a buffer that carried no
    // note_ui_drawn(), which this renderer never calls.
    evo_agc_runtime_set_player_mode(1);

    const int pool_rc = evo_direct_mem_init(kTexturePoolBytes);
    evo_direct_mem_stats_t pool{};
    evo_direct_mem_get_stats(&pool);
    sys::log("[YTV] agc: texture pool rc=%d %zu MB (direct=%d)", pool_rc, pool.total_bytes >> 20,
             pool.is_direct_hardware_mem);

    if (!m.batch.init())
    {
        sys::log("[YTV] agc: ui_sdf batch init failed");
        return false;
    }
    m.quad_base = evo_direct_mem_alloc_gpu(256 + 255);
    if (m.quad_base != nullptr)
    {
        m.quad = reinterpret_cast<std::uint16_t *>(
            (reinterpret_cast<std::uintptr_t>(m.quad_base) + 255u) & ~std::uintptr_t{255});
        const std::uint16_t corners[6] = {0, 1, 2, 2, 1, 3};
        std::memcpy(m.quad, corners, sizeof(corners));
        evo_agc_runtime_cache_flush(m.quad, sizeof(corners));
    }
    m.viewport = gfx::fit_viewport(m.width, m.height);
    const evo_agc_transient_ring_t *ring = evo_agc_runtime_get_transient_ring();
    m.ring_slot_bytes = ring != nullptr ? ring->slots[0].bytes : 0;
    const bool video709 =
        evo_agc_runtime_get_user_data_layout(EVO_AGC_PIPE_VIDEO_NV12_709).vs_count != 0;
    const bool video601 =
        evo_agc_runtime_get_user_data_layout(EVO_AGC_PIPE_VIDEO_NV12).vs_count != 0;
    sys::log("[YTV] agc: ui batch up, video nv12_709=%d nv12=%d, ring slot %zu KB",
             video709 ? 1 : 0, video601 ? 1 : 0, m.ring_slot_bytes / 1024);
    return true;
}

int AgcRenderer::width() const
{
    return impl_->width;
}

int AgcRenderer::height() const
{
    return impl_->height;
}

std::uint32_t AgcRenderer::create_font_texture(const gfx::Font &font)
{
    return impl_->batch.create_font_texture(font);
}

std::uint32_t AgcRenderer::create_texture(int width, int height, const std::uint8_t *rgba)
{
    return impl_->batch.create_texture(width, height, rgba);
}

void AgcRenderer::update_texture(std::uint32_t texture, int width, int height,
                                 const std::uint8_t *rgba)
{
    impl_->batch.update_texture(texture, 0, 0, width, height, rgba, width * 4);
}

void AgcRenderer::release_texture(std::uint32_t texture)
{
    impl_->batch.release_texture(texture);
}

std::uint32_t AgcRenderer::set_video(const gfx::VideoPicture &picture)
{
    if (picture.width <= 0 || picture.height <= 0)
        return 0;
    if (picture.nv12())
        return impl_->stage_nv12(picture);
    if (picture.rgba != nullptr)
        return impl_->stage_rgba(picture);
    return 0;
}

void AgcRenderer::clear_video()
{
    impl_->retire_stages();
    impl_->drop_rgba();
}

void AgcRenderer::begin()
{
    impl_->layers.clear();
}

void AgcRenderer::backdrop(const gfx::BackdropSpec &spec, float opacity)
{
    // The procedural backdrops are GL shaders with no AGC form; the app's
    // theme uses none. Any other mode paints its first colour flat.
    if (spec.mode == gfx::BackdropMode::none || opacity <= 0.0f)
        return;
    Impl::Layer layer;
    layer.kind = Impl::Kind::backdrop;
    layer.color = spec.colors[0];
    layer.color.a *= opacity;
    impl_->layers.push_back(layer);
}

void AgcRenderer::draw(const gfx::DrawList &list)
{
    if (list.empty())
        return;
    Impl::Layer layer;
    layer.kind = Impl::Kind::list;
    layer.list = &list;
    impl_->layers.push_back(layer);
}

void AgcRenderer::glass()
{
    // The frosted-glass copy needs render-to-texture (phase 3); nothing in
    // this app's theme asks for it.
    if (!impl_->logged_glass)
    {
        impl_->logged_glass = true;
        sys::log("[YTV] agc: glass() requested but not drawn on AGC");
    }
}

std::size_t AgcRenderer::last_draw_calls() const
{
    return impl_->draw_calls;
}

std::size_t AgcRenderer::last_instances() const
{
    return impl_->instances;
}

void AgcRenderer::present()
{
    Impl &m = *impl_;
    m.draw_calls = 0;
    m.instances = 0;
    evo_agc_runtime_frame_begin();

    // An opaque base over the whole surface (a little past the edges, so the
    // shader's anti-aliased rim lands off screen): the back buffer is not
    // cleared by the CPU (see init()).
    const gfx::Rect full{-8.0f, -8.0f, gfx::kVirtualWidth + 16.0f, gfx::kVirtualHeight + 16.0f};
    m.base.clear();
    m.base.rounded_rect(full, 0.0f, gfx::Color::rgb(0x000000));
    m.batch.draw(m.base, m.viewport, m.width, m.height);
    m.draw_calls += m.batch.last_draw_calls();

    for (const Impl::Layer &layer : m.layers)
    {
        if (layer.kind == Impl::Kind::backdrop)
        {
            m.fill.clear();
            m.fill.rounded_rect(full, 0.0f, layer.color);
            m.batch.draw(m.fill, m.viewport, m.width, m.height);
        }
        else
        {
            m.batch.draw(*layer.list, m.viewport, m.width, m.height, kVideoHandle, &m);
            m.instances += layer.list->instances().size();
        }
        m.draw_calls += m.batch.last_draw_calls();
    }

    const evo_agc_transient_ring_t *ring = evo_agc_runtime_get_transient_ring();
    const std::size_t used =
        ring != nullptr ? evo_agc_transient_ring_used(ring, evo_agc_runtime_get_current_slot()) : 0;
    m.ring_peak = std::max(m.ring_peak, used);
    m.draws_peak = std::max(m.draws_peak, m.draw_calls);

    evo_agc_runtime_present();
    m.batch.end_frame();
    ++m.frames;
    m.free_retired(false);

    if (m.frames % 600 == 0)
    {
        sys::log("[YTV] agc ui: ring peak %zu KB of %zu KB a frame, draws peak %zu, "
                 "video pictures %zu",
                 m.ring_peak / 1024, m.ring_slot_bytes / 1024, m.draws_peak, m.video_pictures);
        m.ring_peak = 0;
        m.draws_peak = 0;
        m.video_pictures = 0;
    }
}

bool AgcRenderer::capture(int width, int height, std::vector<std::uint8_t> *rgba)
{
    Impl &m = *impl_;
    if (width <= 0 || height <= 0 || rgba == nullptr || m.width <= 0 || m.height <= 0)
        return false;
    // The front buffer is the frame just presented; let the GPU finish it.
    evo_agc_runtime_wait_idle(500);
    std::vector<std::uint32_t> screen(static_cast<std::size_t>(m.width) * m.height);
    evo_agc_runtime_read_scanout(screen.data(), m.width, m.height);
    rgba->assign(static_cast<std::size_t>(width) * height * 4, 0);
    for (int y = 0; y < height; ++y)
    {
        const int y0 = y * m.height / height;
        const int y1 = std::max(y0 + 1, (y + 1) * m.height / height);
        for (int x = 0; x < width; ++x)
        {
            const int x0 = x * m.width / width;
            const int x1 = std::max(x0 + 1, (x + 1) * m.width / width);
            std::uint32_t r = 0;
            std::uint32_t g = 0;
            std::uint32_t b = 0;
            for (int sy = y0; sy < y1; ++sy)
            {
                const std::uint32_t *row = screen.data() + static_cast<std::size_t>(sy) * m.width;
                for (int sx = x0; sx < x1; ++sx)
                {
                    const std::uint32_t p = row[sx]; // 0xAARRGGBB
                    r += (p >> 16) & 0xffu;
                    g += (p >> 8) & 0xffu;
                    b += p & 0xffu;
                }
            }
            const std::uint32_t n = static_cast<std::uint32_t>((y1 - y0) * (x1 - x0));
            std::uint8_t *out = rgba->data() + (static_cast<std::size_t>(y) * width + x) * 4;
            out[0] = static_cast<std::uint8_t>(r / n);
            out[1] = static_cast<std::uint8_t>(g / n);
            out[2] = static_cast<std::uint8_t>(b / n);
            out[3] = 255;
        }
    }
    return true;
}

} // namespace hui::ps5
