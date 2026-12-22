// GoldenNote - Build timestamp returned by yt::log::build_stamp().
// Copyright (C) 2026 GoldenNote contributors
// SPDX-License-Identifier: GPL-3.0-or-later

#include "yt/log.hpp"

#ifndef GOLDENNOTE_BUILD_STAMP
#define GOLDENNOTE_BUILD_STAMP __DATE__ " " __TIME__
#endif

namespace yt::log
{

const char *build_stamp()
{
    return GOLDENNOTE_BUILD_STAMP;
}

} // namespace yt::log
