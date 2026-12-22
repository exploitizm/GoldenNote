// GoldenNote - yt::http::perform for PS4 using libcurl + mbedTLS with strict TLS verification.
// Copyright (C) 2026 GoldenNote contributors
// SPDX-License-Identifier: GPL-3.0-or-later

#include "yt/http.hpp"

#include "ca_bundle.hpp"

#include "net/curl_defaults.h"

#include "yt/curl_peer.hpp"
#include "yt/http_cancel.hpp"
#if defined(__PS4__)
#include <orbis/libkernel.h>
#endif
#include <sys/stat.h>

#include <cstddef>
#include <mutex>
#include <string>

namespace hui::ps4
{

namespace
{

bool g_has_override = false;
std::string g_override_path;

bool is_regular_file(const char *path)
{
    if (path == nullptr || path[0] == '\0')
        return false;
    struct stat st
    {
    };
    return stat(path, &st) == 0 && S_ISREG(st.st_mode);
}

} // namespace

void set_ca_bundle_override(const char *path)
{
    if (path == nullptr)
    {
        g_has_override = false;
        g_override_path.clear();
    }
    else
    {
        g_has_override = true;
        g_override_path = path;
    }
}

const char *ca_bundle_path()
{
    if (g_has_override)
        return is_regular_file(g_override_path.c_str()) ? g_override_path.c_str() : nullptr;

#if defined(__PS4__)
    static const std::string ca_path = []() -> std::string
    {
        if (const char *word = sceKernelGetFsSandboxRandomWord(); word != nullptr && *word != '\0')
        {
            std::string p = std::string("/") + word + "/common/cert/CA_LIST.cer";
            if (is_regular_file(p.c_str()))
                return p;
        }
        if (is_regular_file("/system/common/cert/CA_LIST.cer"))
            return "/system/common/cert/CA_LIST.cer";
        if (is_regular_file("/app0/assets/certs/cacert.pem"))
            return "/app0/assets/certs/cacert.pem";
        return {};
    }();
    return ca_path.empty() ? nullptr : ca_path.c_str();
#else
    return nullptr;
#endif
}

void init_curl_once()
{
    static std::once_flag once;
    std::call_once(once, []() { (void)curl_global_init(CURL_GLOBAL_DEFAULT); });
}

} // namespace hui::ps4

