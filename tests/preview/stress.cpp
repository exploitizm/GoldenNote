// GoldenNote - Drive song previews, setup and songs against a local video host.
// Copyright (C) 2026 GoldenNote contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// The player, service, preview policy and cover loader are the game's own; only
// the textures, the speaker and YouTube's answer are stand-ins. server.py hosts
// the videos and starts this. Build and run:
//
//   python3 tests/preview/server.py "$(tests/preview/build.sh address)" 500
//
// The system's FFmpeg and OpenSSL are not instrumented, so ThreadSanitizer is
// blind to two threads inside one of their contexts. Every call that needs a
// context to itself goes through Use below, which counts overlaps itself and
// touches plain memory per context, so that ThreadSanitizer also reports uses
// that no lock or join puts in order.

#include "app/context.hpp"
#include "app/song_video.hpp"
#include "app/thumbs.hpp"
#include "audio/stream_ring.hpp"
#include "karaoke/library.hpp"
#include "ui/components/toast.hpp"
#include "yt/http.hpp"
#include "yt/log.hpp"
#include "yt/service.hpp"
#ifdef HAS_CURL_AVIO
#include "platform/ps5/curl_avio.hpp"
#endif

#if PREVIEW_STRESS
#include "app/song_library.hpp"
#include "karaoke/file_system.hpp"
#endif

#include <curl/curl.h>
#include <pthread.h>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <fstream>
#include <random>
#include <sstream>
#include <string>
#include <thread>

extern "C"
{
#include <libavcodec/avcodec.h>
#include <libavformat/avformat.h>
    int __real_av_read_frame(AVFormatContext *, AVPacket *);
    int __real_avformat_seek_file(AVFormatContext *, int, int64_t, int64_t, int64_t, int);
    void __real_avformat_close_input(AVFormatContext **);
    int __real_avcodec_send_packet(AVCodecContext *, const AVPacket *);
    int __real_avcodec_receive_frame(AVCodecContext *, AVFrame *);
    void __real_avcodec_flush_buffers(AVCodecContext *);
}

namespace
{
std::atomic<int> overlaps{0};
std::atomic<int> failures{0};

struct Slot
{
    std::atomic<const void *> context{nullptr};
    std::atomic<int> inside{0};
    long uses = 0; // plain on purpose, see the top
};
// One per address ever used as a context, never freed: far more than a run needs.
constexpr std::size_t kSlots = 1u << 16;
Slot slots[kSlots];

Slot &slot_of(const void *context)
{
    for (std::size_t i = reinterpret_cast<std::uintptr_t>(context) >> 5;; ++i)
    {
        Slot &slot = slots[i % kSlots];
        const void *owner = slot.context.load(std::memory_order_relaxed);
        if (owner == context)
            return slot;
        if (owner == nullptr &&
            slot.context.compare_exchange_strong(owner, context, std::memory_order_relaxed))
            return slot;
    }
}

struct Use
{
    Slot &slot;
    Use(const void *context, const char *what) : slot(slot_of(context))
    {
        if (slot.inside.fetch_add(1, std::memory_order_relaxed) != 0)
        {
            if (++overlaps <= 5)
                std::fprintf(stderr, "stress: two threads in one context (%s)\n", what);
        }
        slot.uses = slot.uses + 1;
    }
    ~Use()
    {
        slot.inside.fetch_sub(1, std::memory_order_relaxed);
    }
};
} // namespace

extern "C"
{
    int __wrap_av_read_frame(AVFormatContext *format, AVPacket *packet)
    {
        Use use(format, "av_read_frame");
        return __real_av_read_frame(format, packet);
    }
    int __wrap_avformat_seek_file(AVFormatContext *format, int stream, int64_t low, int64_t at,
                                  int64_t high, int flags)
    {
        Use use(format, "avformat_seek_file");
        return __real_avformat_seek_file(format, stream, low, at, high, flags);
    }
    void __wrap_avformat_close_input(AVFormatContext **format)
    {
        if (format != nullptr && *format != nullptr)
        {
            Use use(*format, "avformat_close_input");
            __real_avformat_close_input(format);
            return;
        }
        __real_avformat_close_input(format);
    }
    int __wrap_avcodec_send_packet(AVCodecContext *codec, const AVPacket *packet)
    {
        Use use(codec, "avcodec_send_packet");
        return __real_avcodec_send_packet(codec, packet);
    }
    int __wrap_avcodec_receive_frame(AVCodecContext *codec, AVFrame *frame)
    {
        Use use(codec, "avcodec_receive_frame");
        return __real_avcodec_receive_frame(codec, frame);
    }
    void __wrap_avcodec_flush_buffers(AVCodecContext *codec)
    {
        Use use(codec, "avcodec_flush_buffers");
        __real_avcodec_flush_buffers(codec);
    }
}

