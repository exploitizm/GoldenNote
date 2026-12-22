// GoldenNote - Component: CoverTile.
// Copyright (C) 2026 GoldenNote contributors
// SPDX-License-Identifier: GPL-3.0-or-later

#include "ui/components/cover_tile.hpp"

#include "gfx/font.hpp"

#include <algorithm>
#include <cstddef>
#include <cstdint>

namespace hui::ui
{
namespace
{

// The capital of a letter, or the code point itself when it has none here.
std::uint32_t capital(std::uint32_t cp)
{
    // Greek small letters with tonos: the capital without it.
    struct Pair
    {
        std::uint32_t from;
        std::uint32_t to;
    };
    static constexpr Pair kGreek[] = {
        {0x0386, 0x0391}, {0x0388, 0x0395}, {0x0389, 0x0397}, {0x038A, 0x0399}, // Ά Έ Ή Ί
        {0x038C, 0x039F}, {0x038E, 0x03A5}, {0x038F, 0x03A9},                   // Ό Ύ Ώ
        {0x0390, 0x03AA}, {0x03AC, 0x0391}, {0x03AD, 0x0395}, {0x03AE, 0x0397}, // ΐ ά έ ή
        {0x03AF, 0x0399}, {0x03B0, 0x03AB}, {0x03C2, 0x03A3}, {0x03CA, 0x03AA}, // ί ΰ ς ϊ
        {0x03CB, 0x03AB}, {0x03CC, 0x039F}, {0x03CD, 0x03A5}, {0x03CE, 0x03A9}, // ϋ ό ύ ώ
    };
    if (cp >= 'a' && cp <= 'z')
        return cp - 0x20;
    if (cp >= 0x00E0 && cp <= 0x00FE && cp != 0x00F7) // à..þ, not ÷
        return cp - 0x20;
    if (cp == 0x00FF) // ÿ
        return 0x0178;
    if (cp == 0x0131 || cp == 0x017F) // dotless ı, long ſ
        return cp == 0x0131 ? 'I' : 'S';
    // Latin Extended-A pairs: capital first, on even code points except in
    // U+0139-U+0148 and U+0179-U+017E (ĸ and ŉ have no capital).
    const bool odd_capitals = (cp >= 0x0139 && cp <= 0x0148) || (cp >= 0x0179 && cp <= 0x017E);
    const bool even_capitals = (cp >= 0x0100 && cp <= 0x0137) || (cp >= 0x014A && cp <= 0x0177);
    if ((odd_capitals && cp % 2 == 0) || (even_capitals && cp % 2 == 1))
        return cp - 1;
    if (cp == 0x0219 || cp == 0x021B) // Romanian ș ț
        return cp - 1;
    for (const Pair &pair : kGreek)
    {
        if (pair.from == cp)
            return pair.to;
    }
    if (cp >= 0x03B1 && cp <= 0x03C9) // α..ω
        return cp - 0x20;
    if (cp >= 0x0430 && cp <= 0x044F) // а..я
        return cp - 0x20;
    if (cp >= 0x0450 && cp <= 0x045F) // ѐ..џ
        return cp - 0x50;
    if (cp == 0x04CF) // palochka
        return 0x04C0;
    // U+0460-U+04FF: the small letter follows its capital (karaoke::fold_text).
    const bool cyrillic_odd = cp >= 0x04C1 && cp <= 0x04CE;
    const bool cyrillic_even = (cp >= 0x0460 && cp <= 0x0481) || (cp >= 0x048A && cp <= 0x04BF) ||
                               (cp >= 0x04D0 && cp <= 0x04FF);
    if ((cyrillic_odd && cp % 2 == 0) || (cyrillic_even && cp % 2 == 1))
        return cp - 1;
    return cp;
}

void append_utf8(std::string &out, std::uint32_t cp)
{
    if (cp < 0x80)
    {
        out.push_back(static_cast<char>(cp));
    }
    else if (cp < 0x800)
    {
        out.push_back(static_cast<char>(0xC0u | (cp >> 6)));
        out.push_back(static_cast<char>(0x80u | (cp & 0x3Fu)));
    }
    else
    {
        // capital() maps nothing to or from code points above U+FFFF.
        out.push_back(static_cast<char>(0xE0u | (cp >> 12)));
        out.push_back(static_cast<char>(0x80u | ((cp >> 6) & 0x3Fu)));
        out.push_back(static_cast<char>(0x80u | (cp & 0x3Fu)));
    }
}

// FNV-1a: small, stable across platforms and runs.
std::uint32_t hash(std::string_view text)
{
    std::uint32_t h = 2166136261u;
    for (const char c : text)
    {
        h ^= static_cast<unsigned char>(c);
        h *= 16777619u;
    }
    return h;
}

} // namespace

std::string cover_initials(std::string_view title)
{
    std::string out;
    int taken = 0;
    std::size_t i = 0;
    while (i < title.size() && taken < 2)
    {
        while (i < title.size() && title[i] == ' ')
            ++i;
        if (i >= title.size())
            break;
        const std::size_t start = i;
        const std::uint32_t cp = gfx::next_codepoint(title, &i);
        const std::uint32_t upper = capital(cp);
        // A character without a capital keeps its bytes, so a broken
        // sequence stays as broken as it came (and draws as the font's '?').
        if (upper != cp)
            append_utf8(out, upper);
        else
            out.append(title.substr(start, i - start));
        ++taken;
        while (i < title.size() && title[i] != ' ')
            ++i;
    }
    return out;
}

CoverPlaceholder cover_placeholder(std::string_view title, std::span<const gfx::Color> palette)
{
    CoverPlaceholder out;
    out.initials = cover_initials(title);
    if (palette.empty())
    {
        out.from = out.to = gfx::Color::rgb(0x000000);
        return out;
    }
    const std::uint32_t h = hash(title);
    const std::size_t count = palette.size();
    const std::size_t first = h % count;
    out.from = palette[first];
    if (count < 2)
    {
        out.to = out.from;
        return out;
    }
    // Any other colour: an offset of 1..count-1 never lands on the first.
    const std::size_t offset = 1 + (h / static_cast<std::uint32_t>(count)) % (count - 1);
    out.to = palette[(first + offset) % count];
    return out;
}

float CoverTile::height_for(float width, const CoverTileStyle &style)
{
    return width * 9.0f / 16.0f + style.text_gap + style.title_size * 1.3f +
           style.artist_size * 1.4f;
}

gfx::Rect CoverTile::cover_rect() const
{
    return {bounds_.x, bounds_.y, bounds_.w, bounds_.w * 9.0f / 16.0f};
}

void CoverTile::set_focused(bool focused, bool snap)
{
    focused_ = focused;
    focus_.target = focused ? 1.0f : 0.0f;
    if (snap)
        focus_.snap(focus_.target);
}

void CoverTile::update(float dt)
{
    focus_.update(dt, style.omega());
}

void CoverTile::draw(Canvas &canvas, const CoverTileContent &content) const
{
    gfx::DrawList &list = canvas.list;
    const Theme &theme = style.theme;
    const float focus = std::clamp(focus_.value, 0.0f, 1.0f);
    const gfx::Rect cover = cover_rect();
    const float scale = 1.0f + (style.focus_scale - 1.0f) * focus;

    // The whole tile grows about the cover's centre, text included, so the
    // title stays attached to its picture.
    list.push_transform(scale, cover.cx(), cover.cy(), 0.0f, 0.0f);

    const gfx::Color glow = style.glow_color.a > 0.0f ? style.glow_color : theme.focus;
    // Outer neon glow sits past the light focus ring so magenta/red covers stay clearly framed.
    neon_glow(list, cover.inset(-3.0f), style.radius + 3.0f, glow, focus, style.glow);

    if (content.texture != 0)
    {
        list.image(content.texture, cover, content.uv, gfx::Color::rgb(0xffffff), style.radius);
    }
    else
    {
        std::vector<gfx::Color> fallback;
        std::span<const gfx::Color> palette = style.placeholder_colors;
        if (palette.empty())
        {
            fallback = {theme.primary, theme.accent, theme.secondary};
            palette = fallback;
        }
        const CoverPlaceholder placeholder = cover_placeholder(content.title, palette);
        list.gradient_rect_h(cover, style.radius, placeholder.from, placeholder.to);
        // A darker foot gives the gradient its diagonal feel and keeps the
        // initials readable on any pair of colours.
        list.gradient_rect(cover, style.radius, gfx::Color::rgb(0x000000, 0.0f),
                           gfx::Color::rgb(0x000000, 0.45f));
        if (canvas.fonts.display.font != nullptr && !placeholder.initials.empty())
            text(list, canvas.fonts.display, placeholder.initials, cover.cx(),
                 cover.cy() + style.initials_size * 0.36f, style.initials_size,
                 gfx::Color::rgb(0xffffff, 0.92f), gfx::Align::center);
    }

    // High-contrast light ring between cover and outer glow: separates focus from every cover
    // colour (including magenta, red and bright white edges).
    if (focus > 0.001f)
    {
        const gfx::Color transparent{0.0f, 0.0f, 0.0f, 0.0f};
        list.bordered_rect(cover, style.radius, transparent, 2.0f,
                           theme.page.with_alpha(0.7f * focus));
        list.bordered_rect(cover.inset(-3.0f), style.radius + 3.0f, transparent, 3.5f,
                           theme.text.with_alpha(0.95f * focus));
    }

    // The language tag: a small dark pill in the cover's top-right corner.
    if (!content.tag.empty() && canvas.fonts.semibold.font != nullptr)
    {
        const float size = style.tag_size;
        const float w = canvas.fonts.semibold.font->measure(content.tag, size) + size * 1.1f;
        const float h = size * 1.6f;
        const gfx::Rect pill{cover.x + cover.w - 12.0f - w, cover.y + 12.0f, w, h};
        list.rounded_rect(pill, h * 0.5f, theme.page.with_alpha(0.78f));
        text(list, canvas.fonts.semibold, content.tag, pill.cx(), pill.cy() + size * 0.36f, size,
             theme.text, gfx::Align::center);
    }

    // Title (bold) and artist under the cover, cut to the tile's width.
    float baseline = cover.y + cover.h + style.text_gap + style.title_size * 0.85f;
    if (canvas.fonts.display.font != nullptr)
        text(list, canvas.fonts.display,
             canvas.fonts.display.font->fit(content.title, style.title_size, cover.w), cover.x,
             baseline, style.title_size, theme.text);
    baseline += style.title_size * 0.45f + style.artist_size * 1.0f;
    if (canvas.fonts.regular.font != nullptr)
        text(list, canvas.fonts.regular,
             canvas.fonts.regular.font->fit(content.artist, style.artist_size, cover.w), cover.x,
             baseline, style.artist_size, theme.text_muted);

    list.pop_transform();
}

} // namespace hui::ui
