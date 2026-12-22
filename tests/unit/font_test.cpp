// ps5-homebrew-ui - Baked font loading and layout tests.
// Copyright (C) 2026 BlackBearReloaded
// SPDX-License-Identifier: GPL-3.0-or-later

#include "core/save_file.hpp"
#include "gfx/font.hpp"

#include <gtest/gtest.h>

#include <algorithm>
#include <initializer_list>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#ifndef HUI_SOURCE_DIR
#define HUI_SOURCE_DIR "."
#endif

namespace
{

using hui::gfx::Align;
using hui::gfx::Font;
using hui::gfx::GlyphQuad;

// A face of its own for what the baked ones cannot show: one square glyph per
// code point (given in rising order), each `advance` wide at `pixel_size`.
std::string small_face(std::initializer_list<std::uint32_t> codepoints, float pixel_size,
                       float advance)
{
    namespace ff = hui::gfx::font_format;
    ff::Header header{};
    header.magic = ff::kMagic;
    header.version = ff::kVersion;
    header.atlas_width = 8;
    header.atlas_height = 8;
    header.pixel_size = pixel_size;
    header.sdf_range = 2.0f;
    header.ascent = pixel_size * 0.8f;
    header.descent = -pixel_size * 0.2f;
    header.glyph_count = static_cast<std::uint32_t>(codepoints.size());
    std::string data(reinterpret_cast<const char *>(&header), sizeof(header));
    for (const std::uint32_t codepoint : codepoints)
    {
        const ff::Glyph glyph{codepoint, 0, 0, 4, 4, 0.0f, -4.0f, advance};
        data.append(reinterpret_cast<const char *>(&glyph), sizeof(glyph));
    }
    data.append(64, '\x80');
    return data;
}

const Font &inter()
{
    static Font font = []
    {
        Font loaded;
        std::string data;
        EXPECT_TRUE(
            hui::save::read_file(HUI_SOURCE_DIR "/assets/fonts/google-sans-medium.huifont", &data));
        EXPECT_TRUE(loaded.load(data)) << loaded.error();
        return loaded;
    }();
    return font;
}

TEST(Font, LoadsAsciiAndSymbols)
{
    const Font &font = inter();
    for (char c = ' '; c < 127; ++c)
        EXPECT_TRUE(font.has_glyph(static_cast<std::uint32_t>(c))) << c;
    EXPECT_TRUE(font.has_glyph(0x2022));
    EXPECT_GT(font.ascent(40), 30.0f);
    EXPECT_GT(font.descent(40), 5.0f);
    EXPECT_GT(font.line_height(40), font.ascent(40));
}

TEST(Font, RejectsCorruptData)
{
    Font font;
    EXPECT_FALSE(font.load("short"));
    std::string data;
    ASSERT_TRUE(
        hui::save::read_file(HUI_SOURCE_DIR "/assets/fonts/google-sans-regular.huifont", &data));
    EXPECT_FALSE(font.load(data.substr(0, data.size() - 1)));
    data[0] = 'X';
    EXPECT_FALSE(font.load(data));
}

TEST(Font, MeasureScalesLinearlyAndKerns)
{
    const Font &font = inter();
    const float at20 = font.measure("Light Up", 20);
    const float at40 = font.measure("Light Up", 40);
    EXPECT_GT(at20, 0.0f);
    EXPECT_NEAR(at40, at20 * 2.0f, 0.01f);
    // stb_truetype only reads legacy/simple kerning; pairs never widen text.
    EXPECT_LE(font.measure("AV", 40), font.measure("A", 40) + font.measure("V", 40));
    EXPECT_FLOAT_EQ(font.measure("", 40), 0.0f);
}

TEST(Font, LayoutAlignsAndSkipsSpaces)
{
    const Font &font = inter();
    std::vector<GlyphQuad> quads;
    const float width = font.layout("A B", 100.0f, 50.0f, 32.0f, Align::left, quads);
    ASSERT_EQ(quads.size(), 2u);
    // Quads include the distance-field margin around each glyph.
    EXPECT_GE(quads[0].x0, 100.0f - font.sdf_range(32.0f) - 1.0f);
    EXPECT_LT(quads[0].x0, 100.0f);
    EXPECT_LT(quads[0].y0, 50.0f); // glyphs rise above the baseline
    EXPECT_GT(quads[1].x0, quads[0].x1 - 20.0f);
    for (const GlyphQuad &q : quads)
    {
        EXPECT_GE(q.u0, 0.0f);
        EXPECT_LE(q.u1, 1.0f);
        EXPECT_LT(q.u0, q.u1);
        EXPECT_LT(q.v0, q.v1);
    }
    std::vector<GlyphQuad> centred;
    font.layout("A B", 100.0f, 50.0f, 32.0f, Align::center, centred);
    EXPECT_NEAR(centred[0].x0, quads[0].x0 - width * 0.5f, 0.01f);
    std::vector<GlyphQuad> right;
    font.layout("A B", 100.0f, 50.0f, 32.0f, Align::right, right);
    EXPECT_NEAR(right[0].x0, quads[0].x0 - width, 0.01f);
}

TEST(Font, UnknownCharactersFallBackToQuestionMark)
{
    const Font &font = inter();
    EXPECT_FLOAT_EQ(font.measure("\xE2\x98\x83", 30), font.measure("?", 30)); // U+2603 snowman
    EXPECT_FLOAT_EQ(font.measure("\xFF", 30), font.measure("?", 30));         // invalid byte
}

TEST(Font, AsksItsFallbacksForWhatItLacks)
{
    Font font = inter(); // a copy: fallbacks belong to one font
    Font other;
    ASSERT_TRUE(other.load(small_face({0x4e16, 0x754c}, 16.0f, 16.0f))) << other.error();
    const std::string mixed = "A\xE4\xB8\x96"; // "A" and U+4E16
    EXPECT_FALSE(font.has_glyph(0x4e16));
    const float before = font.measure(mixed, 32);
    EXPECT_FLOAT_EQ(before, font.measure("A?", 32));

    font.add_fallback(&other, 7);
    EXPECT_TRUE(font.has_glyph(0x4e16));
    // The glyph keeps its own face's metrics: 16 wide at 16, so 32 at 32.
    EXPECT_NEAR(font.measure(mixed, 32), font.measure("A", 32) + 32.0f, 0.01f);
    std::vector<GlyphQuad> quads;
    font.layout(mixed, 0.0f, 0.0f, 32.0f, Align::left, quads);
    ASSERT_EQ(quads.size(), 2u);
    EXPECT_EQ(quads[0].texture, 0u);
    EXPECT_FLOAT_EQ(quads[0].range, font.sdf_range(32.0f));
    EXPECT_EQ(quads[1].texture, 7u);
    EXPECT_FLOAT_EQ(quads[1].range, other.sdf_range(32.0f));
    EXPECT_NEAR(quads[1].x1 - quads[1].x0, 8.0f, 0.01f); // 4 atlas pixels at twice the size
    // What no face has is still the font's own question mark.
    EXPECT_FLOAT_EQ(font.measure("\xE2\x98\x83", 30), inter().measure("?", 30));
    // A fallback is never asked for what the font has itself.
    EXPECT_FLOAT_EQ(font.measure("Light Up", 40), inter().measure("Light Up", 40));

    font.clear_fallbacks();
    EXPECT_FALSE(font.has_glyph(0x4e16));
    EXPECT_FLOAT_EQ(font.measure(mixed, 32), before);
}

// The shipped faces: each Google Sans weight with its Noto Sans Greek and
// Cyrillic fallback, wired as src/main.cpp does.
struct Weight
{
    const char *primary;
    const char *fallback;
};
constexpr Weight kWeights[] = {
    {"google-sans-regular", "noto-sans-regular"},
    {"google-sans-medium", "noto-sans-medium"},
    {"google-sans-bold", "noto-sans-bold"},
};

Font load_shipped(const char *name)
{
    Font font;
    std::string data;
    EXPECT_TRUE(hui::save::read_file(
        std::string(HUI_SOURCE_DIR "/assets/fonts/") + name + ".huifont", &data))
        << name;
    EXPECT_TRUE(font.load(data)) << name << ": " << font.error();
    return font;
}

// The topmost and lowest edge of the glyphs a line of text draws.
std::pair<float, float> ink_extent(const Font &font, std::string_view text, float size)
{
    std::vector<GlyphQuad> quads;
    font.layout(text, 0.0f, 0.0f, size, Align::left, quads);
    float top = 0.0f;
    float bottom = 0.0f;
    for (const GlyphQuad &q : quads)
    {
        top = std::min(top, q.y0);
        bottom = std::max(bottom, q.y1);
    }
    return {top, bottom};
}

TEST(Font, ShippedFallbacksDrawGreekAndCyrillic)
{
    // α Ω ά, ж Я ё, ї є ґ Ґ.
    const std::uint32_t letters[] = {0x03B1, 0x03A9, 0x03AC, 0x0436, 0x042F,
                                     0x0451, 0x0457, 0x0454, 0x0491, 0x0490};
    for (const Weight &weight : kWeights)
    {
        Font primary = load_shipped(weight.primary);
        const Font fallback = load_shipped(weight.fallback);
        for (const std::uint32_t letter : letters)
            EXPECT_FALSE(primary.has_glyph(letter))
                << weight.primary << " U+" << std::hex << letter;
        // The fallback carries only what Google Sans lacks: no ASCII.
        for (const std::uint32_t c : {'A', 'z', '0', '?'})
            EXPECT_FALSE(fallback.has_glyph(c)) << weight.fallback << " " << static_cast<char>(c);

        primary.add_fallback(&fallback, 42);
        for (const std::uint32_t letter : letters)
            EXPECT_TRUE(primary.has_glyph(letter)) << weight.primary << " U+" << std::hex << letter;

        // ASCII still comes from Google Sans (its own atlas, texture 0); the
        // Greek and Cyrillic letters from the fallback's atlas.
        std::vector<GlyphQuad> quads;
        primary.layout("Aж\xCE\xA9g", 0.0f, 0.0f, 56.0f, Align::left, quads);
        ASSERT_EQ(quads.size(), 4u) << weight.primary;
        EXPECT_EQ(quads[0].texture, 0u);
        EXPECT_EQ(quads[1].texture, 42u);
        EXPECT_EQ(quads[2].texture, 42u);
        EXPECT_EQ(quads[3].texture, 0u);
        // Nothing turned into '?': a line of Cyrillic draws no question mark.
        quads.clear();
        primary.layout("ґ", 0.0f, 0.0f, 56.0f, Align::left, quads);
        std::vector<GlyphQuad> question;
        primary.layout("?", 0.0f, 0.0f, 56.0f, Align::left, question);
        ASSERT_EQ(quads.size(), 1u);
        EXPECT_NE(quads[0].u0, question[0].u0);
    }
}

TEST(Font, ShippedFallbacksSitLevelWithGoogleSans)
{
    for (const Weight &weight : kWeights)
    {
        Font primary = load_shipped(weight.primary);
        const Font fallback = load_shipped(weight.fallback);
        primary.add_fallback(&fallback, 42);
        // Capitals: Latin H against Cyrillic Н and Greek Η, on one baseline.
        // At 56 pixels the tops and the baselines agree within two pixels
        // (the distance-field padding is the same in both faces).
        const auto latin = ink_extent(primary, "H", 56.0f);
        for (const char *capital : {"\xD0\x9D", "\xCE\x97"})
        {
            const auto other = ink_extent(primary, capital, 56.0f);
            EXPECT_NEAR(other.first, latin.first, 2.0f) << weight.primary << " " << capital;
            EXPECT_NEAR(other.second, latin.second, 2.0f) << weight.primary << " " << capital;
        }
        // Small letters: Latin x against Cyrillic х (x-heights within ~5%).
        const auto x = ink_extent(primary, "x", 56.0f);
        const auto kha = ink_extent(primary, "\xD1\x85", 56.0f);
        EXPECT_NEAR(kha.first, x.first, 2.5f) << weight.primary;
        EXPECT_NEAR(kha.second, x.second, 2.0f) << weight.primary;
    }
}

TEST(Font, MeasuresAndTruncatesThroughTheFallback)
{
    Font primary = load_shipped("google-sans-bold");
    const Font fallback = load_shipped("noto-sans-bold");
    const std::string title = "Νύχτα Ηλέκτρα στο λιμάνι της Θεσσαλονίκης";
    const float without = primary.measure(title, 30.0f);
    primary.add_fallback(&fallback, 42);
    const float with = primary.measure(title, 30.0f);
    // Real letters are wider than the '?' they replace.
    EXPECT_GT(with, without);
    // A tile-wide fit keeps whole letters and ends in an ellipsis that fits.
    const std::string fitted = primary.fit(title, 30.0f, 240.0f);
    EXPECT_LE(primary.measure(fitted, 30.0f), 240.0f);
    ASSERT_GE(fitted.size(), 3u);
    EXPECT_EQ(fitted.substr(fitted.size() - 3), "\xE2\x80\xA6");
    EXPECT_EQ(fitted.compare(0, 10, title, 0, 10), 0); // "Νύχτα" is ten bytes
    // No code point was cut in half.
    for (std::size_t index = 0; index < fitted.size();)
        EXPECT_NE(hui::gfx::next_codepoint(fitted, &index), 0xfffdu);
}

TEST(Font, DecodesUtf8)
{
    std::size_t index = 0;
    const std::string text = "a\xC3\x97\xE2\x80\xA2";
    EXPECT_EQ(hui::gfx::next_codepoint(text, &index), 'a');
    EXPECT_EQ(hui::gfx::next_codepoint(text, &index), 0xD7u);
    EXPECT_EQ(hui::gfx::next_codepoint(text, &index), 0x2022u);
    EXPECT_EQ(index, text.size());
}

TEST(Font, WrapsAtWordsAndNewlines)
{
    const Font &font = inter();
    const auto lines =
        font.wrap("Connect all the islands with a network of bridges.\nNext", 30, 300);
    ASSERT_GE(lines.size(), 3u);
    for (const std::string &line : lines)
        EXPECT_LE(font.measure(line, 30), 300.0f + 1e-3f) << line;
    EXPECT_EQ(lines.back(), "Next");
}

TEST(Font, BreaksAWordWiderThanTheLine)
{
    const Font &font = inter();
    const std::string address = "https://example.org/a/very/long/address/without/any/space";
    const auto lines = font.wrap("See " + address + " now", 30, 300);
    ASSERT_GE(lines.size(), 3u);
    EXPECT_EQ(lines.front(), "See");
    std::string joined;
    for (const std::string &line : lines)
    {
        EXPECT_LE(font.measure(line, 30), 300.0f + 1e-3f) << line;
        for (const char c : line)
        {
            if (c != ' ')
                joined += c;
        }
    }
    // Nothing is lost or repeated where the word was cut.
    EXPECT_EQ(joined, "See" + address + "now");
    // A code point wider than the line still gets a line: the text is never dropped.
    const auto narrow = font.wrap("Wide", 30, 1.0f);
    ASSERT_EQ(narrow.size(), 4u);
    EXPECT_EQ(narrow.front(), "W");
    EXPECT_EQ(narrow.back(), "e");
}

} // namespace
