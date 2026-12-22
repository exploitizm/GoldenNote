// GoldenNote - PC window and game loop.
// Copyright (C) 2026 GoldenNote contributors
// SPDX-License-Identifier: GPL-3.0-or-later

#include "audio.hpp"
#include "input.hpp"
#include "app/screens.hpp"
#include "shell.hpp"
#include "app/app.hpp"
#include "app/song_library.hpp"
#include "audio/cues.hpp"
#include "audio/stream_ring.hpp"
#include "core/frame_stats.hpp"
#include "core/save_file.hpp"
#include "core/version.hpp"
#include "gfx/gl_program.hpp"
#include "gfx/renderer.hpp"
#include "ui/fonts.hpp"
#include "ui/glyphs.hpp"
#include "yt/log.hpp"
#include "yt/image.hpp"
#include "yt/service.hpp"
#ifdef PC_TEST
#include "../tests/online/pc_online.hpp"
#include "../tests/pc_selfplay.hpp"
#include "../tests/pc_smoke.hpp"
#include "../tests/pc_controls.hpp"
#if !defined(_WIN32)
#include "../tests/phone/pc_sing.hpp"
#endif
#endif
#include <cstdlib>

namespace
{
using namespace hui;

void set_window_icon(SDL_Window *window)
{
    std::string bytes, error;
    std::vector<std::uint8_t> pixels;
    int w = 0, h = 0;
    if (!save::read_file("assets/branding/icon.png", &bytes) ||
        !yt::decode_image(bytes, &w, &h, &pixels, &error))
        return;
    if (auto *icon = SDL_CreateSurfaceFrom(w, h, SDL_PIXELFORMAT_RGBA32, pixels.data(), w * 4))
    {
        SDL_SetWindowIcon(window, icon);
        SDL_DestroySurface(icon);
    }
}

struct Paths : pc::Folders
{
    std::string online_server;
#ifdef PC_TEST
    pc::OnlineTestConfig online_test;
    pc::SelfPlayConfig selfplay;
#endif
    bool parse(const std::vector<std::string> &arguments)
    {
        static_cast<pc::Folders &>(*this) = pc::default_folders();
        for (std::size_t i = 0; i < arguments.size(); i += 2)
        {
            if (i + 1 == arguments.size() || arguments[i + 1].empty())
                return false;
            if (arguments[i] == "--songs")
            {
                songs = pc::absolute(arguments[i + 1]);
                song_roots = {songs};
            }
            else if (arguments[i] == "--data")
                data = pc::absolute(arguments[i + 1]);
            else if (arguments[i] == "--online-server")
                online_server = arguments[i + 1];
#ifdef PC_TEST
            else if (arguments[i] == "--online-role")
            {
                online_test.active = true;
                online_test.role = arguments[i + 1];
            }
            else if (arguments[i] == "--online-code-file")
                online_test.code_file = pc::absolute(arguments[i + 1]);
            else if (arguments[i] == "--online-report")
                online_test.report_file = pc::absolute(arguments[i + 1]);
            else if (arguments[i] == "--online-singers")
                online_test.singers = std::atoi(arguments[i + 1].c_str());
            else if (arguments[i] == "--online-rounds")
                online_test.rounds = std::atoi(arguments[i + 1].c_str());
            else if (arguments[i] == "--online-ready-file")
                online_test.ready_file = pc::absolute(arguments[i + 1]);
            else if (arguments[i] == "--online-sing-file")
                online_test.sing_file = pc::absolute(arguments[i + 1]);
            else if (arguments[i] == "--online-add-phone")
                online_test.add_phone_in_room = std::atoi(arguments[i + 1].c_str()) != 0;
            else if (arguments[i] == "--online-fail-video-round")
                online_test.fail_video_round = std::atoi(arguments[i + 1].c_str());
            else if (arguments[i] == "--online-scenario")
                online_test.scenario = arguments[i + 1];
            else if (arguments[i] == "--selfplay")
            {
                selfplay.active = true;
                selfplay.scenario = arguments[i + 1];
            }
            else if (arguments[i] == "--selfplay-report")
                selfplay.report_file = pc::absolute(arguments[i + 1]);
            else if (arguments[i] == "--selfplay-mics")
                selfplay.mics = std::atoi(arguments[i + 1].c_str());
            else if (arguments[i] == "--selfplay-stop-mid")
                selfplay.stop_mid_round = std::atoi(arguments[i + 1].c_str()) != 0;
            else if (arguments[i] == "--selfplay-resume")
                selfplay.resume_phase = std::atoi(arguments[i + 1].c_str()) != 0;
#endif
            else
                return false;
        }
#ifdef PC_TEST
        online_test.server_url = online_server;
#endif
        return !songs.empty() && !data.empty();
    }
};

struct Sink final : yt::AudioSink
{
    audio::StreamRing ring{1u << 16};
    std::size_t write(const float *samples, std::size_t frames) override
    {
        return ring.write(samples, frames);
    }
    std::size_t buffered() const override
    {
        return ring.available();
    }
    void drain() override
    {
        ring.drain();
    }
};

struct Fonts
{
    ui::Fonts refs;
    gfx::Font regular, medium, bold, mono, noto_bold, noto_regular, noto_medium;

