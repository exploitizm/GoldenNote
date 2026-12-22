// GoldenNote - Host harness exercising FfmpegPlayer + CurlAvio TLS verification.
// Copyright (C) 2026 GoldenNote contributors
// SPDX-License-Identifier: GPL-3.0-or-later

#include "platform/ps5/curl_avio.hpp"
#include "yt/log.hpp"
#include "yt/player.hpp"

#include <chrono>
#include <cstdio>
#include <cstring>
#include <memory>
#include <string>
#include <thread>

namespace
{

class NullAudioSink final : public yt::AudioSink
{
  public:
    std::size_t write(const float *, std::size_t frames) override
    {
        return frames;
    }
    std::size_t buffered() const override
    {
        return 0;
    }
    void drain() override
    {
    }
};

using Clock = std::chrono::steady_clock;

long long ms_since(Clock::time_point start)
{
    return std::chrono::duration_cast<std::chrono::milliseconds>(Clock::now() - start).count();
}

} // namespace

int main(int argc, char **argv)
{
    if (argc < 3)
    {
        std::fprintf(stderr, "usage: %s <ca_path|MISSING> <url> [open|play_all] [log_path]\n",
                     argv[0]);
        return 2;
    }
    const char *ca_arg = argv[1];
    const std::string url = argv[2];
    const std::string mode = argc >= 4 ? argv[3] : "open";
    if (argc >= 5 && argv[4][0] != '\0')
        yt::log::open(argv[4]);

    if (std::strcmp(ca_arg, "MISSING") == 0)
        yt::curl_avio_set_ca_file_for_test("");
    else
        yt::curl_avio_set_ca_file_for_test(ca_arg);

    NullAudioSink sink;
    std::unique_ptr<yt::Player> player = yt::make_player();
    player->set_decode_mode(yt::DecodeMode::software);

    if (!player->open(url, "", &sink))
    {
        std::printf("FAIL %s\n", player->error().c_str());
        yt::log::close();
        return 1;
    }

    const auto start = Clock::now();
    int frames = 0;
    const long long timeout_ms = mode == "play_all" ? 20000 : 10000;
    while (ms_since(start) < timeout_ms)
    {
        player->update();
        const auto view = player->poll_frame();
        if (view.width > 0 && view.height > 0 && view.fresh)
        {
            ++frames;
            if (mode == "open")
            {
                std::printf("OK frames=%d\n", frames);
                player->close();
                yt::log::close();
                return 0;
            }
        }
        if (player->ended())
        {
            if (!player->error().empty())
            {
                std::printf("FAIL %s\n", player->error().c_str());
                player->close();
                yt::log::close();
                return 1;
            }
            std::printf("OK frames=%d\n", frames);
            player->close();
            yt::log::close();
            return frames > 0 ? 0 : 1;
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(5));
    }

    std::printf("FAIL timeout frames=%d err=%s\n", frames, player->error().c_str());
    player->close();
    yt::log::close();
    return 1;
}
