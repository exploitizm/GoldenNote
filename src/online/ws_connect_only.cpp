// GoldenNote - RFC 6455 WebSocket transport over libcurl CURLOPT_CONNECT_ONLY = 1.
// Copyright (C) 2026 GoldenNote contributors
// SPDX-License-Identifier: GPL-3.0-or-later

#include "online/ws_connect_only.hpp"

#if !defined(__PROSPERO__) && !defined(_WIN32)

#include "online/clock.hpp"
#include "online/protocol.hpp"
#include "online/ws_codec.hpp"

#include "net/curl_defaults.h"

#if defined(__PS4__)
#include "ca_bundle.hpp"
#endif

#include <curl/curl.h>
#include <fcntl.h>
#include <poll.h>
#include <unistd.h>

#include <algorithm>
#include <array>
#include <cerrno>
#include <cstdint>
#include <cstring>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace hui::online
{

namespace
{

constexpr int kPollStepMs = 25;
constexpr std::int64_t kHandshakeTimeoutMs = 15000;
constexpr std::int64_t kSendTimeoutMs = 5000;

void ensure_curl_global()
{
#if defined(__PS4__)
    hui::ps4::init_curl_once();
#else
    static const bool ready = []()
    {
        curl_global_init(CURL_GLOBAL_DEFAULT);
        return true;
    }();
    (void)ready;
#endif
}

bool fill_random_bytes(std::uint8_t *dst, std::size_t len)
{
    if (len == 0)
        return true;
    const int fd = ::open("/dev/urandom", O_RDONLY);
    if (fd < 0)
        return false;
    std::size_t got = 0;
    while (got < len)
    {
        const ssize_t n = ::read(fd, dst + got, len - got);
        if (n < 0)
        {
            if (errno == EINTR)
                continue;
            break;
        }
        if (n == 0)
            break;
        got += static_cast<std::size_t>(n);
    }
    ::close(fd);
    return got == len;
}

int on_progress(void *clientp, curl_off_t, curl_off_t, curl_off_t, curl_off_t)
{
    const auto *abort = static_cast<const std::atomic<bool> *>(clientp);
    return (abort != nullptr && abort->load(std::memory_order_relaxed)) ? 1 : 0;
}

int poll_fd(curl_socket_t sock, short events, int timeout_ms)
{
    pollfd pfd{};
    pfd.fd = sock;
    pfd.events = events;
    for (;;)
    {
        const int rc = ::poll(&pfd, 1, timeout_ms);
        if (rc < 0 && errno == EINTR)
            continue;
        return rc;
    }
}

class ConnectOnlyWsConnection final : public WsConnection
{
  public:
    explicit ConnectOnlyWsConnection(ConnectOnlyWsConfig config) : config_(std::move(config))
    {
    }

    ~ConnectOnlyWsConnection() override
    {
        close();
    }

    WsOpenResult connect(const std::string &url,
                         const std::vector<std::pair<std::string, std::string>> &headers,
                         const std::atomic<bool> &abort) override
    {
        close();
        ensure_curl_global();

        WsOpenResult res;
        if (abort.load(std::memory_order_relaxed))
        {
            res.transport_err = "aborted";
            return res;
        }

        const auto parsed = parse_ws_url(url);
        if (!parsed)
        {
            res.transport_err = "invalid url";
            return res;
        }

        if (parsed->secure && config_.require_ca_bundle && config_.ca_bundle_path.empty())
        {
            res.transport_err = "tls";
            return res;
        }

        std::array<std::uint8_t, 16> key_rand{};
        if (!fill_random_bytes(key_rand.data(), key_rand.size()))
        {
            res.transport_err = "random";
            return res;
        }
        const std::string ws_key = make_ws_key(key_rand);
        const std::string expected_accept = compute_ws_accept(ws_key);
        const std::string request = build_ws_handshake_request(*parsed, ws_key, headers);
        if (request.empty())
        {
            res.transport_err = "invalid headers";
            return res;
        }

        handle_ = curl_easy_init();
        if (handle_ == nullptr)
        {
            res.transport_err = "init";
            return res;
        }

        const std::int64_t deadline_ms = steady_now_ms() + kHandshakeTimeoutMs;

        (void)curl_easy_setopt(handle_, CURLOPT_URL, parsed->connect_url.c_str());
        (void)curl_easy_setopt(handle_, CURLOPT_CONNECT_ONLY, 1L);
        // Force HTTP/1.1 ALPN so TLS never negotiates HTTP/2 before our Upgrade request.
        (void)curl_easy_setopt(handle_, CURLOPT_HTTP_VERSION, CURL_HTTP_VERSION_1_1);
        goldennote_curl_defaults(handle_);
        (void)curl_easy_setopt(handle_, CURLOPT_SSL_VERIFYPEER, 1L);
        (void)curl_easy_setopt(handle_, CURLOPT_SSL_VERIFYHOST, 2L);
        if (parsed->secure && !config_.ca_bundle_path.empty())
        {
            (void)curl_easy_setopt(handle_, CURLOPT_CAINFO, config_.ca_bundle_path.c_str());
            (void)curl_easy_setopt(handle_, CURLOPT_CAPATH, nullptr);
        }
#if LIBCURL_VERSION_NUM >= 0x075500
        (void)curl_easy_setopt(handle_, CURLOPT_PROTOCOLS_STR, parsed->secure ? "https" : "http");
#else
        (void)curl_easy_setopt(
            handle_, CURLOPT_PROTOCOLS,
            static_cast<long>(parsed->secure ? CURLPROTO_HTTPS : CURLPROTO_HTTP));
#endif
        (void)curl_easy_setopt(handle_, CURLOPT_CONNECTTIMEOUT, 10L);
        (void)curl_easy_setopt(handle_, CURLOPT_TIMEOUT, 15L);
        (void)curl_easy_setopt(handle_, CURLOPT_NOPROGRESS, 0L);
        (void)curl_easy_setopt(handle_, CURLOPT_XFERINFOFUNCTION, on_progress);
        (void)curl_easy_setopt(handle_, CURLOPT_XFERINFODATA,
                               const_cast<std::atomic<bool> *>(&abort));

        const CURLcode rc = curl_easy_perform(handle_);
        if (rc != CURLE_OK)
        {
            if (rc == CURLE_ABORTED_BY_CALLBACK)
                res.transport_err = "aborted";
            else if (rc == CURLE_OPERATION_TIMEDOUT)
                res.transport_err = "timeout";
            else if (rc == CURLE_SSL_CONNECT_ERROR || rc == CURLE_PEER_FAILED_VERIFICATION ||
                     rc == CURLE_SSL_CERTPROBLEM || rc == CURLE_SSL_CACERT_BADFILE)
                res.transport_err = "tls";
            else
                res.transport_err = "connect";
            teardown();
            return res;
        }

        curl_socket_t sock = CURL_SOCKET_BAD;
        if (curl_easy_getinfo(handle_, CURLINFO_ACTIVESOCKET, &sock) != CURLE_OK ||
            sock == CURL_SOCKET_BAD)
        {
            res.transport_err = "socket";
            teardown();
            return res;
        }
        sock_ = sock;

        // Send HTTP/1.1 Upgrade request.
        if (!send_all_raw(request.data(), request.size(), abort, deadline_ms))
        {
            res.transport_err = abort.load(std::memory_order_relaxed)
                                    ? "aborted"
                                    : (steady_now_ms() >= deadline_ms ? "timeout" : "connect");
            teardown();
            return res;
        }

        // Read HTTP/1.1 Upgrade response head.
        std::string head_buf;
        head_buf.reserve(1024);
        for (;;)
        {
            if (abort.load(std::memory_order_relaxed))
            {
                res.transport_err = "aborted";
                teardown();
                return res;
            }
            const std::int64_t now = steady_now_ms();
            if (now >= deadline_ms)
            {
                res.transport_err = "timeout";
                teardown();
                return res;
            }

            char chunk[2048];
            std::size_t nread = 0;
            const CURLcode rrc = curl_easy_recv(handle_, chunk, sizeof(chunk), &nread);
            if (rrc == CURLE_OK)
            {
                if (nread == 0)
                {
                    res.transport_err = "connect";
                    teardown();
                    return res;
                }
                head_buf.append(chunk, nread);
                const WsHandshakeResponse parsed_resp =
                    parse_ws_handshake_response(head_buf, expected_accept);
                if (parsed_resp.status == WsHandshakeStatus::incomplete)
                    continue;

                res.http_status = parsed_resp.http_status;
                res.room_error = parsed_resp.room_error;
                res.retry_after_s = parsed_resp.retry_after_s;

                if (parsed_resp.status == WsHandshakeStatus::ok)
                {
                    decoder_.reset();
                    if (parsed_resp.head_bytes < head_buf.size())
                    {
                        const std::string_view leftover(head_buf.data() + parsed_resp.head_bytes,
                                                        head_buf.size() - parsed_resp.head_bytes);
                        if (!decoder_.feed(leftover))
                        {
                            res.transport_err = "protocol";
                            teardown();
                            return res;
                        }
                    }
                    res.ok = true;
                    return res;
                }

                if (parsed_resp.status == WsHandshakeStatus::rejected)
                    res.transport_err = "connect";
                else
                    res.transport_err = "protocol";
                teardown();
                return res;
            }

            if (rrc == CURLE_AGAIN)
            {
                const int wait_ms = static_cast<int>(std::min<std::int64_t>(
                    kPollStepMs, std::max<std::int64_t>(1, deadline_ms - now)));
                const int pr = poll_fd(sock_, POLLIN, wait_ms);
                if (pr < 0)
                {
                    res.transport_err = "connect";
                    teardown();
                    return res;
                }
                continue;
            }

            res.transport_err =
                (rrc == CURLE_SSL_CONNECT_ERROR || rrc == CURLE_PEER_FAILED_VERIFICATION)
                    ? "tls"
                    : "connect";
            teardown();
            return res;
        }
    }

    bool send_text(const std::string &text, const std::atomic<bool> &abort) override
    {
        if (handle_ == nullptr || sock_ == CURL_SOCKET_BAD || send_broken_)
            return false;
        return send_frame(WsOpcode::text, text, abort, steady_now_ms() + kSendTimeoutMs);
    }

    WsEvent poll(int timeout_ms, const std::atomic<bool> &abort) override
    {
        WsEvent ev;
        if (handle_ == nullptr || sock_ == CURL_SOCKET_BAD)
        {
            ev.kind = WsPollKind::closed;
            return ev;
        }

        const std::int64_t end_ms = steady_now_ms() + std::max(0, timeout_ms);
        for (;;)
        {
            if (abort.load(std::memory_order_relaxed))
                return ev;

            // Always drain already-buffered bytes before touching the socket: a single
            // TLS record or HTTP 101 read can carry multiple frames.
            const WsDecodedEvent decoded = decoder_.next();
            if (decoded.kind == WsDecodedKind::text)
            {
                ev.kind = WsPollKind::message;
                ev.text = decoded.payload;
                return ev;
            }
            if (decoded.kind == WsDecodedKind::binary)
            {
                continue;
            }
            if (decoded.kind == WsDecodedKind::ping)
            {
                if (!send_broken_ &&
                    !send_frame(WsOpcode::pong, decoded.payload, abort, steady_now_ms() + 1000) &&
                    send_broken_)
                {
                    ev.kind = WsPollKind::error;
                    ev.error = "pong send failed";
                    teardown();
                    return ev;
                }
                continue;
            }
            if (decoded.kind == WsDecodedKind::pong)
            {
                continue;
            }
            if (decoded.kind == WsDecodedKind::close)
            {
                ev.kind = WsPollKind::closed;
                ev.close_code = decoded.close_code;
                if (!send_broken_)
                {
                    const std::string payload = encode_ws_close_payload(1000);
                    (void)send_frame(WsOpcode::close, payload, abort, steady_now_ms() + 200);
                }
                teardown();
                return ev;
            }
            if (decoded.kind == WsDecodedKind::error)
            {
                ev.kind = WsPollKind::error;
                ev.error = decoded.error;
                if (!send_broken_)
                {
                    const std::uint16_t code = (decoded.error == "oversized frame") ? 1009u : 1002u;
                    const std::string payload = encode_ws_close_payload(code);
                    (void)send_frame(WsOpcode::close, payload, abort, steady_now_ms() + 200);
                }
                teardown();
                return ev;
            }

            // Need more bytes from the wire.
            char buf[2048];
            std::size_t nread = 0;
            const CURLcode rc = curl_easy_recv(handle_, buf, sizeof(buf), &nread);
            if (rc == CURLE_OK)
            {
                if (nread == 0)
                {
                    ev.kind = WsPollKind::closed;
                    teardown();
                    return ev;
                }
                if (!decoder_.feed(reinterpret_cast<const std::uint8_t *>(buf), nread))
                {
                    ev.kind = WsPollKind::error;
                    ev.error = "receive buffer overflow";
                    teardown();
                    return ev;
                }
                // Loop immediately: TLS may have more decrypted bytes ready without poll().
                continue;
            }

            if (rc == CURLE_AGAIN)
            {
                const std::int64_t now = steady_now_ms();
                if (now >= end_ms)
                    return ev;
                // Short bounded poll step so we notice `abort` promptly AND retry
                // curl_easy_recv even if TLS buffered bytes invisible to poll().
                const int step =
                    static_cast<int>(std::min<std::int64_t>(kPollStepMs, end_ms - now));
                const int pr = poll_fd(sock_, POLLIN, step);
                if (pr < 0)
                {
                    ev.kind = WsPollKind::error;
                    ev.error = "poll";
                    teardown();
                    return ev;
                }
                continue;
            }

            if (rc == CURLE_GOT_NOTHING)
            {
                ev.kind = WsPollKind::closed;
                teardown();
                return ev;
            }

            ev.kind = WsPollKind::error;
            ev.error = curl_easy_strerror(rc);
            teardown();
            return ev;
        }
    }

    void close() override
    {
        if (handle_ != nullptr && sock_ != CURL_SOCKET_BAD && !send_broken_)
        {
            std::atomic<bool> no_abort{false};
            const std::string payload = encode_ws_close_payload(1000);
            (void)send_frame(WsOpcode::close, payload, no_abort, steady_now_ms() + 200);
        }
        teardown();
    }

  private:
    bool send_frame(WsOpcode opcode, std::string_view payload, const std::atomic<bool> &abort,
                    std::int64_t deadline_ms)
    {
        if (handle_ == nullptr || sock_ == CURL_SOCKET_BAD || send_broken_)
            return false;
        std::array<std::uint8_t, 4> mask{};
        if (!fill_random_bytes(mask.data(), mask.size()))
            return false;
        const std::vector<std::uint8_t> wire = encode_ws_client_frame(opcode, payload, mask);
        if (wire.empty())
            return false;
        return send_all_raw(reinterpret_cast<const char *>(wire.data()), wire.size(), abort,
                            deadline_ms);
    }

    bool send_all_raw(const char *data, std::size_t len, const std::atomic<bool> &abort,
                      std::int64_t deadline_ms)
    {
        std::size_t offset = 0;
        while (offset < len)
        {
            if (abort.load(std::memory_order_relaxed))
            {
                if (offset > 0)
                    send_broken_ = true;
                return false;
            }
            const std::int64_t now = steady_now_ms();
            if (now >= deadline_ms)
            {
                if (offset > 0)
                    send_broken_ = true;
                return false;
            }

            std::size_t sent = 0;
            const CURLcode rc = curl_easy_send(handle_, data + offset, len - offset, &sent);
            if (rc == CURLE_OK)
            {
                if (sent == 0)
                {
                    if (offset > 0)
                        send_broken_ = true;
                    return false;
                }
                offset += sent;
                continue;
            }
            if (rc == CURLE_AGAIN)
            {
                const int step = static_cast<int>(std::min<std::int64_t>(
                    kPollStepMs, std::max<std::int64_t>(1, deadline_ms - now)));
                const int pr = poll_fd(sock_, POLLOUT, step);
                if (pr < 0)
                {
                    if (offset > 0)
                        send_broken_ = true;
                    return false;
                }
                continue;
            }
            if (offset > 0)
                send_broken_ = true;
            return false;
        }
        return true;
    }

    void teardown()
    {
        if (handle_ != nullptr)
        {
            curl_easy_cleanup(handle_);
            handle_ = nullptr;
        }
        sock_ = CURL_SOCKET_BAD;
        send_broken_ = false;
        decoder_.reset();
    }

    ConnectOnlyWsConfig config_;
    CURL *handle_ = nullptr;
    curl_socket_t sock_ = CURL_SOCKET_BAD;
    bool send_broken_ = false;
    WsFrameDecoder decoder_{kMaxServerMessageBytes};
};

} // namespace

std::unique_ptr<WsConnection> make_connect_only_ws_connection(ConnectOnlyWsConfig config)
{
    return std::make_unique<ConnectOnlyWsConnection>(std::move(config));
}

} // namespace hui::online

#endif // !defined(__PROSPERO__) && !defined(_WIN32)