    bool load(gfx::Renderer &renderer)
    {
        auto face = [](gfx::Font &font, const char *name)
        {
            auto path = std::string("assets/fonts/") + name + ".huifont";
            std::string bytes;
            if (save::read_file(path, &bytes) && font.load(bytes))
                return true;
            sys::log("Cannot load %s", path.c_str());
            return false;
        };
        auto load = [&](gfx::Font &font, const char *name, ui::FontRef &ref)
        {
            if (!face(font, name))
                return false;
            ref.font = &font;
            ref.texture = renderer.create_font_texture(font);
            return ref.texture != 0;
        };
        if (!load(regular, "google-sans-regular", refs.regular) ||
            !load(medium, "google-sans-medium", refs.semibold) ||
            !load(bold, "google-sans-bold", refs.display) ||
            !load(mono, "dejavu-sans-mono", refs.mono))
            return false;
        auto fallback = [&](gfx::Font &primary, gfx::Font &font, const char *name)
        {
            if (face(font, name))
                if (auto texture = ui::upload_fallback_atlas(renderer, font))
                    primary.add_fallback(&font, texture);
        };
        fallback(bold, noto_bold, "noto-sans-bold");
        fallback(regular, noto_regular, "noto-sans-regular");
        fallback(medium, noto_medium, "noto-sans-medium");
        return true;
    }
};

// Backdrops fill the target. Blit only when the drawable needs black bars.
bool present(SDL_Window *window, gfx::Renderer &renderer, gfx::Canvas &canvas)
{
    int w = 0, h = 0;
    if (!SDL_GetWindowSizeInPixels(window, &w, &h))
        return false;
    if (w <= 0 || h <= 0)
        return true;
    int width = std::max(1, std::min(w, h * 16 / 9)), height = std::max(1, std::min(h, w * 9 / 16));
    bool bars = width != w || height != h;
    if (bars && (canvas.width() != width || canvas.height() != height) &&
        !canvas.create(width, height, 1))
        return false;
    glDisable(GL_SCISSOR_TEST);
    glBindFramebuffer(GL_FRAMEBUFFER, 0);
    glClearColor(0, 0, 0, 1);
    glClear(GL_COLOR_BUFFER_BIT);
    if (bars)
    {
        canvas.bind();
        glClear(GL_COLOR_BUFFER_BIT);
    }
    renderer.present(bars ? canvas.framebuffer() : 0, width, height);
    if (bars)
    {
        int x = (w - width) / 2, y = (h - height) / 2;
        glDisable(GL_SCISSOR_TEST);
        glBindFramebuffer(GL_READ_FRAMEBUFFER, canvas.framebuffer());
        glBindFramebuffer(GL_DRAW_FRAMEBUFFER, 0);
        glBlitFramebuffer(0, 0, width, height, x, y, x + width, y + height, GL_COLOR_BUFFER_BIT,
                          GL_NEAREST);
        glBindFramebuffer(GL_FRAMEBUFFER, 0);
    }
#ifdef PC_TEST
    // Optional evidence from this test window only. Never capture the desktop.
    if (const char *dir = SDL_getenv("GN_TEST_FRAMES"); dir && *dir)
    {
        static Uint64 last = 0;
        const auto now = SDL_GetTicks();
        if (now - last >= 200)
        {
            last = now;
            if (auto *image = SDL_CreateSurface(w, h, SDL_PIXELFORMAT_RGBA32))
            {
                glReadPixels(0, 0, w, h, GL_RGBA, GL_UNSIGNED_BYTE, image->pixels);
                SDL_FlipSurface(image, SDL_FLIP_VERTICAL);
                const auto stamp = std::chrono::duration_cast<std::chrono::milliseconds>(
                                       std::chrono::system_clock::now().time_since_epoch())
                                       .count();
                SDL_SaveBMP(image,
                            (std::string(dir) + "/" + std::to_string(stamp) + ".bmp").c_str());
                SDL_DestroySurface(image);
            }
        }
    }
#endif
    return SDL_GL_SwapWindow(window);
}

int run(SDL_Window *window, const Paths &paths)
{
    ui::set_prompts(ui::Prompts::keyboard);
    sys::log("Video %s / %s, audio %s", SDL_GetCurrentVideoDriver(), glGetString(GL_RENDERER),
             SDL_GetCurrentAudioDriver());
    gfx::set_glsl_prefix("#version 450 core\n");
    gfx::Renderer renderer;
    gfx::Canvas canvas;
    Fonts fonts;
    if (!renderer.init())
    {
        pc::fail("The graphics driver could not set up the game's picture. Updating the driver "
                 "often helps. The file yt.log in the game's data folder says more.");
        return 1;
    }
    if (!fonts.load(renderer))
    {
        pc::fail("The game's own files are missing or damaged. The folder \"assets\" must lie "
                 "beside the program: please copy the whole GoldenNote folder again.");
        return 1;
    }
    auto saved = app::App::load_settings(paths.data);
    pc::Controls controls;
    controls.tracker.set_settings({saved.swap_confirm});
    audio::SoundBank bank;
    bank.load("assets/audio/sfx");
    Sink sink;
    audio::Mixer mixer;
    mixer.attach_stream(1, &sink.ring);
    mixer.set_stream_gain(0, 0, 0);
    float gain = Settings::gain(saved.video_volume);
    mixer.set_stream_gain(1, gain, 0);
    pc::Sound sound(mixer);
    if (!sound.start())
    {
        sys::log("Audio output failed: %s", SDL_GetError());
        pc::fail("No sound output was found. Please connect speakers or headphones and start "
                 "the game again.");
        return 1;
    }
    yt::Service service(paths.data + "/auth.json", paths.data, &sink);
    ::karaoke::PosixFileSystem files;
    auto config = app::console_song_library_config(files, paths.data);
    config.roots =
        paths.song_roots.empty() ? std::vector<std::string>{paths.songs} : paths.song_roots;
    config.create_root = paths.songs;
#ifdef PC_TEST
    config.community_folder.clear();
    pc::Smoke smoke;
    std::unique_ptr<pc::OnlineTestDriver> online_driver;
    if (paths.online_test.active)
        online_driver = std::make_unique<pc::OnlineTestDriver>(paths.online_test);
    std::unique_ptr<pc::SelfPlayDriver> selfplay_driver;
    if (paths.selfplay.active)
        selfplay_driver = std::make_unique<pc::SelfPlayDriver>(paths.selfplay);
    saved.song_previews = PreviewMode::off;
#endif
    app::App game(fonts.refs, saved, paths.data, renderer, service, "assets");
    game.set_song_library(std::make_unique<app::SongLibrary>(std::move(config)));
    game.set_mixer(mixer);
    game.set_output_levels(sound.levels);
    game.set_mic(&sound);
    game.set_phone_page("assets/phone");
    std::string version = read_content_version("sce_sys/param.json");
#ifdef GOLDENNOTE_CONTENT_VERSION
    if (version.empty())
        version = GOLDENNOTE_CONTENT_VERSION;
#endif
    game.set_version(version.empty() ? yt::log::build_stamp() : version);
    if (!paths.online_server.empty())
        game.set_online_server(paths.online_server);
#ifdef PC_TEST
    if (online_driver)
    {
        online_driver->setup(game);
    }
    else if (selfplay_driver)
    {
        selfplay_driver->setup(game);
    }
    else
    {
        game.set_online_server("");
        game.set_load_covers(false);
        game.set_song_video(&smoke.video);
        game.song_library().start();
    }
#else
    game.start();
#endif
    auto previous = sys::monotonic_us();
    FrameStats pace;
    auto log_pace = [&]
    {
        char summary[128];
        pace.format(summary, sizeof(summary));
        yt::log::line("pace %s", summary);
        pace.reset();
    };
    while (!game.wants_quit())
    {
        auto now = sys::monotonic_us();
        float dt = std::min(.05f, (now - previous) * 1e-6f);
        pace.add((now - previous) * 1e-3);
        if (pace.count() == 3600)
            log_pace();
        previous = now;
#ifdef PC_TEST
        if (online_driver)
        {
            dt = 0.016f;
            if (!online_driver->step(game, dt))
                break;
        }
        else if (selfplay_driver)
        {
            dt = 0.05f;
            if (!selfplay_driver->step(game, dt, window))
                break;
        }
        else if (!smoke.step(game, dt, window))
            return 1;
#endif
        auto input = controls.poll(window, now,
                                   game.current_screen() == app::kSongBrowserScreen ||
                                       game.current_screen() == app::kPartyScreen,
                                   game.current_screen() == app::kKaraokeScreen);
        if (controls.quit)
            break;
        sound.update(controls.devices_changed, game.settings().mics);
#ifdef PC_TEST
        const auto frame_begin = sys::monotonic_us();
#endif
        game.update(input, dt);
        auto next = game.video_gain();
        auto &settings = game.settings();
        if (next != gain)
        {
            if (next > gain && next == Settings::gain(settings.video_volume))
                sink.drain();
            if (mixer.set_stream_gain(1, next, 0))
                gain = next;
        }
        if (game.take_settings_changed())
        {
            mixer.set_bus_gain(audio::Bus::music, 1);
            mixer.set_bus_gain(audio::Bus::sfx, Settings::gain(settings.sfx_volume));
            mixer.set_bus_gain(audio::Bus::ui, Settings::gain(settings.ui_volume));
            controls.tracker.set_settings({settings.swap_confirm});
        }
        for (auto &cue : game.feedback().cues)
            bank.play(mixer, game.sound_set(), cue);
        if (SDL_GetWindowFlags(window) & (SDL_WINDOW_HIDDEN | SDL_WINDOW_MINIMIZED))
        {
            // The video goes on, and so do its uploads. Without a swap the driver would collect
            // them: more than 1 GB in a few seconds.
            glFinish();
            SDL_Delay(50);
            continue;
        }
        game.compose(renderer);
#ifdef PC_TEST
        if (online_driver)
        {
            const auto frame_us = static_cast<double>(sys::monotonic_us() - frame_begin);
            online_driver->record_frame_us(frame_us,
                                           app::ResultsSnapshots::on(game, app::kKaraokeScreen));
        }
#endif
        if (!present(window, renderer, canvas))
        {
            sys::log("Presentation failed: %s", SDL_GetError());
            return 1;
        }
        // Some compositors and offscreen drivers accept vsync but never block.
#ifdef PC_TEST
        if (!selfplay_driver)
#endif
        {
            auto remaining = 16667 - (sys::monotonic_us() - now);
            if (remaining > 1000)
                SDL_Delay(remaining / 1000);
        }
    }
#ifdef PC_TEST
    if (online_driver)
    {
        game.stop_online();
        online_driver->write_report();
        return (online_driver->finished && !online_driver->failed) ? 0 : 1;
    }
    if (selfplay_driver)
    {
        game.stop_online();
        selfplay_driver->write_report();
        return (selfplay_driver->finished && !selfplay_driver->failed) ? 0 : 1;
    }
    if (!smoke.finished)
        return 1;
#endif
    game.stop_online();
    log_pace();
    yt::log::line("PC closing, video audio mixed=%llu frames, mic restarts=%llu",
                  static_cast<unsigned long long>(sink.ring.total_read()),
                  static_cast<unsigned long long>(game.mic_restarts()));
    return 0;
}
} // namespace

