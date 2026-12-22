// GoldenNote - Component: CoverTile, a song tile with a 16:9 cover, title, artist and a tag.
// Copyright (C) 2026 GoldenNote contributors
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

#include "ui/components/component.hpp"
#include "ui/components/neon_glow.hpp"

#include <cstdint>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace hui::ui
{

// What a cover shows while its picture is missing: a diagonal gradient in two
// palette colours picked from the title, and the title's initials on it. The
// same title always gives the same placeholder.
struct CoverPlaceholder
{
    gfx::Color from;
    gfx::Color to;
    std::string initials;
};

// Up to two initials: the first character of the first two words, letters in
// capitals ("neon nights" -> "NN", "Gold" -> "G", "élan vital" -> "ÉV",
// "Νύχτα Ηλέκτρα" -> "ΝΗ", "ночной город" -> "НГ"). Words start after a space
// and each gives one whole UTF-8 character. Capitals come from the letters
// karaoke::fold_text covers: ASCII, Latin-1 and Latin Extended-A, Greek (which
// drops the tonos, as Greek capitals do) and Cyrillic U+0400-U+04FF; anything
// else (a digit, punctuation, another script) is kept as it is.
std::string cover_initials(std::string_view title);

// Picks two different colours of `palette` from a hash of the title. With
// fewer than two colours both ends are the first (or black when it is empty).
CoverPlaceholder cover_placeholder(std::string_view title, std::span<const gfx::Color> palette);

struct CoverTileStyle : ComponentStyle
{
    // ---- geometry ----
    float radius = 18.0f;      // the cover's corners
    float text_gap = 16.0f;    // cover to the title's top
    float focus_scale = 1.06f; // a focused tile grows by this much, about its centre
    // ---- type ----
    float title_size = 32.0f;
    float artist_size = 25.0f;
    float tag_size = 24.0f;
    float initials_size = 84.0f;
    // ---- look ----
    NeonGlowStyle glow;                            // around a focused cover
    gfx::Color glow_color{0.0f, 0.0f, 0.0f, 0.0f}; // alpha 0: the theme's focus colour
    std::vector<gfx::Color> placeholder_colors;    // empty: primary, accent, secondary
};

// What one tile shows. The texture is asked for by the owner each frame (a
// cache may drop it); 0 draws the placeholder.
struct CoverTileContent
{
    std::string_view title;
    std::string_view artist;
    std::string_view tag; // "EN", "DE": a small pill on the cover's corner
    std::uint32_t texture = 0;
    gfx::Rect uv = gfx::kFullUv;
};

// A song tile for a grid. It owns only its focus animation; the grid that
// holds it moves the focus and tells it with set_focused().
//
//   ui::CoverTile tile;
//   tile.style.theme = theme;
//   tile.set_bounds({x, y, 400, ui::CoverTile::height_for(400, tile.style)});
//   tile.set_focused(index == focus);
//   tile.update(dt);
//   tile.draw(canvas, {song.title, song.artist, "EN", thumbs.texture(url)});
class CoverTile
{
  public:
    CoverTileStyle style;

    void set_bounds(const gfx::Rect &bounds)
    {
        bounds_ = bounds;
    }
    const gfx::Rect &bounds() const
    {
        return bounds_;
    }
    // The tile's full height for a width: the 16:9 cover and two text lines.
    static float height_for(float width, const CoverTileStyle &style);
    // The cover's rectangle inside the bounds (before the focus scale).
    gfx::Rect cover_rect() const;

    void set_focused(bool focused, bool snap = false);
    bool focused() const
    {
        return focused_;
    }
    // 0..1, eased.
    float focus() const
    {
        return focus_.value;
    }

    void update(float dt);
    void draw(Canvas &canvas, const CoverTileContent &content) const;

  private:
    gfx::Rect bounds_{0.0f, 0.0f, 400.0f, 340.0f};
    bool focused_ = false;
    tween::Spring focus_;
};

} // namespace hui::ui
