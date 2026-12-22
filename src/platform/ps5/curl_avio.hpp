// GoldenNote - Verified HTTPS/HTTP AVIOContext backed by libcurl.
// Copyright (C) 2026 GoldenNote contributors
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

#include <cstdint>
#include <string>
#include <vector>

extern "C"
{
#include <libavformat/avio.h>
}

typedef void CURL;
typedef void CURLM;

namespace yt
{

// Test-only hook: points CurlAvio at a custom CA bundle PEM file.
// Passing "" simulates a missing CA list; passing nullptr restores the platform default.
// Never wired to any user setting or CLI option.
void curl_avio_set_ca_file_for_test(const char *path);

// Sanitizes a URL to "scheme://host[:port]" (stripping userinfo, path, query, and tokens)
// so logs never record credentials or signed query parameters.
std::string sanitize_url_for_log(const std::string &url);

// True if `url` uses http:// or https://.
bool is_http_url(const std::string &url);

// Custom FFmpeg AVIOContext reading HTTP/HTTPS streams through libcurl so that
// certificate chain, expiry, and hostname verification run identically on PS5,
// PS4, Linux, and Windows, including across redirects, seeks, and reconnects.
//
// Threading: one owner at a time, matching the AVFormatContext that holds it.
class CurlAvio
{
  public:
    using InterruptFn = int (*)(void *opaque);

    CurlAvio();
    ~CurlAvio();
    CurlAvio(const CurlAvio &) = delete;
    CurlAvio &operator=(const CurlAvio &) = delete;

    // Opens `url`, performs TLS verification, and waits for the final HTTP headers.
    // On failure, writes a concise reason to *error and returns false.
    bool open(const std::string &url, InterruptFn interrupt_cb, void *interrupt_opaque,
              std::string *error);

    void close();

    AVIOContext *avio_context() const
    {
        return avio_;
    }

    const std::string &last_error() const
    {
        return last_error_;
    }

    bool tls_failed() const
    {
        return tls_failed_;
    }

  private:
    static int avio_read(void *opaque, std::uint8_t *buf, int buf_size);
    static std::int64_t avio_seek(void *opaque, std::int64_t offset, int whence);
    static std::size_t on_header(char *buffer, std::size_t size, std::size_t nitems, void *user);
    static std::size_t on_write(char *ptr, std::size_t size, std::size_t nmemb, void *user);

    int read_packet(std::uint8_t *dst, int size);
    std::int64_t seek_to(std::int64_t offset, int whence);

    bool configure_tls(std::string *error);
    bool start_transfer(std::int64_t offset, std::string *error);
    void stop_transfer();
    bool wait_for_headers(std::string *error);
    bool interrupted() const;
    std::size_t buffered_bytes() const;
    void compact_buffer();
    void maybe_unpause();
    bool handle_completion(int curl_code, std::string *error);

    std::string url_;
    std::string host_label_;
    InterruptFn interrupt_cb_ = nullptr;
    void *interrupt_opaque_ = nullptr;

    CURLM *multi_ = nullptr;
    CURL *easy_ = nullptr;
    AVIOContext *avio_ = nullptr;
    bool active_ = false;
    bool paused_ = false;

    std::vector<std::uint8_t> buf_;
    std::size_t buf_head_ = 0;

    std::int64_t pos_ = 0;
    std::int64_t stream_pos_ = 0;
    std::int64_t request_offset_ = 0;
    std::int64_t total_size_ = -1;
    bool seekable_ = true;
    bool eof_ = false;
    bool tls_failed_ = false;
    bool tls_logged_ = false;

    // Per-response header parser state (reset on each HTTP/ status line for redirects).
    long status_code_ = 0;
    bool headers_complete_ = false;
    std::int64_t resp_content_length_ = -1;
    std::int64_t resp_range_start_ = -1;
    std::int64_t resp_range_total_ = -1;
    bool resp_accept_ranges_ = false;

    int consecutive_reconnects_ = 0;
    char errbuf_[256] = {};
    std::string last_error_;
};

} // namespace yt
