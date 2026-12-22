// GoldenNote - The menus' layout: sizes and places of Home and the song browser.
// Copyright (C) 2026 GoldenNote contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// On the 1920 x 1080 virtual canvas (scaled to the 4K output). Text sizes are
// for a 1080p TV seen from about 3 m: nothing below 22 px, body text 25 px or
// more, titles 32 px or more (docs/UI.md).

#pragma once

#include "core/settings.hpp"
#include "gfx/draw_list.hpp"
#include "ui/glyphs.hpp"

namespace hui::app::karaoke
{

// ---- the page ----
constexpr float kMarginX = 96.0f; // left and right page margin
constexpr float kPageRight = 1920.0f - kMarginX;

// ---- singing over video ----
namespace performance
{
constexpr float middle = 960, lyricWidth = 1600, labelWidth = 1660;
constexpr float topTrack = 165, bottomTrack = 940, trackHalf = 84, pitchStep = 8;
constexpr float trackLeft = 300, trackWidth = 1520, nowX = 770, pixelsPerSecond = 380;
constexpr float scoreX = 188, nameOffset = -32, scoreOffset = 22, statusOffset = 60;
constexpr float nameSize = 26, scoreSize = 56, statusSize = 29;
constexpr float cueOffset = -78, cueSize = 38, bufferY = 76, bufferSize = 28;
constexpr float soloBaseline = 942, soloSize = 84, soloNextGap = 66, soloNextSize = 43;
constexpr float upperBaseline = 304, lowerBaseline = 778, pairSize = 62;
constexpr float pairNextGap = 43, pairNextSize = 34;
constexpr float shortFade = 268, longFade = 360, edgeAlpha = .55f;
constexpr float shoulder = 190, shoulderAlpha = .40f;
// Keep the original trail discontinuity threshold in semitones as the track scales.
constexpr float trailBreak = 75.f / 13.f;
constexpr float noteEdge = 2, outline = 3;
// Note names on/above bars (never below 24 px) and the singer's live note beside the score.
constexpr float noteNameSize = 24;
constexpr float soloScoreWithNoteX = 126, soloScoreWithNoteSize = 48;
constexpr float soloNoteLeft = 212, soloNoteSize = 36;
constexpr float soloArrowX = 278, soloArrowSize = 24;

// Three or four singers: two or more of them share a track. Their scores stand in fixed rows to
// its left, as far apart as the tallest digits need, with room for "Phone away" behind them.
constexpr float boardRow = 50, boardScoreSize = 46, boardStatusSize = 28;
constexpr float boardBadge = 72, boardScoreRight = 246, boardStatusLeft = 262, badge = 38;
constexpr float boardNoteLeft = 258, boardNoteSize = 32, boardArrowX = 318, boardArrowSize = 20;
constexpr float boardStatusWithNote = 338;
// "Now" is further right than for two: the scores and the numbers take room from the lines.
constexpr float sharedLeft = 430, sharedHalf = 100, sharedNowX = 900;
constexpr float sharedNowHalf = 88; // ends above the lyrics of a duet
// Hits are stripes below the bar, one per singer from the top: inside it the lines hide them.
constexpr float stripe = 5, stripePitch = 6, stripeTop = 14;
constexpr float voiceLine = 6, voiceEdge = 10;
// Lines on top of each other take turns on top, so that all show as dashes.
constexpr double weave = .08;
constexpr size_t voiceStep = 4; // trail points per piece of line: 20 ms
// The singers' numbers at the "now" line, side by side so that none covers another.
constexpr float tag = 30, tagSize = 24, tagPitch = 33;
constexpr float sharedCueX = 780, sharedCueSize = 72;
// The others online (T-070): their lines come about a second late, so "now" moves right to leave
// them room behind it (1.6 s instead of 1.2). Thinner and calmer than one's own line.
constexpr float othersNowX = 1000, othersSharedNowX = 1080;
constexpr float othersGlide = .8f; // seconds, once the first pitch has come
constexpr float otherLine = 3.5f, otherEdge = 7.5f, otherLit = 5, otherGlow = 12;
constexpr float otherMark = 30, otherMarkSize = 24, otherMarkGap = 20;
// A part sung elsewhere but not here, below the single singer's track.
constexpr float slimTrack = 322, slimHalf = 46, slimFade = 440;
// The others' marks beside their names in the ranking.
constexpr float rankMarkX = 64, rankNameX = 86, rankNameWidth = 190;
} // namespace performance

// ---- Home ----
constexpr gfx::Rect kLogo{535.0f, 14.0f, 850.0f, 282.4f};
constexpr float kTaglineY = 336.0f;
constexpr float kTaglineSize = 32.0f;
constexpr gfx::Rect kHomeMenu{660.0f, 400.0f, 600.0f, 0.0f}; // the height follows the items
constexpr float kHomeItemH = 62.0f;
constexpr float kHomeItemGap = 10.0f;
constexpr float kHomeItemText = 35.0f;
constexpr gfx::Rect kMicStrip{0.0f, 920.0f, 1920.0f, 76.0f};

// ---- the song browser ----
constexpr float kBrowserTitleY = 124.0f; // "Songs" baseline
constexpr float kBrowserTitleSize = 60.0f;
constexpr float kBrowserCountY = 172.0f; // "14 songs" baseline
constexpr float kBrowserCountSize = 26.0f;
constexpr float kBarY = 72.0f; // the top bar's pills
constexpr float kBarH = 76.0f;
constexpr float kBarText = 28.0f;
constexpr float kBarGap = 24.0f;
constexpr gfx::Rect kSearchPill{380.0f, kBarY, 430.0f, kBarH};
constexpr gfx::Rect kFilterPill{kSearchPill.x + kSearchPill.w + kBarGap, kBarY, 274.0f, kBarH};
constexpr gfx::Rect kSortPill{kFilterPill.x + kFilterPill.w + kBarGap, kBarY, 372.0f, kBarH};
constexpr gfx::Rect kRandomPill{kSortPill.x + kSortPill.w + kBarGap, kBarY,
                                kPageRight - (kSortPill.x + kSortPill.w + kBarGap), kBarH};
constexpr int kGridColumns = 4;
constexpr int kGridPageRows = 2; // L1 / R1 move this many rows
constexpr float kGridGapX = 48.0f;
constexpr float kGridTileW =
    (kPageRight - kMarginX - kGridGapX * (kGridColumns - 1)) / kGridColumns;
constexpr float kGridTop = 222.0f;        // the first row's top
constexpr float kGridRowPitch = 362.0f;   // top to top
constexpr float kGridClipTop = 188.0f;    // the grid scrolls under the top bar from here
constexpr float kGridClipBottom = 940.0f; // above the quiet footer strip; row 2 starts at 946
constexpr float kKeyboardW = 980.0f;
constexpr float kKeyboardBottom = 1004.0f;
constexpr float kPreviewDelay = 1.0f; // seconds on a tile before its preview is asked for
constexpr float kHintCy = 1036.0f;
constexpr float kHintIconSize = 34.0f;
constexpr float kHintTextSize = 25.0f;
constexpr float kHintGap = 32.0f;
constexpr float kHintBaseline = kHintCy + kHintTextSize * 0.35f;
constexpr float kStatusY = kHintBaseline; // the quiet status line, bottom left (the hints' row)
constexpr float kStatusSize = kHintTextSize;

// The face buttons by name, as the player has them mapped (Settings can swap
// Cross and Circle).
inline ui::Button confirm_button(const Settings &settings)
{
    return settings.swap_confirm ? ui::Button::circle : ui::Button::cross;
}
inline ui::Button back_button(const Settings &settings)
{
    return settings.swap_confirm ? ui::Button::cross : ui::Button::circle;
}
inline const char *confirm_name(const Settings &settings)
{
    return ui::button_name(confirm_button(settings));
}
inline const char *back_name(const Settings &settings)
{
    return ui::button_name(back_button(settings));
}

} // namespace hui::app::karaoke
