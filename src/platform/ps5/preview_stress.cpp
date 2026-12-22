// GoldenNote - Test build that previews songs by itself to look for crashes.
// Copyright (C) 2026 GoldenNote contributors
// SPDX-License-Identifier: GPL-3.0-or-later

#include "platform/ps5/preview_stress.hpp"

#if PREVIEW_STRESS
#include "app/context.hpp"
#include "app/song_browser_model.hpp"
#include "app/song_library.hpp"
#include "app/song_video.hpp"
#include "app/thumbs.hpp"
#include "core/save_file.hpp"
#include "karaoke/library.hpp"
#include "ui/components/toast.hpp"
#include "yt/log.hpp"
#include "yt/service.hpp"

#include <atomic>
#include <cstdint>
#include <cstdio>
#include <string>
#include <string_view>

namespace hui::ps5::stress
{
namespace
{
std::atomic<int> hardware_opens{};

// FFmpeg also switches to software before HardwareDecoder::open (unsupported
// profile) and after it (decode failure). Count its decisions, once per line,
// from the current tour only. A missing log must never look like zero failures.
int software_fallbacks()
{
    std::string log;
    if (!save::read_file("/download0/hui/dev/yt.log", &log, 16u << 20))
        return -1;
    auto pos = log.rfind("[ytv] stress: start ");
    if (pos == std::string::npos)
        return -1;
    int count = 0;
    while ((pos = log.find("[ytv] ffmpeg: ", pos)) != std::string::npos)
    {
        const auto end = log.find('\n', pos);
        if (end == std::string::npos)
            return -1;
        if (std::string_view(log).substr(pos, end - pos).find("using software") !=
            std::string_view::npos)
            ++count;
        pos = end + 1;
    }
    return count;
}

constexpr double kLength = 600;
#ifndef PREVIEW_STRESS_PAUSE // tests/preview has no YouTube to spare
#define PREVIEW_STRESS_PAUSE 5
#endif
constexpr double kBetweenVideos = PREVIEW_STRESS_PAUSE;
#ifndef PREVIEW_STRESS_FILE // tests/preview puts it elsewhere
#define PREVIEW_STRESS_FILE "/app0/dev/preview_stress.txt"
#endif
constexpr const char *kSwitchFile = PREVIEW_STRESS_FILE;

enum class Step
{
    resting, // SongPreview opens and plays the preview
    setup,
    song,
    pause,
    finished
};

struct Tour
{
    app::Context *context = nullptr;
    ::karaoke::SongInfo song; // a copy: a scan may replace the library
    yt::DecodeMode saved_mode{};
    Step step = Step::pause;
    double began = -1, step_began = 0, opened = -kBetweenVideos, shown = -1;
    double stay = 0;
    bool seeked = false, hurry = false;
    int previews = 0, pictures = 0, songs = 0;
    std::size_t next = 0;
    std::uint32_t seed = 40; // fixed: two runs take the same way

    double random(double low, double high)
    {
        seed = seed * 1664525u + 1013904223u;
        return low + (high - low) * ((seed >> 8) & 0xffff) / 65535.;
    }
    void enter(Step to, double now)
    {
        step = to;
        step_began = now;
        shown = -1;
        seeked = false;
    }
    void count(double now)
    {
        char text[96];
        const int left = static_cast<int>(began + kLength - now);
        std::snprintf(text, sizeof(text), "%d previews, %d pictures, %d songs, %d:%02d left",
                      previews, pictures, songs, left / 60, left % 60);
        context->toasts.push(ui::StatusKind::info, "Preview test", text);
        yt::log::line("stress: %s", text);
    }
    bool next_song(double now)
    {
        const auto library = context->songs != nullptr ? context->songs->library() : nullptr;
        if (library == nullptr || library->songs().empty())
            return false;
        const auto &all = library->songs();
        for (std::size_t tried = 0; tried < all.size(); ++tried)
        {
            const ::karaoke::SongInfo &candidate = all[next++ % all.size()];
            if (candidate.video_id.empty())
                continue;
            song = candidate;
            // Beside the tiles' own: covers that come in while the video opens.
            if (context->load_covers)
                for (std::size_t i = 0; i < 2; ++i)
                {
                    const auto &other = all[(next * 7 + i) % all.size()];
                    if (!other.video_id.empty())
                        (void)context->thumbs.texture(app::cover_url(other.video_id));
                }
            hurry = random(0, 1) < .2;
            stay = hurry ? random(.6, 2) : random(.5, 4);
            ++previews;
            opened = now;
            enter(Step::resting, now);
            count(now);
            return true;
        }
        return false;
    }
    void after_preview(double now)
    {
        const double choice = random(0, 1);
        if (choice < .3)
        {
            context->service.prepare_video(song.video_id);
            stay = random(.2, 2);
            enter(Step::setup, now);
        }
        else
            enter(Step::pause, now);
    }

