// youtube-tv - Headless host renderer: runs the app's screens on the PC and
// writes PNG files, so the layout can be reviewed without a console.
// Copyright (C) 2026 BlackBearReloaded
// SPDX-License-Identifier: GPL-3.0-or-later
//
// usage: hui_snapshots <assets dir> <output dir> [screen id|all] [width height]
//
// The app runs with injected fixture data: no network, no player. The service
// is never started. The song library reads made-up charts from memory
// (host/fake_songs.cpp), never a folder on the PC; the song browser is pictured
// again with an empty library and during a first scan. The microphone is a
// steady made-up tone (host/fake_mic.hpp); Home and the microphone view are
// pictured again with it muted and missing. YT_SNAPSHOT_BENCH=1 also times the
// browser over 10 000 generated songs.

#include "app/app.hpp"
#include "party_snapshots.hpp"
#include "app/screens.hpp"
#include "app/song_library.hpp"
#include "app/theme.hpp"
#include "audio/mixer.hpp"
#include "core/save_file.hpp"
#include "core/version.hpp"
#include "yt/update.hpp"
#include "gfx/gl_program.hpp"
#include "gfx/renderer.hpp"
#include "ui/fonts.hpp"
#include "yt/service.hpp"

#include "fake_mic.hpp"
#include "karaoke_snapshots.hpp"
#include "song_setup_snapshots.hpp"
#include "calibration_snapshots.hpp"
#include "microphone_snapshots.hpp"
#include "crowd_snapshots.hpp"
#include "game_snapshots.hpp"
#include "modifier_snapshots.hpp"
#include "championship_snapshots.hpp"
#include "championship_3d1_snapshots.hpp"
#include "cooperative_snapshots.hpp"
#include "online_snapshots.hpp"
#include "fake_songs.hpp"

#include <EGL/egl.h>
#include <EGL/eglext.h>
#include <GL/glcorearb.h>

#define STB_IMAGE_WRITE_IMPLEMENTATION
#include "third_party/stb/stb_image_write.h"

#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <functional>
#include <memory>
#include <string>
#include <thread>
#include <vector>

namespace
{

constexpr int kFrameWidth = 1920;
constexpr int kFrameHeight = 1080;

bool open_context()
{
    auto get_platform_display = reinterpret_cast<PFNEGLGETPLATFORMDISPLAYEXTPROC>(
        eglGetProcAddress("eglGetPlatformDisplayEXT"));
    EGLDisplay display =
        get_platform_display != nullptr
            ? get_platform_display(EGL_PLATFORM_SURFACELESS_MESA, EGL_DEFAULT_DISPLAY, nullptr)
            : eglGetDisplay(EGL_DEFAULT_DISPLAY);
    EGLint major = 0;
    EGLint minor = 0;
    if (display == EGL_NO_DISPLAY || !eglInitialize(display, &major, &minor) ||
        !eglBindAPI(EGL_OPENGL_API))
        return false;
    const EGLint context_attributes[] = {EGL_CONTEXT_MAJOR_VERSION,
                                         4,
                                         EGL_CONTEXT_MINOR_VERSION,
                                         5,
                                         EGL_CONTEXT_OPENGL_PROFILE_MASK,
                                         EGL_CONTEXT_OPENGL_CORE_PROFILE_BIT,
                                         EGL_NONE};
    EGLContext context =
        eglCreateContext(display, EGL_NO_CONFIG_KHR, EGL_NO_CONTEXT, context_attributes);
    return context != EGL_NO_CONTEXT &&
           eglMakeCurrent(display, EGL_NO_SURFACE, EGL_NO_SURFACE, context);
}

bool load_font(hui::gfx::Renderer &renderer, const std::string &path, hui::gfx::Font *font,
               hui::ui::FontRef *ref)
{
    std::string data;
    if (!hui::save::read_file(path, &data) || !font->load(data))
    {
        std::fprintf(stderr, "cannot load font %s\n", path.c_str());
        return false;
    }
    ref->font = font;
    ref->texture = renderer.create_font_texture(*font);
    return true;
}

// The console's fallback wiring (src/main.cpp): a missing face is reported
// and skipped, and those letters draw as '?'.
void add_fallback_face(hui::gfx::Renderer &renderer, const std::string &path, hui::gfx::Font *face,
                       hui::gfx::Font *primary)
{
    std::string data;
    if (!hui::save::read_file(path, &data) || !face->load(data))
    {
        std::fprintf(stderr, "cannot load fallback font %s\n", path.c_str());
        return;
    }
    const std::uint32_t texture = hui::ui::upload_fallback_atlas(renderer, *face);
    if (texture != 0)
        primary->add_fallback(face, texture);
}

// Made-up songs in Greek, Russian and Ukrainian among Latin ones, for one grid
// that shows the Noto Sans fallback letters next to Google Sans; the first
// Greek title is long enough to end in an ellipsis on its tile.
void add_script_songs(karaoke::MemoryFileSystem &fs, const std::string &root)
{
    struct Song
    {
        const char *title;
        const char *artist;
        const char *language;
    };
    const Song songs[] = {
        {"Midnight Arcade", "Lumen Drive", "English"},
        {"Paper Moon Parade", "Ivy & The Satellites", "English"},
        {"Süß und salzig", "Die Neonfalter", "German"},
        {"Αστέρια πάνω από το λιμάνι τη νύχτα", "Η Ορχήστρα της Αποβάθρας", "Greek"},
        {"Ελιά και θάλασσα", "Λευκά Πανιά", "Greek"},
        {"Ночной город", "Белые Окна", "Russian"},
        {"Єдиний шлях додому", "Ґудзики", "Ukrainian"},
        {"Їжак і ґава", "Сонячний Ґанок", "Ukrainian"},
    };
    fs.add_directory(root);
    int number = 90100;
    for (const Song &song : songs)
    {
        const std::string text =
            std::string("#TITLE:") + song.title + "\n#ARTIST:" + song.artist +
            "\n#LANGUAGE:" + song.language + "\n#BPM:240\n#GAP:1000\n#VIDEO:v=PKfake" +
            std::to_string(number++) + "\n: 0 4 60 La\n: 4 4 62  la\n- 10\n: 12 4 64 lo\nE\n";
        fs.add_file(
            karaoke::join_path(root, std::string(song.artist) + " - " + song.title + "/song.txt"),
            text);
    }
}

// A synthetic player so the song preview can be pictured on the PC (there is no
// decoding host build). It draws colour bars.
class PreviewPlayer final : public yt::Player
{
  public:
    void set_decode_mode(yt::DecodeMode mode) override
    {
        // The preview has no decoder; the switch is accepted and ignored.
        (void)mode;
    }

