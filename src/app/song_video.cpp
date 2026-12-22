// GoldenNote - Adopt a service player and upload its latest picture.
// Copyright (C) 2026 GoldenNote contributors
// SPDX-License-Identifier: GPL-3.0-or-later

#include "app/song_video.hpp"
#include "app/context.hpp"
#include "yt/service.hpp"
#include "yt/player.hpp"
#include "gfx/render_backend.hpp"
#if PREVIEW_STRESS
#include "platform/ps5/preview_stress.hpp"
#endif

namespace hui::app
{
namespace
{
class ServiceVideo final : public SongVideo
{
    Context &c;
    std::unique_ptr<yt::Player> player;
    int repeats = 0;
    bool preview = false;
    yt::VideoTiming timing;
    long long picture = -1, sound = -1;
    bool measuring = false;
#if PREVIEW_STRESS
    double frame_seek = 0;
#endif

    void report()
    {
        if (measuring)
            timing.summary(preview, picture, sound);
        measuring = false;
    }

  public:
    explicit ServiceVideo(Context &context) : c(context)
    {
#if PREVIEW_STRESS
        ps5::stress::attach(context);
#endif
    }
    void open(const std::string &id, double start, int height_cap) override
    {
        if (player)
            close();
        state = Playback::loading;
        repeats = 0;
        preview = height_cap != 0;
        detail.clear();
        clock_s = start;
        buffering = false;
        yt::CodecChoice choice;
        choice.avc = c.settings.codec_avc;
        choice.vp9 = c.settings.codec_vp9;
        choice.av1 = c.settings.codec_av1;
        choice.max_height = height_cap ? height_cap : c.settings.max_height;
        choice.decode = c.settings.decode_mode;
        choice.prefer_highest_resolution = c.settings.prefer_highest_resolution;
#if defined(__PS4__)
        // PS4 decodes in software only and skips AV1 (too slow/heavy for the 192 MiB heap).
        choice.decode = yt::DecodeMode::software;
        choice.av1 = false;
        choice.prefer_highest_resolution = false;
#endif
#if PREVIEW_STRESS
        if (ps5::stress::switches().software)
            choice.decode = yt::DecodeMode::software;
        frame_seek = ps5::stress::switches().frame_seek ? start : 0;
#endif
        c.service.request_video(id, choice, preview, start);
    }
    void close() override
    {
        report();
#if PREVIEW_STRESS
        if (ps5::stress::switches().overlap)
        {
            c.service.request_close_video();
            player.reset();
        }
#endif
        c.service.request_close_video(std::move(player));
        c.textures.clear_video();
        texture = 0;
    }
    void pause(bool on) override
    {
        if (player)
            player->set_paused(on);
    }
    void seek(double media) override
    {
        player->seek(media);
        clock_s = player->clock_s();
        state = Playback::ready;
    }
    void update() override
    {
        if (!player)
        {
            player = c.service.take_player(&timing);
            if (!player)
            {
                // App::update drives the service watchdog even while loading.
                auto view = c.service.video();
                if (view.state == yt::Load::failed)
                {
                    state = Playback::failed;
                    detail = view.error;
                }
                else
                    detail = view.stage;
                return;
            }
#if PREVIEW_STRESS
            if (frame_seek > 0)
                player->seek(frame_seek);
#endif
            clock_s = player->clock_s();
            picture = sound = -1;
            measuring = true;
        }
        player->update();
        auto frame = player->poll_frame();
        if (frame.fresh && (frame.rgba || (frame.y && frame.uv)) && frame.width > 0 &&
            frame.height > 0)
        {
            gfx::VideoPicture pic;
            pic.y = frame.y;
            pic.uv = frame.uv;
            pic.pitch = frame.pitch;
            pic.rgba = frame.rgba;
            pic.width = width = frame.width;
            pic.height = height = frame.height;
            pic.bt709 = frame.bt709;
            pic.full_range = frame.full_range;
            texture = c.textures.set_video(pic);
        }
        if (measuring)
        {
            if (picture < 0 && texture)
                picture = timing.elapsed();
            if (sound < 0 && c.service.audio_started())
                sound = timing.elapsed();
            if (picture >= 0 && sound >= 0)
                report();
        }
        double raw = player->clock_s();
        // buffered_s describes pictures, not audio. Allow one repeated grain.
        repeats = !player->paused() && raw == clock_s ? repeats + 1 : 0;
        buffering = repeats >= 2;
        clock_s = raw;
        state = player->ended() ? Playback::ended : Playback::ready;
        if (!player->error().empty())
        {
            state = Playback::failed;
            detail = player->error();
        }
    }
};
} // namespace
std::unique_ptr<SongVideo> make_song_video(Context &context)
{
    return std::make_unique<ServiceVideo>(context);
}
} // namespace hui::app
