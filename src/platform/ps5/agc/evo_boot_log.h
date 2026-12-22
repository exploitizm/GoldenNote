// youtube-tv - Logging shim for the vendored EVO-PLAYER AGC runtime.
// Copyright (C) 2026 BlackBearReloaded
// SPDX-License-Identifier: GPL-3.0-or-later
//
// third_party/evo_agc logs through EVO's boot log, which also runs a log
// server and a crash ring. Only the two calls the vendored files make are
// provided; they write to stdout (app.log) and the kernel log, like sys::log.

#pragma once

#ifdef __cplusplus
extern "C"
{
#endif

    void evo_boot_log(const char *format, ...) __attribute__((format(printf, 1, 2)));
    void evo_boot_log_flush(void);

#ifdef __cplusplus
}
#endif