    bool open(const std::string &video_url, const std::string &audio_url,
              yt::AudioSink *sink) override
    {
        (void)audio_url;
        (void)sink;
        open_ = !video_url.empty();
        clock_ = 0.0;
        return open_;
    }
    void close() override
    {
        open_ = false;
    }
    bool running() const override
    {
        return open_;
    }
    double duration_s() const override
    {
        return 1548.0;
    }
    std::string quality_label() const override
    {
        return "Preview (PC)";
    }
    void update() override
    {
        if (open_ && !paused_)
            clock_ += 1.0 / 60.0;
        // The bars shift slightly every frame, like a real decoder would.
        if (open_)
            paint();
    }
    yt::VideoFrameView poll_frame() override
    {
        yt::VideoFrameView view;
        if (!open_)
            return view;
        view.rgba = pixels_.data();
        view.width = width_;
        view.height = height_;
        view.pts = clock_;
        view.fresh = fresh_;
        fresh_ = false;
        return view;
    }
    double clock_s() const override
    {
        return clock_;
    }
    void seek(double seconds) override
    {
        clock_ = seconds;
    }
    void set_paused(bool paused) override
    {
        paused_ = paused;
    }
    bool paused() const override
    {
        return paused_;
    }
    void set_playback_rate(double rate) override
    {
        rate_ = rate;
    }
    double playback_rate() const override
    {
        return rate_;
    }
    double buffered_s() const override
    {
        return 12.0;
    }
    bool ended() const override
    {
        return clock_ >= duration_s();
    }
    const std::string &error() const override
    {
        return error_;
    }

  private:
    void paint()
    {
        static const std::uint8_t bars[8][3] = {{255, 255, 255}, {255, 255, 0}, {0, 255, 255},
                                                {0, 255, 0},     {255, 0, 255}, {255, 0, 0},
                                                {0, 0, 255},     {16, 16, 16}};
        for (int y = 0; y < height_; ++y)
        {
            for (int x = 0; x < width_; ++x)
            {
                const int bar = x * 8 / width_;
                std::uint8_t *pixel =
                    pixels_.data() + (static_cast<std::size_t>(y) * width_ + x) * 4;
                const float shade = 0.55f + 0.45f * (1.0f - static_cast<float>(y) / height_);
                pixel[0] = static_cast<std::uint8_t>(bars[bar][0] * shade);
                pixel[1] = static_cast<std::uint8_t>(bars[bar][1] * shade);
                pixel[2] = static_cast<std::uint8_t>(bars[bar][2] * shade);
                pixel[3] = 255;
            }
        }
        fresh_ = true;
    }

    bool open_ = true; // injected ready: the screen shows the preview at once
    bool paused_ = false;
    bool fresh_ = true;
    double clock_ = 0.0;
    int width_ = 1280;
    int height_ = 720;
    std::vector<std::uint8_t> pixels_ =
        std::vector<std::uint8_t>(static_cast<std::size_t>(1280 * 720 * 4), 0);
    std::string error_;
    double rate_ = 1.0;
};

// A song library over a memory tree: no cache file on the PC, no folder created there.
std::unique_ptr<hui::app::SongLibrary> memory_library(karaoke::FileSystem &fs, bool cache)
{
    hui::app::SongLibraryConfig config;
    config.fs = &fs;
    config.roots = {"/fake/songs"};
    config.create_root = "/fake/songs";
    if (cache)
    {
        config.cache_path = "/fake/library.cache";
        config.played_path = "/fake/played.txt";
    }
    return std::make_unique<hui::app::SongLibrary>(std::move(config));
}

// Waits (bounded) until `done`, letting the library hand its result to the frame side.
bool wait_for(hui::app::SongLibrary &songs, const std::function<bool()> &done)
{
    for (int i = 0; i < 20000; ++i)
    {
        songs.update();
        if (done())
            return true;
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }
    std::fprintf(stderr, "song library: gave up waiting\n");
    return false;
}

double ms_since(std::chrono::steady_clock::time_point start)
{
    return std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start)
        .count();
}

