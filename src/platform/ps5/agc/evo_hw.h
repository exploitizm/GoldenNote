// youtube-tv - Console-model shim for the vendored EVO-PLAYER AGC runtime.
// Copyright (C) 2026 BlackBearReloaded
// SPDX-License-Identifier: GPL-3.0-or-later
//
// EVO probes PS5 vs PS5 Pro through dlsym; its runtime only asks for the
// upscaler, which this app does not use. Everything reports "unknown/base".

#pragma once

#ifdef __cplusplus
extern "C"
{
#endif

    enum
    {
        EVO_HW_UNKNOWN = -1
    };
    void evo_hw_probe(void);
    int evo_hw_is_ps5_pro(void);
    int evo_hw_trinity_mode(void);
    int evo_hw_authentic_trinity(void);
    int evo_hw_model_known(void);
    const char *evo_hw_model_name(void);

#ifdef __cplusplus
}
#endif
