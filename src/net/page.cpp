// GoldenNote - Fixed phone assets and calibration messages.
// Copyright (C) 2026 GoldenNote contributors
// SPDX-License-Identifier: GPL-3.0-or-later

#include "net/server.hpp"
#include <cstdio>
namespace hui::net
{
bool Server::load_page() noexcept
{
    static constexpr PageFile pages[] = {{"/", "text/html", {}},
                                         {"/style.css", "text/css", {}},
                                         {"/phone.js", "text/javascript", {}},
                                         {"/pitch.js", "text/javascript", {}},
                                         {"/timing.js", "text/javascript", {}},
                                         {"/logo.png", "image/png", {}},
                                         {"/party.js", "text/javascript", {}}};
    static_assert(std::size(pages) == std::tuple_size_v<decltype(files_)>);
    for (size_t i = 0; i < files_.size(); ++i)
    {
        std::string path =
            std::string(config_.page_root) + (i == 0 ? "/index.html" : pages[i].path.data());
        auto *f = std::fopen(path.c_str(), "rb");
        if (!f)
            return false;
        auto &body = files_[i];
        body.resize(65536);
        auto n = std::fread(body.data(), 1, body.size(), f);
        bool ok = n > 0 && std::feof(f);
        std::fclose(f);
        if (!ok)
            return false;
        body.resize(n);
        config_.files[i] = {pages[i].path, pages[i].type, body};
    }
    config_.file_count = files_.size();
    return true;
}
std::uint64_t Server::orders(int phone) const noexcept
{
    const std::uint64_t saved = saved_[phone].load() & 0xffff;
    const unsigned measure = measuring_.load() >> phone & 1;
    return saved << 8 | measure << 4 | unsigned(singers_[phone].load() - kNotSinging);
}
int Server::reply(char *out, size_t size, int phone) noexcept
{
    auto stats = phones_.stats(phone);
    int singer = singers_[phone].load();
    auto saved = saved_[phone].load();
    const int command = (saved >> 32) == stats.generation ? int(saved & 0xffff) : 0;
    const int ms = command == 0 ? -1 : command == 1 ? kForget : command - 2;
    const int waiting = singer == kNotSinging; // gives no voice to anybody
    return std::snprintf(out, size,
                         "{\"singer\":%d,\"batches\":%u,\"lost\":%u,\"measure\":%d,\"save\":%d,"
                         "\"waiting\":%d,\"phone\":%d}",
                         singer > 0 ? singer : phone + 1, stats.batches, stats.lost,
                         int(measuring_.load() >> phone & 1), ms, waiting, phone + 1);
}
BatchResult Server::receive(int phone, const Message &message, std::int64_t now) noexcept
{
    auto result = phones_.batch(phone, message, now);
    if (result == BatchResult::ok && message.tone_count && (measuring_.load() >> phone & 1))
    {
        auto generation = phones_.stats(phone).generation;
        for (size_t i = 0; i < message.tone_count; ++i)
        {
            auto tone = message.tones[i];
            double us = (tone.time_ms + message.offset_ms) * 1000;
            if (us >= now / 1000 - 1500000 && us <= now / 1000 + 250000)
                (void)readings_.push(
                    {phone, generation, std::int64_t(us), tone.power, tone.purity});
        }
    }
    return result;
}
} // namespace hui::net