// The song browser over 10 000 generated songs: the time of one update + draw-list
// recording per frame while the focus moves, and of the frames that change the query.
void bench_large_library(hui::app::App &app, hui::host::FakeSongVideo &video)
{
    hui::app::SongLibrary &songs = app.song_library();
    const float dt = 1.0f / 60.0f;
    hui::InputFrame idle;
    idle.connected = true;
    app.show(hui::app::kSongBrowserScreen);
    for (int i = 0; i < 30; ++i)
    {
        app.update(idle, dt);
        app.rehearse();
    }
    const auto frame = [&](const hui::InputFrame &in)
    {
        const auto start = std::chrono::steady_clock::now();
        app.update(in, dt);
        app.rehearse();
        return ms_since(start);
    };
    // Hold the same tile and backdrop time for both draw-list measurements.
    const auto measure = [&]
    {
        auto start = std::chrono::steady_clock::now();
        for (int i = 0; i < 1000; ++i)
        {
            app.update(idle, 0);
            app.rehearse();
        }
        return ms_since(start) / 1000;
    };
    measure(); // warm the font and draw-list caches
    const double before = measure();
    app.update(idle, 1);
    video.state = hui::app::Playback::ready;
    video.texture = 1;
    video.width = 640;
    video.height = 360;
    app.update(idle, dt);
    app.update(idle, .5f);
    const double after = measure();
    std::fprintf(stderr,
                 "bench: stationary browser, 1000 frames each, without %.4f ms, preview %.4f ms "
                 "(gain %.3f)\n",
                 before, after, app.video_gain());
    app.show(hui::app::kHomeScreen);
    video.texture = 0;
    app.show(hui::app::kSongBrowserScreen);
    double total = 0.0;
    double worst = 0.0;
    int frames = 0;
    for (int i = 0; i < 600; ++i)
    {
        hui::InputFrame in = idle;
        if (i % 6 == 0)
            in.nav = i % 240 < 120 ? hui::Direction::down : hui::Direction::up;
        else if (i % 6 == 3)
            in.nav = hui::Direction::right;
        const double ms = frame(in);
        total += ms;
        worst = std::max(worst, ms);
        ++frames;
    }
    // Into the bar, then each pill: a frame that runs a query.
    for (int i = 0; i < 40; ++i)
    {
        hui::InputFrame up = idle;
        up.nav = hui::Direction::up;
        frame(up);
    }
    const auto press = [&](hui::Action action)
    {
        hui::InputFrame in = idle;
        in.pressed = hui::action_bit(action);
        in.held = in.pressed;
        return frame(in);
    };
    const auto move = [&](hui::Direction direction)
    {
        hui::InputFrame in = idle;
        in.nav = direction;
        frame(in);
        frame(idle);
    };
    move(hui::Direction::right);
    press(hui::Action::confirm);
    const double language = press(hui::Action::confirm);
    press(hui::Action::back);
    move(hui::Direction::right);
    const double sort = press(hui::Action::confirm);
    const double surprise = press(hui::Action::west);
    std::fprintf(stderr,
                 "bench: %zu songs, -O2 host build: update+draw avg %.3f ms, worst %.3f ms over "
                 "%d frames; query frames: language %.3f ms, sort %.3f ms, surprise %.3f ms\n",
                 songs.library()->songs().size(), total / frames, worst, frames, language, sort,
                 surprise);
}

} // namespace

