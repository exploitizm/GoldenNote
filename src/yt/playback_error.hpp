// GoldenNote - Shared playback error classification.
// Copyright (C) 2026 GoldenNote contributors
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

#include <string_view>

namespace yt
{
inline bool is_http_forbidden(std::string_view detail)
{
    return detail == "http: status 403" || detail == "HTTP 403" || detail == "http 403" ||
           detail == "403 Forbidden";
}
} // namespace yt
