// ps5-homebrew-ui - The font set every screen draws with.
// Copyright (C) 2026 BlackBearReloaded
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

#include "gfx/draw_list.hpp"
#include "gfx/font.hpp"
#include "gfx/render_backend.hpp"

#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

namespace hui::ui
{

// A loaded font and the GL texture holding its atlas.
struct FontRef
{
    const gfx::Font *font = nullptr;
    std::uint32_t texture = 0;

    float measure(std::string_view text, float size, float tracking = 0.0f) const
    {
        return font->measure(text, size, tracking);
    }
};

struct Fonts
{
    FontRef regular;  // Google Sans Flex Regular: body text
    FontRef semibold; // Google Sans Flex Medium: titles, labels, buttons
    FontRef display;  // Google Sans Flex Bold: headlines
    FontRef mono;     // DejaVu Sans Mono: numbers that must not jump, terminals
    FontRef pixel;    // unused: the kit's Pixel theme slot, left empty by this app
    FontRef hand;     // unused: the kit's Sketch theme slot, left empty by this app
};

// Uploads a fallback face's atlas (gfx::Font::add_fallback): into a font slot
// while one is free, otherwise as an ordinary RGBA texture whose red channel
// carries the distance field. Both renderers' shaders sample a glyph without
// a slot from the run's own texture, so a face past the slots still draws,
// only in draw runs of its own. Returns 0 when the upload failed.
inline std::uint32_t upload_fallback_atlas(gfx::TextureHost &textures, const gfx::Font &face)
{
    const std::uint32_t slotted = textures.create_font_texture(face);
    if (slotted != 0)
        return slotted;
    const std::vector<std::uint8_t> &atlas = face.atlas();
    std::vector<std::uint8_t> rgba(atlas.size() * 4);
    for (std::size_t i = 0; i < atlas.size(); ++i)
    {
        rgba[i * 4 + 0] = atlas[i];
        rgba[i * 4 + 1] = atlas[i];
        rgba[i * 4 + 2] = atlas[i];
        rgba[i * 4 + 3] = 255;
    }
    return textures.create_texture(face.atlas_width(), face.atlas_height(), rgba.data());
}

// Draws one line with its baseline at y; x is the left edge, centre or right
// edge depending on align. Returns the width.
inline float text(gfx::DrawList &list, const FontRef &font, std::string_view value, float x,
                  float baseline, float size, gfx::Color color, gfx::Align align = gfx::Align::left,
                  float tracking = 0.0f)
{
    if (font.font == nullptr || font.texture == 0)
        return 0.0f; // a screen that lost its font draws nothing instead of crashing
    return list.text(*font.font, font.texture, value, x, baseline, size, color, align, tracking);
}

// ASCII upper case, for small tracked labels ("CONTINUE PLAYING").
inline std::string upper(std::string_view value)
{
    std::string result(value);
    for (char &c : result)
    {
        if (c >= 'a' && c <= 'z')
            c = static_cast<char>(c - 'a' + 'A');
    }
    return result;
}

// Draws word-wrapped text from its first baseline at y, at most max_lines
// lines (the last one ends in an ellipsis if text remains). Returns the
// baseline after the last line drawn.
inline float paragraph(gfx::DrawList &list, const FontRef &font, std::string_view value, float x,
                       float y, float size, float width, float line_height, gfx::Color color,
                       int max_lines = 99, gfx::Align align = gfx::Align::left)
{
    const std::vector<std::string> lines = font.font->wrap(value, size, width);
    int drawn = 0;
    for (const std::string &line : lines)
    {
        const bool last =
            drawn + 1 == max_lines && lines.size() > static_cast<std::size_t>(max_lines);
        if (last)
            text(list, font, font.font->fit(line + " \xE2\x80\xA6", size, width), x, y, size, color,
                 align);
        else
            text(list, font, line, x, y, size, color, align);
        y += line_height;
        if (++drawn >= max_lines)
            break;
    }
    return y;
}

} // namespace hui::ui