    const ::karaoke::SongInfo *run(app::SongVideo &video, double now)
    {
        if (began < 0)
        {
            began = now;
            hardware_opens = 0;
            saved_mode = context->settings.decode_mode;
            const Switches &s = switches();
            yt::log::line("stress: start decoder=%s nocovers=%d frameseek=%d overlap=%d "
                          "oldorder=%d",
                          s.software ? "software" : "hardware", s.no_covers, s.frame_seek,
                          s.overlap, s.old_order);
        }
        // ServiceVideo takes the mode from Settings for both previews and songs.
        if (step != Step::finished && !switches().software)
            context->settings.decode_mode = yt::DecodeMode::hardware;
        const double here = now - step_began;
        switch (step)
        {
        case Step::resting:
            if (video.texture != 0 && shown < 0)
            {
                shown = now;
                ++pictures;
            }
            if (hurry ? here > stay : (shown >= 0 && now - shown > stay) || here > 15)
            {
                after_preview(now);
                break;
            }
            return &song;
        case Step::setup:
            if (here < stay)
                break;
            if (random(0, 1) < .5)
            {
                context->service.cancel_prepare();
                enter(Step::pause, now);
                break;
            }
            ++songs;
            video.open(song.video_id, 0);
            opened = now;
            enter(Step::song, now);
            break;
        case Step::song:
            video.update();
            if (video.texture != 0 && shown < 0)
                shown = now;
            if (shown >= 0 && now - shown > 3 && !seeked)
            {
                seeked = true;
                video.seek(30);
            }
            if ((shown >= 0 && now - shown > 6) || here > 20 ||
                video.state == app::Playback::failed)
            {
                video.close();
                enter(Step::pause, now);
            }
            break;
        case Step::pause:
            if (now - began > kLength)
            {
                count(began + kLength);
                context->settings.decode_mode = saved_mode;
                const int opened_count = hardware_opens.load();
                const int fallbacks = software_fallbacks();
                char text[96];
                if (fallbacks < 0)
                    std::snprintf(text, sizeof(text),
                                  "%d hardware opens, fallback count unavailable", opened_count);
                else
                    std::snprintf(text, sizeof(text), "%d hardware opens, %d software fallbacks",
                                  opened_count, fallbacks);
                yt::log::line("stress: finished %s", text);
                const bool ok = fallbacks == 0 && (switches().software || opened_count > 0);
                context->toasts.push(ok ? ui::StatusKind::success : ui::StatusKind::warning,
                                     "Preview test finished", text);
                enter(Step::finished, now);
            }
            else if (now - opened >= kBetweenVideos)
                (void)next_song(now);
            break;
        case Step::finished:
            break;
        }
        return nullptr;
    }
};

Tour &tour()
{
    static Tour instance;
    return instance;
}
} // namespace

const Switches &switches()
{
    static const Switches read = []
    {
        Switches out;
        std::string words;
        if (save::read_file(kSwitchFile, &words, 256))
        {
            const auto has = [&](const char *word)
            { return words.find(word) != std::string::npos; };
            out.software = has("software") && !has("hardware");
            out.no_covers = has("nocovers");
            out.frame_seek = has("frameseek");
            out.overlap = has("overlap");
            out.old_order = has("oldorder");
        }
        return out;
    }();
    return read;
}

void decoder_opened()
{
    ++hardware_opens;
}

void attach(app::Context &context)
{
    tour().context = &context;
    if (switches().no_covers)
        context.load_covers = false;
}

const ::karaoke::SongInfo *song_to_preview(app::SongVideo &video, double now)
{
    return tour().context != nullptr ? tour().run(video, now) : nullptr;
}
} // namespace hui::ps5::stress
#endif
