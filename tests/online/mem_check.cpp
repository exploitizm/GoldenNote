// GoldenNote - Standalone 10-room OnlineClient memory check (no SDL/llvmpipe).
// Copyright (C) 2026 GoldenNote contributors
// SPDX-License-Identifier: GPL-3.0-or-later

#include "client_trace.hpp"
#include "online/client.hpp"
#include "online/ws_connect_only.hpp"

#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <malloc.h>
#include <string>
#include <thread>
#include <vector>

namespace
{

bool enter(hui::online::OnlineClient &who, hui::online::OnlineClient &other)
{
    const std::int64_t end = hui::online::steady_now_ms() + 60000;
    while (!who.has_room())
    {
        who.poll();
        other.poll();
        if (who.state() == hui::online::ConnectionState::failed ||
            hui::online::steady_now_ms() > end)
        {
            std::printf("not in the room: %s\n", hui::online::test::describe(who).c_str());
            return false;
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(10));
    }
    return true;
}

} // namespace

int main(int argc, char **argv)
{
    if (argc < 2)
        return 2;
    const std::string url = argv[1];
    hui::online::OnlineClient host;
    hui::online::OnlineClient guest;
    if (const char *tr = std::getenv("ONLINE_WS_TRANSPORT");
        tr != nullptr && std::strcmp(tr, "connect-only") == 0)
    {
        auto factory = []() { return hui::online::make_connect_only_ws_connection(); };
        host.set_ws_factory(factory);
        guest.set_ws_factory(factory);
    }
    const std::vector<hui::online::SingerIdentity> singers = {{1, {0, 0, 1}}};
    if (!host.create_room(url, singers))
        return 1;
    if (!enter(host, guest))
        return 1;
    const std::string code = host.room_code();
    std::size_t after_1 = 0;
    std::size_t after_10 = 0;
    for (int i = 1; i <= 10; ++i)
    {
        if (!guest.join_room(url, code, singers))
            return 1;
        if (!enter(guest, host))
            return 1;
        guest.leave();
        const std::size_t kb = mallinfo2().uordblks / 1024;
        std::printf("room %2d: heap=%zu KiB\n", i, kb);
        if (i == 1)
            after_1 = kb;
        if (i == 10)
            after_10 = kb;
    }
    host.leave();
    const long delta = static_cast<long>(after_10) - static_cast<long>(after_1);
    std::printf("delta=%+ld KiB\n", delta);
    return (delta < 512) ? 0 : 1;
}
