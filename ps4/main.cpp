// GoldenNote - PS4 entry point (Piglet GLES2 + OpenOrbis).
// Copyright (C) 2026 GoldenNote contributors
// SPDX-License-Identifier: GPL-3.0-or-later

#include "boot_ps4.hpp"
#include "ca_bundle.hpp"
#include "display_piglet.hpp"
#include "gles2_renderer.hpp"
#include "graphics_plan.hpp"
#include "heap_ps4.hpp"
#include "modules_ps4.hpp"
#if defined(PS4_DIAG)
#include "diag_ps4.hpp"
#endif

#include "app/app.hpp"
#include "audio/cues.hpp"
#include "audio/mixer.hpp"
#include "audio/stream_ring.hpp"
#include "core/frame_stats.hpp"
#include "core/input.hpp"
#include "core/save_file.hpp"
#include "core/settings.hpp"
#include "core/version.hpp"
#include "platform/ps5/audio_out.hpp"
#include "platform/ps5/mic_in.hpp"
#include "platform/ps5/pad.hpp"
#include "platform/ps5/system.hpp"
#include "ui/fonts.hpp"
#include "yt/log.hpp"
#include "yt/service.hpp"

#include <orbis/Net.h>

#include <cstdint>
#include <cstdio>
#include <cstring>
#include <fcntl.h>
#include <string>
#include <unistd.h>

// Satisfy the weak hook referenced by src/platform/ps5/system.cpp so create-fself
// sees no unresolved dynamic symbol.
extern "C" void hui_release_splash(void)
{
}

extern "C" int getentropy(void *buffer, std::size_t length)
{
    if (length > 256)
        return -1;
    const int fd = open("/dev/urandom", O_RDONLY);
    if (fd < 0)
        return -1;
    auto *dst = static_cast<std::uint8_t *>(buffer);
    std::size_t got = 0;
    while (got < length)
    {
        const ssize_t n = read(fd, dst + got, length - got);
        if (n <= 0)
            break;
        got += static_cast<std::size_t>(n);
    }
    close(fd);
    return got == length ? 0 : -1;
}

namespace
{

constexpr const char *kAssets = "/app0/assets";
constexpr const char *kInstallRoot = "/app0";

class RingSink final : public yt::AudioSink
{
  public:
    explicit RingSink(hui::audio::StreamRing &ring) : ring_(ring)
    {
    }
    std::size_t write(const float *stereo, std::size_t frames) override
    {
        return ring_.write(stereo, frames);
    }
    std::size_t buffered() const override
    {
        return ring_.available();
    }
    void drain() override
    {
        ring_.drain();
    }

  private:
    hui::audio::StreamRing &ring_;
};

bool load_font(hui::gfx::TextureHost &textures, const char *name, hui::gfx::Font *font,
               hui::ui::FontRef *ref)
{
    std::string data;
    const std::string path = std::string(kAssets) + "/fonts/" + name;
    if (!hui::save::read_file(path, &data) || !font->load(data))
    {
        hui::sys::log("[PS4] font %s failed: %s", name, font->error().c_str());
        return false;
    }
    ref->font = font;
    ref->texture = textures.create_font_texture(*font);
    return ref->texture != 0;
}

void add_fallback_face(hui::gfx::TextureHost &textures, const char *name, hui::gfx::Font *face,
                       hui::gfx::Font *primary)
{
    std::string data;
    const std::string path = std::string(kAssets) + "/fonts/" + name;
    if (!hui::save::read_file(path, &data) || !face->load(data))
    {
        hui::sys::log("[PS4] fallback font %s skipped: %s", name, face->error().c_str());
        return;
    }
    const std::uint32_t texture = hui::ui::upload_fallback_atlas(textures, *face);
    if (texture != 0)
        primary->add_fallback(face, texture);
}

} // namespace