int main(int argc, char **argv)
{
    if (argc < 3)
    {
        std::fprintf(stderr, "usage: %s <assets dir> <output dir> [screen id|all] [width height]\n",
                     argv[0]);
        return 2;
    }
    const std::string assets = argv[1];
    const std::string output = argv[2];
    const std::string only = argc > 3 && std::string(argv[3]) != "all" ? argv[3] : "";
    const int width = argc > 5 ? std::atoi(argv[4]) : kFrameWidth;
    const int height = argc > 5 ? std::atoi(argv[5]) : kFrameHeight;

    if (!open_context())
    {
        std::fprintf(stderr, "no surfaceless EGL OpenGL 4.5 context\n");
        return 1;
    }
    std::fprintf(stderr, "GL %s / %s\n", reinterpret_cast<const char *>(glGetString(GL_VERSION)),
                 reinterpret_cast<const char *>(glGetString(GL_RENDERER)));
    hui::gfx::set_glsl_prefix("#version 450 core\n");

    hui::gfx::Renderer renderer;
    hui::gfx::Font regular;
    hui::gfx::Font semibold;
    hui::gfx::Font display;
    hui::gfx::Font mono;
    hui::ui::Fonts fonts;
    if (!renderer.init() ||
        !load_font(renderer, assets + "/fonts/google-sans-regular.huifont", &regular,
                   &fonts.regular) ||
        !load_font(renderer, assets + "/fonts/google-sans-medium.huifont", &semibold,
                   &fonts.semibold) ||
        !load_font(renderer, assets + "/fonts/google-sans-bold.huifont", &display,
                   &fonts.display) ||
        !load_font(renderer, assets + "/fonts/dejavu-sans-mono.huifont", &mono, &fonts.mono))
        return 1;
    // Same order as on the console: bold and regular take the free font slots.
    hui::gfx::Font noto_bold;
    hui::gfx::Font noto_regular;
    hui::gfx::Font noto_medium;
    add_fallback_face(renderer, assets + "/fonts/noto-sans-bold.huifont", &noto_bold, &display);
    add_fallback_face(renderer, assets + "/fonts/noto-sans-regular.huifont", &noto_regular,
                      &regular);
    add_fallback_face(renderer, assets + "/fonts/noto-sans-medium.huifont", &noto_medium,
                      &semibold);

    const std::string data_root = output + "/.data";
    hui::save::ensure_directory(output);
    hui::save::ensure_directory(data_root);
    std::remove((data_root + "/settings.bin").c_str());

    // The mixer is a sink for the decoded audio; nothing starts an audio
    // thread on the PC, so the ring just collects whatever a player writes.
    hui::audio::Mixer mixer;
    hui::audio::StreamRing ring(1u << 14);
    mixer.attach_stream(1, &ring);

    yt::Service service(data_root + "/auth.json", assets, nullptr);
    yt::update::set_current_version(hui::read_content_version(assets + "/../sce_sys/param.json"));
    yt::LoginView login;
    login.state = yt::Load::loading;
    login.user_code = "JZC-NSJ-SJHY";
    login.verification_url = "https://www.google.com/device";
    service.inject_login(login);
    // YT_SNAPSHOT_SIGNED_IN: the screens as an account sees them (Settings
    // shows "Signed in").
    if (std::getenv("YT_SNAPSHOT_SIGNED_IN") != nullptr)
        service.inject_signed_in(true);

    GLuint framebuffer = 0;
    GLuint color = 0;
    glGenFramebuffers(1, &framebuffer);
    glGenRenderbuffers(1, &color);
    glBindRenderbuffer(GL_RENDERBUFFER, color);
    glRenderbufferStorage(GL_RENDERBUFFER, GL_RGBA8, width, height);
    glBindFramebuffer(GL_FRAMEBUFFER, framebuffer);
    glFramebufferRenderbuffer(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_RENDERBUFFER, color);
    if (glCheckFramebufferStatus(GL_FRAMEBUFFER) != GL_FRAMEBUFFER_COMPLETE)
        return 1;

    std::vector<unsigned char> pixels(static_cast<std::size_t>(width) * height * 4);
    stbi_flip_vertically_on_write(1);
    bool ok = true;
    std::size_t pictures = 0;
    hui::host::FakeSongVideo tour_video;
    const auto make_app = [&]()
    {
        auto app = std::make_unique<hui::app::App>(fonts, hui::app::App::load_settings(data_root),
                                                   data_root, renderer, service, assets);
        app->set_version("host");
        // Snapshots never connect to the real room server.
        app->set_online_server("");
        // Song covers would come from YouTube's thumbnail server: the snapshot run
        // stays off the network and shows the generated placeholders.
        app->set_load_covers(false);
        app->set_song_video(&tour_video);
        return app;
    };
    const auto save_picture = [&](hui::app::App &app, const std::string &name)
    {
        glBindFramebuffer(GL_FRAMEBUFFER, framebuffer);
        glClearColor(0, 0, 0, 1);
        glClear(GL_COLOR_BUFFER_BIT);
        app.compose(renderer);
        renderer.present(framebuffer, width, height);
        glBindFramebuffer(GL_FRAMEBUFFER, framebuffer);
        glReadPixels(0, 0, width, height, GL_RGBA, GL_UNSIGNED_BYTE, pixels.data());
        for (std::size_t i = 3; i < pixels.size(); i += 4)
            pixels[i] = 255;
        const std::string path = output + "/" + name + ".png";
        ok = stbi_write_png(path.c_str(), width, height, 4, pixels.data(), width * 4) != 0 && ok;
        std::fprintf(stderr, "wrote %s: %zu shapes, %zu draw calls\n", path.c_str(),
                     renderer.last_instances(), renderer.last_draw_calls());
        ++pictures;
    };
    // first_only stops after the tour's opening picture.
    const auto run_tour = [&](hui::app::App &app, const std::string &screen, bool first_only)
    {
        app.begin_tour(screen);
        for (int frame = 0; frame < 20000 && !app.tour_finished(); ++frame)
        {
            const hui::InputFrame input = app.tour_step(1.0f / 60.0f);
            app.update(input, 1.0f / 60.0f);
            if (app.tour_capture().empty())
            {
                // Frames without a picture still record their draw lists, so lazy
                // text layout and thumbnail lookups stay on the frame's budget.
                app.rehearse();
                continue;
            }
            save_picture(app, app.tour_capture());
            app.tour_capture_done();
            if (first_only)
                break;
        }
        for (const std::string &line : app.tour_report())
            std::fprintf(stderr, "%s\n", line.c_str());
    };

    // The main tour: every screen, over the made-up song library (with two songs played,
    // for the Recently played sort, and three charts the scan skips).
    {
        hui::host::HeldFileSystem fs(static_cast<std::size_t>(-1));
        hui::host::add_fake_songs(fs.memory, "/fake/songs");
        fs.unreadable_folder = "/fake/songs/Locked";
        fs.memory.add_directory(fs.unreadable_folder);
        hui::host::FakeMic mic(0);
        std::unique_ptr<hui::app::App> app = make_app();
        app->set_mic(&mic);
        app->set_song_library(memory_library(fs, true));
        hui::app::SongLibrary &songs = app->song_library();
        songs.start();
        ok = wait_for(songs, [&] { return songs.scanned() && !songs.progress().scanning; }) && ok;
        songs.mark_played(songs.library()->songs()[2].id, 1000);
        songs.mark_played(songs.library()->songs()[5].id, 2000);
        if (only.empty() || only == "songs")
        {
            app->show(hui::app::kSongBrowserScreen);
            app->update({}, .016f);
            app->update({}, 1.f);
            ok &= tour_video.opened;
            tour_video.state = hui::app::Playback::ready;
            tour_video.width = 480;
            tour_video.height = 360;
            std::vector<unsigned char> rgba(480 * 360 * 4, 255);
            app->update({}, .016f);
            app->update({}, .25f);
            for (int pattern = 0; pattern < 3; ++pattern)
            {
                for (int y = 0; y < 360; ++y)
                    for (int x = 0; x < 480; ++x)
                    {
                        auto *pixel = &rgba[(480 * y + x) * 4];
                        int stripe = ((x + y) / 14 ^ (x - y + 360) / 16) % 3;
                        for (int channel = 0; channel < 3; ++channel)
                            pixel[channel] = pattern == 0   ? 255 - channel * y / 9
                                             : pattern == 1 ? (stripe == channel ? 20 : 255)
                                                            : (x + y) / 30 + channel * 10;
                    }
                tour_video.texture = renderer.create_texture(480, 360, rgba.data());
                if (pattern == 0)
                {
                    save_picture(*app, "preview-mid-fade");
                    app->update({}, .25f);
                }
                save_picture(*app, pattern == 0   ? "preview-bright"
                                   : pattern == 1 ? "preview-busy"
                                                  : "preview-dark");
                renderer.release_texture(tour_video.texture);
                tour_video.texture = 0;
            }
            hui::InputFrame keyboard;
            keyboard.desktop = true;
            keyboard.connected = true;
            keyboard.edits = "Né";
            hui::ui::set_prompts(hui::ui::Prompts::keyboard);
            app->update(keyboard, .016f);
            keyboard.edits = "\1";
            app->update(keyboard, .016f);
            save_picture(*app, "desktop-search");
            keyboard.edits = "\b";
            keyboard.pressed = hui::action_bit(hui::Action::confirm);
            app->update(keyboard, .016f);
            auto click = [&](float x, float y)
            {
                app->rehearse();
                hui::InputFrame mouse;
                mouse.desktop = true;
                mouse.connected = true;
                mouse.pointer = {x, y, false, true};
                app->update(mouse, .016f);
            };
            for (int i = 0; i < 40; ++i)
                app->update({.desktop = true}, .016f);
            click(135, 260);
            ok &= songs.favourites().size() == 1 &&
                  app->current_screen() == hui::app::kSongBrowserScreen;
            click(940, 110);
            click(130, 300); // Outside the panel, over the first cover.
            ok &= app->current_screen() == hui::app::kSongBrowserScreen;
            click(1250, 272);
            app->update({.desktop = true}, .016f);
            save_picture(*app, "desktop-filters");
            hui::InputFrame back;
            back.desktop = true;
            back.pressed = hui::action_bit(hui::Action::back);
            app->update(back, .016f);
            for (int i = 0; i < 40; ++i)
                app->update({.desktop = true}, .016f);
            save_picture(*app, "desktop-favourites");
            click(230, 320);
            ok &= app->current_screen() == hui::app::kSongSetupScreen;
            app->update({.desktop = true}, .016f);
            save_picture(*app, "desktop-setup");
            click(135, 250);
            ok &= songs.favourites().empty();
            app->update(back, .016f);
            app->update({.desktop = true}, .016f);
            save_picture(*app, "desktop-empty-favourites");
            click(940, 110);
            click(1250, 272);
            app->update(back, .016f);
            ok &= app->current_screen() == hui::app::kSongBrowserScreen;
            hui::ui::set_prompts(hui::ui::Prompts::playstation);
            app->show(hui::app::kHomeScreen);
        }
        if (only.empty() || only == "party")
            ok &= hui::app::PartySnapshots::first_frame(*app);
        run_tour(*app, only, false);
        if (only.empty() || only == "party")
            ok &= hui::app::PartySnapshots::render(*app, save_picture, tour_video);
        if (only.empty() || only == "songs")
        {
            // Publish just before the keyboard opens. The real adapter must
            // retire the unclaimed player without advancing its audio clock.
            app->show(hui::app::kHomeScreen);
            app->set_song_video(nullptr);
            app->update({}, 4.f);
            app->show(hui::app::kSongBrowserScreen);
            app->update({}, .016f);
            app->update({}, 1.f);
            ok &= service.video().state == yt::Load::loading;
            yt::VideoView ready;
            ready.state = yt::Load::ready;
            service.inject_video(ready, std::make_unique<PreviewPlayer>());
            hui::InputFrame keyboard;
            keyboard.pressed = hui::action_bit(hui::Action::north);
            app->update(keyboard, .016f);
            ok &= !service.take_player() &&
                  app->video_gain() == hui::Settings::gain(app->settings().video_volume);
        }
    }
    if (only.empty() || only == "calibration")
    {
        hui::host::FakeRoom room;
        auto app = make_app();
        ok = hui::host::calibrate(*app, room, save_picture) && ok;
    }
    if (only.empty() || only == "microphones")
    {
        karaoke::MemoryFileSystem fs;
        fs.add_file("/fake/songs/pc.txt", "#TITLE:Blue Lanterns\n#ARTIST:Paper Harbor\n#BPM:120\n"
                                          "#VIDEO:v=PKfake91001\n#P1:Luna\n#P2:Sol\nP1\n"
                                          ": 0 8 9 Light\nP2\n: 0 8 5 Glow\nE\n");
        auto app = make_app(), other = make_app();
        other->set_song_library(memory_library(fs, false));
        auto &songs = other->song_library();
        songs.start();
        ok = wait_for(songs, [&] { return songs.scanned() && !songs.progress().scanning; }) && ok;
        hui::ui::set_prompts(hui::ui::Prompts::keyboard);
        ok = hui::host::microphones(*app, *other, save_picture) && ok;
        hui::ui::set_prompts(hui::ui::Prompts::playstation);
    }
    if (only.empty() || only == "setup")
    {
        karaoke::MemoryFileSystem fs;
        fs.add_directory("/fake/songs");
        const char *titles[] = {"After Midnight", "Blue Lanterns",
                                "Chasing Every Last Reflection Across the Water Until Morning",
                                "Ночной поезд"};
        for (int i = 0; i < 4; ++i)
        {
            std::string chart =
                std::string("#TITLE:") + titles[i] +
                "\n#ARTIST:Paper Harbor\n#LANGUAGE:" + (i == 3 ? "Russian" : "English") +
                "\n#YEAR:2026\n#START:2\n#ALLKARAOKE_DURATION:203\n#BPM:120\n#VIDEO:v=PKfake9100" +
                std::to_string(i) + "\n";
            if (i == 1)
                chart += "#P1:Luna\n#P2:Sol\nP1\n";
            chart += ": 0 8 9 Lights\n";
            if (i == 1)
                chart += "P2\n: 0 8 13 Glow\n";
            fs.add_file("/fake/songs/" + std::to_string(i) + ".txt", chart + "E\n");
        }
        auto app = make_app();
        app->set_song_library(memory_library(fs, false));
        auto &songs = app->song_library();
        songs.start();
        ok = wait_for(songs, [&] { return songs.scanned() && !songs.progress().scanning; }) && ok;
        ok = hui::app::SetupSnapshots::run(*app, fs, save_picture, wait_for) && ok;
    }
    if (only.empty() || only == "karaoke")
    {
        karaoke::MemoryFileSystem fs;
        fs.add_directory("/fake/songs");
        fs.add_file("/fake/songs/signal.txt", hui::host::performance_chart());
        auto app = make_app();
        app->set_song_library(memory_library(fs, false));
        auto &songs = app->song_library();
        songs.start();
        ok = wait_for(songs, [&] { return songs.scanned() && !songs.progress().scanning; }) && ok;
        ok = hui::host::performances(*app, fs, renderer, save_picture) && ok;
    }
    if (only.empty() || only == "karaoke")
    {
        karaoke::MemoryFileSystem fs;
        fs.add_file("/fake/songs/rest.txt",
                    "#TITLE:Moonrise\n#ARTIST:Sea\n#BPM:120\n#GAP:12000\n#VIDEO:v=PKfake91001\n: 0 "
                    "8 3 Shine\n- 8\n: 120 8 4 Again\nE\n");
        hui::host::FakeSongVideo video;
        auto app = make_app();
        app->set_song_video(&video);
        app->set_song_library(memory_library(fs, false));
        auto &songs = app->song_library();
        songs.start();
        ok = wait_for(songs, [&] { return songs.scanned() && !songs.progress().scanning; }) && ok;
        app->show(hui::app::kSongBrowserScreen);
        hui::InputFrame in;
        in.connected = true;
        in.pressed = hui::action_bit(hui::Action::confirm);
        app->update(in, .016f);
        app->update(in, .016f);
        video.state = hui::app::Playback::ready;
        for (auto [t, name] : {std::pair{.5, "intro"}, {9.5, "countdown"}, {16., "instrumental"}})
        {
            video.clock_s = t;
            app->update({}, .016f);
            app->update({}, .016f);
            save_picture(*app, name);
        }
    }
    if (only.empty() || only == "crowd")
    {
        karaoke::MemoryFileSystem fs;
        hui::host::add_crowd_songs(fs);
        auto app = make_app();
        app->set_song_library(memory_library(fs, false));
        auto &songs = app->song_library();
        songs.start();
        ok = wait_for(songs, [&] { return songs.scanned() && !songs.progress().scanning; }) && ok;
        ok = hui::host::crowds(*app, renderer, save_picture) && ok;
    }
    if (only.empty() || only == "games")
    {
        karaoke::MemoryFileSystem fs;
        hui::host::add_game_songs(fs);
        auto app = make_app();
        app->set_song_library(memory_library(fs, false));
        auto &songs = app->song_library();
        songs.start();
        ok = wait_for(songs, [&] { return songs.scanned() && !songs.progress().scanning; }) && ok;
        ok = hui::host::games(*app, renderer, save_picture) && ok;
    }
    if (only.empty() || only == "karaoke")
    {
        karaoke::MemoryFileSystem fs;
        fs.add_file("/fake/songs/records.txt", R"(#TITLE:Blue Lanterns
#ARTIST:Paper Harbor
#BPM:120
#VIDEO:v=PKfake91001
#P1:Luna
#P2:Sol
P1
: 0 8 9 Light
- 8
: 8 8 9 up
- 16
: 16 8 9 the
- 24
: 24 8 9 sky
P2
: 0 8 13 Glow
E
)");
        int best = 0;
        for (int run = 0; run < 2; ++run)
        {
            auto app = make_app();
            app->set_song_library(memory_library(fs, false));
            auto &songs = app->song_library();
            songs.start();
            ok = wait_for(songs, [&] { return songs.scanned() && !songs.progress().scanning; }) &&
                 ok;
            ok = hui::app::ResultsSnapshots::records(*app, fs, save_picture, best) && ok;
            ok &= best > 0;
        }
    }
    if (only.empty() || only == "songs")
    {
        // Distinguish an empty folder from a failed listing.
        for (bool unreadable : {false, true})
        {
            hui::host::HeldFileSystem fs(static_cast<std::size_t>(-1));
            if (unreadable)
                fs.unreadable_folder = "/fake/songs";
            std::unique_ptr<hui::app::App> app = make_app();
            app->set_song_library(memory_library(fs, false));
            hui::app::SongLibrary &songs = app->song_library();
            songs.start();
            ok = wait_for(songs, [&] { return songs.scanned() && !songs.progress().scanning; }) &&
                 ok;
            app->set_tour_label(unreadable ? "unreadable" : "empty");
            run_tour(*app, "songs", unreadable);
        }
        // Greek, Russian and Ukrainian titles in one grid with Latin ones.
        {
            hui::host::HeldFileSystem fs(static_cast<std::size_t>(-1));
            add_script_songs(fs.memory, "/fake/songs");
            std::unique_ptr<hui::app::App> app = make_app();
            app->set_song_library(memory_library(fs, false));
            hui::app::SongLibrary &songs = app->song_library();
            songs.start();
            ok = wait_for(songs, [&] { return songs.scanned() && !songs.progress().scanning; }) &&
                 ok;
            app->set_tour_label("scripts");
            run_tour(*app, "songs", true);
        }
        // The first scan without a cache, held after 40 of 120 charts.
        {
            hui::host::HeldFileSystem fs(40);
            hui::host::add_generated_songs(fs.memory, "/fake/songs", 120);
            std::unique_ptr<hui::app::App> app = make_app();
            app->set_song_library(memory_library(fs, false));
            hui::app::SongLibrary &songs = app->song_library();
            songs.start();
            ok = wait_for(songs, [&] { return fs.holding(); }) && ok;
            app->set_tour_label("scanning");
            run_tour(*app, "songs", false);
            fs.open(); // lets the scan end, so the app can stop its worker
        }
    }
    // Home and the microphones with the mic muted and with none.
    for (const bool muted : {true, false})
    {
        const std::string suffix = muted ? "mic-muted" : "mic-none";
        hui::host::HeldFileSystem fs(static_cast<std::size_t>(-1));
        hui::host::FakeMic mic(muted ? 4 : 1);
        std::unique_ptr<hui::app::App> app = make_app();
        app->set_song_library(memory_library(fs, false));
        app->set_mic(&mic);
        const auto step = [&](hui::Direction nav, int frames)
        {
            hui::InputFrame input;
            input.connected = true;
            input.nav = nav;
            for (int i = 0; i < frames; ++i)
            {
                app->update(input, 1.0f / 60.0f);
                input.nav = hui::Direction::none;
            }
        };
        if (only.empty() || only == "home")
        {
            step(hui::Direction::none, 90);
            save_picture(*app, "01-home-" + suffix);
        }
        if (only.empty() || only == "microphones")
        {
            app->show(hui::app::kMicrophonesScreen);
            step(hui::Direction::none, 60);
            save_picture(*app, "10-microphones-" + suffix);
        }
    }
    if ((only.empty() || only == "settings") && !service.signed_in())
    {
        // Exercise actions separately from the shared console tour, which must
        // never change real settings or sign anyone out.
        using namespace hui;
        host::HeldFileSystem fs(static_cast<std::size_t>(-1));
        host::add_fake_songs(fs.memory, "/fake/songs");
        host::FakeMic mic(0);
        auto app = make_app();
        app->set_mic(&mic);
        app->set_song_library(memory_library(fs, false));
        auto &songs = app->song_library();
        songs.start();
        ok &= wait_for(songs, [&] { return songs.scanned() && !songs.progress().scanning; });
        auto step = [&](Direction nav, uint32_t pressed = 0)
        {
            InputFrame input;
            input.connected = true;
            input.nav = nav;
            input.pressed = pressed;
            app->update(input, .016f);
        };
        auto down = [&] { step(Direction::down); };
        auto back = [&] { step(Direction::none, action_bit(Action::back)); };
        auto confirm = [&] { step(Direction::none, action_bit(Action::confirm)); };
        auto choose = [&](Direction change = Direction::none)
        {
            step(Direction::right);
            step(change);
            confirm();
            back();
        };
        auto open = [&]
        {
            app->show(hui::app::kHomeScreen);
            app->show(hui::app::kSettingsScreen);
        };
        open();
        auto scans = songs.scans_done();
        choose();
        ok &= wait_for(songs,
                       [&] { return songs.scans_done() > scans && !songs.progress().scanning; });
        down();
        choose(); // close skipped charts
        back();   // leave options
        down();
        choose(Direction::down);
        const auto &settings = app->settings();
        ok &= settings.song_previews == PreviewMode::muted;
        down();
        choose(Direction::down);
        ok &= !settings.community_songs;
        choose(Direction::up);
        ok &= settings.community_songs;
        down();
        choose(Direction::down);
        ok &= !settings.automatic_song_updates;
        down();
        choose(); // rescan personal songs
        down();
        confirm(); // microphones
        back();
        down();
        confirm(); // lyrics timing
        step(Direction::left);
        ok &= settings.lyrics_ms == -10 && settings.lyrics_set;
        step(Direction::none, action_bit(Action::west));
        ok &= settings.lyrics_ms == 0 && !settings.lyrics_set;
        back();
        down();
        choose(Direction::up); // note names: Song's and yours -> Song's notes
        ok &= settings.note_names == NoteNames::song;
        down();
        choose(Direction::down); // show others' singing: On -> Off
        ok &= !settings.show_others;
        choose(Direction::up);
        ok &= settings.show_others;
        down();
        choose(Direction::up); // online rooms on
        ok &= settings.online_enabled;
        choose(Direction::down); // online rooms off again
        ok &= !settings.online_enabled;
        down();
        choose(Direction::down);
        ok &= !settings.countdowns;
        choose(Direction::up);
        ok &= settings.countdowns;
        down();
        choose(Direction::up);
        ok &= settings.ui_volume == 4;
        down();
        choose(Direction::down);
        ok &= settings.swap_confirm;
        down();
        choose(Direction::down);
        ok &= !settings.haptics;
        down();
        choose();
        ok &= !settings.codec_avc;
        down();
        choose(Direction::up);
        ok &= settings.max_height == 720;
        down();
        choose(Direction::down);
        ok &= settings.decode_mode == yt::DecodeMode::auto_detect;
        down();
        choose(Direction::up);
        ok &= settings.prefer_highest_resolution;
        down();
        down();
        choose(); // back up while signed out
        down();
        choose(); // sign out while signed out
        down();
        down(); // scroll About
        step(Direction::up);
        open();
        for (int i = 0; i < 14; ++i)
            down();
        // Capture the Settings list mid-movement while the scroll spring is in flight.
        for (int i = 0; i < 4; ++i)
            step(Direction::none);
        save_picture(*app, "03-settings-mid-scroll");
        open();
        for (int i = 0; i < 18; ++i)
            down();
        step(Direction::right);
        confirm(); // injected login screen, swapped buttons
        for (int i = 0; i < 240; ++i)
            step(Direction::none);
        save_picture(*app, "login-swapped");
        back();
        host::FakeRoom room;
        auto timing = make_app();
        ok = host::timing_in_settings(*timing, room, save_picture) && ok;
    }
    if (only.empty() || only == "online")
    {
        hui::host::run_online_snapshots(make_app, save_picture, renderer);
    }
    if (only.empty() || only == "modifiers" || only == "phase3b")
    {
        hui::host::HeldFileSystem fs(static_cast<std::size_t>(-1));
        hui::host::add_game_songs(fs.memory);
        std::unique_ptr<hui::app::App> app = make_app();
        app->set_song_library(memory_library(fs, false));
        hui::app::SongLibrary &songs = app->song_library();
        songs.start();
        ok = wait_for(songs, [&] { return songs.scanned() && !songs.progress().scanning; }) && ok;
        const char *clips_env = std::getenv("PHASE3B_CLIPS_DIR");
        ok = hui::host::run_phase3b_snapshots(*app, renderer, save_picture,
                                              clips_env ? std::string(clips_env) : std::string()) &&
             ok;
    }
    if (only.empty() || only == "cooperative" || only == "phase3c")
    {
        hui::host::HeldFileSystem fs(static_cast<std::size_t>(-1));
        hui::host::add_game_songs(fs.memory);
        std::unique_ptr<hui::app::App> app = make_app();
        app->set_song_library(memory_library(fs, false));
        hui::app::SongLibrary &songs = app->song_library();
        songs.start();
        ok = wait_for(songs, [&] { return songs.scanned() && !songs.progress().scanning; }) && ok;
        const char *clips_env = std::getenv("PHASE3C_CLIPS_DIR");
        ok = hui::host::run_phase3c_snapshots(*app, renderer, save_picture,
                                              clips_env ? std::string(clips_env) : std::string()) &&
             ok;
    }
    if (only.empty() || only == "championships" || only == "phase3d")
    {
        hui::host::HeldFileSystem fs(static_cast<std::size_t>(-1));
        hui::host::add_game_songs(fs.memory);
        std::unique_ptr<hui::app::App> app = make_app();
        app->set_song_library(memory_library(fs, false));
        hui::app::SongLibrary &songs = app->song_library();
        songs.start();
        ok = wait_for(songs, [&] { return songs.scanned() && !songs.progress().scanning; }) && ok;
        const char *clips_env = std::getenv("PHASE3D_CLIPS_DIR");
        ok = hui::host::run_phase3d_snapshots(*app, renderer, save_picture,
                                              clips_env ? std::string(clips_env) : std::string()) &&
             ok;
    }
    if (only == "phase3d1")
    {
        hui::host::HeldFileSystem fs(static_cast<std::size_t>(-1));
        hui::host::add_game_songs(fs.memory);
        std::unique_ptr<hui::app::App> app = make_app();
        app->set_song_library(memory_library(fs, false));
        hui::app::SongLibrary &songs = app->song_library();
        songs.start();
        ok = wait_for(songs, [&] { return songs.scanned() && !songs.progress().scanning; }) && ok;
        const char *clips_env = std::getenv("PHASE3D1_CLIPS_DIR");
        ok =
            hui::host::run_phase3d1_snapshots(*app, renderer, save_picture,
                                              clips_env ? std::string(clips_env) : std::string()) &&
            ok;
    }
    if (std::getenv("YT_SNAPSHOT_BENCH") != nullptr)
    {
        hui::host::HeldFileSystem fs(static_cast<std::size_t>(-1));
        hui::host::add_generated_songs(fs.memory, "/fake/songs", 10000);
        std::unique_ptr<hui::app::App> app = make_app();
        app->set_song_library(memory_library(fs, false));
        hui::app::SongLibrary &songs = app->song_library();
        const auto start = std::chrono::steady_clock::now();
        songs.start();
        ok = wait_for(songs, [&] { return songs.scanned() && !songs.progress().scanning; }) && ok;
        std::fprintf(stderr, "bench: first scan of %zu charts (memory) %.0f ms\n",
                     songs.library()->songs().size(), ms_since(start));
        bench_large_library(*app, tour_video);
    }
    if (pictures == 0)
    {
        std::fprintf(stderr, "no pictures: unknown screen id '%s'?\n", only.c_str());
        return 1;
    }
    return ok ? 0 : 1;
}
