// GoldenNote - Interrupt worker transfers when their owner shuts down.
// Copyright (C) 2026 GoldenNote contributors
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once
#include "yt/http.hpp"
#include <curl/curl.h>

namespace yt::http
{
inline void enable_cancellation(CURL *handle, const Request &request)
{
    if (!request.cancel)
        return;
    const auto progress = +[](void *user, curl_off_t, curl_off_t, curl_off_t, curl_off_t) -> int
    { return static_cast<const Request *>(user)->cancel->load() ? 1 : 0; };
    (void)curl_easy_setopt(handle, CURLOPT_XFERINFOFUNCTION, progress);
    (void)curl_easy_setopt(handle, CURLOPT_XFERINFODATA, &request);
    (void)curl_easy_setopt(handle, CURLOPT_NOPROGRESS, 0L);
}
} // namespace yt::http
