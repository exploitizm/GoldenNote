// GoldenNote - Bind the console player's static filter references to system FFmpeg.
// Copyright (C) 2026 GoldenNote contributors
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once
#include <cstdint>
extern "C"
{
#include <libavfilter/avfilter.h>
}

// Only the console's static archives expose ff_* objects. Turn each extern
// declaration into a pointer declaration and each &object into &(*pointer).
// The player's replacement registry must not interpose on libavfilter.

extern "C"
{
    const AVFilter *pc_source = ::avfilter_get_by_name("abuffer");
    const AVFilter *pc_sink = ::avfilter_get_by_name("abuffersink");
    const AVFilter *pc_tempo = ::avfilter_get_by_name("atempo");
    const AVFilter *pc_format = ::avfilter_get_by_name("aformat");
    const AVFilter *pc_resample = ::avfilter_get_by_name("aresample");
    const AVFilter *pc_null = ::avfilter_get_by_name("anull");

    // The private dav1d mask is used only by a diagnostic. Report host AVX2
    // capability there. dav1d itself chooses its SIMD path independently.
    unsigned pc_cpu_flags =
#if defined(__x86_64__)
        __builtin_cpu_supports("avx2") ? 8u : 0u;
#else
        0;
#endif
}
#define av_filter_iterate pc_filter_iterate
#define avfilter_get_by_name pc_filter_by_name
#define dav1d_cpu_flags pc_cpu_flags
#define ff_asrc_abuffer (*pc_source)
#define ff_asink_abuffer (*pc_sink)
#define ff_af_atempo (*pc_tempo)
#define ff_af_aformat (*pc_format)
#define ff_af_aresample (*pc_resample)
#define ff_af_anull (*pc_null)
