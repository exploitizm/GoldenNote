// GoldenNote - PS4 on-screen diagnostic build (PS4_DIAG=1).
// Copyright (C) 2026 GoldenNote contributors
// SPDX-License-Identifier: GPL-3.0-or-later

#include "diag_ps4.hpp"

#include "boot_ps4.hpp"
#include "ca_bundle.hpp"
#include "core/folders.hpp"
#include "crash_context.hpp"
#include "core/frame_stats.hpp"
#include "core/input.hpp"
#include "core/save_file.hpp"
#include "gfx/draw_list.hpp"
#include "heap_ps4.hpp"
#include "karaoke/file_system.hpp"
#include "karaoke/library.hpp"
#include "net/address.hpp"
#include "net/server.hpp"
#include "online/protocol.hpp"
#include "online/ws.hpp"
#include "platform/ps5/system.hpp"
#include "ui/widgets.hpp"
#include "yt/http.hpp"
#include "yt/log.hpp"

#include <arpa/inet.h>
#include <atomic>
#include <cerrno>
#include <csignal>
#include <cstdio>
#include <cstring>
#include <fcntl.h>
#include <netinet/in.h>
#include <poll.h>
#include <pthread.h>
#include <string>
#include <sys/socket.h>
#include <sys/syscall.h>
#include <unistd.h>
#include <vector>

