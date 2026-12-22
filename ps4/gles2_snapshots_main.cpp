// GoldenNote - Host Mesa OpenGL ES 2.0 snapshot harness for ps4/gles2_renderer.cpp.
// Copyright (C) 2026 GoldenNote contributors
// SPDX-License-Identifier: GPL-3.0-or-later

#include "gles2_renderer.hpp"

#include "app/app.hpp"
#include "app/screens.hpp"
#include "app/song_library.hpp"
#include "app/theme.hpp"
#include "core/save_file.hpp"
#include "ui/fonts.hpp"
#include "yt/service.hpp"

#include "crowd_snapshots.hpp"
#include "fake_mic.hpp"
#include "fake_songs.hpp"
#include "karaoke_snapshots.hpp"
#include "results_snapshots.hpp"

#include <EGL/egl.h>
#include <EGL/eglext.h>
#include <GLES2/gl2.h>

#define STB_IMAGE_WRITE_IMPLEMENTATION
#include "third_party/stb/stb_image_write.h"

#include <algorithm>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <string>
#include <thread>
#include <vector>

namespace
{

constexpr int kWidth = 1920;
constexpr int kHeight = 1080;

bool open_gles2_context()
{
    auto get_platform_display = reinterpret_cast<PFNEGLGETPLATFORMDISPLAYEXTPROC>(
        eglGetProcAddress("eglGetPlatformDisplayEXT"));
    EGLDisplay display =
        get_platform_display != nullptr
            ? get_platform_display(EGL_PLATFORM_SURFACELESS_MESA, EGL_DEFAULT_DISPLAY, nullptr)
            : eglGetDisplay(EGL_DEFAULT_DISPLAY);
    EGLint major = 0, minor = 0;
    if (display == EGL_NO_DISPLAY || !eglInitialize(display, &major, &minor) ||
        !eglBindAPI(EGL_OPENGL_ES_API))
        return false;

    const EGLint cfg_attribs[] = {
        EGL_SURFACE_TYPE,
        EGL_PBUFFER_BIT,
        EGL_RENDERABLE_TYPE,
        EGL_OPENGL_ES2_BIT,
        EGL_RED_SIZE,
        8,
        EGL_GREEN_SIZE,
        8,
        EGL_BLUE_SIZE,
        8,
        EGL_ALPHA_SIZE,
        8,
        EGL_NONE,
    };
    EGLConfig cfg = nullptr;
    EGLint n = 0;
    if (!eglChooseConfig(display, cfg_attribs, &cfg, 1, &n) || n <= 0)
        return false;

    const EGLint ctx_attribs[] = {EGL_CONTEXT_CLIENT_VERSION, 2, EGL_NONE};
    EGLContext ctx = eglCreateContext(display, cfg, EGL_NO_CONTEXT, ctx_attribs);
    if (ctx == EGL_NO_CONTEXT)
        return false;

    const EGLint pb_attribs[] = {EGL_WIDTH, 16, EGL_HEIGHT, 16, EGL_NONE};
    EGLSurface surf = eglCreatePbufferSurface(display, cfg, pb_attribs);
    if (surf == EGL_NO_SURFACE)
        return false;

    if (!eglMakeCurrent(display, surf, surf, ctx))
        return false;

    std::printf("GLES2 %s / %s\n", reinterpret_cast<const char *>(glGetString(GL_VERSION)),
                reinterpret_cast<const char *>(glGetString(GL_RENDERER)));
    return true;
}

bool load_font(hui::gfx::TextureHost &textures, const std::string &path, hui::gfx::Font *font,
               hui::ui::FontRef *ref)
{
    std::string data;
    if (!hui::save::read_file(path, &data) || !font->load(data))
    {
        std::fprintf(stderr, "cannot load font %s\n", path.c_str());
        return false;
    }
    ref->font = font;
    ref->texture = textures.create_font_texture(*font);
    return ref->texture != 0;
}

void add_fallback(hui::gfx::TextureHost &textures, const std::string &path, hui::gfx::Font *face,
                  hui::gfx::Font *primary)
{
    std::string data;
    if (!hui::save::read_file(path, &data) || !face->load(data))
        return;
    if (const std::uint32_t tex = hui::ui::upload_fallback_atlas(textures, *face); tex != 0)
        primary->add_fallback(face, tex);
}

bool save_fbo_png(GLuint fbo, const std::string &path)
{
    glBindFramebuffer(GL_FRAMEBUFFER, fbo);
    glPixelStorei(GL_PACK_ALIGNMENT, 1);
    std::vector<std::uint8_t> pixels(static_cast<std::size_t>(kWidth) * kHeight * 4);
    glReadPixels(0, 0, kWidth, kHeight, GL_RGBA, GL_UNSIGNED_BYTE, pixels.data());
    // Flip vertically for PNG.
    const std::size_t stride = static_cast<std::size_t>(kWidth) * 4;
    std::vector<std::uint8_t> row(stride);
    for (int y = 0; y < kHeight / 2; ++y)
    {
        std::uint8_t *top = pixels.data() + static_cast<std::size_t>(y) * stride;
        std::uint8_t *bot = pixels.data() + static_cast<std::size_t>(kHeight - 1 - y) * stride;
        std::copy(top, top + stride, row.data());
        std::copy(bot, bot + stride, top);
        std::copy(row.data(), row.data() + stride, bot);
    }
    return stbi_write_png(path.c_str(), kWidth, kHeight, 4, pixels.data(),
                          static_cast<int>(stride)) != 0;
}

} // namespace