namespace yt::http
{

namespace
{

void ensure_global()
{
    hui::ps4::init_curl_once();
}

struct Sink
{
    std::string *body;
    std::size_t limit;
};

std::size_t on_write(char *data, std::size_t size, std::size_t count, void *user)
{
    Sink *sink = static_cast<Sink *>(user);
    const std::size_t bytes = size * count;
    if (bytes == 0)
        return 0;
    const std::size_t used = sink->body->size();
    const std::size_t room = sink->limit > used ? sink->limit - used : 0;
    const std::size_t take = bytes < room ? bytes : room;
    if (take > 0)
        sink->body->append(data, take);
    return bytes;
}

const char *describe(CURLcode code)
{
    switch (code)
    {
    case CURLE_OPERATION_TIMEDOUT:
        return "timeout";
    case CURLE_COULDNT_RESOLVE_HOST:
    case CURLE_COULDNT_RESOLVE_PROXY:
        return "resolve";
    case CURLE_COULDNT_CONNECT:
        return "connect";
    case CURLE_SSL_CONNECT_ERROR:
    case CURLE_PEER_FAILED_VERIFICATION:
    case CURLE_SSL_CERTPROBLEM:
    case CURLE_SSL_CACERT_BADFILE:
        return "tls";
    case CURLE_WRITE_ERROR:
        return "write";
    case CURLE_READ_ERROR:
        return "read";
    case CURLE_SEND_ERROR:
        return "send";
    case CURLE_RECV_ERROR:
        return "recv";
    case CURLE_GOT_NOTHING:
        return "empty";
    case CURLE_TOO_MANY_REDIRECTS:
        return "redirect";
    case CURLE_OUT_OF_MEMORY:
        return "memory";
    default:
        return curl_easy_strerror(code);
    }
}

} // namespace

Response perform(const Request &request)
{
    Response response;
    ensure_global();

    // Never turn off certificate checking: refuse immediately if no CA bundle is readable.
    const char *ca = hui::ps4::ca_bundle_path();
    if (ca == nullptr)
    {
        response.error = "tls: certificate list missing";
        return response;
    }

    CURL *handle = curl_easy_init();
    if (handle == nullptr)
    {
        response.error = "init";
        return response;
    }

    const long timeout = request.timeout_s > 0 ? request.timeout_s : 20L;

    goldennote_curl_defaults(handle);
    (void)curl_easy_setopt(handle, CURLOPT_CAINFO, ca);
    (void)curl_easy_setopt(handle, CURLOPT_CAPATH, nullptr);
    (void)curl_easy_setopt(handle, CURLOPT_SSL_VERIFYPEER, 1L);
    (void)curl_easy_setopt(handle, CURLOPT_SSL_VERIFYHOST, 2L);

    Sink sink{&response.body, request.max_bytes};
    curl_slist *headers = nullptr;
    for (const Header &header : request.headers)
    {
        std::string line = header.name;
        line += ": ";
        line += header.value;
        curl_slist *updated = curl_slist_append(headers, line.c_str());
        if (updated != nullptr)
            headers = updated;
    }

    const bool starts_https = request.url.rfind("https://", 0) == 0;
    (void)curl_easy_setopt(handle, CURLOPT_URL, request.url.c_str());
    if (headers != nullptr)
        (void)curl_easy_setopt(handle, CURLOPT_HTTPHEADER, headers);
    (void)curl_easy_setopt(handle, CURLOPT_FOLLOWLOCATION, 1L);
    (void)curl_easy_setopt(handle, CURLOPT_MAXREDIRS, 5L);
#if LIBCURL_VERSION_NUM >= 0x075500
    (void)curl_easy_setopt(handle, CURLOPT_PROTOCOLS_STR, starts_https ? "https" : "http,https");
    (void)curl_easy_setopt(handle, CURLOPT_REDIR_PROTOCOLS_STR,
                           starts_https ? "https" : "http,https");
#else
    const long allowed =
        static_cast<long>(starts_https ? CURLPROTO_HTTPS : (CURLPROTO_HTTP | CURLPROTO_HTTPS));
    (void)curl_easy_setopt(handle, CURLOPT_PROTOCOLS, allowed);
    (void)curl_easy_setopt(handle, CURLOPT_REDIR_PROTOCOLS, allowed);
#endif
    (void)curl_easy_setopt(handle, CURLOPT_ACCEPT_ENCODING, "");
    (void)curl_easy_setopt(handle, CURLOPT_CONNECTTIMEOUT, timeout);
    enable_cancellation(handle, request);
    (void)curl_easy_setopt(handle, CURLOPT_TIMEOUT, timeout);
    (void)curl_easy_setopt(handle, CURLOPT_WRITEFUNCTION, on_write);
    (void)curl_easy_setopt(handle, CURLOPT_WRITEDATA, &sink);

    if (request.method == "POST")
    {
        (void)curl_easy_setopt(handle, CURLOPT_POST, 1L);
        (void)curl_easy_setopt(handle, CURLOPT_POSTFIELDS, request.body.data());
        (void)curl_easy_setopt(handle, CURLOPT_POSTFIELDSIZE_LARGE,
                               static_cast<curl_off_t>(request.body.size()));
    }
    else if (request.method != "GET" && !request.method.empty())
    {
        (void)curl_easy_setopt(handle, CURLOPT_CUSTOMREQUEST, request.method.c_str());
    }

    const CURLcode result = curl_easy_perform(handle);
    response.peer_family = curl_peer_family(handle);
    if (result != CURLE_OK)
    {
        response.error = describe(result);
    }
    else
    {
        long status = 0;
        (void)curl_easy_getinfo(handle, CURLINFO_RESPONSE_CODE, &status);
        response.status = static_cast<int>(status);
    }

    curl_slist_free_all(headers);
    curl_easy_cleanup(handle);
    return response;
}

} // namespace yt::http
