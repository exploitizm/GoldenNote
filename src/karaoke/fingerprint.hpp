// GoldenNote - Chart fingerprint: the same song on every console, whatever its file is called.
// Copyright (C) 2026 GoldenNote contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// Two charts with equal fingerprints give the same singing the same score (to within the time
// grid below). The fingerprint covers what scoring.cpp, timing.cpp and the sing session read,
// and nothing else. This comment is the format's definition; it can be rebuilt from it in any
// language (tests/fingerprint_reference.py does).
//
// FORMAT, version 1. Build this byte string, hash it with SHA-256 (FIPS 180-4) and write the
// first 16 bytes of the digest as 32 lower-case hex digits. Integers are little-endian; i32 and
// i64 are two's complement. There is no padding.
//
//   4 bytes   "PKFP"
//   u32       format version, 1
//   11 bytes  YouTube video id, ASCII (11 zero bytes when the chart has none)
//   i64       BPM        in 1/10000       grid(#BPM, 10000); 0 without a #BPM
//   i64       GAP        in milliseconds  grid(#GAP, 1)
//   i64       VIDEOGAP   in milliseconds  grid(#VIDEOGAP, 1000)
//   i64       where in the video the song starts, in milliseconds:
//             max(0, grid(#START, 1000) + VIDEOGAP as above); 0 without a #START
//   u8        1 with an #END, else 0
//   i64       END        in milliseconds  grid(#END, 1); 0 without an #END
//   u32       number of tracks (voices that have notes), then for each, by voice number:
//     u32       number of phrases, then for each, in the chart's order:
//       u32       number of notes, then for each, in the chart's order:
//         u8        type: 0 normal ':', 1 golden '*', 2 rap 'R', 3 golden rap 'G'
//         i32       start beat, absolute (#RELATIVE already resolved)
//         i32       length in beats, at least 1
//         u8        pitch class 0..11: the chart's pitch modulo 12, never negative;
//                   255 for rap
//
//   grid(x, scale) = floor(x * scale + 0.5 + 1/1024), in IEEE double precision, then limited
//   to +-9 000 000 000 000 000 (so it also fits a JavaScript number).
//
// What is left out, because no score depends on it: freestyle and zero-length notes; phrases
// in which nothing else is left (the order of the others stays); the octave of a pitch (D-019:
// singing is compared by pitch class, and charts write C4 as 0 or as 60); the pitch of rap;
// the *beat* of an end-of-phrase marker (only which notes it groups matters, so a marker
// counts as moved when it moves past a scored note); voice numbers (P1+P2 equals P1+P4); and,
// of course, every text. Headers are read as karaoke::parse_chart reads them.
//
// Why this grid: 1 ms is below what can be sung or measured (a pitch frame is 5 ms, an online
// clock offset no better than 1 ms), yet a GAP changed by hand by one millisecond is another
// chart. A BPM step of 1/10000 moves the last note of a ten-minute song by at most 1 ms at 60
// BPM. "22071,739130434784" and the same value saved with fewer decimals agree, unless the
// shortening itself crosses a step.
// Why 1/1024: decimals such as 0.0005 s fall exactly between two steps, and the last bit of
// the parsed double would pick the side. The nudge puts the border where no short decimal
// lies, so a written half always rounds up.
//
// A change to this format or to the rules it mirrors needs a new version number, and the
// library cache's kCacheVersion raised. Never change what version 1 means.
//
// Published examples (E1..E3 are tests/fixtures/charts/fingerprint_e1.txt and so on):
//   E1  415022c2788a3a754368b1135bfcf994  one voice, normal and golden notes
//   E2  34e7b3d8b6ef14b1462ee5ce0298c87a  decimal commas, START, END, rap, freestyle
//   E3  b68a3e2bcd165167654d3381ec3ffa70  two voices, relative beats

#pragma once

#include "karaoke/chart.hpp"

#include <cstdint>
#include <string>
#include <string_view>

namespace karaoke
{

constexpr std::uint32_t kFingerprintVersion = 1;

// 32 lower-case hex digits. Defined for every chart; only meaningful for a playable one.
std::string chart_fingerprint(const Chart &chart);

// The byte string that is hashed. Exposed for tests and tools.
std::string fingerprint_bytes(const Chart &chart);

// True for exactly 32 lower-case hex digits (a value from a cache or from the network).
bool is_fingerprint(std::string_view text);

} // namespace karaoke