int main()
{
    using namespace hui;
    namespace boot = ps4::boot;
    boot::start();
    ps4::modules::load_system();
    if (ps4::heap_capacity_bytes() == 0)
        boot::fail("no memory for the game");
    (void)boot::memory("at the start");

    // From here on a crash leaves a record in the same file.
    yt::log::open(boot::log_path());
    const yt::log::ThreadRole frame_role("frame");
    boot::check_console();
    ps4::modules::list_loaded();

    boot::step("sceNetInit");
    if (const int error = sceNetInit(); error >= 0)
        boot::step_ok();
    else
        boot::step_failed(ps4::system_error(error).text);

    // Initialize libcurl global state once on the main thread before any worker starts.
    ps4::init_curl_once();

    const std::string data_root = boot::data_root();
    const Settings saved = app::App::load_settings(data_root);

    ps4::DisplayPiglet display;
    if (!display.open(1920, 1080))
        boot::fail(display.last_error().c_str());

    boot::step("compiling the shaders");
    const std::int64_t shaders_from = sys::monotonic_us();
    ps4::Gles2Renderer renderer;
    if (!renderer.init(ps4::boot::shader_skip_path()))
        boot::fail("the shaders don't compile, or the renderer can't start");
    char shaders[96];
    std::snprintf(shaders, sizeof(shaders), "%.0f ms (backdrop=%s, blur=%s)",
                  static_cast<double>(sys::monotonic_us() - shaders_from) / 1e3,
                  renderer.has_backdrop() ? "on" : "off", renderer.has_blur() ? "on" : "off");
    boot::step_ok(shaders);

    boot::step("loading the fonts");
    gfx::Font regular;
    gfx::Font semibold;
    gfx::Font display_font;
    gfx::Font mono;
    ui::Fonts fonts;
    if (!load_font(renderer, "google-sans-regular.huifont", &regular, &fonts.regular) ||
        !load_font(renderer, "google-sans-medium.huifont", &semibold, &fonts.semibold) ||
        !load_font(renderer, "google-sans-bold.huifont", &display_font, &fonts.display) ||
        !load_font(renderer, "dejavu-sans-mono.huifont", &mono, &fonts.mono))
    {
        boot::fail("its fonts are missing. Install the package again");
    }

    gfx::Font noto_bold;
    gfx::Font noto_regular;
    gfx::Font noto_medium;
    add_fallback_face(renderer, "noto-sans-bold.huifont", &noto_bold, &display_font);
    add_fallback_face(renderer, "noto-sans-regular.huifont", &noto_regular, &regular);
    add_fallback_face(renderer, "noto-sans-medium.huifont", &noto_medium, &semibold);

    boot::step_ok();
    (void)boot::memory("with shaders and fonts");

    boot::step("opening the controller");
    ps5::Pad pad;
    if (pad.open())
        boot::step_ok();
    else
        boot::step_failed("the game goes on without it");
    InputTracker tracker;

    audio::Mixer mixer;
    audio::StreamRing video_ring(1u << 16);
    mixer.attach_stream(1, &video_ring);
    mixer.set_stream_gain(0, 0.0f, 0.0f);
    float video_gain = Settings::gain(saved.video_volume);
    mixer.set_stream_gain(1, video_gain, 0.0f);
    ps5::AudioOut audio_out;
    boot::step("opening the sound");
    if (audio_out.start(mixer))
        boot::step_ok();
    else
        boot::step_failed("the game goes on without it");
    boot::step("opening the microphone");
    static ps5::MicIn mic;
    mic.start();
    boot::step_ok("its own lines say how it went");
    boot::check_timed_wait();
#if defined(PS4_DIAG)
    ps4::run_diagnostics(display, renderer, fonts, pad, audio_out, data_root.c_str(),
                         boot::log_path());
    pad.close();
    audio_out.stop();
    mic.stop();
    renderer.release();
    display.close();
    yt::log::close();
    sys::quit();
#endif
    audio::SoundBank sounds;
    const auto bank = sounds.load(std::string(kAssets) + "/audio/sfx");
    sys::log("[PS4] sounds files=%d rejected=%d", bank.files, bank.rejected);

    RingSink sink(video_ring);
    yt::Service service(data_root + "/auth.json", kInstallRoot, &sink);
    app::App application(fonts, saved, data_root, renderer, service, kAssets);
    std::string version;
#ifdef GOLDENNOTE_CONTENT_VERSION
    version = GOLDENNOTE_CONTENT_VERSION;
#endif
    application.set_version(version.empty() ? (std::string("PS4  ") + yt::log::build_stamp())
                                            : version);
    application.set_mixer(mixer);
    application.set_output_levels(audio_out.levels);
    application.set_mic(&mic);
    application.set_phone_page("/app0/assets/phone");
    boot::step("starting the game");
    application.start();
    boot::step_ok();

    std::uint64_t frames = 0;
    FrameStats stats;
    PadSample samples[64];
    std::int64_t last_frame_start = sys::monotonic_us();
    bool splash_hidden = false;

    for (;;)
    {
        const std::int64_t now = sys::monotonic_us();
        float dt = frames == 0 ? 1.0f / 60.0f : static_cast<float>(now - last_frame_start) / 1e6f;
        last_frame_start = now;
        if (dt > 0.05f)
            dt = 0.05f;

        const std::size_t count = pad.read(samples);
        const InputFrame input = tracker.update(std::span<const PadSample>(samples, count),
                                                static_cast<std::uint64_t>(now));

        application.update(input, dt);
        const float gain = application.video_gain();
        if (gain != video_gain)
        {
            if (gain > video_gain && gain == Settings::gain(application.settings().video_volume))
                video_ring.drain();
            if (mixer.set_stream_gain(1, gain, 0.0f))
                video_gain = gain;
        }
        if (application.take_settings_changed())
        {
            const Settings &settings = application.settings();
            mixer.set_bus_gain(audio::Bus::music, 1.0f);
            mixer.set_bus_gain(audio::Bus::sfx, Settings::gain(settings.sfx_volume));
            mixer.set_bus_gain(audio::Bus::ui, Settings::gain(settings.ui_volume));
            InputSettings input_settings = tracker.settings();
            input_settings.swap_confirm = settings.swap_confirm;
            tracker.set_settings(input_settings);
        }

        const ui::Feedback &feedback = application.feedback();
        for (const audio::CueEvent &event : feedback.cues)
            sounds.play(mixer, application.sound_set(), event);
        const Settings &settings = application.settings();
        if (settings.haptics && feedback.rumble_strength > 0.0f)
            pad.rumble(feedback.rumble_strength, feedback.rumble_seconds);
        pad.tick(dt);
        if (settings.light_bar)
        {
            const gfx::Color accent = application.accent();
            pad.set_light_bar(static_cast<std::uint8_t>(accent.r * 255.0f),
                              static_cast<std::uint8_t>(accent.g * 255.0f),
                              static_cast<std::uint8_t>(accent.b * 255.0f));
        }

        application.compose(renderer);
        renderer.present(display.width(), display.height());
        display.swap();
        if (!splash_hidden)
        {
            splash_hidden = true;
            boot::say("the game's first picture is out, OpenGL error 0x%x",
                      static_cast<unsigned>(glGetError()));
            sys::hide_splash_screen();
        }

        ++frames;
        const std::int64_t after = sys::monotonic_us();
        const float frame_ms = static_cast<float>(after - now) / 1000.0f;
        stats.add(static_cast<double>(frame_ms));

        if (frames % 60 == 0 && application.wants_quit())
        {
            sys::log("[PS4] closing on user request");
            application.flush_settings();
            pad.close();
            application.stop_online();
            application.stop_phones();
            audio_out.stop();
            mic.stop();
            renderer.release();
            display.close();
            sys::quit();
        }
        if (stats.count() == 600)
        {
            char summary[160];
            stats.format(summary, sizeof(summary));
            sys::log("[PS4] %s draws=%zu shapes=%zu", summary, renderer.last_draw_calls(),
                     renderer.last_instances());
            stats.reset();
        }
    }
}
