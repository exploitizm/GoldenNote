// GoldenNote - Phone Host: the HTTPS and WebSocket server the phones talk to.
// Copyright (C) 2026 GoldenNote contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// One thread with non-blocking sockets. OpenSSL never touches a socket: it reads and writes
// two fixed buffers per connection, and the thread moves bytes between those and the
// network. So a slow phone can't hold up the others, the memory is bounded, and the console
// needs no more than its plain socket calls.

#pragma once

#include "net/address.hpp"
#include "net/companion.hpp"
#include "net/identity.hpp"
#include "net/phones.hpp"
#include "net/rate_limit.hpp"
#include "net/snapshot.hpp"

#include <array>
#include <string>
#include <atomic>
#include <cstddef>
#include <cstdint>
#include <pthread.h>
#include <string_view>

typedef struct ssl_st SSL;
typedef struct bio_st BIO;

namespace hui::net
{
constexpr std::size_t kMaxConnections = 24;
constexpr std::size_t kMaxFiles = 8;
constexpr std::size_t kMaxPorts = 6;

// One file of the page, kept in memory by the caller. Nothing else can be fetched.
struct PageFile
{
    std::string_view path; // "/phone.js"; "/" is the page itself
    std::string_view type;
    std::string_view body;
};

struct ServerConfig
{
    const char *page_root = nullptr;
    std::shared_ptr<Companion> companion{};
    PageFile files[kMaxFiles];
    std::size_t file_count = 0;
    // Tried in this order.
    std::uint16_t ports[kMaxPorts] = {8443, 9443, 10443, 18443, 28443, 38443};
    std::size_t port_count = kMaxPorts;
    // One line of text. Called on the server's thread only; nullptr for none.
    void (*log)(const char *line) = nullptr;
    AddressSearch (*find_address)() = hui::net::find_address; // replaced by the tests
};

enum class ServerState
{
    starting,
    running,
    no_network, // waiting for an address on a home network
    no_port,    // has an address, but no port would open; keeps trying
    unsafe,     // no trustworthy random numbers: refuses to run
    failed,     // key or certificate could not be made
    stopped,
};

struct Counters
{
    std::uint32_t accepted = 0;
    std::uint32_t refused_subnet = 0;
    std::uint32_t refused_rate = 0;
    std::uint32_t refused_full = 0;
    std::uint32_t handshakes = 0;
    std::uint32_t handshakes_failed = 0;
    std::uint32_t warnings = 0; // of those failed, the phone showed the certificate warning
    std::uint32_t pages = 0;    // "/" was sent
    std::uint32_t requests = 0;
    std::uint32_t bad_requests = 0;
    std::uint32_t websockets = 0;
    std::uint32_t bad_messages = 0;
    std::uint32_t wrong_codes = 0;
    std::uint32_t full = 0; // a fifth singer was turned away
    std::uint32_t timeouts = 0;
    std::uint32_t listens = 0; // times the port was opened
    std::uint32_t accept_errors = 0;
    std::uint32_t stalls = 0; // the thread didn't run for over a second
    std::uint32_t longest_stall_ms = 0;
};

struct ServerStatus
{
    ServerState state = ServerState::starting;
    char link[64] = {}; // https://address:port/?c=code
    char address[16] = {};
    std::uint16_t port = 0;
    std::uint32_t link_number = 0; // goes up when the link changes
    unsigned open_connections = 0;
    std::uint32_t key_us = 0;
    std::uint32_t certificate_us = 0;
    std::uint32_t handshake_ms = 0;      // the last one, from accept to done, with the network
    std::uint32_t handshake_work_us = 0; // the processor's part of it
    std::uint32_t load_permille = 0;     // of one core, the server's thread, last 10 seconds
    Counters counters{};
    PhoneStats phones[kMaxPhones]{};
};

struct Reading
{
    int phone;
    unsigned generation;
    std::int64_t us;
    float power, purity;
};
// One per millisecond and phone while measuring: 2 s of four phones, as the notes have 2.5 s.
constexpr std::size_t kReadingRing = 8192;
class Server
{
  public:
    Server() = default;
    ~Server()
    {
        stop();
    }
    // Bit n: phone n measures. Any set of them at once.
    void calibrate(unsigned phones)
    {
        measuring_.store(phones);
    }
    bool read(Reading &reading)
    {
        return readings_.pop(reading);
    }
    [[nodiscard]] std::uint64_t readings_dropped() const noexcept
    {
        return readings_.dropped();
    }
    // The phone keeps its delay itself. kForget: it isn't calibrated any more.
    static constexpr int kForget = -2;
    void save(int phone, unsigned generation, int ms)
    {
        // Tag the command so that a replacement never inherits the previous delay.
        // 0 is no command at all, 1 is kForget.
        const unsigned command = ms == kForget ? 1 : unsigned(ms + 2);
        saved_[phone].store((std::uint64_t(generation) << 32) | command);
    }