namespace hui::ps4
{

namespace
{

enum class Status
{
    pending,
    ok,
    warn,
    fail,
};

struct Line
{
    std::string label;
    Status status = Status::pending;
    std::string detail;
};

struct SongScanState
{
    std::atomic<bool> done{false};
    std::atomic<bool> cancel{false};
    std::atomic<std::size_t> files_found{0};
    std::atomic<std::size_t> files_done{0};
    std::atomic<std::size_t> songs_found{0};
    std::atomic<std::size_t> songs_skipped{0};
    std::atomic<long long> elapsed_ms{0};
};

void *song_scan_thread(void *arg)
{
    const yt::log::ThreadRole role("diag-scan");
    auto *st = static_cast<SongScanState *>(arg);
    yt::log::line("diag: -> song scan");
    const std::int64_t t0 = sys::monotonic_us();
    ::karaoke::PosixFileSystem fs;
    auto progress = [st](const ::karaoke::ScanProgress &p)
    {
        st->files_found.store(p.files_found, std::memory_order_relaxed);
        st->files_done.store(p.files_done, std::memory_order_relaxed);
    };
    const auto resolved = folders::resolve_ps4(fs);
    if (auto lib = ::karaoke::scan(fs, resolved.songs.roots, {}, nullptr, progress, st->cancel))
    {
        st->songs_found.store(lib->songs().size(), std::memory_order_relaxed);
        st->songs_skipped.store(lib->skipped().size(), std::memory_order_relaxed);
    }
    const long long ms = (sys::monotonic_us() - t0) / 1000;
    st->elapsed_ms.store(ms, std::memory_order_relaxed);
    st->done.store(true, std::memory_order_release);
    yt::log::line("diag: ok song scan songs=%zu skipped=%zu ms=%lld",
                  st->songs_found.load(std::memory_order_relaxed),
                  st->songs_skipped.load(std::memory_order_relaxed), ms);
    return nullptr;
}

// ---- Thread ID & concurrent function-local static init probe ----

struct ThreadStaticProbe
{
    std::atomic<bool> done{false};
    bool tids_ok = false;
    bool static_ok = false;
    std::string detail;
};

struct TidWorkerArg
{
    long first = 0;
    long second = 0;
};

void *tid_worker(void *arg)
{
    auto *out = static_cast<TidWorkerArg *>(arg);
    out->first = ::syscall(SYS_gettid);
    ::usleep(5000);
    out->second = ::syscall(SYS_gettid);
    return nullptr;
}

std::atomic<int> g_slow_static_inits{0};

int slow_static_value()
{
    static const int value = []()
    {
        ::usleep(120000); // 120 ms so all 8 threads definitely contend on __cxa_guard_acquire
        g_slow_static_inits.fetch_add(1, std::memory_order_relaxed);
        return 42;
    }();
    return value;
}

struct StaticWorkerArg
{
    std::atomic<int> *ready = nullptr;
    std::atomic<bool> *go = nullptr;
    int got = 0;
};

void *static_worker(void *arg)
{
    auto *w = static_cast<StaticWorkerArg *>(arg);
    w->ready->fetch_add(1, std::memory_order_release);
    while (!w->go->load(std::memory_order_acquire))
        ::usleep(500);
    w->got = slow_static_value();
    return nullptr;
}

void *thread_static_probe_thread(void *arg)
{
    const yt::log::ThreadRole role("diag-tid");
    auto *out = static_cast<ThreadStaticProbe *>(arg);
    yt::log::line("diag: -> thread IDs and 8-thread static init");

    constexpr int kTidThreads = 4;
    TidWorkerArg targs[kTidThreads]{};
    pthread_t ttids[kTidThreads]{};
    int tspawned = 0;
    for (int i = 0; i < kTidThreads; ++i)
    {
        if (pthread_create(&ttids[i], nullptr, &tid_worker, &targs[i]) == 0)
            ++tspawned;
        else
            ttids[i] = 0;
    }
    for (int i = 0; i < kTidThreads; ++i)
    {
        if (ttids[i] != 0)
            pthread_join(ttids[i], nullptr);
    }

    bool tids_ok = (tspawned == kTidThreads);
    for (int i = 0; i < kTidThreads && tids_ok; ++i)
    {
        if (targs[i].first <= 0 || targs[i].first != targs[i].second ||
            targs[i].first > 0x7fffffffL)
        {
            tids_ok = false;
            break;
        }
        for (int j = i + 1; j < kTidThreads; ++j)
        {
            if (targs[i].first == targs[j].first)
                tids_ok = false;
        }
    }

    constexpr int kStaticThreads = 8;
    std::atomic<int> ready{0};
    std::atomic<bool> go{false};
    StaticWorkerArg sargs[kStaticThreads]{};
    pthread_t stids[kStaticThreads]{};
    int sspawned = 0;
    for (int i = 0; i < kStaticThreads; ++i)
    {
        sargs[i].ready = &ready;
        sargs[i].go = &go;
        if (pthread_create(&stids[i], nullptr, &static_worker, &sargs[i]) == 0)
            ++sspawned;
        else
            stids[i] = 0;
    }
    const std::int64_t wait_until = sys::monotonic_us() + 2'000'000;
    while (ready.load(std::memory_order_acquire) < sspawned && sys::monotonic_us() < wait_until)
        ::usleep(1000);
    go.store(true, std::memory_order_release);
    for (int i = 0; i < kStaticThreads; ++i)
    {
        if (stids[i] != 0)
            pthread_join(stids[i], nullptr);
    }

    bool static_ok =
        (sspawned == kStaticThreads && g_slow_static_inits.load(std::memory_order_relaxed) == 1);
    for (int i = 0; i < kStaticThreads && static_ok; ++i)
    {
        if (sargs[i].got != 42)
            static_ok = false;
    }

    out->tids_ok = tids_ok;
    out->static_ok = static_ok;
    char buf[160];
    std::snprintf(buf, sizeof(buf), "tids=%ld,%ld,%ld,%ld (%s)  8x static init=%d (%s)",
                  targs[0].first, targs[1].first, targs[2].first, targs[3].first,
                  tids_ok ? "ok" : "FAIL", g_slow_static_inits.load(std::memory_order_relaxed),
                  static_ok ? "ok" : "FAIL");
    out->detail = buf;
    out->done.store(true, std::memory_order_release);
    yt::log::line("diag: ok thread/static: %s", out->detail.c_str());
    return nullptr;
}

// ---- Concurrent HTTPS probe (2 threads x 3 requests, like ThumbCache covers) ----

struct HttpsProbe
{
    std::atomic<bool> done{false};
    std::atomic<int> completed{0};
    std::atomic<int> ok_count{0};
    std::string last_error;
    long long elapsed_ms = 0;
};

struct HttpsWorkerArg
{
    HttpsProbe *probe = nullptr;
    int worker_id = 0;
    std::string error;
};

void *https_worker_thread(void *arg)
{
    auto *w = static_cast<HttpsWorkerArg *>(arg);
    for (int i = 0; i < 3; ++i)
    {
        yt::http::Request req;
        req.url = "https://www.youtube.com/generate_204";
        req.method = "GET";
        req.timeout_s = 10;
        req.max_bytes = 1024;
        const yt::http::Response res = yt::http::perform(req);
        if (res.error.empty() && res.status == 204)
            w->probe->ok_count.fetch_add(1, std::memory_order_relaxed);
        else if (w->error.empty())
            w->error = res.error.empty() ? ("HTTP " + std::to_string(res.status)) : res.error;
        w->probe->completed.fetch_add(1, std::memory_order_relaxed);
    }
    return nullptr;
}

void *https_probe_thread(void *arg)
{
    const yt::log::ThreadRole role("diag-https");
    auto *p = static_cast<HttpsProbe *>(arg);
    yt::log::line("diag: -> 2-thread concurrent HTTPS (6 requests)");
    const std::int64_t t0 = sys::monotonic_us();
    HttpsWorkerArg w[2]{{p, 0, {}}, {p, 1, {}}};
    pthread_t tids[2]{};
    for (int i = 0; i < 2; ++i)
    {
        if (pthread_create(&tids[i], nullptr, &https_worker_thread, &w[i]) != 0)
            tids[i] = 0;
    }
    for (int i = 0; i < 2; ++i)
    {
        if (tids[i] != 0)
            pthread_join(tids[i], nullptr);
    }
    if (!w[0].error.empty())
        p->last_error = w[0].error;
    else if (!w[1].error.empty())
        p->last_error = w[1].error;
    p->elapsed_ms = (sys::monotonic_us() - t0) / 1000;
    p->done.store(true, std::memory_order_release);
    yt::log::line("diag: ok https %d/6 err=%s ms=%lld", p->ok_count.load(std::memory_order_relaxed),
                  p->last_error.c_str(), p->elapsed_ms);
    return nullptr;
}

// ---- Online room server WebSocket probe (create -> hello -> welcome -> leave) ----

struct OnlineProbe
{
    std::atomic<bool> done{false};
    std::atomic<bool> cancel{false};
    bool ok = false;
    long long elapsed_ms = 0;
    std::string detail;
};

void *online_probe_thread(void *arg)
{
    const yt::log::ThreadRole role("diag-online");
    auto *p = static_cast<OnlineProbe *>(arg);
    const std::string_view raw_url = online::default_server_url();
    yt::log::line("diag: -> online probe url=%s",
                  raw_url.empty() ? "(empty)" : std::string(raw_url).c_str());
    const std::int64_t t0 = sys::monotonic_us();

    auto finish = [&](bool ok, std::string detail)
    {
        p->elapsed_ms = (sys::monotonic_us() - t0) / 1000;
        p->ok = ok;
        p->detail = std::move(detail);
        p->done.store(true, std::memory_order_release);
        yt::log::line("diag: %s online %s (%lld ms)", ok ? "ok" : "FAIL", p->detail.c_str(),
                      p->elapsed_ms);
    };

    if (raw_url.empty())
    {
        finish(false, "no server address compiled in");
        return nullptr;
    }
    const auto parsed = online::parse_server_url(raw_url, false);
    if (!parsed)
    {
        finish(false, "invalid server address");
        return nullptr;
    }

    auto ws = online::make_ws_connection();
    const online::WsOpenResult open = ws->connect(parsed->ws_base + "/v1/create", {}, p->cancel);
    if (!open.ok)
    {
        std::string reason;
        if (open.http_status > 0)
        {
            reason = "HTTP " + std::to_string(open.http_status);
            if (!open.room_error.empty())
                reason += " " + open.room_error;
        }
        else if (!open.transport_err.empty())
        {
            reason = open.transport_err;
        }
        else
        {
            reason = "connect failed";
        }
        finish(false, reason);
        return nullptr;
    }

    std::string version = "1.0.0";
#ifdef GOLDENNOTE_CONTENT_VERSION
    version = GOLDENNOTE_CONTENT_VERSION;
#endif
    const std::vector<online::SingerIdentity> singers = {{1, {0, 0, 1}}};
    const std::string hello = online::encode_hello(version, 1, singers);
    if (hello.empty() || !ws->send_text(hello, p->cancel))
    {
        ws->close();
        finish(false, "send hello failed");
        return nullptr;
    }

    const std::int64_t deadline = sys::monotonic_us() + 10'000'000;
    bool got_welcome = false;
    std::string fail_reason = "timeout waiting for welcome";
    while (!p->cancel.load(std::memory_order_relaxed) && sys::monotonic_us() < deadline)
    {
        const online::WsEvent ev = ws->poll(100, p->cancel);
        if (ev.kind == online::WsPollKind::none)
            continue;
        if (ev.kind == online::WsPollKind::closed)
        {
            fail_reason = "closed (" + std::to_string(ev.close_code) + ")";
            break;
        }
        if (ev.kind == online::WsPollKind::error)
        {
            fail_reason = ev.error.empty() ? "transport error" : ev.error;
            break;
        }
        const auto msg = online::parse_server_message(ev.text);
        if (!msg)
            continue;
        if (msg->kind == online::ServerMsgKind::welcome)
        {
            got_welcome = true;
            break;
        }
        if (msg->kind == online::ServerMsgKind::error)
        {
            fail_reason = "server error: " + msg->error.code;
            break;
        }
    }

    if (got_welcome)
    {
        (void)ws->send_text(online::encode_leave(), p->cancel);
        ws->close();
        char buf[96];
        std::snprintf(buf, sizeof(buf), "welcome + leave in %lld ms",
                      static_cast<long long>((sys::monotonic_us() - t0) / 1000));
        finish(true, buf);
        return nullptr;
    }

    ws->close();
    finish(false, fail_reason);
    return nullptr;
}

bool test_writable(const std::string &dir)
{
    if (!save::ensure_directory(dir))
        return false;
    const std::string probe = dir + "/.ps4_diag_probe";
    const bool ok = save::write_atomic(probe, "ok").empty();
    (void)std::remove(probe.c_str());
    return ok;
}

struct SocketProbeResult
{
    bool ok = false;
    std::string detail;
};

SocketProbeResult probe_nonblocking_socket()
{
    SocketProbeResult out;
    auto close_if = [](int &fd)
    {
        if (fd >= 0)
        {
            ::close(fd);
            fd = -1;
        }
    };
    int listener = ::socket(AF_INET, SOCK_STREAM, 0);
    int client = -1;
    int peer = -1;
    if (listener < 0)
    {
        out.detail = "socket errno=" + std::to_string(errno);
        return out;
    }
    int one = 1;
    (void)::setsockopt(listener, SOL_SOCKET, SO_REUSEADDR, &one, sizeof(one));
    sockaddr_in addr{};
    addr.sin_family = AF_INET;
    addr.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    addr.sin_port = 0;
    socklen_t len = sizeof(addr);
    if (::bind(listener, reinterpret_cast<const sockaddr *>(&addr), sizeof(addr)) != 0 ||
        ::listen(listener, 2) != 0 ||
        ::getsockname(listener, reinterpret_cast<sockaddr *>(&addr), &len) != 0)
    {
        out.detail = "bind/listen errno=" + std::to_string(errno);
        close_if(listener);
        return out;
    }
    (void)::fcntl(listener, F_SETFL, ::fcntl(listener, F_GETFL, 0) | O_NONBLOCK);

    client = ::socket(AF_INET, SOCK_STREAM, 0);
    if (client < 0)
    {
        out.detail = "client socket errno=" + std::to_string(errno);
        close_if(listener);
        return out;
    }
    (void)::fcntl(client, F_SETFL, ::fcntl(client, F_GETFL, 0) | O_NONBLOCK);
    const int conn_rc = ::connect(client, reinterpret_cast<const sockaddr *>(&addr), sizeof(addr));
    const int conn_err = conn_rc == 0 ? 0 : errno;
    if (conn_rc != 0 && conn_err != EINPROGRESS && conn_err != EWOULDBLOCK)
    {
        out.detail = "connect errno=" + std::to_string(conn_err);
        close_if(client);
        close_if(listener);
        return out;
    }

    pollfd pfd{listener, POLLIN, 0};
    if (::poll(&pfd, 1, 500) > 0)
        peer = ::accept(listener, nullptr, nullptr);
    if (peer < 0)
    {
        out.detail = "accept errno=" + std::to_string(errno);
        close_if(client);
        close_if(listener);
        return out;
    }
    (void)::fcntl(peer, F_SETFL, ::fcntl(peer, F_GETFL, 0) | O_NONBLOCK);

    char buf[8] = {};
    const ssize_t empty_rc = ::recv(peer, buf, sizeof(buf), MSG_DONTWAIT);
    const int empty_err = empty_rc < 0 ? errno : 0;

    const ssize_t sent = ::send(client, "hi", 2, MSG_NOSIGNAL | MSG_DONTWAIT);
    pollfd rfd{peer, POLLIN, 0};
    ssize_t got = -1;
    if (::poll(&rfd, 1, 500) > 0)
        got = ::recv(peer, buf, 2, MSG_DONTWAIT);

    close_if(peer);
    (void)::send(client, "x", 1, MSG_NOSIGNAL | MSG_DONTWAIT);
    close_if(client);
    close_if(listener);

    const bool empty_ok = (empty_rc < 0 && (empty_err == EAGAIN || empty_err == EWOULDBLOCK));
    const bool io_ok = (sent == 2 && got == 2 && buf[0] == 'h' && buf[1] == 'i');
    out.ok = empty_ok && io_ok;
    char text[160];
    std::snprintf(text, sizeof(text), "connect=%d empty_err=%d io=%s", conn_err, empty_err,
                  io_ok ? "ok" : "fail");
    out.detail = text;
    return out;
}

volatile sig_atomic_t g_sig_called = 0;
volatile sig_atomic_t g_sig_has_info = 0;
volatile std::uintptr_t g_sig_ip = 0;

void sigusr1_probe_handler(int /*sig*/, siginfo_t *info, void *context)
{
    g_sig_called = 1;
    g_sig_has_info = is_siginfo_pointer(info) ? 1 : 0;
    if (context != nullptr)
        g_sig_ip = read_freebsd_ucontext(context, 0, 0).ip;
}

struct SignalProbeResult
{
    bool ok = false;
    std::string detail;
};

SignalProbeResult probe_siginfo()
{
    SignalProbeResult out;
    g_sig_called = 0;
    g_sig_has_info = 0;
    g_sig_ip = 0;
    struct sigaction act
    {
    };
    struct sigaction prev
    {
    };
    act.__sa_handler.__sa_sigaction = sigusr1_probe_handler;
    act.sa_flags = SA_SIGINFO;
    sigemptyset(&act.sa_mask);
    if (::sigaction(SIGUSR1, &act, &prev) != 0)
    {
        out.detail = "sigaction errno=" + std::to_string(errno);
        return out;
    }
    (void)::raise(SIGUSR1);
    (void)::sigaction(SIGUSR1, &prev, nullptr);
    out.ok = (g_sig_called != 0 && g_sig_has_info != 0 && g_sig_ip != 0);
    char text[128];
    std::snprintf(text, sizeof(text), "called=%d siginfo=%d ip=0x%lx",
                  static_cast<int>(g_sig_called), static_cast<int>(g_sig_has_info),
                  static_cast<unsigned long>(g_sig_ip));
    out.detail = text;
    return out;
}

gfx::Color status_color(Status s)
{
    switch (s)
    {
    case Status::ok:
        return gfx::Color::rgb(0x4ade80);
    case Status::warn:
        return gfx::Color::rgb(0xfbbf24);
    case Status::fail:
        return gfx::Color::rgb(0xf87171);
    case Status::pending:
    default:
        return gfx::Color::rgb(0x38bdf8);
    }
}

const char *status_tag(Status s)
{
    switch (s)
    {
    case Status::ok:
        return "OK";
    case Status::warn:
        return "WARN";
    case Status::fail:
        return "FAIL";
    case Status::pending:
    default:
        return "...";
    }
}

} // namespace

void run_diagnostics(DisplayPiglet &display, Gles2Renderer &renderer, const ui::Fonts &fonts,
                     ps5::Pad &pad, ps5::AudioOut &audio_out, const char *data_root,
                     const char *log_path)
{
    yt::log::line("diag: starting PS4 diagnostic screen");

    bool probes_started = false;
    bool data_rw = false;
    bool songs_rw = false;
    const char *ca = nullptr;
    SocketProbeResult sock_probe;
    SignalProbeResult sig_probe;

    SongScanState scan_state;
    pthread_t scan_tid{};
    bool scan_started = false;

    ThreadStaticProbe tid_probe;
    pthread_t tid_probe_thread{};
    bool tid_started = false;

    HttpsProbe https_probe;
    pthread_t https_tid{};
    bool https_started = false;

    OnlineProbe online_probe;
    pthread_t online_tid{};
    bool online_started = false;

    net::Server phone_server;
    bool phone_started = false;

    InputTracker tracker;
    PadSample samples[64];
    FrameStats stats;
    bool splash_hidden = false;
    std::string last_button = "Press any button...";
    std::vector<Status> logged;
    double avg_ms = 0.0;
    double worst_ms = 0.0;

    for (;;)
    {
        const std::int64_t now = sys::monotonic_us();
        const std::size_t count = pad.read(samples);
        const InputFrame in = tracker.update(std::span<const PadSample>(samples, count),
                                             static_cast<std::uint64_t>(now));

        if (in.is_pressed(Action::back) || in.is_pressed(Action::menu))
            break;
        if (in.is_pressed(Action::confirm))
            last_button = "Cross pressed";
        else if (in.is_pressed(Action::north))
            last_button = "Triangle pressed";
        else if (in.is_pressed(Action::west))
            last_button = "Square pressed";
        else if (in.nav != Direction::none)
            last_button = "D-pad / stick moved";

        // Start probes only AFTER frame 1 is on screen and splash is hidden.
        if (splash_hidden && !probes_started)
        {
            probes_started = true;
            yt::log::line("diag: -> folders and certificates");
            data_rw = test_writable(data_root);
            songs_rw = test_writable(boot::songs_primary());
            ca = ca_bundle_path();
            yt::log::line("diag: ok folders data_rw=%d songs_rw=%d ca=%s", data_rw ? 1 : 0,
                          songs_rw ? 1 : 0, ca != nullptr ? ca : "(missing)");

            yt::log::line("diag: -> kernel ABI probes");
            sock_probe = probe_nonblocking_socket();
            sig_probe = probe_siginfo();
            yt::log::line("diag: ok kernel ABI sock=%s (%s) sig=%s (%s)",
                          sock_probe.ok ? "OK" : "FAIL", sock_probe.detail.c_str(),
                          sig_probe.ok ? "OK" : "FAIL", sig_probe.detail.c_str());

            yt::log::line("diag: -> phone server");
            net::ServerConfig phone_cfg;
            phone_cfg.page_root = "/app0/assets/phone";
            const int phone_rc = phone_server.start(phone_cfg);
            phone_started = (phone_rc == 0);
            yt::log::line("diag: ok phone_server start rc=%d", phone_rc);

            scan_started = pthread_create(&scan_tid, nullptr, &song_scan_thread, &scan_state) == 0;
            tid_started = pthread_create(&tid_probe_thread, nullptr, &thread_static_probe_thread,
                                         &tid_probe) == 0;
            https_started =
                pthread_create(&https_tid, nullptr, &https_probe_thread, &https_probe) == 0;
            {
                pthread_attr_t attr;
                if (pthread_attr_init(&attr) == 0)
                {
                    (void)pthread_attr_setstacksize(&attr, 1u << 20);
                    online_started = pthread_create(&online_tid, &attr, &online_probe_thread,
                                                    &online_probe) == 0;
                    (void)pthread_attr_destroy(&attr);
                }
            }
        }

        const net::ServerStatus pstat = phone_server.status();

        std::vector<Line> rows;
        // 1. Modules
        {
            char buf[160];
            std::snprintf(buf, sizeof(buf), "Piglet=%d  Shacc=%d", display.piglet_handle(),
                          display.shacc_handle());
            const Status st = (display.piglet_handle() >= 0 && display.shacc_handle() >= 0)
                                  ? Status::ok
                                  : (display.piglet_handle() >= 0 ? Status::warn : Status::fail);
            rows.push_back({"Modules", st, buf});
        }
        // 2. Graphics
        {
            char buf[200];
            std::snprintf(buf, sizeof(buf), "%dx%d  %s, %s (backdrop=%s blur=%s)", display.width(),
                          display.height(), display.renderer_name().c_str(),
                          display.set_up().c_str(), renderer.has_backdrop() ? "on" : "off",
                          renderer.has_blur() ? "on" : "off");
            rows.push_back({"Graphics", Status::ok, buf});
        }
        // 3. Memory
        {
            const std::size_t mib = heap_capacity_bytes() / (std::size_t{1024} * 1024);
            const std::uint64_t oom = heap_oom_count();
            char buf[160];
            std::snprintf(buf, sizeof(buf), "%zu MiB of %s  OOM=%llu", mib,
                          heap_kind_name(heap_report().kind), static_cast<unsigned long long>(oom));
            rows.push_back({"Memory", (mib >= 96 && oom == 0) ? Status::ok : Status::warn, buf});
        }
        // 4. Folders
        {
            if (!probes_started)
            {
                rows.push_back({"Folders", Status::pending, "Checking..."});
            }
            else
            {
                std::string d = std::string(data_root) + (data_rw ? " (R/W)  " : " (FAIL)  ") +
                                boot::songs_primary() + (songs_rw ? " (R/W)" : " (NO ACCESS)");
                rows.push_back({"Folders", (data_rw && songs_rw) ? Status::ok : Status::fail, d});
            }
        }
        // 5. Songs (background scan with live progress)
        {
            char buf[160];
            if (!scan_started)
            {
                rows.push_back({"Songs", Status::pending, "Starting scan..."});
            }
            else if (!scan_state.done.load(std::memory_order_acquire))
            {
                std::snprintf(buf, sizeof(buf), "Scanning... %zu / %zu files",
                              scan_state.files_done.load(std::memory_order_relaxed),
                              scan_state.files_found.load(std::memory_order_relaxed));
                rows.push_back({"Songs", Status::pending, buf});
            }
            else
            {
                const std::size_t found = scan_state.songs_found.load(std::memory_order_relaxed);
                const std::size_t skipped =
                    scan_state.songs_skipped.load(std::memory_order_relaxed);
                std::snprintf(buf, sizeof(buf), "%zu songs (%zu skipped) in %lld ms", found,
                              skipped, scan_state.elapsed_ms.load(std::memory_order_relaxed));
                rows.push_back({"Songs", found > 0 ? Status::ok : Status::warn, buf});
            }
        }
        // 6. Certificates
        {
            if (!probes_started)
                rows.push_back({"Certificates", Status::pending, "Checking..."});
            else
                rows.push_back({"Certificates", ca != nullptr ? Status::ok : Status::fail,
                                ca != nullptr ? ca : "No CA bundle found"});
        }
        // 7. Threads & static init
        {
            if (!tid_started || !tid_probe.done.load(std::memory_order_acquire))
            {
                rows.push_back({"Threads", Status::pending, "Testing 4 TIDs + 8x static init..."});
            }
            else
            {
                rows.push_back(
                    {"Threads",
                     (tid_probe.tids_ok && tid_probe.static_ok) ? Status::ok : Status::fail,
                     tid_probe.detail});
            }
        }
        // 8. Concurrent HTTPS (2 threads x 3)
        {
            if (!https_started)
            {
                rows.push_back({"HTTPS (2x3)", Status::pending, "Starting..."});
            }
            else if (!https_probe.done.load(std::memory_order_acquire))
            {
                char buf[128];
                std::snprintf(buf, sizeof(buf), "2 threads running (%d/6 done)...",
                              https_probe.completed.load(std::memory_order_relaxed));
                rows.push_back({"HTTPS (2x3)", Status::pending, buf});
            }
            else if (https_probe.ok_count.load(std::memory_order_relaxed) == 6)
            {
                char buf[128];
                std::snprintf(buf, sizeof(buf), "6/6 HTTP 204 verified in %lld ms",
                              https_probe.elapsed_ms);
                rows.push_back({"HTTPS (2x3)", Status::ok, buf});
            }
            else
            {
                char buf[160];
                std::snprintf(buf, sizeof(buf), "%d/6 ok  err=%s (%lld ms)",
                              https_probe.ok_count.load(std::memory_order_relaxed),
                              https_probe.last_error.c_str(), https_probe.elapsed_ms);
                rows.push_back({"HTTPS (2x3)", Status::fail, buf});
            }
        }
        // 9. Online room server (WSS connect -> hello -> welcome -> leave)
        {
            if (!online_started)
            {
                rows.push_back({"Online", Status::pending, "Starting..."});
            }
            else if (!online_probe.done.load(std::memory_order_acquire))
            {
                rows.push_back({"Online", Status::pending, "Connecting to room server..."});
            }
            else if (online_probe.ok)
            {
                rows.push_back({"Online", Status::ok, online_probe.detail});
            }
            else
            {
                char buf[192];
                std::snprintf(buf, sizeof(buf), "%s (%lld ms)", online_probe.detail.c_str(),
                              online_probe.elapsed_ms);
                rows.push_back({"Online", Status::fail, buf});
            }
        }
        // 9. Sound
        {
            const std::uint64_t g = audio_out.grains();
            const std::uint64_t e = audio_out.errors();
            char buf[128];
            std::snprintf(buf, sizeof(buf), "grains=%llu  errors=%llu",
                          static_cast<unsigned long long>(g), static_cast<unsigned long long>(e));
            rows.push_back({"Sound", (g > 0 && e == 0) ? Status::ok : Status::warn, buf});
        }
        // 10. Controller
        {
            const bool ok = in.connected;
            rows.push_back(
                {"Controller", ok ? Status::ok : Status::warn, ok ? last_button : "Not connected"});
        }
        // 11. Phone server
        {
            if (!phone_started)
            {
                rows.push_back({"Phone server", Status::pending, "Starting..."});
            }
            else if (pstat.state == net::ServerState::running)
            {
                char buf[96];
                std::snprintf(buf, sizeof(buf), "https://%s:%u", pstat.address,
                              static_cast<unsigned>(pstat.port));
                rows.push_back({"Phone server", Status::ok, buf});
            }
            else if (pstat.state == net::ServerState::starting)
            {
                rows.push_back({"Phone server", Status::pending, "Starting..."});
            }
            else
            {
                const char *reason = "Failed to start";
                if (pstat.state == net::ServerState::no_network)
                    reason = "No home network address";
                else if (pstat.state == net::ServerState::no_port)
                    reason = "No free port";
                else if (pstat.state == net::ServerState::unsafe)
                    reason = "Random number source failed";
                rows.push_back({"Phone server", Status::fail, reason});
            }
        }
        // 12. Kernel ABI (sockets + SA_SIGINFO)
        {
            if (!probes_started)
            {
                rows.push_back({"Kernel ABI", Status::pending, "Checking..."});
            }
            else
            {
                const std::string detail =
                    "sock[" + sock_probe.detail + "]  sig[" + sig_probe.detail + "]";
                const Status st = (sock_probe.ok && sig_probe.ok)
                                      ? Status::ok
                                      : (sock_probe.ok ? Status::warn : Status::fail);
                rows.push_back({"Kernel ABI", st, detail});
            }
        }
        // 13. Frame time
        {
            char buf[128];
            std::snprintf(buf, sizeof(buf), "avg %.2f ms  worst %.2f ms", avg_ms, worst_ms);
            rows.push_back({"Frame time",
                            (avg_ms > 0.0 && avg_ms < 20.0) ? Status::ok : Status::pending, buf});
        }

        // Log each row when its status settles.
        logged.resize(rows.size(), Status::pending);
        for (std::size_t i = 0; i < rows.size(); ++i)
            if (rows[i].status != logged[i])
            {
                logged[i] = rows[i].status;
                yt::log::line("diag: %s %s: %s", rows[i].label.c_str(), status_tag(logged[i]),
                              rows[i].detail.c_str());
            }

        gfx::DrawList list;
        list.rounded_rect({0, 0, 1920, 1080}, 0, gfx::Color::rgb(0x0b0f1a));
        ui::text(list, fonts.display, "GoldenNote Diagnostic Build", 96, 84, 48,
                 gfx::Color::rgb(0xf8fafc));
        ui::text(list, fonts.regular,
                 std::string("Log: ") + log_path + "   —   Press Circle or Options to quit", 96,
                 128, 24, gfx::Color::rgb(0x94a3b8));

        float y = 152.0f;
        for (const Line &row : rows)
        {
            list.rounded_rect({96, y, 1728, 54}, 10, gfx::Color::rgb(0x131b2e));
            ui::text(list, fonts.semibold, row.label, 128, y + 36, 25, gfx::Color::rgb(0xe2e8f0));
            ui::text(list, fonts.display, status_tag(row.status), 410, y + 36, 23,
                     status_color(row.status));
            ui::text(list, fonts.mono, row.detail, 520, y + 36, 20, gfx::Color::rgb(0xcbd5e1));
            y += 62.0f;
        }

        renderer.begin();
        renderer.draw(list);
        renderer.present(display.width(), display.height());
        display.swap();
        if (!splash_hidden)
        {
            splash_hidden = true;
            yt::log::line("diag: first picture shown");
            sys::hide_splash_screen();
        }

        const std::int64_t after = sys::monotonic_us();
        const double ms = static_cast<double>(after - now) / 1000.0;
        stats.add(ms);
        if (stats.count() >= 30)
        {
            avg_ms = stats.mean_ms();
            worst_ms = stats.max_ms();
            stats.reset();
        }
    }

    scan_state.cancel.store(true, std::memory_order_relaxed);
    online_probe.cancel.store(true, std::memory_order_relaxed);
    if (phone_started)
        phone_server.stop();
    if (scan_started)
        pthread_join(scan_tid, nullptr);
    if (tid_started)
        pthread_join(tid_probe_thread, nullptr);
    if (https_started)
        pthread_join(https_tid, nullptr);
    if (online_started)
        pthread_join(online_tid, nullptr);
    yt::log::line("diag: exiting PS4 diagnostic screen");
}

} // namespace hui::ps4
