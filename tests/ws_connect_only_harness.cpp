// GoldenNote - Host test harness for src/online/ws_connect_only.cpp (TLS, refusals, framing).
// Copyright (C) 2026 GoldenNote contributors
// SPDX-License-Identifier: GPL-3.0-or-later

#include "online/ws_connect_only.hpp"

#include <atomic>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <thread>
#include <utility>
#include <vector>

int main(int argc, char **argv)
{
    if (argc < 4)
    {
        std::fprintf(stderr,
                     "usage: %s <mode> <url> <ca_bundle_or_empty> [require_ca=0|1] [header=k:v]\n",
                     argv[0]);
        return 2;
    }

    const std::string mode = argv[1];
    const std::string url = argv[2];
    const std::string ca = argv[3];
    const bool require_ca = (argc >= 5 && std::strcmp(argv[4], "1") == 0);

    std::vector<std::pair<std::string, std::string>> headers;
    for (int i = 5; i < argc; ++i)
    {
        const std::string arg = argv[i];
        const std::size_t colon = arg.find(':');
        if (colon != std::string::npos)
            headers.emplace_back(arg.substr(0, colon), arg.substr(colon + 1));
    }

    hui::online::ConnectOnlyWsConfig cfg;
    cfg.ca_bundle_path = ca;
    cfg.require_ca_bundle = require_ca;
    auto ws = hui::online::make_connect_only_ws_connection(cfg);

    std::atomic<bool> abort{false};
    std::thread abort_thread;
    if (mode == "abort_connect")
    {
        abort_thread = std::thread(
            [&]()
            {
                std::this_thread::sleep_for(std::chrono::milliseconds(150));
                abort.store(true, std::memory_order_relaxed);
            });
    }

    const auto open = ws->connect(url, headers, abort);
    if (abort_thread.joinable())
        abort_thread.join();

    std::printf("ok=%d\nhttp_status=%ld\nroom_error=%s\nretry_after=%d\ntransport_err=%s\n",
                open.ok ? 1 : 0, open.http_status, open.room_error.c_str(), open.retry_after_s,
                open.transport_err.c_str());

    if (!open.ok || mode == "connect_only")
    {
        ws->close();
        return 0;
    }

    if (mode == "send_and_recv")
    {
        const bool sent = ws->send_text("hello-from-client", abort);
        std::printf("sent=%d\n", sent ? 1 : 0);
        for (int i = 0; i < 8; ++i)
        {
            const auto ev = ws->poll(2000, abort);
            if (ev.kind == hui::online::WsPollKind::message)
            {
                std::printf("msg=%s\n", ev.text.c_str());
            }
            else if (ev.kind == hui::online::WsPollKind::closed)
            {
                std::printf("closed=%d\n", ev.close_code);
                break;
            }
            else if (ev.kind == hui::online::WsPollKind::error)
            {
                std::printf("poll_error=%s\n", ev.error.c_str());
                break;
            }
            else
            {
                std::printf("poll_timeout=1\n");
                break;
            }
        }
    }

    ws->close();
    return 0;
}
