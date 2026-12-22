// GoldenNote - Shared connection defaults for outbound curl requests.
// Copyright (C) 2026 GoldenNote contributors
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

#include <curl/curl.h>

static inline void goldennote_curl_defaults(CURL *handle)
{
    // Let curl choose between all addresses returned by the platform resolver.
    // A single-family network must still work without a settings change.
    (void)curl_easy_setopt(handle, CURLOPT_IPRESOLVE, (long)CURL_IPRESOLVE_WHATEVER);
    (void)curl_easy_setopt(handle, CURLOPT_NOSIGNAL, 1L);
}