int main(int argc, char **argv)
{
#ifdef PC_TEST
    if (argc == 2 && std::string_view(argv[1]) == "--controls-test")
    {
        const bool passed = SDL_Init(SDL_INIT_GAMEPAD) && hui::pc::test_controls();
        SDL_Quit();
        return passed ? 0 : 1;
    }
#endif
#if defined(PC_TEST) && !defined(_WIN32)
    if (argc == 3 && std::string_view(argv[1]) == "--phone-test" && hui::pc::prepare({}))
        return hui::pc::phone_test(std::atoi(argv[2]));
#endif
    Paths paths;
    if (!paths.parse(hui::pc::arguments(argc, argv)))
    {
        hui::pc::fail("Usage: GoldenNote [--songs folder] [--data folder] [--online-server url]");
        return 2;
    }
    for (auto &dir : {paths.songs, paths.data})
        if (!hui::pc::make_folder(dir))
        {
            hui::pc::fail("This folder can't be made or opened:\n" + dir);
            return 1;
        }
    if (!hui::pc::prepare(paths))
    {
        hui::pc::fail("The folder the game lies in can't be opened.");
        return 1;
    }
    hui::sys::log("Songs: %s\nData: %s", paths.songs.c_str(), paths.data.c_str());
    yt::log::open((paths.data + "/yt.log").c_str());
    yt::log::line("PC start %s", yt::log::build_stamp());
    yt::log::line("folders: data=%s songs=%s", paths.data.c_str(), paths.songs.c_str());
    for (const std::string &root : paths.song_roots)
        yt::log::line("folders: song_root=%s", root.c_str());
    // Let SDL negotiate the device period. Forcing a size leaks thread-local
    // hint data in SDL 3.4.2 on PulseAudio. Our mixer and mic still use 256 frames.
    int result = 1;
    if (SDL_Init(SDL_INIT_VIDEO | SDL_INIT_AUDIO | SDL_INIT_GAMEPAD))
    {
        SDL_GL_SetAttribute(SDL_GL_CONTEXT_MAJOR_VERSION, 4);
        SDL_GL_SetAttribute(SDL_GL_CONTEXT_MINOR_VERSION, 5);
        SDL_GL_SetAttribute(SDL_GL_CONTEXT_PROFILE_MASK, SDL_GL_CONTEXT_PROFILE_CORE);
        const auto size = hui::pc::window_size();
        auto *window = SDL_CreateWindow("GoldenNote", size.x, size.y,
                                        SDL_WINDOW_OPENGL | SDL_WINDOW_RESIZABLE |
                                            SDL_WINDOW_HIGH_PIXEL_DENSITY);
        auto context = window ? SDL_GL_CreateContext(window) : nullptr;
        const char *missing = context ? hui::pc::load_opengl() : nullptr;
        if (context && !missing)
        {
            set_window_icon(window);
            SDL_GL_SetSwapInterval(1);
#ifdef PC_TEST
            if (paths.selfplay.active)
            {
                // Desktop pointer motion over a newly opened window can move menu focus
                // between scripted key presses. Keep actual SDL clicks and key events.
                SDL_SetEventEnabled(SDL_EVENT_MOUSE_MOTION, false);
                SDL_SetWindowSize(window, 768, 432);
                SDL_GL_SetSwapInterval(0);
            }
#endif
            result = run(window, paths);
        }
        else
        {
            hui::sys::log("OpenGL 4.5 window failed: %s", missing ? missing : SDL_GetError());
            hui::pc::fail("The game needs a graphics card and driver with OpenGL 4.5. Please "
                          "install the newest driver from the maker of the graphics card.");
        }
        if (context)
            SDL_GL_DestroyContext(context);
        SDL_DestroyWindow(window);
    }
    else
    {
        hui::sys::log("SDL init failed: %s", SDL_GetError());
        hui::pc::fail(std::string("Window, sound or gamepads could not be started: ") +
                      SDL_GetError());
    }
    SDL_Quit();
    yt::log::close();
    return result;
}
