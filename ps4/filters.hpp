// GoldenNote - Bind player_ffmpeg filter lookups for PacBrew PS4 FFmpeg.
// Copyright (C) 2026 GoldenNote contributors
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

#include <cstdint>

extern "C"
{
#include <libavfilter/avfilter.h>
}

extern "C"
{
    const AVFilter *ps4_source = ::avfilter_get_by_name("abuffer");
    const AVFilter *ps4_sink = ::avfilter_get_by_name("abuffersink");
    const AVFilter *ps4_tempo = ::avfilter_get_by_name("atempo");
    const AVFilter *ps4_format = ::avfilter_get_by_name("aformat");
    const AVFilter *ps4_resample = ::avfilter_get_by_name("aresample");
    const AVFilter *ps4_null = ::avfilter_get_by_name("anull");
    unsigned ps4_cpu_flags = 0;
    // Minimal FFmpeg 7.1.1 builds without the av1 decoder leave this SEI helper unresolved.
    void ff_aom_uninit_film_grain_params(void *)
    {
    }
}

#define av_filter_iterate ps4_filter_iterate
#define avfilter_get_by_name ps4_filter_by_name
#define dav1d_cpu_flags ps4_cpu_flags
#define ff_asrc_abuffer (*ps4_source)
#define ff_asink_abuffer (*ps4_sink)
#define ff_af_atempo (*ps4_tempo)
#define ff_af_aformat (*ps4_format)
#define ff_af_aresample (*ps4_resample)
#define ff_af_anull (*ps4_null)
