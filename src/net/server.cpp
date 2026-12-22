// GoldenNote - Phone Host: the HTTPS and WebSocket server the phones talk to: thread and network.
// Copyright (C) 2026 GoldenNote contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// What is said over a connection is in server_http.cpp.

#include "net/server.hpp"

#include <cerrno>
#include <cstdarg>
#include <cstdio>
#include <cstring>
#include <ctime>
#include <sys/types.h>

#include <fcntl.h>
#include <netinet/in.h>
#include <netinet/tcp.h>
#include <openssl/bio.h>
#include <openssl/err.h>
#include <openssl/ssl.h>
#include <poll.h>
#include <sys/socket.h>
#include <unistd.h>

namespace hui::net
{
namespace
{
constexpr std::int64_t kMs = 1'000'000;
constexpr std::int64_t kSecond = 1000 * kMs;
// One TLS record and a bit, each way and per connection.
constexpr std::size_t kWireBuffer = 17 * 1024;
constexpr std::size_t kPerAddress = 12; // a browser opens about 6, plus the WebSocket
constexpr std::size_t kStack = 512 * 1024;

// The console refuses fcntl on sockets; this is its own socket option for the same thing
// (value from ytps5's console_curl.c, found on hardware).
int set_nonblocking(int socket) noexcept
{
#if defined(__linux__)
    return fcntl(socket, F_SETFL, fcntl(socket, F_GETFL) | O_NONBLOCK);
#elif defined(_WIN32)
    return make_nonblocking(socket); // pc/windows/include/sys/socket.h
#else
    constexpr int kSoNbio = 0x1200;
    const int on = 1;
    return setsockopt(socket, SOL_SOCKET, kSoNbio, &on, sizeof(on));
#endif
}

int set_option(int socket, int level, int option) noexcept
{
    const int on = 1;
    return setsockopt(socket, level, option, &on, sizeof(on));
}

void pause_ms(long ms) noexcept
{
    const timespec time{ms / 1000, static_cast<long>(ms % 1000 * kMs)};
    (void)nanosleep(&time, nullptr);
}

bool would_block(int error) noexcept
{
    return error == EAGAIN || error == EWOULDBLOCK || error == EINTR;
}

unsigned last_number(std::uint32_t address) noexcept
{
    return address & 0xff;
}

unsigned prefix(std::uint32_t mask) noexcept
{
    unsigned bits = 0;
    for (; (mask & 0x80000000) != 0; mask <<= 1)
        ++bits;
    return bits;
}

const char *state_name(ServerState state) noexcept
{
    switch (state)
    {
    case ServerState::starting:
        return "starting";
    case ServerState::running:
        return "running";
    case ServerState::no_network:
        return "no network";
    case ServerState::no_port:
        return "no port";
    case ServerState::unsafe:
        return "unsafe";
    case ServerState::failed:
        return "failed";
    case ServerState::stopped:
        return "stopped";
    }
    return "?";
}
} // namespace

std::int64_t monotonic_ns() noexcept
{
    timespec time{};
    clock_gettime(CLOCK_MONOTONIC, &time);
    return static_cast<std::int64_t>(time.tv_sec) * kSecond + time.tv_nsec;
}

// ---------------------------------------------------------------------------
// Thread

int Server::start(const ServerConfig &config) noexcept
{
    if (thread_started_)
        return EBUSY;
    config_ = config;
    stop_.store(false, std::memory_order_relaxed);
    finished_.store(false, std::memory_order_relaxed);
    pthread_attr_t attributes;
    pthread_attr_init(&attributes);
    pthread_attr_setstacksize(&attributes, kStack);
    const int result = pthread_create(&thread_, &attributes, thread_main, this);
    pthread_attr_destroy(&attributes);
    thread_started_ = result == 0;
    return result;
}

void Server::stop() noexcept
{
    if (!thread_started_)
        return;
    stop_.store(true, std::memory_order_relaxed);
    pthread_join(thread_, nullptr);
    thread_started_ = false;
}

void *Server::thread_main(void *self) noexcept
{
    Server &server = *static_cast<Server *>(self);
    server.run();
    server.finished_.store(true, std::memory_order_release);
    return nullptr;
}

void Server::log(const char *format, ...) noexcept
{
    if (config_.log == nullptr)
        return;
    char line[512];
    va_list arguments;
    va_start(arguments, format);
    std::vsnprintf(line, sizeof(line), format, arguments);
    va_end(arguments);
    config_.log(line);
}

// For lines a guest can cause: a flood of them must not fill the disk. The counters in the
// summary stay complete.
void Server::log_event(const char *format, ...) noexcept
{
    if (config_.log == nullptr || !log_events_.take(monotonic_ns()))
        return;
    char line[512];
    va_list arguments;
    va_start(arguments, format);
    std::vsnprintf(line, sizeof(line), format, arguments);
    va_end(arguments);
    config_.log(line);
}

void Server::run() noexcept
{
    const std::uint32_t link_number = now_.link_number;
    now_ = {};
    now_.link_number = link_number; // after a stop() too, a new link is a new number
    publish();
    if (config_.page_root && !load_page())
    {
        now_.state = ServerState::failed;
        publish();
        return;
    }
    if (!prepare_identity())
    {
        publish();
        while (!stop_.load(std::memory_order_relaxed))
            pause_ms(50);
        return;
    }
    std::int64_t last_ns = monotonic_ns();
    std::time_t last_date = std::time(nullptr);
    summary_start_ns_ = last_ns;
    summary_work_ns_ = 0; // a new thread, which has used nothing yet
    next_summary_ns_ = last_ns + 10 * kSecond;
    next_network_check_ns_ = 0;

    pollfd waiting[kMaxConnections + 1];
    Connection *owners[kMaxConnections + 1];
    bool poll_failed = false;
    while (!stop_.load(std::memory_order_relaxed))
    {
        std::int64_t now_ns = monotonic_ns();
        // The title was stopped (PS button) or the console slept. The monotonic clock may
        // stand still during sleep, so the date is looked at too.
        const std::int64_t stall_ns = now_ns - last_ns;
        const std::time_t date = std::time(nullptr);
        const auto hidden_s = static_cast<long long>(date - last_date) - stall_ns / kSecond;
        if (stall_ns > kSecond || hidden_s > 2)
        {
            ++now_.counters.stalls;
            const auto ms = static_cast<std::uint32_t>(stall_ns / kMs);
            if (ms > now_.counters.longest_stall_ms)
                now_.counters.longest_stall_ms = ms;
            log("the server's thread stood still for %u ms (the date moved %lld s more)", ms,
                hidden_s);
            if (stall_ns > 3 * kSecond || hidden_s > 2)
                check_network(now_ns, true);
        }
        last_ns = now_ns;
        last_date = date;
        if (now_ns >= next_network_check_ns_)
            check_network(now_ns, false);

        nfds_t count = 0;
        bool unfinished = false;
        const bool accepting = listener_ >= 0 && now_ns >= accept_again_ns_;
        if (accepting)
        {
            owners[count] = nullptr;
            waiting[count++] = {listener_, POLLIN, 0};
        }
        for (Connection &c : connections_)
        {
            if (c.stage == Stage::unused)
                continue;
            short events = 0;
            if (!c.peer_finished &&
                (c.stage == Stage::closing || BIO_ctrl_get_write_guarantee(c.network) > 0))
                events |= POLLIN;
            if (BIO_ctrl_pending(c.network) > 0)
                events |= POLLOUT;
            unfinished = unfinished || c.unfinished;
            owners[count] = &c;
            waiting[count++] = {c.socket, events, 0};
        }
        const int ready = poll(waiting, count, unfinished ? 0 : 100);
        if (ready < 0 && !would_block(errno))
        {
            if (!poll_failed)
                log("poll = %d, errno %d", ready, errno);
            poll_failed = true;
            pause_ms(20);
        }
        now_ns = monotonic_ns();
        for (nfds_t i = 0; ready >= 0 && i < count; ++i)
        {
            const bool left_over = owners[i] != nullptr && owners[i]->unfinished;
            if (waiting[i].revents == 0 && !left_over)
                continue;
            if (owners[i] != nullptr)
            {
                // It may have been closed for another one in this round.
                if (owners[i]->stage != Stage::unused && owners[i]->socket == waiting[i].fd)
                    serve(*owners[i], now_ns);
            }
            else if ((waiting[i].revents & (POLLERR | POLLHUP | POLLNVAL)) != 0)
            {
                log("the open port reported 0x%x: opening it again",
                    static_cast<unsigned>(waiting[i].revents));
                close_listener();
                next_network_check_ns_ = now_ns + kSecond;
            }
            else
                accept_waiting(now_ns);
        }
        timers(now_ns);
    }

    for (Connection &c : connections_)
        close_connection(c, monotonic_ns());
    close_listener();
    now_.state = ServerState::stopped;
    log_summary(monotonic_ns());
    publish();
}

void Server::publish() noexcept
{
    now_.open_connections = 0;
    for (const Connection &c : connections_)
        now_.open_connections += c.stage != Stage::unused ? 1 : 0;
    for (std::size_t i = 0; i < kMaxPhones; ++i)
        now_.phones[i] = phones_.stats(static_cast<int>(i));
    status_.back() = now_;
    status_.publish();
}

void Server::timers(std::int64_t now_ns) noexcept
{
    for (Connection &c : connections_)
    {
        if (c.stage == Stage::unused)
            continue;
        if (now_ns >= c.deadline_ns)
        {
            const bool idle = c.stage == Stage::closing || (c.stage == Stage::http && !c.active);
            now_.counters.timeouts += idle ? 0 : 1;
            close_connection(c, now_ns);
            continue;
        }
        if (c.call && c.call->ready.load())
        {
            c.response = c.call->search ? c.call->search() : std::move(c.call->output);
            c.call.reset();
            if (c.response.size() > 262144)
                c.response = R"({"error":"Response too large"})";
            answer(c, 200, "application/json", c.response, false);
            serve(c, now_ns);
            continue;
        }
        if (c.stage != Stage::websocket || c.phone < 0)
            continue;
        const std::uint64_t orders = this->orders(c.phone);
        // A phone that doesn't read gets nothing more until it does.
        if (now_ns >= c.next_ping_ns || (orders != c.told && !output_waiting(c)))
        {
            // Tells the page that we are still here and that its notes arrive. A browser
            // answers the ping by itself, which tells us the same about the phone.
            c.next_ping_ns = now_ns + kSecond;
            char text[128];
            reply(text, sizeof(text), c.phone);
            if (!output_waiting(c) && ws_send(c, 1, text) && ws_send(c, 9, {}))
            {
                c.told = orders;
                serve(c, now_ns);
            }
        }
    }
    for (std::size_t i = 0; i < kMaxPhones; ++i)
    {
        // By POST there is no connection to lose, only silence.
        const PhoneStats stats = phones_.stats(static_cast<int>(i));
        if (stats.connected && stats.by_post && now_ns - stats.last_seen_ns > 5 * kSecond)
        {
            phones_.disconnected(static_cast<int>(i), now_ns);
            log_event("singer %u: no more POSTs", static_cast<unsigned>(i + 1));
        }
    }
    if (now_ns >= next_publish_ns_)
    {
        next_publish_ns_ = now_ns + 100 * kMs;
        publish();
    }
    if (now_ns >= next_summary_ns_)
        log_summary(now_ns);
}

void Server::log_summary(std::int64_t now_ns) noexcept
{
    next_summary_ns_ = now_ns + 10 * kSecond;
    timespec work{};
    const int clock = clock_gettime(CLOCK_THREAD_CPUTIME_ID, &work);
    const std::int64_t work_ns = static_cast<std::int64_t>(work.tv_sec) * kSecond + work.tv_nsec;
    const std::int64_t span_ns = now_ns - summary_start_ns_;
    if (clock == 0 && span_ns > 0)
        now_.load_permille =
            static_cast<std::uint32_t>((work_ns - summary_work_ns_) * 1000 / span_ns);
    summary_start_ns_ = now_ns;
    summary_work_ns_ = work_ns;

    unsigned connected = 0;
    for (std::size_t i = 0; i < kMaxPhones; ++i)
        connected += phones_.stats(static_cast<int>(i)).connected ? 1 : 0;
    const Counters &n = now_.counters;
    log("%s: %u singers, %u connections, load %u.%u %% of one core (clock %d); accepted %u, "
        "refused %u other subnet / %u too many / %u no room; TLS %u ok / %u failed (%u at the "
        "warning); pages %u, requests %u (%u bad), WebSockets %u, bad messages %u, wrong codes "
        "%u, fifth singers %u, timeouts %u, notes dropped %llu",
        state_name(now_.state), connected, now_.open_connections, now_.load_permille / 10,
        now_.load_permille % 10, clock, n.accepted, n.refused_subnet, n.refused_rate,
        n.refused_full, n.handshakes, n.handshakes_failed, n.warnings, n.pages, n.requests,
        n.bad_requests, n.websockets, n.bad_messages, n.wrong_codes, n.full, n.timeouts,
        static_cast<unsigned long long>(ring_.dropped()));
    for (std::size_t i = 0; i < kMaxPhones; ++i)
    {
        const PhoneStats s = phones_.stats(static_cast<int>(i));
        if (!s.used)
            continue;
        log("singer %u (.%u, %s%s): batches %u, lost %u, late %u, wrong time %u; frames %u, "
            "backwards %u, gaps over 25 ms %u (longest %u ms); delay %u ms, median %u, 95 %% %u; "
            "clock spread %u us in %u measurements, %u jumps, round trip %u us; joined %u times",
            static_cast<unsigned>(i + 1), s.address_end, s.connected ? "connected" : "away",
            s.by_post ? ", POST" : "", s.batches, s.lost, s.late, s.wrong_time, s.frames,
            s.backwards, s.gaps, s.max_gap_ms, s.delay_ms, s.delay50_ms, s.delay95_ms,
            s.clock_spread_us, s.syncs, s.clock_jumps, s.round_trip_us, s.joins);
    }
}

// ---------------------------------------------------------------------------
// Getting on the network

bool Server::prepare_identity() noexcept
{
    const RandomCheck random = prepare_random();
    log("random numbers: kernel = %d (errno %d) %s, processor %s, OpenSSL status %d: %s",
        random.kernel_result, random.kernel_errno, random.kernel_ok ? "good" : "NOT usable",
        !random.cpu_present ? "has none"
        : random.cpu_ok     ? "good"
                            : "NOT usable",
        random.openssl_status, random.ok ? "safe" : "NOT SAFE, the server will not run");
    if (!random.ok)
    {
        now_.state = ServerState::unsafe;
        return false;
    }
    const std::int64_t before = monotonic_ns();
    if (!identity_.make_key() || !make_code(code_))
    {
        char error[160];
        openssl_error(error, sizeof(error));
        log("making the key failed: %s", error);
        now_.state = ServerState::failed;
        return false;
    }
    now_.key_us = static_cast<std::uint32_t>((monotonic_ns() - before) / 1000);
    log("key made in %u us", now_.key_us);
    interface_ = {};
    port_ = 0;
    had_network_ = true;
    return true;
}

void Server::check_network(std::int64_t now_ns, bool reopen) noexcept
{
    next_network_check_ns_ = now_ns + (listener_ >= 0 ? 2 : 1) * kSecond;
    const AddressSearch search = config_.find_address();
    if (!search.found)
    {
        if (had_network_)
        {
            log("no home network: route errno %d, list errno %d, %u usable interfaces",
                search.route_error, search.list_error, search.count);
            had_network_ = false;
            close_listener();
        }
        now_.state = ServerState::no_network;
        return;
    }
    if (!had_network_)
    {
        log("the network is back");
        had_network_ = true;
        reopen = true;
    }
    if (search.chosen.address != interface_.address || identity_.context() == nullptr)
    {
        log("route errno %d, list errno %d, %u usable interfaces", search.route_error,
            search.list_error, search.count);
        for (unsigned i = 0; i < search.count; ++i)
            log("  interface %s: address ending in .%u/%u%s", search.interfaces[i].name,
                last_number(search.interfaces[i].address), prefix(search.interfaces[i].mask),
                search.interfaces[i].address == search.route_address ? " (used for sending)" : "");
        if (!use_address(search.chosen))
            return;
        log("using %s, .%u/%u%s", search.chosen.name, last_number(search.chosen.address),
            prefix(search.chosen.mask), search.mask_guessed ? " (subnet GUESSED)" : "");
    }
    interface_ = search.chosen;
    if (reopen)
        close_listener();
    if (listener_ < 0)
        open_port(now_ns);
}

bool Server::use_address(const Interface &interface) noexcept
{
    for (Connection &c : connections_)
        close_connection(c, monotonic_ns());
    close_listener();
    port_ = 0;
    const std::int64_t before = monotonic_ns();
    const std::time_t date = std::time(nullptr);
    if (!identity_.make_certificate(interface.address, date))
    {
        char error[160];
        openssl_error(error, sizeof(error));
        log("making the certificate failed: %s", error);
        now_.state = ServerState::failed;
        return false;
    }
    now_.certificate_us = static_cast<std::uint32_t>((monotonic_ns() - before) / 1000);
    log("certificate made in %u us, print %08x, console date %lld", now_.certificate_us,
        static_cast<unsigned>(identity_.fingerprint()), static_cast<long long>(date));
    return true;
}

int Server::listen_on(std::uint16_t port) noexcept
{
    const int descriptor = socket(AF_INET, SOCK_STREAM, 0);
    const int socket_error = errno;
    if (descriptor < 0)
    {
        log("socket = %d, errno %d", descriptor, socket_error);
        return -1;
    }
    const int reuse = set_option(descriptor, SOL_SOCKET, SO_REUSEADDR);
    const int reuse_error = reuse != 0 ? errno : 0;
    const int nonblocking = set_nonblocking(descriptor);
    const int nonblocking_error = nonblocking != 0 ? errno : 0;

    sockaddr_in own{};
    own.sin_family = AF_INET;
    own.sin_port = htons(port);
    // Only this interface, not all of them.
    own.sin_addr.s_addr = htonl(interface_.address);
    const int bound = bind(descriptor, reinterpret_cast<const sockaddr *>(&own), sizeof(own));
    const int bind_error = bound != 0 ? errno : 0;
    const int listening = bound == 0 ? listen(descriptor, 16) : -1;
    const int listen_error = bound == 0 && listening != 0 ? errno : 0;
    log("port %u: socket = %d, SO_REUSEADDR = %d (errno %d), non-blocking = %d (errno %d), "
        "bind = %d (errno %d), listen = %d (errno %d)",
        port, descriptor, reuse, reuse_error, nonblocking, nonblocking_error, bound, bind_error,
        listening, listen_error);
    // Without non-blocking accept one vanished guest could stop the thread for good.
    if (listening == 0 && nonblocking == 0)
        return descriptor;
    close(descriptor);
    return -1;
}

void Server::open_port(std::int64_t now_ns) noexcept
{
    // The link on the screen and in the phones names the port: keep it as long as possible.
    if (port_ != 0 && same_port_tries_ < 10)
    {
        ++same_port_tries_;
        listener_ = listen_on(port_);
    }
    else
    {
        for (std::size_t i = 0; listener_ < 0 && i < config_.port_count; ++i)
        {
            listener_ = listen_on(config_.ports[i]);
            port_ = config_.ports[i];
        }
        if (listener_ < 0)
            port_ = 0;
    }
    if (listener_ < 0)
    {
        now_.state = ServerState::no_port;
        next_network_check_ns_ = now_ns + kSecond;
        return;
    }
    same_port_tries_ = 0;
    accept_again_ns_ = 0;
    ++now_.counters.listens;
    now_.state = ServerState::running;
    update_link();
}

void Server::close_listener() noexcept
{
    if (listener_ >= 0)
        close(listener_);
    listener_ = -1;
}

void Server::update_link() noexcept
{
    format_address(now_.address, interface_.address);
    now_.port = port_;
    std::snprintf(host_, sizeof(host_), "%s:%u", now_.address, port_);
    std::snprintf(origin_, sizeof(origin_), "https://%s", host_);
    char link[sizeof(now_.link)];
    std::snprintf(link, sizeof(link), "%s/?c=%s", origin_, code_);
    if (std::strcmp(link, now_.link) != 0)
    {
        std::memcpy(now_.link, link, sizeof(link));
        ++now_.link_number;
    }
}

// ---------------------------------------------------------------------------
// Connections

void Server::accept_waiting(std::int64_t now_ns) noexcept
{
    for (int i = 0; i < 8; ++i)
    {
        sockaddr_in from{};
        socklen_t length = sizeof(from);
        const int descriptor = accept(listener_, reinterpret_cast<sockaddr *>(&from), &length);
        if (descriptor < 0)
        {
            const int error = errno;
            if (would_block(error) || error == ECONNABORTED)
                return;
            ++now_.counters.accept_errors;
            log_event("accept = %d, errno %d", descriptor, error);
            // Out of descriptors passes; anything else is a broken port.
            accept_again_ns_ = now_ns + 200 * kMs;
            if (error != EMFILE && error != ENFILE && error != ENOBUFS && error != ENOMEM)
            {
                close_listener();
                next_network_check_ns_ = now_ns + kSecond;
            }
            return;
        }
        const std::uint32_t address = ntohl(from.sin_addr.s_addr);
        if (from.sin_family != AF_INET || !same_subnet(interface_, address))
        {
            ++now_.counters.refused_subnet;
            close(descriptor);
            continue;
        }
        admit(descriptor, address, now_ns);
    }
}

void Server::admit(int socket, std::uint32_t address, std::int64_t now_ns) noexcept
{
    // One address at a time is refused before it can use up what is meant for all.
    if (!guests_.get(address, now_ns).connections.take(now_ns) || !all_connections_.take(now_ns))
    {
        ++now_.counters.refused_rate;
        close(socket);
        return;
    }
    std::size_t open = 0;
    for (const Connection &c : connections_)
        open += c.stage != Stage::unused && c.address == address ? 1 : 0;
    Connection *free = open < kPerAddress ? free_connection() : nullptr;
    if (free == nullptr)
    {
        ++now_.counters.refused_full;
        close(socket);
        return;
    }
    const int nonblocking = set_nonblocking(socket);
    const int nonblocking_error = nonblocking != 0 ? errno : 0;
    // Notes and clock answers are small: waiting to fill a packet would only delay them.
    const int nodelay = set_option(socket, IPPROTO_TCP, TCP_NODELAY);
    const int nodelay_error = nodelay != 0 ? errno : 0;
    int nosigpipe = 0;
    int nosigpipe_error = 0;
#if defined(SO_NOSIGPIPE)
    nosigpipe = set_option(socket, SOL_SOCKET, SO_NOSIGPIPE);
    nosigpipe_error = nosigpipe != 0 ? errno : 0;
#elif defined(__PS4__)
    // OpenOrbis' sys/socket.h omits FreeBSD's SO_NOSIGPIPE (0x0800).
    nosigpipe = set_option(socket, SOL_SOCKET, 0x0800);
    nosigpipe_error = nosigpipe != 0 ? errno : 0;
#endif
    if (!first_accept_logged_)
    {
        first_accept_logged_ = true;
        log("first guest (.%u): accept = %d, non-blocking = %d (errno %d), TCP_NODELAY = %d (errno "
            "%d), SO_NOSIGPIPE = %d (errno %d)",
            last_number(address), socket, nonblocking, nonblocking_error, nodelay, nodelay_error,
            nosigpipe, nosigpipe_error);
    }

    Connection &c = *free;
    ERR_clear_error();
    SSL *ssl = SSL_new(identity_.context());
    BIO *inside = nullptr;
    BIO *network = nullptr;
    if (ssl == nullptr || BIO_new_bio_pair(&inside, kWireBuffer, &network, kWireBuffer) != 1)
    {
        SSL_free(ssl);
        ++now_.counters.refused_full;
        close(socket);
        return;
    }
    SSL_set_bio(ssl, inside, inside);
    SSL_set_accept_state(ssl);

    c.socket = socket;
    c.stage = Stage::handshake;
    c.ssl = ssl;
    c.network = network;
    c.address = address;
    c.peer_finished = c.close_after = c.shutdown_started = c.active = c.unfinished = false;
    c.phone = -1;
    c.told = 0;
    c.opened_ns = now_ns;
    c.deadline_ns = now_ns + 8 * kSecond;
    c.next_ping_ns = 0;
    c.work_ns = 0;
    c.messages = TokenBucket{40, 120};
    c.in_size = c.out_size = c.out_sent = 0;
    c.body = {};
    ++now_.counters.accepted;
}

Server::Connection *Server::free_connection() noexcept
{
    Connection *idle = nullptr;
    Connection *stuck = nullptr;
    const std::int64_t now_ns = monotonic_ns();
    for (Connection &c : connections_)
    {
        if (c.stage == Stage::unused)
            return &c;
        // Browsers keep connections open for later; they open new ones without complaint.
        if (((c.stage == Stage::http && !c.active && c.in_size == 0) ||
             c.stage == Stage::closing) &&
            (idle == nullptr || c.deadline_ns < idle->deadline_ns))
            idle = &c;
        if (c.stage == Stage::handshake && now_ns - c.opened_ns > 2 * kSecond &&
            (stuck == nullptr || c.opened_ns < stuck->opened_ns))
            stuck = &c;
    }
    Connection *chosen = idle != nullptr ? idle : stuck;
    if (chosen != nullptr)
        close_connection(*chosen, now_ns);
    return chosen;
}

void Server::close_connection(Connection &c, std::int64_t now_ns) noexcept
{
    if (c.stage == Stage::unused)
        return;
    if (c.phone >= 0)
    {
        phones_.disconnected(c.phone, now_ns);
        log_event("singer %d: connection gone", c.phone + 1);
        c.phone = -1;
    }
    SSL_free(c.ssl); // and the inner buffer
    BIO_free(c.network);
    close(c.socket);
    c.ssl = nullptr;
    c.network = nullptr;
    c.socket = -1;
    c.body = {};
    c.call.reset();
    c.response.clear();
    c.stage = Stage::unused;
}

// Moves one connection on until it has to wait, but not for ever: the others wait too.
void Server::serve(Connection &c, std::int64_t now_ns) noexcept
{
    c.unfinished = false;
    for (int round = 0; round < 16; ++round)
    {
        const bool moved = move_bytes(c);
        if (c.stage == Stage::unused)
            return;
        const bool stepped = step(c, now_ns);
        if (c.stage == Stage::unused || (!moved && !stepped))
            return;
    }
    // Data may be left in our own buffers, where poll() can't see it.
    c.unfinished = true;
}

// Between the socket and the connection's buffers. Closes the connection on an error.
bool Server::move_bytes(Connection &c) noexcept
{
    bool moved = false;
    char *data = nullptr;
    const int waiting = BIO_nread0(c.network, &data);
    if (waiting > 0)
    {
        const ssize_t sent =
            send(c.socket, data, static_cast<std::size_t>(waiting), MSG_NOSIGNAL | MSG_DONTWAIT);
        const int error = sent < 0 ? errno : 0;
        if (!first_io_logged_)
        {
            first_io_logged_ = true;
            log("first answer: send(%d bytes) = %d, errno %d", waiting, static_cast<int>(sent),
                error);
        }
        if (sent > 0)
        {
            (void)BIO_nread(c.network, &data, static_cast<int>(sent));
            moved = true;
        }
        else if (sent < 0 && !would_block(error))
        {
            close_connection(c, monotonic_ns());
            return true;
        }
    }
    if (c.peer_finished)
        return moved;

    char ignored[2048];
    int space = sizeof(ignored);
    data = ignored;
    if (c.stage != Stage::closing)
    {
        space = BIO_nwrite0(c.network, &data);
        if (space <= 0)
            return moved;
    }
    const ssize_t got = recv(c.socket, data, static_cast<std::size_t>(space), MSG_DONTWAIT);
    if (got > 0)
    {
        if (c.stage != Stage::closing)
            (void)BIO_nwrite(c.network, &data, static_cast<int>(got));
        return true;
    }
    if (got == 0)
    {
        c.peer_finished = true;
        (void)BIO_shutdown_wr(c.network);
        return true;
    }
    if (!would_block(errno))
    {
        close_connection(c, monotonic_ns());
        return true;
    }
    return moved;
}

bool Server::step(Connection &c, std::int64_t now_ns) noexcept
{
    if (c.stage == Stage::handshake)
        return do_handshake(c, now_ns);
    if (c.stage == Stage::closing)
    {
        if (BIO_ctrl_pending(c.network) > 0)
            return false;
        if (!c.shutdown_started)
        {
            // Reading on until the other side closes: closing with unread bytes would
            // throw away the answer that is still on its way.
            c.shutdown_started = true;
            if (shutdown(c.socket, SHUT_WR) != 0)
                c.peer_finished = true;
        }
        if (c.peer_finished)
            close_connection(c, now_ns);
        return false;
    }
    bool moved = write_some(c, now_ns);
    if (c.stage != Stage::http && c.stage != Stage::websocket)
        return true;
    if (!c.close_after)
        moved = read_some(c, now_ns) || moved;
    if (c.stage != Stage::http && c.stage != Stage::websocket)
        return true;
    if (c.close_after)
        return moved;
    return (c.stage == Stage::http ? do_http(c, now_ns) : do_websocket(c, now_ns)) || moved;
}

bool Server::do_handshake(Connection &c, std::int64_t now_ns) noexcept
{
    ERR_clear_error();
    const std::int64_t before = monotonic_ns();
    const int result = SSL_accept(c.ssl);
    const std::int64_t after = monotonic_ns();
    c.work_ns += after - before;
    if (result == 1)
    {
        ++now_.counters.handshakes;
        now_.handshake_ms = static_cast<std::uint32_t>((after - c.opened_ns) / kMs);
        now_.handshake_work_us = static_cast<std::uint32_t>(c.work_ns / 1000);
        log_event("TLS with .%u: %s %s in %u ms, of which %u us of work", last_number(c.address),
                  SSL_get_version(c.ssl), SSL_get_cipher_name(c.ssl), now_.handshake_ms,
                  now_.handshake_work_us);
        c.stage = Stage::http;
        c.deadline_ns = now_ns + 20 * kSecond;
        return true;
    }
    const int reason = SSL_get_error(c.ssl, result);
    if (reason == SSL_ERROR_WANT_READ || reason == SSL_ERROR_WANT_WRITE)
        return false;
    ++now_.counters.handshakes_failed;
    const unsigned long error = ERR_peek_error();
    const int why = ERR_GET_REASON(error);
    // The phone said no to the certificate: its owner is looking at the warning now.
    const bool warning =
        why == SSL_R_SSLV3_ALERT_CERTIFICATE_UNKNOWN || why == SSL_R_SSLV3_ALERT_BAD_CERTIFICATE ||
        why == SSL_R_TLSV1_ALERT_UNKNOWN_CA || why == SSL_R_SSLV3_ALERT_CERTIFICATE_EXPIRED;
    now_.counters.warnings += warning ? 1 : 0;
    const char *text = ERR_reason_error_string(error);
    log_event("TLS with .%u failed: %s", last_number(c.address),
              text != nullptr ? text : "the connection ended");
    c.shutdown_started = false;
    c.stage = Stage::closing; // lets OpenSSL's alert out; no polite goodbye after an error
    c.deadline_ns = now_ns + 2 * kSecond;
    return true;
}

bool Server::read_some(Connection &c, std::int64_t now_ns) noexcept
{
    if (c.in_size == c.in.size())
        return false;
    ERR_clear_error();
    const int got =
        SSL_read(c.ssl, c.in.data() + c.in_size, static_cast<int>(c.in.size() - c.in_size));
    if (got > 0)
    {
        c.in_size += static_cast<std::size_t>(got);
        return true;
    }
    const int reason = SSL_get_error(c.ssl, got);
    if (reason == SSL_ERROR_WANT_READ || reason == SSL_ERROR_WANT_WRITE)
        return false;
    if (reason == SSL_ERROR_ZERO_RETURN)
    {
        // It has said all it wanted; what we still owe it goes out first.
        if (output_waiting(c))
            c.close_after = true;
        else
            finish(c, now_ns);
        return true;
    }
    // Not TLS any more, or cut off in the middle.
    ERR_clear_error();
    if (c.phone >= 0)
    {
        phones_.disconnected(c.phone, now_ns);
        log_event("singer %d: connection broken", c.phone + 1);
        c.phone = -1;
    }
    c.stage = Stage::closing;
    c.deadline_ns = now_ns + 2 * kSecond;
    return true;
}

bool Server::output_waiting(const Connection &c) noexcept
{
    return c.out_sent < c.out_size || !c.body.empty();
}

bool Server::write_some(Connection &c, std::int64_t now_ns) noexcept
{
    if (!output_waiting(c))
        return false;
    const bool head = c.out_sent < c.out_size;
    const char *from = head ? c.out.data() + c.out_sent : c.body.data();
    const std::size_t size = head ? c.out_size - c.out_sent : c.body.size();
    ERR_clear_error();
    const int sent = SSL_write(c.ssl, from, static_cast<int>(size));
    if (sent <= 0)
    {
        const int reason = SSL_get_error(c.ssl, sent);
        if (reason == SSL_ERROR_WANT_READ || reason == SSL_ERROR_WANT_WRITE)
            return false;
        close_connection(c, now_ns);
        return true;
    }
    if (head)
        c.out_sent += static_cast<std::size_t>(sent);
    else
        c.body.remove_prefix(static_cast<std::size_t>(sent));
    if (output_waiting(c))
        return true;
    c.out_sent = c.out_size = 0;
    if (c.close_after)
        finish(c, now_ns);
    else if (c.stage == Stage::http)
    {
        c.active = false;
        c.deadline_ns = now_ns + 20 * kSecond;
    }
    return true;
}

void Server::consume(Connection &c, std::size_t bytes) noexcept
{
    c.in_size -= bytes;
    if (c.in_size != 0)
        std::memmove(c.in.data(), c.in.data() + bytes, c.in_size);
}

void Server::finish(Connection &c, std::int64_t now_ns) noexcept
{
    if (c.phone >= 0)
    {
        phones_.disconnected(c.phone, now_ns);
        log_event("singer %d: connection closed", c.phone + 1);
        c.phone = -1;
    }
    ERR_clear_error();
    (void)SSL_shutdown(c.ssl);
    c.stage = Stage::closing;
    c.deadline_ns = now_ns + 2 * kSecond;
}
} // namespace hui::net
