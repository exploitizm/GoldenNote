// youtube-tv - Stream selection: which adaptive format plays.
// Copyright (C) 2026 BlackBearReloaded
// SPDX-License-Identifier: GPL-3.0-or-later

#include "yt/codec.hpp"

#include <cctype>

#include "yt/log.hpp"

namespace yt
{

bool codec_enabled(const CodecChoice &choice, Codec codec)
{
    switch (codec)
    {
    case Codec::avc:
        return choice.avc;
    case Codec::vp9:
        return choice.vp9;
    case Codec::av1:
        return choice.av1;
    default:
        return false;
    }
}

bool exceeds_software_limit(const Format &format, const CodecChoice &choice)
{
    return format.height > kSoftwareMaxHeight &&
           (choice.decode == DecodeMode::software || format.codec == Codec::av1);
}

int codec_height_ceiling(Codec codec, const CodecChoice &choice)
{
    // AV1 decodes in software (libdav1d) inside the app's fixed 256 MiB heap:
    // above 1080p its frames do not fit (4K 10-bit ran the heap out and took
    // the app down), so "prefer highest resolution" does not lift its ceiling.
    if (choice.prefer_highest_resolution && is_video_codec(codec) && codec != Codec::av1)
    {
        if (choice.decode == DecodeMode::software &&
            (choice.max_height <= 0 || choice.max_height > kSoftwareMaxHeight))
            return kSoftwareMaxHeight;
        return choice.max_height;
    }

    int ceiling = 0;
    switch (codec)
    {
    case Codec::avc:
        ceiling = kSoftwareCeilingAvc;
        break;
    case Codec::vp9:
        // Hardware decodes VP9 at any size YouTube serves: the user's cap only.
        if (choice.decode == DecodeMode::hardware)
            return choice.max_height;
        ceiling = kSoftwareCeilingVp9;
        break;
    case Codec::av1:
        ceiling = kSoftwareCeilingAv1;
        break;
    default:
        return 0; // audio and unknown carry no ceiling of their own
    }
    // The user's cap is the overall limit: it lowers the software ceiling.
    if (choice.max_height > 0 && choice.max_height < ceiling)
        ceiling = choice.max_height;
    return ceiling;
}

std::string describe_selection(const Format *format, const CodecChoice &choice)
{
    if (format == nullptr)
        return "none";
    std::string text = "itag=" + std::to_string(format->itag) + " " +
                       std::to_string(format->width) + "x" + std::to_string(format->height) + " " +
                       codec_label(format->codec) + (format->ciphered ? " (ciphered)" : " (plain)");
    const int ceiling = codec_height_ceiling(format->codec, choice);
    text += ceiling > 0 ? " ceiling=" + std::to_string(ceiling) + "p" : " ceiling=none";
    if (ceiling > 0 && format->height > ceiling)
        text += " fallback=above ceiling";
    return text;
}

namespace
{

// Preference among equal heights: AVC, then VP9, then AV1 - the order that
// keeps software decoding real time. (The hardware decoder, once it lands,
// prefers the reverse.) Ties inside one codec go to the higher bitrate.
int codec_rank(Codec codec)
{
    switch (codec)
    {
    case Codec::avc:
        return 3;
    case Codec::vp9:
        return 2;
    case Codec::av1:
        return 1;
    default:
        return 0;
    }
}

// True when `candidate` beats `current` at the same height.
bool beats_at_equal_height(const Format &candidate, const Format &current)
{
    const int rank = codec_rank(candidate.codec);
    const int current_rank = codec_rank(current.codec);
    return rank > current_rank || (rank == current_rank && candidate.bitrate > current.bitrate);
}

// The two formats one URL kind can end on: the highest inside its codec
// ceiling, and - when nothing fits - the lowest above it.
struct Pool
{
    const Format *best = nullptr;     // highest format inside its codec ceiling
    const Format *fallback = nullptr; // lowest format above its codec ceiling
};

} // namespace

namespace
{

// One selection pass. allow_av1 = false leaves AV1 out entirely (hardware
// mode's first pass: AV1 decodes in software on the CPU, so a stream the
// console decoder takes always wins over it).
const Format *select_pass(const std::vector<Format> &formats, const CodecChoice &choice,
                          bool allow_av1)
{
    // The two URL kinds are scored apart: a plain URL opens as it stands,
    // while a signatureCipher format needs the descrambler first (an unproven
    // heuristic) whose output googlevideo can refuse with 403. A plain format
    // is therefore picked whenever one survives the caps and the ceilings;
    // only when none does the best ciphered format under the caps take over -
    // a refused ciphered URL still beats no stream, and the caller retries
    // past it. The lowest over-ceiling plain format stays the last resort.
    Pool plain;
    Pool ciphered;
    for (const Format &format : formats)
    {
        if (!is_video_codec(format.codec) || !codec_enabled(choice, format.codec))
            continue;
        if (!allow_av1 && format.codec == Codec::av1)
            continue;
        // 10-bit VP9/AV1 (HDR) comes out of the console decoder as P010 and
        // out of dav1d as 16-bit planes; the player shows 8-bit SDR only.
        // 10-bit AV1 is left out in every mode: it doubles dav1d's memory for
        // a picture the player cuts to 8 bits anyway.
        if (format.high_bit_depth &&
            (choice.decode == DecodeMode::hardware || format.codec == Codec::av1))
            continue;
        if (format.url.empty() || format.height <= 0)
            continue;
        if (choice.max_height > 0 && format.height > choice.max_height)
            continue; // the user's cap is hard: the fallback never crosses it
        if (exceeds_software_limit(format, choice))
            continue;
        Pool &pool = format.ciphered ? ciphered : plain;
        const int ceiling = codec_height_ceiling(format.codec, choice);
        if (ceiling > 0 && format.height > ceiling)
        {
            // Above the codec's software ceiling: keep the lowest one around as
            // a last resort, a low stream still beats a black screen.
            if (pool.fallback == nullptr || format.height < pool.fallback->height ||
                (format.height == pool.fallback->height &&
                 beats_at_equal_height(format, *pool.fallback)))
                pool.fallback = &format;
            continue;
        }
        if (pool.best == nullptr || format.height > pool.best->height ||
            (format.height == pool.best->height && beats_at_equal_height(format, *pool.best)))
            pool.best = &format;
    }
    // Plain first while any plain format fits the caps and the ceilings, then
    // the ciphered pool under the caps, and only then the over-ceiling plain
    // fallback - a low stream still beats a black screen.
    const Format *picked = plain.best;
    if (picked == nullptr)
        picked = ciphered.best != nullptr ? ciphered.best : ciphered.fallback;
    if (picked == nullptr)
        picked = plain.fallback;
    return picked;
}

} // namespace

const Format *select_video_format(const std::vector<Format> &formats, const CodecChoice &choice)
{
    const Format *picked = nullptr;
    if (choice.decode == DecodeMode::hardware)
    {
        // Hardware first: AVC and VP9 on the console decoder. AV1 (libdav1d on
        // the CPU) only when no stream the hardware takes is left.
        picked = select_pass(formats, choice, false);
        if (picked == nullptr)
        {
            picked = select_pass(formats, choice, true);
            if (picked != nullptr)
                log::line("video: no hardware-decodable stream, AV1 in software (libdav1d)");
        }
    }
    else
    {
        picked = select_pass(formats, choice, true);
    }
    log::line("video: selection %s", describe_selection(picked, choice).c_str());
    return picked;
}

namespace
{

bool says_original(const std::string &name)
{
    // displayName ends in "original" for the uploader's own track
    // ("English (United States) original").
    std::string lower;
    lower.reserve(name.size());
    for (const char c : name)
        lower.push_back(static_cast<char>(std::tolower(static_cast<unsigned char>(c))));
    return lower.find("original") != std::string::npos;
}

} // namespace

const Format *select_audio_format(const std::vector<Format> &formats)
{
    // A video with dubbed audio lists every language as streams of its own;
    // the uploader's language is marked as the default track (or named
    // "original"). Only that track's streams compete, so a dub with a higher
    // bitrate never wins. A video without track information is unaffected.
    bool tracks = false;
    bool any_default = false;
    bool any_original = false;
    for (const Format &format : formats)
    {
        if (!is_audio_codec(format.codec) || format.url.empty() || format.audio_track.empty())
            continue;
        tracks = true;
        any_default = any_default || format.audio_default;
        any_original = any_original || says_original(format.audio_track_name);
    }
    const auto own_language = [&](const Format &format)
    {
        if (!tracks || format.audio_track.empty())
            return true;
        if (any_default)
            return format.audio_default;
        if (any_original)
            return says_original(format.audio_track_name);
        return true;
    };

    const Format *best = nullptr;
    for (const Format &format : formats)
    {
        if (!is_audio_codec(format.codec) || format.url.empty() || !own_language(format))
            continue;
        if (best == nullptr)
        {
            best = &format;
            continue;
        }
        // The plain mix before YouTube's volume-compressed copy (isDrc).
        if (format.audio_drc != best->audio_drc)
        {
            if (!format.audio_drc)
                best = &format;
            continue;
        }
        const bool opus = format.codec == Codec::opus;
        const bool best_opus = best->codec == Codec::opus;
        if (opus != best_opus)
        {
            if (opus)
                best = &format;
            continue;
        }
        if (format.bitrate > best->bitrate)
            best = &format;
    }
    return best;
}

} // namespace yt
