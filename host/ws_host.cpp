// GoldenNote - libcurl WebSocket transport for PC and host tests (CURLOPT_CONNECT_ONLY = 2).
// Copyright (C) 2026 GoldenNote contributors
// SPDX-License-Identifier: GPL-3.0-or-later

#include "online/ws.hpp"

#include "net/curl_defaults.h"

#include "online/protocol.hpp"

#include <poll.h>
#include <curl/curl.h>

#include <algorithm>
#include <cctype>
#include <cstdlib>
#include <cstring>
#include <string>
#include <string_view>

namespace hui::online
{

namespace
{

void ensure_curl_global()
{
    static const bool ready = []()
    {
        curl_global_init(CURL_GLOBAL_DEFAULT);
        return true;
    }();
    (void)ready;
}

bool iequals(std::string_view a, std::string_view b)
{
    if (a.size() != b.size())
        return false;
    for (std::size_t i = 0; i < a.size(); ++i)
    {
        if (std::tolower(static_cast<unsigned char>(a[i])) !=
            std::tolower(static_cast<unsigned char>(b[i])))
            return false;
    }
    return true;
}

std::string_view trim(std::string_view s)
{
    while (!s.empty() &&
           (s.front() == ' ' || s.front() == '\t' || s.front() == '\r' || s.front() == '\n'))
        s.remove_prefix(1);
    while (!s.empty() &&
           (s.back() == ' ' || s.back() == '\t' || s.back() == '\r' || s.back() == '\n'))
        s.remove_suffix(1);
    return s;
}

struct HeaderCapture
{
    std::string room_error;
    int retry_after_s = 0;
};

std::size_t on_header(char *buffer, std::size_t size, std::size_t nitems, void *userdata)
{
    const std::size_t bytes = size * nitems;
    auto *cap = static_cast<HeaderCapture *>(userdata);
    const std::string_view line(buffer, bytes);
    const std::size_t colon = line.find(':');
    if (colon != std::string_view::npos)
    {
        const std::string_view name = trim(line.substr(0, colon));
        const std::string_view val = trim(line.substr(colon + 1));
        if (iequals(name, "X-Room-Error"))
        {
            cap->room_error.assign(val.data(), std::min<std::size_t>(val.size(), 64));
        }
        else if (iequals(name, "Retry-After"))
        {
            int secs = 0;
            for (char c : val)
            {
                if (c < '0' || c > '9')
                {
                    secs = 0;
                    break;
                }
                secs = std::min(86400, secs * 10 + (c - '0'));
            }
            cap->retry_after_s = secs;
        }
    }
    return bytes;
}

int on_progress(void *clientp, curl_off_t, curl_off_t, curl_off_t, curl_off_t)
{
    const auto *abort = static_cast<const std::atomic<bool> *>(clientp);
    return (abort != nullptr && abort->load(std::memory_order_relaxed)) ? 1 : 0;
}

int poll_socket(curl_socket_t sock, short events, int timeout_ms)
{
#if defined(_WIN32)
    hui::net::pollfd pfd{};
    pfd.fd = static_cast<int>(sock);
    pfd.events = events;
    return hui::net::poll(&pfd, 1, timeout_ms);
#else
    pollfd pfd{};
    pfd.fd = sock;
    pfd.events = events;
    return ::poll(&pfd, 1, timeout_ms);
#endif
}

class CurlWsConnection final : public WsConnection
{
  public:
    ~CurlWsConnection() override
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

        handle_ = curl_easy_init();
        if (handle_ == nullptr)
        {
            res.transport_err = "init";
            return res;
        }

        HeaderCapture cap;
        // Suppress any Origin header (server/PROTOCOL.md: requests with Origin are refused).
        curl_slist *hdrs = curl_slist_append(nullptr, "Origin:");
        for (const auto &[k, v] : headers)
        {
            std::string line = k + ": " + v;
            curl_slist *next = curl_slist_append(hdrs, line.c_str());
            if (next != nullptr)
                hdrs = next;
        }

