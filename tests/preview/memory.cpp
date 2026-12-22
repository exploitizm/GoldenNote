// GoldenNote - Exercise the console playback loop with local streams and injected decoder failures.
// Copyright (C) 2026 GoldenNote contributors
// SPDX-License-Identifier: GPL-3.0-or-later

#include "../unit/http_stub.hpp"
#include "yt/codec.hpp"
#include "yt/service.hpp"
#include "platform/ps5/videodec.hpp"

extern "C"
{
#include <libavcodec/avcodec.h>
    int __real_avcodec_send_packet(AVCodecContext *, const AVPacket *);
    int __real_avcodec_receive_frame(AVCodecContext *, AVFrame *);
}

#include <cassert>
#include <chrono>
#include <thread>

namespace
{
using namespace std::chrono_literals;
enum class Fault
{
    open,
    hardware,
    only,
    twice,
    send,
    receive
};
Fault fault;
int opens, units, packets, pictures;
} // namespace

extern "C" int __wrap_avcodec_send_packet(AVCodecContext *codec, const AVPacket *packet)
{
    assert(codec->height <= 1080);
    if (packet && ((++packets == 10 && (fault == Fault::send || fault == Fault::only)) ||
                   (packets % 10 == 0 && fault == Fault::twice)))
        return AVERROR(ENOMEM);
    return __real_avcodec_send_packet(codec, packet);
}

extern "C" int __wrap_avcodec_receive_frame(AVCodecContext *codec, AVFrame *frame)
{
    if (pictures == 2 && fault == Fault::receive && codec->height == 360)
        return AVERROR(ENOMEM);
    int rc = __real_avcodec_receive_frame(codec, frame);
    if (!rc)
        ++pictures;
    return rc;
}

namespace hui::ps5
{
bool videodec_supports(yt::Codec)
{
    return true;
}
struct HardwareDecoder::Session
{
};
HardwareDecoder::HardwareDecoder() = default;
HardwareDecoder::~HardwareDecoder() = default;
bool HardwareDecoder::open(yt::Codec, int, int height, std::string *)
{
    ++opens;
    return height > 1080 && fault == Fault::hardware;
}
bool HardwareDecoder::decode(const std::uint8_t *, std::size_t, std::int64_t, DecodedPicture &out,
                             std::string *)
{
    if (++units == 2)
        return false;
    static std::uint8_t pixels[3840 * 2160 * 3 / 2]{};
    out = {pixels, pixels + 3840 * 2160, 3840, 2160, 3840, 0};
    return true;
}
bool HardwareDecoder::flush(DecodedPicture &, std::string *)
{
    return false;
}
bool HardwareDecoder::reset(std::string *)
{
    return true;
}
void HardwareDecoder::release_picture(int)
{
}
int HardwareDecoder::slot_count() const
{
    return 8;
}
} // namespace hui::ps5

int main()
{
    hui::testing::HttpStub::instance().set_handler(
        [](const yt::http::Request &)
        {
            yt::http::Response response;
            response.status = 200;
            response.body =
                R"({"playabilityStatus":{"status":"OK"},"streamingData":{"adaptiveFormats":[
            {"itag":313,"url":"large.webm","width":3840,"height":2160,"mimeType":"video/webm; codecs=\"vp9\""},
            {"itag":133,"url":"tiny.mp4","width":320,"height":180,"mimeType":"video/mp4; codecs=\"avc1.640028\""},
            {"itag":134,"url":"small.mp4","width":640,"height":360,"mimeType":"video/mp4; codecs=\"avc1.640028\""}]}})";
            return response;
        });
    for (auto test :
         {Fault::open, Fault::hardware, Fault::send, Fault::receive, Fault::twice, Fault::only})
    {
        fault = test;
        opens = units = packets = pictures = 0;
        yt::Service service("missing", "", nullptr);
        service.start();
        yt::CodecChoice choice;
        choice.decode = test == Fault::open || test == Fault::hardware ? yt::DecodeMode::hardware
                                                                       : yt::DecodeMode::software;
        choice.max_height = test == Fault::only ? 180 : 2160;
        choice.prefer_highest_resolution = true;
        service.request_video("local000000", choice, false, 0.5);
        while (service.video().state == yt::Load::loading)
            std::this_thread::sleep_for(1ms);
        auto player = service.take_player();
        assert(player);
        if (test == Fault::open)
        {
            assert(opens == 2 && player->clock_s() == 0.5);
            continue;
        }
        const auto initial = player->quality_label();
        while (!player->ended() && player->quality_label() == initial)
        {
            player->update();
            player->poll_frame();
            std::this_thread::sleep_for(1ms);
        }
        assert(!player->ended() && player->error().empty());
        double held = player->clock_s();
        assert(held >= 0.5);
        while (player->quality_label().empty() && !player->ended())
        {
            player->update();
            std::this_thread::sleep_for(1ms);
        }
        if (test == Fault::only)
        {
            assert(player->ended() && player->error() == yt::kVideoMemoryError);
            assert(packets == 10);
            continue;
        }
        assert(player->clock_s() >= held && player->clock_s() < held + 0.1);
        assert(player->quality_label().find(test == Fault::hardware ? "360p" : "180p") !=
               std::string::npos);
        if (test == Fault::twice)
        {
            while (!player->ended())
            {
                player->update();
                player->poll_frame();
                std::this_thread::sleep_for(1ms);
            }
            assert(player->error() == yt::kVideoMemoryError && packets == 20);
        }
        else
        {
            while (!player->ended() && !player->poll_frame().fresh)
            {
                player->update();
                std::this_thread::sleep_for(1ms);
            }
            assert(!player->ended() && player->error().empty());
        }
        player->close();
        if (test == Fault::hardware)
            assert(units == 2 && opens == 2);
        else
            assert(pictures >= 2);
    }
}