int main(int argc, char **argv)
{
    if (argc < 3)
    {
        std::fprintf(stderr, "usage: %s <assets dir> <output dir>\n", argv[0]);
        return 2;
    }
    const std::string assets = argv[1];
    const std::string out_dir = argv[2];

    if (!open_gles2_context())
    {
        std::fprintf(stderr, "failed to open Mesa OpenGL ES 2.0 context\n");
        return 1;
    }

    hui::ps4::Gles2Renderer renderer;
    if (!renderer.init())
    {
        std::fprintf(stderr, "Gles2Renderer::init() failed on Mesa GLES2\n");
        return 1;
    }

    GLuint target_tex = 0;
    GLuint target_fbo = 0;
    glGenTextures(1, &target_tex);
    glBindTexture(GL_TEXTURE_2D, target_tex);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA, kWidth, kHeight, 0, GL_RGBA, GL_UNSIGNED_BYTE, nullptr);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
    glGenFramebuffers(1, &target_fbo);
    glBindFramebuffer(GL_FRAMEBUFFER, target_fbo);
    glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, target_tex, 0);
    if (glCheckFramebufferStatus(GL_FRAMEBUFFER) != GL_FRAMEBUFFER_COMPLETE)
    {
        std::fprintf(stderr, "target FBO incomplete\n");
        return 1;
    }

    hui::gfx::Font regular, semibold, display_font, mono, noto_b, noto_r, noto_m;
    hui::ui::Fonts fonts;
    if (!load_font(renderer, assets + "/fonts/google-sans-regular.huifont", &regular,
                   &fonts.regular) ||
        !load_font(renderer, assets + "/fonts/google-sans-medium.huifont", &semibold,
                   &fonts.semibold) ||
        !load_font(renderer, assets + "/fonts/google-sans-bold.huifont", &display_font,
                   &fonts.display) ||
        !load_font(renderer, assets + "/fonts/dejavu-sans-mono.huifont", &mono, &fonts.mono))
    {
        return 1;
    }
    add_fallback(renderer, assets + "/fonts/noto-sans-bold.huifont", &noto_b, &display_font);
    add_fallback(renderer, assets + "/fonts/noto-sans-regular.huifont", &noto_r, &regular);
    add_fallback(renderer, assets + "/fonts/noto-sans-medium.huifont", &noto_m, &semibold);

    yt::Service service("/tmp/ps4_gles2_snap_auth.json", "/tmp", nullptr);
    hui::Settings settings;
    hui::app::App game(fonts, settings, "", renderer, service, assets);
    game.set_load_covers(false);

    auto fs = std::make_unique<::karaoke::MemoryFileSystem>();
    hui::host::add_fake_songs(*fs, "/fake");
    fs->add_file("/fake/performance.txt", hui::host::performance_chart());
    hui::app::SongLibraryConfig lib_cfg;
    lib_cfg.fs = fs.get();
    lib_cfg.roots = {"/fake"};
    game.set_song_library(std::make_unique<hui::app::SongLibrary>(lib_cfg));
    game.song_library().start();
    while (!game.song_library().scanned())
    {
        hui::InputFrame in{};
        game.update(in, 0.016f);
    }

    hui::host::FakeMic mic(0, 261.6256);
    game.set_mic(&mic);

    auto capture = [&](hui::app::App &app, const std::string &name)
    {
        app.compose(renderer);
        renderer.present(kWidth, kHeight, target_fbo);
        const std::string path = out_dir + "/" + name + ".png";
        if (!save_fbo_png(target_fbo, path))
        {
            std::fprintf(stderr, "failed writing %s\n", path.c_str());
            std::exit(1);
        }
        std::printf("wrote %s (%zu draws, %zu shapes)\n", path.c_str(), renderer.last_draw_calls(),
                    renderer.last_instances());
        std::fflush(stdout);
    };

    auto settle = [&](int frames = 45)
    {
        for (int i = 0; i < frames; ++i)
        {
            hui::InputFrame in{};
            in.connected = true;
            game.update(in, 0.016f);
        }
    };

    // 1. Home
    game.show(hui::app::kHomeScreen);
    settle();
    capture(game, "01-home");

    // 2. Song browser
    game.show(hui::app::kSongBrowserScreen);
    settle();
    capture(game, "02-songs");

    // 3. Microphones
    game.show(hui::app::kMicrophonesScreen);
    settle();
    capture(game, "10-microphones");

    // Settings > Lyrics timing
    {
        hui::host::FakeRoom room;
        hui::app::App timing_app(fonts, settings, "", renderer, service, assets);
        if (!hui::host::timing_in_settings(timing_app, room, capture))
            return 1;
    }

    // 4. Singing (1 singer solo) & Results (on a fresh App with performance chart)
    {
        ::karaoke::MemoryFileSystem perf_fs;
        perf_fs.add_file("/fake/songs/performance.txt", hui::host::performance_chart());
        hui::app::App perf_app(fonts, settings, "", renderer, service, assets);
        perf_app.set_load_covers(false);
        hui::app::SongLibraryConfig cfg;
        cfg.fs = &perf_fs;
        cfg.roots = {"/fake/songs"};
        perf_app.set_song_library(std::make_unique<hui::app::SongLibrary>(cfg));
        perf_app.song_library().start();
        while (!perf_app.song_library().scanned() || perf_app.song_library().progress().scanning)
        {
            perf_app.update({}, 0.016f);
            std::this_thread::sleep_for(std::chrono::milliseconds(2));
        }
        (void)hui::host::performances(perf_app, perf_fs, renderer,
                                      [&](hui::app::App &app, const std::string &name)
                                      {
                                          if (name == "sing-normal" || name == "sing-mid" ||
                                              name == "results-middle" || name == "results-four" ||
                                              name.find("sing-") == 0)
                                              capture(app, name);
                                      });
    }

    // 5. Singing with 4 singers (solo + duet)
    {
        ::karaoke::MemoryFileSystem crowd_fs;
        hui::host::add_crowd_songs(crowd_fs);
        hui::app::App crowd_app(fonts, settings, "", renderer, service, assets);
        crowd_app.set_load_covers(false);
        hui::app::SongLibraryConfig cfg;
        cfg.fs = &crowd_fs;
        cfg.roots = {"/fake/songs"};
        crowd_app.set_song_library(std::make_unique<hui::app::SongLibrary>(cfg));
        crowd_app.song_library().start();
        while (!crowd_app.song_library().scanned() || crowd_app.song_library().progress().scanning)
        {
            crowd_app.update({}, 0.016f);
            std::this_thread::sleep_for(std::chrono::milliseconds(2));
        }
        (void)hui::host::crowds(crowd_app, renderer,
                                [&](hui::app::App &app, const std::string &name)
                                {
                                    if (name == "crowd-four" || name == "crowd-duet-four" ||
                                        name == "crowd-load-four")
                                        capture(app, name);
                                });
    }

    glDeleteFramebuffers(1, &target_fbo);
    glDeleteTextures(1, &target_tex);
    renderer.release();
    return 0;
}