namespace
{
std::string base, answer, certificate;

std::size_t append(char *data, std::size_t size, std::size_t count, void *body)
{
    static_cast<std::string *>(body)->append(data, size * count);
    return size * count;
}
} // namespace

// Covers come over TLS from the local host, YouTube's answers from memory.
namespace yt::http
{
Response perform(const Request &request)
{
    Response response;
    if (!request.url.starts_with(base))
    {
        const bool player = request.url.find("/player") != std::string::npos;
        std::this_thread::sleep_for(std::chrono::milliseconds(player ? 5 : 1));
        response.status = player ? 200 : 404;
        if (player)
            response.body = answer;
        return response;
    }
    CURL *handle = curl_easy_init();
    curl_easy_setopt(handle, CURLOPT_URL, request.url.c_str());
    curl_easy_setopt(handle, CURLOPT_CAINFO, certificate.c_str());
    curl_easy_setopt(handle, CURLOPT_NOSIGNAL, 1L);
    curl_easy_setopt(handle, CURLOPT_TIMEOUT, 15L);
    curl_easy_setopt(handle, CURLOPT_WRITEFUNCTION, append);
    curl_easy_setopt(handle, CURLOPT_WRITEDATA, &response.body);
    if (curl_easy_perform(handle) != CURLE_OK)
        response.error = "cover";
    curl_easy_getinfo(handle, CURLINFO_RESPONSE_CODE, &response.status);
    curl_easy_cleanup(handle);
    return response;
}
} // namespace yt::http

