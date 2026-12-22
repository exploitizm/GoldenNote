// youtube-tv - The 10-foot layout: the sizes and margins Settings and the sign-in share.
// Copyright (C) 2026 BlackBearReloaded
// SPDX-License-Identifier: GPL-3.0-or-later
//
// Measured from the leanback TV interface on a 1920 x 1080 canvas (the
// virtual canvas, scaled to the 4K output). Change a value here and both
// screens follow.

#pragma once

#include "app/theme.hpp"
#include "gfx/draw_list.hpp"

namespace hui::app::tv
{

// ---- colours: GoldenNote's Disco palette (app/theme.cpp), under the roles the
// inherited screens (settings, sign-in) use ----
inline const gfx::Color kInk = karaoke_palette().text;          // titles, icons
inline const gfx::Color kMuted = karaoke_palette().text_muted;  // secondary lines
inline const gfx::Color kPill = karaoke_theme().surface_high;   // an unfocused pill
inline const gfx::Color kFocusPill = karaoke_palette().accent;  // a focused pill / row
inline const gfx::Color kOnFocus = karaoke_palette().on_accent; // text on it
inline const gfx::Color kAccent = karaoke_palette().accent;     // the sign-in's waiting dot
inline const gfx::Color kDivider =
    karaoke_theme().outline.with_alpha(0.6f); // hairlines between areas

// ---- the page ----
constexpr float kContentX = 156.0f;   // left edge of page content
constexpr float kPageTitleY = 103.0f; // centre line of a page title ("Settings")
constexpr float kPageTitleSize = 44.0f;

// ---- the settings list (geometry first measured for the Subscriptions list) ----
constexpr float kSubsListX = 147.0f; // the rows' plates
constexpr float kSubsListW = 426.0f;
constexpr float kSubsListY = 192.0f; // first row's top
constexpr float kSubsText = 30.0f;
constexpr float kSubsDivider = 588.0f; // the line between list and detail pane

// ---- Settings ----
constexpr float kSetTextX = 165.0f; // a row's words and a heading's
constexpr float kSetRowPitch = 78.0f;
constexpr float kSetRow = 74.0f;
constexpr float kSetSection = 64.0f; // room a heading takes
constexpr float kSetListBottom = 996.0f;
constexpr float kSetPaneCx = 1260.0f; // the detail pane's centre line
constexpr float kSetTitleY = 330.0f;
constexpr float kSetTitleSize = 48.0f;
constexpr float kSetDescY = 402.0f;
constexpr float kSetDescW = 820.0f;
constexpr float kSetOptionX = 947.0f;
constexpr float kSetOptionY = 500.0f; // first option's top
constexpr float kSetOptionW = 626.0f;
constexpr float kSetOptionH = 94.0f;
constexpr float kSetOptionPitch = 108.0f;

// ---- the bottom hint row ----
constexpr float kHintY = 1045.0f;
constexpr float kHintSize = 24.0f;

} // namespace hui::app::tv