    Server(const Server &) = delete;
    Server &operator=(const Server &) = delete;

    // Starts the thread and returns at once: making the key, finding the address and opening
    // the port all happen there, again and again until they work. 0 or the pthread error.
    int start(const ServerConfig &config) noexcept;
    // Closes everything and waits for the thread. May be followed by start().
    void stop() noexcept;
    // stop() in two parts for a caller that must not wait: once finished() says so, stop()
    // returns at once.
    void request_stop() noexcept
    {
        stop_.store(true, std::memory_order_relaxed);
    }
    [[nodiscard]] bool finished() const noexcept
    {
        return finished_.load(std::memory_order_acquire);
    }
    // The number the page shows: the singer (from 1), or kNotSinging. Until the game has
    // decided it is the phone's own number.
    static constexpr int kNotSinging = -1;
    void assign(int phone, int singer)
    {
        singers_[phone].store(singer);
    }
    void hold_places(bool on)
    {
        hold_.store(on);
    }

    // Frame thread only.
    bool pop(NoteFrame &frame) noexcept
    {
        return ring_.pop(frame);
    }
    [[nodiscard]] std::uint64_t notes_dropped() const noexcept
    {
        return ring_.dropped();
    }
    const ServerStatus &status() noexcept
    {
        return status_.read();
    }

  private:
    enum class Stage : std::uint8_t
    {
        unused,
        handshake,
        http,
        websocket,
        closing, // the last bytes are going out
    };

    struct Connection
    {
        int socket = -1;
        Stage stage = Stage::unused;
        SSL *ssl = nullptr;
        BIO *network = nullptr; // our end of the two fixed buffers
        std::uint32_t address = 0;
        bool peer_finished = false;
        bool close_after = false; // after the current answer
        bool shutdown_started = false;
        bool active = false;     // a request or an answer is under way
        bool unfinished = false; // to be served again without waiting
        int phone = -1;          // joined over this WebSocket
        std::uint64_t told = 0;  // the orders() in the last message
        std::int64_t opened_ns = 0;
        std::int64_t deadline_ns = 0; // gone when this passes
        std::int64_t next_ping_ns = 0;
        std::int64_t work_ns = 0;
        TokenBucket messages{40, 120};
        std::size_t in_size = 0;
        std::size_t out_size = 0;
        std::size_t out_sent = 0;
        std::shared_ptr<PartyCall> call;
        std::string response;
        std::string_view body; // a page file still to send
        std::array<char, kMaxHead + kMaxMessage> in{};
        std::array<char, 2048> out{};
    };

    static void *thread_main(void *self) noexcept;
    void run() noexcept;
    void log(const char *format, ...) noexcept __attribute__((format(printf, 2, 3)));
    void log_event(const char *format, ...) noexcept __attribute__((format(printf, 2, 3)));

    // Getting on the network.
    bool prepare_identity() noexcept;
    void check_network(std::int64_t now_ns, bool reopen) noexcept;
    bool use_address(const Interface &interface) noexcept;
    void open_port(std::int64_t now_ns) noexcept;
    int listen_on(std::uint16_t port) noexcept;
    void close_listener() noexcept;
    void update_link() noexcept;