namespace
{
using namespace hui;
using Clock = std::chrono::steady_clock;
using std::chrono::milliseconds;

struct Textures final : gfx::TextureHost
{
    int covers = 0;
    unsigned pixels = 0;
    std::uint32_t create_font_texture(const gfx::Font &) override
    {
        return 0;
    }
    std::uint32_t create_texture(int, int, const std::uint8_t *) override
    {
        return static_cast<std::uint32_t>(++covers);
    }
    void update_texture(std::uint32_t, int, int, const std::uint8_t *) override
    {
    }
    void release_texture(std::uint32_t) override
    {
    }
    std::uint32_t set_video(const gfx::VideoPicture &picture) override
    {
        // Read the whole picture, as an upload does.
        const std::uint8_t *bytes = picture.rgba ? picture.rgba : picture.y;
        const int stride = picture.rgba ? picture.width * 4 : picture.pitch;
        for (int i = 0; i < stride * picture.height; i += 61)
            pixels += bytes[i];
        return 1;
    }
    void clear_video() override
    {
    }
};

struct Sink final : yt::AudioSink
{
    audio::StreamRing ring;
    std::size_t write(const float *stereo, std::size_t frames) override
    {
        return ring.write(stereo, frames);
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

struct Speaker
{
    Sink &sink;
    std::atomic<bool> quit{false};
    std::thread thread;
    explicit Speaker(Sink &output) : sink(output), thread([this] { run(); })
    {
    }
    ~Speaker()
    {
        quit = true;
        thread.join();
    }
    void run()
    {
        float grain[512 * 2];
        while (!quit)
        {
            sink.ring.read(grain, 512);
            std::this_thread::sleep_for(std::chrono::microseconds(10667));
        }
    }
};

struct Run
{
    app::Context &c;
    app::SongVideo &video;
    std::mt19937 random;
    karaoke::SongInfo song;
    long long worst_close_us = 0;
    int pictures = 0, abandoned = 0, songs = 0;

    int pick(int below)
    {
        return static_cast<int>(random() % static_cast<unsigned>(below));
    }
    void frame(bool browsing)
    {
        c.preview.advance(.004);
        if (browsing)
            c.preview.update(video, &song, PreviewMode::on);
        else
            video.update();
        c.thumbs.pump();
        std::this_thread::sleep_for(milliseconds(4));
    }
    template <typename Call> void timed_close(Call &&call)
    {
        const auto begin = Clock::now();
        call();
        worst_close_us = std::max<long long>(
            worst_close_us,
            std::chrono::duration_cast<std::chrono::microseconds>(Clock::now() - begin).count());
    }
    // Frames until the picture is there, or `limit_ms` passed.
    bool watch(bool browsing, int limit_ms)
    {
        const auto end = Clock::now() + milliseconds(limit_ms);
        while (Clock::now() < end)
        {
            frame(browsing);
            if (video.state == app::Playback::failed)
            {
                std::fprintf(stderr, "stress: video failed: %s\n", video.detail.c_str());
                ++failures;
                return false;
            }
            if (video.texture != 0)
                return true;
        }
        return false;
    }
    void preview(int index)
    {
        song.id = song.video_id = "stress" + std::to_string(index);
        song.preview_start_s = 2. + pick(50);
        for (int i = 0; i < 3; ++i)
            c.thumbs.texture(base + "/cover/" + std::to_string(index * 3 + i));
        frame(true);
        c.preview.advance(4); // the rest and the pause between requests
        if (pick(6) == 0)
        {
            // Moved on before the picture: any step of opening can be cut.
            watch(true, pick(120));
            ++abandoned;
        }
        else
        {
            if (watch(true, 15000))
                ++pictures;
            else
            {
                std::fprintf(stderr, "stress: preview %d showed no picture\n", index);
                ++failures;
            }
            for (int i = pick(30); i > 0; --i)
                frame(true);
        }
        timed_close([&] { c.preview.stop(video); });
    }
    void perform()
    {
        ++songs;
        video.open(song.video_id, 0, 0);
        if (!watch(false, 15000))
            ++failures;
        for (int i = pick(20); i > 0; --i)
            frame(false);
        if (video.state == app::Playback::ready && pick(2) == 0)
            video.seek(5 + pick(40));
        for (int i = pick(20); i > 0; --i)
            frame(false);
        timed_close([&] { video.close(); });
    }
};
} // namespace

int main(int argc, char **argv)
{
    if (argc != 7)
        return 2;
    base = argv[1];
    std::stringstream text;
    text << std::ifstream(argv[2]).rdbuf();
    answer = text.str();
    certificate = argv[3];
#ifdef HAS_CURL_AVIO
    yt::curl_avio_set_ca_file_for_test(certificate.c_str());
#endif
    yt::log::open(argv[4]);
    const int count = std::atoi(argv[5]);
    curl_global_init(CURL_GLOBAL_DEFAULT);

    Sink sink;
    Speaker speaker(sink);
    Textures textures;
    ui::Fonts fonts{};
    Settings settings{};
    ui::ToastStack toasts;
    app::Nav nav;
    yt::Service service("missing", "", &sink);
    app::ThumbCache thumbs(textures);
    app::Context context{fonts, settings, false, thumbs, textures, service, toasts, nav};
    auto video = app::make_song_video(context);
    service.start();

    Run run{context, *video, std::mt19937(std::atoi(argv[6])), {}};
#if PREVIEW_STRESS
    // `count` seconds of the console's tour, which needs a library to walk through.
    karaoke::MemoryFileSystem files;
    // Where a preview starts decides whether its first read waits for the host.
    // The first three are the ones that crashed on the console.
    int number = 0;
    for (const char *start : {"55", "69", "38.5", "7.3", "12.9", "21.4", "26.6", "33.1", "41.7",
                              "44.2", "47.8", "51.9"})
    {
        const std::string n = std::to_string(number++);
        files.add_file("/songs/" + n + ".txt", "#TITLE:Song " + n +
                                                   "\n#ARTIST:Test\n#VIDEO:v=stress0000" + n +
                                                   "\n#BPM:240\n#GAP:0\n#PREVIEWSTART:" + start +
                                                   "\n: 0 8 0 La\n: 900 8 0 La\nE\n");
    }
    app::SongLibraryConfig config;
    config.fs = &files;
    config.roots = {"/songs"};
    app::SongLibrary library(config);
    context.songs = &library;
    context.load_covers = false; // its links go to YouTube; not from here
    library.start();
    const auto end = Clock::now() + std::chrono::seconds(count);
    while (Clock::now() < end)
    {
        library.update();
        run.frame(true);
        if (video->state == app::Playback::failed)
            ++failures;
    }
    context.preview.stop(*video);
    service.stop();
    library.shutdown();
    std::printf("stress: tour done, %d overlaps, %d failures\n", overlaps.load(), failures.load());
    return overlaps || failures ? 1 : 0;
#endif
    for (int i = 0; i < count; ++i)
    {
        run.preview(i);
#ifndef NO_PREPARE
        if (run.pick(3) == 0)
        {
            service.prepare_video(run.song.video_id); // setup, and back or on to the song
            std::this_thread::sleep_for(milliseconds(run.pick(20)));
            if (run.pick(2) == 0)
                service.cancel_prepare();
            else
                run.perform();
        }
#endif
        if (run.pick(8) == 0)
            run.perform();
        if ((i + 1) % 100 == 0)
            std::fprintf(stderr, "stress: %d previews, %d overlaps\n", i + 1, overlaps.load());
    }
    service.stop();
    std::printf("stress: %d previews (%d with a picture, %d abandoned), %d songs, %d covers, "
                "%d overlaps, %d failures, longest close %lld us\n",
                count, run.pictures, run.abandoned, run.songs, textures.covers, overlaps.load(),
                failures.load(), run.worst_close_us);
    return overlaps || failures || !textures.covers ? 1 : 0;
}
