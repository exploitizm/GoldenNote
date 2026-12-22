// youtube-tv - Implementations behind the EVO-PLAYER AGC runtime shims.
// Copyright (C) 2026 BlackBearReloaded
// SPDX-License-Identifier: GPL-3.0-or-later

#include "evo_boot_log.h"
#include "evo_hw.h"

#include <stdarg.h>
#include <stdio.h>
#include <string.h>

int sceKernelDebugOutText(int channel, const char *text);

void evo_boot_log(const char *format, ...)
{
    char line[512] = "[evo_agc] ";
    const size_t prefix = strlen(line);
    va_list arguments;
    va_start(arguments, format);
    const int length = vsnprintf(line + prefix, sizeof(line) - prefix - 1, format, arguments);
    va_end(arguments);
    if (length < 0)
        return;
    size_t used = strlen(line);
    if (used == 0 || line[used - 1] != '\n')
    {
        line[used] = '\n';
        line[used + 1] = '\0';
    }
    fputs(line, stdout);
    sceKernelDebugOutText(0, line);
}

void evo_boot_log_flush(void)
{
    fflush(stdout);
}

void evo_hw_probe(void)
{
}

int evo_hw_is_ps5_pro(void)
{
    return 0;
}

int evo_hw_trinity_mode(void)
{
    return EVO_HW_UNKNOWN;
}

int evo_hw_authentic_trinity(void)
{
    return EVO_HW_UNKNOWN;
}

int evo_hw_model_known(void)
{
    return 0;
}

const char *evo_hw_model_name(void)
{
    return "unknown";
}
