// GoldenNote - Verified HTTPS/HTTP AVIOContext backed by libcurl.
// Copyright (C) 2026 GoldenNote contributors
// SPDX-License-Identifier: GPL-3.0-or-later

#include "platform/ps5/curl_avio.hpp"

#include "net/curl_defaults.h"

#include "yt/curl_peer.hpp"
#include "yt/log.hpp"

#if defined(__PROSPERO__)
#include "platform/ps5/console_curl.h"
#elif defined(__PS4__)
#include "ca_bundle.hpp"
#endif

#include <curl/curl.h>

extern "C"
{
#include <libavutil/error.h>
#include <libavutil/mem.h>
}

#include <sys/stat.h>

#include <algorithm>
#include <cctype>
#include <cerrno>
#include <cstdio>
#include <cstring>
#include <mutex>

namespace yt
{

namespace
{

constexpr int kAvioBufferBytes = 64 * 1024;
constexpr std::size_t kMaxBufferedBytes = 256 * 1024;
constexpr std::size_t kResumeBufferBytes = 128 * 1024;
constexpr std::size_t kCompactThreshold = 64 * 1024;
constexpr std::int64_t kForwardSkipMax = 64 * 1024;
constexpr int kPollTimeoutMs = 20;
constexpr long kConnectTimeoutS = 15;
constexpr long kLowSpeedTimeS = 15;
constexpr long kMaxRedirects = 10;
constexpr int kMaxReconnects = 3;

std::mutex g_test_ca_mutex;
bool g_test_ca_set = false;
std::string g_test_ca_path;

void ensure_curl_global()
{
    static const bool ready = []()
    {
        curl_global_init(CURL_GLOBAL_DEFAULT);
        return true;
    }();
    (void)ready;
}

bool is_regular_readable_file(const char *path)
{
    if (path == nullptr || path[0] == '\0')
        return false;
    struct stat st
    {
    };
    return stat(path, &st) == 0 && S_ISREG(st.st_mode);
}

bool is_tls_curl_error(CURLcode code)
{
    switch (code)
    {
    case CURLE_SSL_CONNECT_ERROR:
    case CURLE_PEER_FAILED_VERIFICATION:
    case CURLE_SSL_CERTPROBLEM:
    case CURLE_SSL_CIPHER:
    case CURLE_SSL_CACERT_BADFILE:
    case CURLE_SSL_ISSUER_ERROR:
    case CURLE_SSL_PINNEDPUBKEYNOTMATCH:
    case CURLE_SSL_INVALIDCERTSTATUS:
    case CURLE_SSL_ENGINE_NOTFOUND:
    case CURLE_SSL_ENGINE_SETFAILED:
    case CURLE_SSL_ENGINE_INITFAILED:
        return true;
    default:
        return false;
    }
}

bool is_retryable_drop(CURLcode code)
{
    switch (code)
    {
    case CURLE_PARTIAL_FILE:
    case CURLE_RECV_ERROR:
    case CURLE_SEND_ERROR:
    case CURLE_GOT_NOTHING:
    case CURLE_OPERATION_TIMEDOUT:
    case CURLE_HTTP2:
    case CURLE_HTTP2_STREAM:
        return true;
    default:
        return false;
    }
}

bool ascii_istarts_with(const char *text, std::size_t len, const char *prefix)
{
    const std::size_t plen = std::strlen(prefix);
    if (len < plen)
        return false;
    for (std::size_t i = 0; i < plen; ++i)
    {
        const unsigned char a = static_cast<unsigned char>(text[i]);
        const unsigned char b = static_cast<unsigned char>(prefix[i]);
        if (std::tolower(a) != std::tolower(b))
            return false;
    }
    return true;
}

bool parse_nonneg_int64(const char *begin, const char *end, std::int64_t *out)
{
    while (begin < end && (*begin == ' ' || *begin == '\t'))
        ++begin;
    if (begin >= end || *begin < '0' || *begin > '9')
        return false;
    std::int64_t value = 0;
    while (begin < end && *begin >= '0' && *begin <= '9')
    {
        const int digit = *begin - '0';
        if (value > (INT64_MAX - digit) / 10)
            return false;
        value = value * 10 + digit;
        ++begin;
    }
    *out = value;
    return true;
}

std::string format_curl_error(CURLcode code, const char *errbuf)
{
    if (errbuf != nullptr && errbuf[0] != '\0')
        return std::string(errbuf);
    return std::string(curl_easy_strerror(code));
}

} // namespace

void curl_avio_set_ca_file_for_test(const char *path)
{
    std::lock_guard<std::mutex> lock(g_test_ca_mutex);
    if (path == nullptr)
    {
        g_test_ca_set = false;
        g_test_ca_path.clear();
    }
    else
    {
        g_test_ca_set = true;
        g_test_ca_path = path;
    }
}

bool is_http_url(const std::string &url)
{
    return url.rfind("https://", 0) == 0 || url.rfind("http://", 0) == 0;
}

std::string sanitize_url_for_log(const std::string &url)
{
    const std::size_t scheme_end = url.find("://");
    if (scheme_end == std::string::npos)
        return "<local>";
    const std::size_t host_start = scheme_end + 3;
    std::size_t host_end = url.find_first_of("/?#", host_start);
    if (host_end == std::string::npos)
        host_end = url.size();
    std::size_t actual_start = host_start;
    const std::size_t at = url.find('@', host_start);
    if (at != std::string::npos && at < host_end)
        actual_start = at + 1;
    return url.substr(actual_start, host_end - actual_start);
}

CurlAvio::CurlAvio()
{
    static_assert(sizeof(errbuf_) >= CURL_ERROR_SIZE, "errbuf_ too small for libcurl");
}

CurlAvio::~CurlAvio()
{
    close();
}

bool CurlAvio::interrupted() const
{
    return interrupt_cb_ != nullptr && interrupt_cb_(interrupt_opaque_) != 0;
}

std::size_t CurlAvio::buffered_bytes() const
{
    return buf_.size() - buf_head_;
}

void CurlAvio::compact_buffer()
{
    if (buf_head_ == 0)
        return;
    if (buf_head_ >= buf_.size())
    {
        buf_.clear();
        buf_head_ = 0;
    }
    else if (buf_head_ >= kCompactThreshold)
    {
        const std::size_t remaining = buf_.size() - buf_head_;
        std::memmove(buf_.data(), buf_.data() + buf_head_, remaining);
        buf_.resize(remaining);
        buf_head_ = 0;
    }
}

void CurlAvio::maybe_unpause()
{
    if (paused_ && active_ && easy_ != nullptr && buffered_bytes() < kResumeBufferBytes)
    {
        paused_ = false;
        (void)curl_easy_pause(easy_, CURLPAUSE_CONT);
    }
}

bool CurlAvio::configure_tls(std::string *error)
{
    goldennote_curl_defaults(easy_);
    (void)curl_easy_setopt(easy_, CURLOPT_SSL_VERIFYPEER, 1L);
    (void)curl_easy_setopt(easy_, CURLOPT_SSL_VERIFYHOST, 2L);
    (void)curl_easy_setopt(easy_, CURLOPT_FOLLOWLOCATION, 1L);
    (void)curl_easy_setopt(easy_, CURLOPT_MAXREDIRS, kMaxRedirects);
    (void)curl_easy_setopt(easy_, CURLOPT_CONNECTTIMEOUT, kConnectTimeoutS);
    (void)curl_easy_setopt(easy_, CURLOPT_LOW_SPEED_LIMIT, 1L);
    (void)curl_easy_setopt(easy_, CURLOPT_LOW_SPEED_TIME, kLowSpeedTimeS);
    (void)curl_easy_setopt(easy_, CURLOPT_ERRORBUFFER, errbuf_);
    (void)curl_easy_setopt(easy_, CURLOPT_HEADERFUNCTION, &CurlAvio::on_header);
    (void)curl_easy_setopt(easy_, CURLOPT_HEADERDATA, this);
    (void)curl_easy_setopt(easy_, CURLOPT_WRITEFUNCTION, &CurlAvio::on_write);
    (void)curl_easy_setopt(easy_, CURLOPT_WRITEDATA, this);

    const bool starts_https = url_.rfind("https://", 0) == 0;
#if LIBCURL_VERSION_NUM >= 0x075500
    (void)curl_easy_setopt(easy_, CURLOPT_PROTOCOLS_STR, starts_https ? "https" : "http,https");
    (void)curl_easy_setopt(easy_, CURLOPT_REDIR_PROTOCOLS_STR,
                           starts_https ? "https" : "http,https");
#else
    const long allowed =
        static_cast<long>(starts_https ? CURLPROTO_HTTPS : (CURLPROTO_HTTP | CURLPROTO_HTTPS));
    (void)curl_easy_setopt(easy_, CURLOPT_PROTOCOLS, allowed);
    (void)curl_easy_setopt(easy_, CURLOPT_REDIR_PROTOCOLS, allowed);
#endif

    // Test-only CA bundle override (takes precedence so local TLS tests work identically on all
    // host platforms without trusting the system store).
    bool use_test_ca = false;
    std::string test_ca;
    {
        std::lock_guard<std::mutex> lock(g_test_ca_mutex);
        if (g_test_ca_set)
        {
            use_test_ca = true;
            test_ca = g_test_ca_path;
        }
    }
    if (use_test_ca)
    {
        if (!is_regular_readable_file(test_ca.c_str()))
        {
            tls_failed_ = true;
            last_error_ = "tls: certificate list missing";
            if (error != nullptr)
                *error = last_error_;
            log::line("ffmpeg: tls failed host=%s: certificate list missing", host_label_.c_str());
            return false;
        }
        (void)curl_easy_setopt(easy_, CURLOPT_CAINFO, test_ca.c_str());
        (void)curl_easy_setopt(easy_, CURLOPT_CAPATH, nullptr);
        return true;
    }

#if defined(__PROSPERO__)
    console_curl_setup(easy_);
    const char *ca = console_curl_ca_file();
    if (!is_regular_readable_file(ca))
    {
        tls_failed_ = true;
        last_error_ = "tls: certificate list missing";
        if (error != nullptr)
            *error = last_error_;
        log::line("ffmpeg: tls failed host=%s: certificate list missing", host_label_.c_str());
        return false;
    }
#elif defined(__PS4__)
    const char *ca = hui::ps4::ca_bundle_path();
    if (!is_regular_readable_file(ca))
    {
        tls_failed_ = true;
        last_error_ = "tls: certificate list missing";
        if (error != nullptr)
            *error = last_error_;
        log::line("ffmpeg: tls failed host=%s: certificate list missing", host_label_.c_str());
        return false;
    }
    (void)curl_easy_setopt(easy_, CURLOPT_CAINFO, ca);
    (void)curl_easy_setopt(easy_, CURLOPT_CAPATH, nullptr);
#elif defined(_WIN32)
    (void)curl_easy_setopt(easy_, CURLOPT_CAINFO, nullptr);
    (void)curl_easy_setopt(easy_, CURLOPT_CAPATH, nullptr);
    (void)curl_easy_setopt(easy_, CURLOPT_SSL_OPTIONS, static_cast<long>(CURLSSLOPT_NATIVE_CA));
#else
    // Linux: libcurl's built-in system CA store with strict verification already enabled above.
#endif

    return true;
}

std::size_t CurlAvio::on_header(char *buffer, std::size_t size, std::size_t nitems, void *user)
{
    const std::size_t total = size * nitems;
    auto *self = static_cast<CurlAvio *>(user);
    if (total == 0 || self == nullptr)
        return total;

    const char *end = buffer + total;
    while (end > buffer && (end[-1] == '\r' || end[-1] == '\n'))
        --end;
    const std::size_t len = static_cast<std::size_t>(end - buffer);

    if (len == 0)
    {
        // End of a header block. Redirects (3xx) and 1xx responses are followed by another block.
        if (self->status_code_ >= 200 && (self->status_code_ < 300 || self->status_code_ >= 400))
        {
            self->headers_complete_ = true;
        }
        return total;
    }

    if (len >= 5 && std::memcmp(buffer, "HTTP/", 5) == 0)
    {
        self->status_code_ = 0;
        self->headers_complete_ = false;
        self->resp_content_length_ = -1;
        self->resp_range_start_ = -1;
        self->resp_range_total_ = -1;
        self->resp_accept_ranges_ = false;
        const char *sp = static_cast<const char *>(std::memchr(buffer, ' ', len));
        if (sp != nullptr)
        {
            std::int64_t code = 0;
            if (parse_nonneg_int64(sp + 1, end, &code))
                self->status_code_ = static_cast<long>(code);
        }
        return total;
    }

    if (ascii_istarts_with(buffer, len, "Content-Length:"))
    {
        std::int64_t cl = -1;
        if (parse_nonneg_int64(buffer + 15, end, &cl))
            self->resp_content_length_ = cl;
    }
    else if (ascii_istarts_with(buffer, len, "Accept-Ranges:"))
    {
        const char *val = buffer + 14;
        while (val < end && (*val == ' ' || *val == '\t'))
            ++val;
        if (ascii_istarts_with(val, static_cast<std::size_t>(end - val), "bytes"))
            self->resp_accept_ranges_ = true;
    }
    else if (ascii_istarts_with(buffer, len, "Content-Range:"))
    {
        // Format: "bytes <start>-<end>/<total>"
        const char *val = buffer + 14;
        while (val < end && (*val == ' ' || *val == '\t'))
            ++val;
        if (ascii_istarts_with(val, static_cast<std::size_t>(end - val), "bytes"))
        {
            val += 5;
            std::int64_t start = -1;
            if (parse_nonneg_int64(val, end, &start))
                self->resp_range_start_ = start;
            const char *slash = static_cast<const char *>(
                std::memchr(val, '/', static_cast<std::size_t>(end - val)));
            if (slash != nullptr)
            {
                std::int64_t total_len = -1;
                if (parse_nonneg_int64(slash + 1, end, &total_len))
                    self->resp_range_total_ = total_len;
            }
        }
    }
    return total;
}

std::size_t CurlAvio::on_write(char *ptr, std::size_t size, std::size_t nmemb, void *user)
{
    const std::size_t bytes = size * nmemb;
    auto *self = static_cast<CurlAvio *>(user);
    if (bytes == 0 || self == nullptr)
        return 0;

    // A body byte implies final response headers are complete.
    self->headers_complete_ = true;

    if (self->status_code_ >= 400)
        return 0; // abort error body promptly

    if (self->buffered_bytes() >= kMaxBufferedBytes)
    {
        self->paused_ = true;
        return CURL_WRITEFUNC_PAUSE;
    }

    const std::size_t old_size = self->buf_.size();
    self->buf_.resize(old_size + bytes);
    std::memcpy(self->buf_.data() + old_size, ptr, bytes);
    self->stream_pos_ += static_cast<std::int64_t>(bytes);
    self->consecutive_reconnects_ = 0;
    return bytes;
}

void CurlAvio::stop_transfer()
{
    if (active_ && multi_ != nullptr && easy_ != nullptr)
    {
        (void)curl_multi_remove_handle(multi_, easy_);
        active_ = false;
    }
    paused_ = false;
    buf_.clear();
    buf_head_ = 0;
}

bool CurlAvio::start_transfer(std::int64_t offset, std::string *error)
{
    stop_transfer();
    errbuf_[0] = '\0';
    status_code_ = 0;
    headers_complete_ = false;
    resp_content_length_ = -1;
    resp_range_start_ = -1;
    resp_range_total_ = -1;
    resp_accept_ranges_ = false;
    request_offset_ = offset;
    pos_ = offset;
    stream_pos_ = offset;
    eof_ = false;

    // Send "Range: bytes=<offset>-" even for offset 0 (matching FFmpeg's http.c):
    // googlevideo.com otherwise delays the first audio chunk by ~450 ms.
    const std::string range = std::to_string(offset) + "-";
    (void)curl_easy_setopt(easy_, CURLOPT_URL, url_.c_str());
    (void)curl_easy_setopt(easy_, CURLOPT_RANGE, range.c_str());

    const CURLMcode mc = curl_multi_add_handle(multi_, easy_);
    if (mc != CURLM_OK)
    {
        last_error_ = std::string("curl_multi_add_handle: ") + curl_multi_strerror(mc);
        if (error != nullptr)
            *error = last_error_;
        return false;
    }
    active_ = true;
    return true;
}

bool CurlAvio::handle_completion(int curl_code_int, std::string *error)
{
    const CURLcode code = static_cast<CURLcode>(curl_code_int);
    if (active_ && multi_ != nullptr && easy_ != nullptr)
    {
        (void)curl_multi_remove_handle(multi_, easy_);
        active_ = false;
    }
    paused_ = false;

    long status = status_code_;
    if (status == 0 && easy_ != nullptr)
        (void)curl_easy_getinfo(easy_, CURLINFO_RESPONSE_CODE, &status);

    if (is_tls_curl_error(code))
    {
        tls_failed_ = true;
        const std::string detail = format_curl_error(code, errbuf_);
        last_error_ = "tls: " + detail;
        if (error != nullptr)
            *error = last_error_;
        log::line("ffmpeg: tls failed host=%s: %s", host_label_.c_str(), detail.c_str());
        return false;
    }

    if (status >= 400)
    {
        log::line("media connection ip=%s http=%ld", curl_peer_family(easy_), status);
        last_error_ = "http: status " + std::to_string(status);
        if (error != nullptr)
            *error = last_error_;
        log::line("ffmpeg: http error host=%s status=%ld", host_label_.c_str(), status);
        return false;
    }

    if (code == CURLE_OK)
    {
        if (total_size_ >= 0 && stream_pos_ < total_size_)
        {
            // Server closed early before Content-Length: treat as a retryable drop.
            return true;
        }
        eof_ = true;
        return true;
    }

    if (is_retryable_drop(code))
        return true;

    const std::string detail = format_curl_error(code, errbuf_);
    last_error_ = "network: " + detail;
    if (error != nullptr)
        *error = last_error_;
    log::line("ffmpeg: curl_avio failed host=%s: %s (%d)", host_label_.c_str(), detail.c_str(),
              static_cast<int>(code));
    return false;
}

bool CurlAvio::wait_for_headers(std::string *error)
{
    while (active_ && !headers_complete_)
    {
        if (interrupted())
        {
            stop_transfer();
            last_error_ = "interrupted";
            if (error != nullptr)
                *error = last_error_;
            return false;
        }

        int running = 0;
        const CURLMcode mc = curl_multi_perform(multi_, &running);
        if (mc != CURLM_OK)
        {
            stop_transfer();
            last_error_ = std::string("curl_multi_perform: ") + curl_multi_strerror(mc);
            if (error != nullptr)
                *error = last_error_;
            return false;
        }

        int msgs = 0;
        while (CURLMsg *msg = curl_multi_info_read(multi_, &msgs))
        {
            if (msg->msg == CURLMSG_DONE && msg->easy_handle == easy_)
            {
                const CURLcode code = msg->data.result;
                if (!handle_completion(static_cast<int>(code), error))
                    return false;
                if (!headers_complete_)
                {
                    // Finished without headers (e.g. empty reply / dropped before headers).
                    last_error_ = "network: " + format_curl_error(code, errbuf_);
                    if (error != nullptr)
                        *error = last_error_;
                    return false;
                }
            }
        }

        if (headers_complete_ || !active_)
            break;

        (void)curl_multi_poll(multi_, nullptr, 0, kPollTimeoutMs, nullptr);
    }

    if (status_code_ > 0)
        log::line("media connection ip=%s http=%ld", curl_peer_family(easy_), status_code_);
    if (status_code_ >= 400)
    {
        stop_transfer();
        last_error_ = "http: status " + std::to_string(status_code_);
        if (error != nullptr)
            *error = last_error_;
        log::line("ffmpeg: http error host=%s status=%ld", host_label_.c_str(), status_code_);
        return false;
    }

    if (status_code_ == 206)
    {
        if (resp_range_total_ >= 0)
            total_size_ = resp_range_total_;
        else if (resp_content_length_ >= 0)
            total_size_ = request_offset_ + resp_content_length_;
        seekable_ = true;
    }
    else if (status_code_ == 200)
    {
        if (request_offset_ == 0)
        {
            if (resp_content_length_ >= 0)
                total_size_ = resp_content_length_;
            seekable_ = resp_accept_ranges_ || total_size_ > 0;
        }
        else
        {
            // Requested a range, server sent 200 from byte 0 instead of 206.
            seekable_ = false;
            stop_transfer();
            last_error_ = "http: server ignored range request";
            if (error != nullptr)
                *error = last_error_;
            return false;
        }
    }

    if (!tls_logged_ && url_.rfind("https://", 0) == 0)
    {
        tls_logged_ = true;
        const char *eff = nullptr;
        (void)curl_easy_getinfo(easy_, CURLINFO_EFFECTIVE_URL, &eff);
        const std::string eff_host =
            eff != nullptr ? sanitize_url_for_log(std::string(eff)) : host_label_;
        log::line("ffmpeg: tls verified host=%s", eff_host.c_str());
    }

    return true;
}

bool CurlAvio::open(const std::string &url, InterruptFn interrupt_cb, void *interrupt_opaque,
                    std::string *error)
{
    close();
    ensure_curl_global();

    url_ = url;
    host_label_ = sanitize_url_for_log(url);
    interrupt_cb_ = interrupt_cb;
    interrupt_opaque_ = interrupt_opaque;
    total_size_ = -1;
    seekable_ = true;
    eof_ = false;
    tls_failed_ = false;
    tls_logged_ = false;
    consecutive_reconnects_ = 0;
    last_error_.clear();

    multi_ = curl_multi_init();
    easy_ = curl_easy_init();
    if (multi_ == nullptr || easy_ == nullptr)
    {
        last_error_ = "curl init failed";
        if (error != nullptr)
            *error = last_error_;
        close();
        return false;
    }

    if (!configure_tls(error))
    {
        close();
        return false;
    }

    if (!start_transfer(0, error) || !wait_for_headers(error))
    {
        close();
        return false;
    }

    auto *avio_buf = static_cast<std::uint8_t *>(av_malloc(kAvioBufferBytes));
    if (avio_buf == nullptr)
    {
        last_error_ = "out of memory";
        if (error != nullptr)
            *error = last_error_;
        close();
        return false;
    }

    avio_ = avio_alloc_context(avio_buf, kAvioBufferBytes, 0, this, &CurlAvio::avio_read, nullptr,
                               &CurlAvio::avio_seek);
    if (avio_ == nullptr)
    {
        av_free(avio_buf);
        last_error_ = "avio_alloc_context failed";
        if (error != nullptr)
            *error = last_error_;
        close();
        return false;
    }
    avio_->seekable = seekable_ ? AVIO_SEEKABLE_NORMAL : 0;
    return true;
}

void CurlAvio::close()
{
    stop_transfer();
    if (avio_ != nullptr)
    {
        av_freep(&avio_->buffer);
        avio_context_free(&avio_);
    }
    if (easy_ != nullptr)
    {
        curl_easy_cleanup(easy_);
        easy_ = nullptr;
    }
    if (multi_ != nullptr)
    {
        curl_multi_cleanup(multi_);
        multi_ = nullptr;
    }
    interrupt_cb_ = nullptr;
    interrupt_opaque_ = nullptr;
}

int CurlAvio::avio_read(void *opaque, std::uint8_t *buf, int buf_size)
{
    return static_cast<CurlAvio *>(opaque)->read_packet(buf, buf_size);
}

std::int64_t CurlAvio::avio_seek(void *opaque, std::int64_t offset, int whence)
{
    return static_cast<CurlAvio *>(opaque)->seek_to(offset, whence);
}

int CurlAvio::read_packet(std::uint8_t *dst, int size)
{
    if (size <= 0)
        return 0;

    while (buffered_bytes() == 0)
    {
        if (tls_failed_)
            return AVERROR(EIO);
        if (eof_)
            return AVERROR_EOF;
        if (interrupted())
            return AVERROR_EXIT;

        if (!active_)
        {
            if (consecutive_reconnects_ >= kMaxReconnects)
            {
                last_error_ = "network: reconnect limit reached";
                return AVERROR(EIO);
            }
            ++consecutive_reconnects_;
            log::line("ffmpeg: curl_avio reconnect host=%s offset=%lld try=%d/%d",
                      host_label_.c_str(), static_cast<long long>(pos_), consecutive_reconnects_,
                      kMaxReconnects);
            std::string err;
            if (!start_transfer(pos_, &err) || !wait_for_headers(&err))
            {
                if (interrupted())
                    return AVERROR_EXIT;
                return AVERROR(EIO);
            }
            if (buffered_bytes() > 0)
                break;
            if (eof_)
                return AVERROR_EOF;
        }

        int running = 0;
        const CURLMcode mc = curl_multi_perform(multi_, &running);
        if (mc != CURLM_OK)
        {
            stop_transfer();
            last_error_ = std::string("curl_multi_perform: ") + curl_multi_strerror(mc);
            return AVERROR(EIO);
        }

        int msgs = 0;
        while (CURLMsg *msg = curl_multi_info_read(multi_, &msgs))
        {
            if (msg->msg == CURLMSG_DONE && msg->easy_handle == easy_)
            {
                std::string err;
                if (!handle_completion(static_cast<int>(msg->data.result), &err))
                    return AVERROR(EIO);
            }
        }

        if (buffered_bytes() > 0)
            break;
        if (eof_)
            return AVERROR_EOF;
        if (!active_)
            continue; // loop will reconnect at pos_

        (void)curl_multi_poll(multi_, nullptr, 0, kPollTimeoutMs, nullptr);
    }

    const std::size_t take = std::min(static_cast<std::size_t>(size), buffered_bytes());
    std::memcpy(dst, buf_.data() + buf_head_, take);
    buf_head_ += take;
    pos_ += static_cast<std::int64_t>(take);
    compact_buffer();
    maybe_unpause();
    return static_cast<int>(take);
}

std::int64_t CurlAvio::seek_to(std::int64_t offset, int whence)
{
    if (whence == AVSEEK_SIZE)
        return total_size_ >= 0 ? total_size_ : AVERROR(ENOSYS);

    if (tls_failed_)
        return AVERROR(EIO);
    if (!seekable_)
        return AVERROR(ENOSYS);

    std::int64_t target = 0;
    const int base = whence & ~AVSEEK_FORCE;
    if (base == SEEK_SET)
        target = offset;
    else if (base == SEEK_CUR)
        target = pos_ + offset;
    else if (base == SEEK_END)
    {
        if (total_size_ < 0)
            return AVERROR(ENOSYS);
        target = total_size_ + offset;
    }
    else
    {
        return AVERROR(EINVAL);
    }

    if (target < 0)
        return AVERROR(EINVAL);
    if (total_size_ >= 0 && target > total_size_)
        target = total_size_;

    if (target == pos_)
        return pos_;

    // Already inside our unread buffer: zero network cost.
    if (target > pos_ && target <= stream_pos_)
    {
        const std::size_t skip = static_cast<std::size_t>(target - pos_);
        buf_head_ += skip;
        pos_ = target;
        compact_buffer();
        maybe_unpause();
        return pos_;
    }

    // Small forward skip on an active transfer: drain instead of tearing down the request.
    if (target > stream_pos_ && (target - stream_pos_) <= kForwardSkipMax && active_ && !eof_)
    {
        std::uint8_t scratch[4096];
        while (pos_ < target)
        {
            const int want = static_cast<int>(
                std::min<std::int64_t>(target - pos_, static_cast<std::int64_t>(sizeof(scratch))));
            const int got = read_packet(scratch, want);
            if (got < 0)
                return got;
            if (got == 0)
                break;
        }
        return pos_;
    }

    if (total_size_ >= 0 && target == total_size_)
    {
        stop_transfer();
        pos_ = total_size_;
        stream_pos_ = total_size_;
        eof_ = true;
        return pos_;
    }

    std::string err;
    consecutive_reconnects_ = 0;
    if (!start_transfer(target, &err) || !wait_for_headers(&err))
    {
        if (interrupted())
            return AVERROR_EXIT;
        return AVERROR(EIO);
    }
    return pos_;
}

} // namespace yt