        (void)curl_easy_setopt(handle_, CURLOPT_URL, url.c_str());
        (void)curl_easy_setopt(handle_, CURLOPT_CONNECT_ONLY, 2L);
        goldennote_curl_defaults(handle_);
        (void)curl_easy_setopt(handle_, CURLOPT_SSL_VERIFYPEER, 1L);
        (void)curl_easy_setopt(handle_, CURLOPT_SSL_VERIFYHOST, 2L);
#if defined(_WIN32)
        // Use Windows' own certificate store, matching host/http_host.cpp.
        (void)curl_easy_setopt(handle_, CURLOPT_CAINFO, nullptr);
        (void)curl_easy_setopt(handle_, CURLOPT_CAPATH, nullptr);
        (void)curl_easy_setopt(handle_, CURLOPT_SSL_OPTIONS,
                               static_cast<long>(CURLSSLOPT_NATIVE_CA));
#endif
        (void)curl_easy_setopt(handle_, CURLOPT_CONNECTTIMEOUT, 10L);
        (void)curl_easy_setopt(handle_, CURLOPT_TIMEOUT, 15L);
        (void)curl_easy_setopt(handle_, CURLOPT_HTTPHEADER, hdrs);
        (void)curl_easy_setopt(handle_, CURLOPT_HEADERFUNCTION, on_header);
        (void)curl_easy_setopt(handle_, CURLOPT_HEADERDATA, &cap);
        (void)curl_easy_setopt(handle_, CURLOPT_NOPROGRESS, 0L);
        (void)curl_easy_setopt(handle_, CURLOPT_XFERINFOFUNCTION, on_progress);
        (void)curl_easy_setopt(handle_, CURLOPT_XFERINFODATA,
                               const_cast<std::atomic<bool> *>(&abort));

        const CURLcode rc = curl_easy_perform(handle_);
        curl_slist_free_all(hdrs);

        long status = 0;
        (void)curl_easy_getinfo(handle_, CURLINFO_RESPONSE_CODE, &status);
        res.http_status = status;
        res.room_error = cap.room_error;
        res.retry_after_s = cap.retry_after_s;

        if (rc == CURLE_OK)
        {
            curl_socket_t sock = CURL_SOCKET_BAD;
            if (curl_easy_getinfo(handle_, CURLINFO_ACTIVESOCKET, &sock) == CURLE_OK &&
                sock != CURL_SOCKET_BAD)
            {
                sock_ = sock;
                res.ok = true;
                return res;
            }
            res.transport_err = "socket";
            close();
            return res;
        }

        if (rc == CURLE_ABORTED_BY_CALLBACK)
            res.transport_err = "aborted";
        else if (rc == CURLE_OPERATION_TIMEDOUT)
            res.transport_err = "timeout";
        else if (rc == CURLE_SSL_CONNECT_ERROR || rc == CURLE_PEER_FAILED_VERIFICATION ||
                 rc == CURLE_SSL_CERTPROBLEM)
            res.transport_err = "tls";
        else
            res.transport_err = "connect";

        close();
        return res;
    }

    bool send_text(const std::string &text, const std::atomic<bool> &abort) override
    {
        if (handle_ == nullptr || sock_ == CURL_SOCKET_BAD)
            return false;
        std::size_t offset = 0;
        int idle_waits = 0;
        while (offset < text.size() || (text.empty() && offset == 0))
        {
            if (abort.load(std::memory_order_relaxed))
                return false;
            const std::size_t remaining = text.size() - offset;
            std::size_t sent = 0;
            const unsigned int flags = offset == 0 ? static_cast<unsigned int>(CURLWS_TEXT)
                                                   : static_cast<unsigned int>(CURLWS_CONT);
            const CURLcode rc = curl_ws_send(handle_, text.data() + offset, remaining, &sent,
                                             static_cast<curl_off_t>(remaining), flags);
            if (rc == CURLE_OK)
            {
                offset += sent;
                if (text.empty())
                    break;
                idle_waits = 0;
                continue;
            }
            if (rc == CURLE_AGAIN)
            {
                if (++idle_waits > 200) // 5 seconds without drain
                    return false;
                (void)poll_socket(sock_, POLLOUT, 25);
                continue;
            }
            return false;
        }
        return true;
    }

