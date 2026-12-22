// youtube-tv - Stream selection: which adaptive format plays.
// Copyright (C) 2026 BlackBearReloaded
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

#include "yt/types.hpp"

#include <string>
#include <vector>

namespace yt
{

// True when the settings allow this video codec at all.
bool codec_enabled(const CodecChoice &choice, Codec codec);

// Budget for 8-bit VP9 in the 256 MiB heap. Allow eight references, four
// in-flight frames and one output, plus the packed queue (12 + 2 slots,
// at most 48 MiB) and 24 MiB read-ahead. At 1080p that's ~104 MiB. At
// 1440p it's ~140 MiB and at 2160p ~226 MiB, before padding, decoder
// scratch and the rest of the app. Keep half the heap for those costs.
inline constexpr int kSoftwareMaxHeight = 1080;
inline const std::string kSoftwareLimitError =
    "Video needs hardware decoding above 1080p. Choose a lower resolution.";
inline const std::string kVideoMemoryError = "Out of video memory. Choose a lower resolution.";

// Speed preferences inside the hard memory limit.
inline constexpr int kSoftwareCeilingAvc = kSoftwareMaxHeight;
inline constexpr int kSoftwareCeilingVp9 = 720;
// AV1 decodes in libdav1d (the console has no AV1 hardware path); dav1d keeps
// 1080p60 in real time on this CPU with room to spare.
inline constexpr int kSoftwareCeilingAv1 = kSoftwareMaxHeight;
// With DecodeMode::hardware the console decodes VP9 (Profile 0) itself, up to
// 3840x2176, so VP9 is no longer held to its software ceiling: only the user's
// cap applies. AVC keeps its ceiling (YouTube serves no AVC above 1080p).

// Applies before either URL pool, including its over-ceiling fallback.
bool exceeds_software_limit(const Format &format, const CodecChoice &choice);

// The height this codec may be selected at: its software-decode ceiling, or the
// user's own cap when that is lower. 0 means the codec carries no ceiling.
int codec_height_ceiling(Codec codec, const CodecChoice &choice);

// The video format to play: at equal height AVC before VP9 before AV1 (the
// software-decode order, not YouTube's hardware order), the highest height that
// fits both choice.max_height and the codec's ceiling, and the higher bitrate
// inside one codec. The URL kinds are ranked apart: a plain URL opens as it
// stands, while a signatureCipher format needs the descrambler first (an
// unproven heuristic) whose output googlevideo can refuse with 403. A plain
// format is picked whenever one survives the caps and the ceilings; only when
// none does the best ciphered format under the caps take over (its over-ceiling
// fallback included) - a refused ciphered URL still beats no stream, and the
// caller retries past it. In DecodeMode::hardware AV1 (software, libdav1d) is
// returned only when no AVC or VP9 format survives, and 10-bit formats are
// left out; the codec ceilings still apply. When the ceilings filter everything out, the
// lowest-height enabled format is returned instead of nothing - a 480p AVC stream still beats a
// black screen - and that over-ceiling plain fallback comes only after the
// ciphered pool has nothing left. nullptr only when no enabled codec has a
// usable format inside the hard limits (the caller shows "Kein Stream für
// aktive Codecs").
const Format *select_video_format(const std::vector<Format> &formats, const CodecChoice &choice);

// One line describing a selection: "itag=137 1920x1080 AVC (plain)
// ceiling=1080p" - the URL kind the format carries - plus "fallback=above
// ceiling" when the format only got picked because nothing inside the software
// ceiling was left. nullptr becomes "none". Used for the selector's own log
// line and available to the callers.
std::string describe_selection(const Format *format, const CodecChoice &choice);

// The audio format to play: Opus before AAC, higher bitrate first.
const Format *select_audio_format(const std::vector<Format> &formats);

} // namespace yt