    // Connections.
    void accept_waiting(std::int64_t now_ns) noexcept;
    void admit(int socket, std::uint32_t address, std::int64_t now_ns) noexcept;
    Connection *free_connection() noexcept;
    void close_connection(Connection &c, std::int64_t now_ns) noexcept;
    void serve(Connection &c, std::int64_t now_ns) noexcept;
    bool move_bytes(Connection &c) noexcept;
    bool step(Connection &c, std::int64_t now_ns) noexcept;
    bool do_handshake(Connection &c, std::int64_t now_ns) noexcept;
    bool read_some(Connection &c, std::int64_t now_ns) noexcept;
    bool write_some(Connection &c, std::int64_t now_ns) noexcept;
    static bool output_waiting(const Connection &c) noexcept;
    static void consume(Connection &c, std::size_t bytes) noexcept;
    void finish(Connection &c, std::int64_t now_ns) noexcept;

    // HTTP.
    bool do_http(Connection &c, std::int64_t now_ns) noexcept;
    void answer(Connection &c, int code, std::string_view type, std::string_view body,
                bool copy_body) noexcept;
    void refuse(Connection &c, int code) noexcept;
    void get(Connection &c, const HttpHead &head, std::int64_t now_ns) noexcept;
    void post(Connection &c, const HttpHead &head, std::string_view body,
              std::int64_t now_ns) noexcept;
    void upgrade(Connection &c, const HttpHead &head, std::int64_t now_ns) noexcept;

    // WebSocket.
    bool do_websocket(Connection &c, std::int64_t now_ns) noexcept;
    void on_message(Connection &c, std::string_view text, std::int64_t now_ns) noexcept;
    bool ws_send(Connection &c, std::uint8_t kind, std::string_view payload) noexcept;
    void ws_close(Connection &c, std::uint16_t code, std::int64_t now_ns) noexcept;

    enum class Join
    {
        ok,
        wrong_code,
        blocked,
        full,
    };
    Join try_join(const Message &message, std::uint32_t address, bool by_post, std::int64_t now_ns,
                  int &phone) noexcept;

    void timers(std::int64_t now_ns) noexcept;
    void publish() noexcept;
    void log_summary(std::int64_t now_ns) noexcept;

    bool load_page() noexcept;
    // What the game wants of a phone, as one number: another number is told at once.
    std::uint64_t orders(int phone) const noexcept;
    int reply(char *out, std::size_t size, int phone) noexcept;
    BatchResult receive(int phone, const Message &message, std::int64_t now) noexcept;
    std::array<std::string, 7> files_;
    std::array<std::atomic<int>, kMaxPhones> singers_{};
    std::atomic<unsigned> measuring_{0};
    std::atomic<bool> hold_{false};
    std::array<std::atomic<std::uint64_t>, kMaxPhones> saved_{};
    SpscRing<Reading, kReadingRing> readings_;
    ServerConfig config_{};
    pthread_t thread_{};
    bool thread_started_ = false;
    std::atomic<bool> stop_{false};
    std::atomic<bool> finished_{false};

    Identity identity_;
    char code_[kCodeLength + 1] = {};
    char host_[32] = {};   // "10.0.1.20:8443"
    char origin_[40] = {}; // "https://10.0.1.20:8443"
    Interface interface_{};
    std::uint16_t port_ = 0;
    int listener_ = -1;
    unsigned same_port_tries_ = 0;

    std::array<Connection, kMaxConnections> connections_{};
    Guests guests_;
    TokenBucket all_connections_{32, 64};
    NoteRing ring_;
    Phones phones_{ring_};
    ServerStatus now_{}; // the server thread's own copy
    Snapshot<ServerStatus> status_;

    std::int64_t next_network_check_ns_ = 0;
    std::int64_t next_publish_ns_ = 0;
    std::int64_t next_summary_ns_ = 0;
    std::int64_t accept_again_ns_ = 0;
    std::int64_t summary_start_ns_ = 0;
    std::int64_t summary_work_ns_ = 0;
    std::uint32_t logged_requests_ = 0;
    TokenBucket log_events_{2, 40};
    bool first_accept_logged_ = false;
    bool first_io_logged_ = false;
    int last_route_error_ = 0;
    bool had_network_ = true;
};

// CLOCK_MONOTONIC, as the game and /clock use it.
std::int64_t monotonic_ns() noexcept;
} // namespace hui::net