    WsEvent poll(int timeout_ms, const std::atomic<bool> &abort) override
    {
        WsEvent ev;
        if (handle_ == nullptr || sock_ == CURL_SOCKET_BAD)
        {
            ev.kind = WsPollKind::closed;
            return ev;
        }

        int remaining_ms = std::max(0, timeout_ms);
        for (;;)
        {
            if (abort.load(std::memory_order_relaxed))
                return ev;

            char buf[2048];
            std::size_t nread = 0;
            const curl_ws_frame *meta = nullptr;
            const CURLcode rc = curl_ws_recv(handle_, buf, sizeof(buf), &nread, &meta);

            if (rc == CURLE_OK)
            {
                if (meta == nullptr)
                {
                    ev.kind = WsPollKind::closed;
                    return ev;
                }
                if ((meta->flags & CURLWS_CLOSE) != 0)
                {
                    int code = 0;
                    if (nread >= 2)
                    {
                        code = (static_cast<unsigned char>(buf[0]) << 8) |
                               static_cast<unsigned char>(buf[1]);
                    }
                    ev.kind = WsPollKind::closed;
                    ev.close_code = code;
                    return ev;
                }
                if ((meta->flags & CURLWS_PING) != 0)
                {
                    std::size_t sent = 0;
                    (void)curl_ws_send(handle_, buf, nread, &sent, 0, CURLWS_PONG);
                    continue;
                }
                if ((meta->flags & CURLWS_PONG) != 0)
                {
                    continue;
                }
                if ((meta->flags & CURLWS_TEXT) != 0 || !rx_buf_.empty())
                {
                    if (rx_buf_.size() + nread > kMaxServerMessageBytes)
                    {
                        rx_buf_.clear();
                        ev.kind = WsPollKind::error;
                        ev.error = "oversized frame";
                        return ev;
                    }
                    rx_buf_.append(buf, nread);
                    if ((meta->flags & CURLWS_CONT) == 0 && meta->bytesleft == 0)
                    {
                        ev.kind = WsPollKind::message;
                        ev.text = std::move(rx_buf_);
                        rx_buf_.clear();
                        return ev;
                    }
                }
                continue;
            }

            if (rc == CURLE_AGAIN)
            {
                if (remaining_ms <= 0)
                    return ev;
                const int step = std::min(remaining_ms, 25);
                const int pr = poll_socket(sock_, POLLIN, step);
                remaining_ms -= step;
                if (pr > 0)
                    continue;
                if (pr < 0)
                {
                    ev.kind = WsPollKind::error;
                    ev.error = "poll";
                    return ev;
                }
                if (remaining_ms <= 0)
                    return ev;
                continue;
            }

            if (rc == CURLE_GOT_NOTHING)
            {
                ev.kind = WsPollKind::closed;
                return ev;
            }

            ev.kind = WsPollKind::error;
            ev.error = curl_easy_strerror(rc);
            return ev;
        }
    }

    void close() override
    {
        if (handle_ != nullptr)
        {
            if (sock_ != CURL_SOCKET_BAD)
            {
                std::size_t sent = 0;
                const unsigned char payload[2] = {0x03, 0xe8}; // 1000 normal closure
                (void)curl_ws_send(handle_, payload, sizeof(payload), &sent, 0, CURLWS_CLOSE);
            }
            curl_easy_cleanup(handle_);
            handle_ = nullptr;
        }
        sock_ = CURL_SOCKET_BAD;
        rx_buf_.clear();
    }

  private:
    CURL *handle_ = nullptr;
    curl_socket_t sock_ = CURL_SOCKET_BAD;
    std::string rx_buf_;
};

} // namespace

std::unique_ptr<WsConnection> make_ws_connection()
{
    return std::make_unique<CurlWsConnection>();
}

} // namespace hui::online
