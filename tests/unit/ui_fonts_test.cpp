// GoldenNote - Tests for uploading fallback font atlases (ui/fonts.hpp).
// Copyright (C) 2026 GoldenNote contributors
// SPDX-License-Identifier: GPL-3.0-or-later

#include "gfx/font.hpp"
#include "gfx/render_backend.hpp"
#include "ui/fonts.hpp"

#include <gtest/gtest.h>

#include <cstdint>
#include <string>
#include <vector>

namespace
{

namespace ff = hui::gfx::font_format;

// Records uploads; font slots run out after `slots` atlases, as the AGC
// renderer's do.
class FakeTextures final : public hui::gfx::TextureHost
{
  public:
    explicit FakeTextures(int slots) : slots_(slots)
    {
    }

    std::uint32_t create_font_texture(const hui::gfx::Font &font) override
    {
        (void)font;
        if (slots_ == 0)
            return 0;
        --slots_;
        return hui::gfx::kFontHandleBase | ++font_handles_;
    }
    std::uint32_t create_texture(int width, int height, const std::uint8_t *rgba) override
    {
        width_ = width;
        height_ = height;
        rgba_.assign(rgba, rgba + static_cast<std::size_t>(width * height) * 4);
        return 77;
    }
    void update_texture(std::uint32_t, int, int, const std::uint8_t *) override
    {
    }
    void release_texture(std::uint32_t) override
    {
    }
    std::uint32_t set_video(const hui::gfx::VideoPicture &) override
    {
        return 0;
    }
    void clear_video() override
    {
    }

    int slots_;
    std::uint32_t font_handles_ = 0;
    int width_ = 0;
    int height_ = 0;
    std::vector<std::uint8_t> rgba_;
};

// A 4x2 atlas with no glyphs and a distinct value in every texel.
hui::gfx::Font tiny_face()
{
    ff::Header header{};
    header.magic = ff::kMagic;
    header.version = ff::kVersion;
    header.atlas_width = 4;
    header.atlas_height = 2;
    header.pixel_size = 56.0f;
    header.sdf_range = 8.0f;
    std::string data(reinterpret_cast<const char *>(&header), sizeof(header));
    for (int i = 0; i < 8; ++i)
        data.push_back(static_cast<char>(10 + i * 30));
    hui::gfx::Font font;
    EXPECT_TRUE(font.load(data)) << font.error();
    return font;
}

TEST(UiFonts, FallbackAtlasTakesAFreeFontSlot)
{
    FakeTextures textures(1);
    const hui::gfx::Font face = tiny_face();
    EXPECT_EQ(hui::ui::upload_fallback_atlas(textures, face), hui::gfx::kFontHandleBase | 1u);
    EXPECT_TRUE(textures.rgba_.empty());
}

TEST(UiFonts, FallbackAtlasPastTheSlotsBecomesAnRgbaTexture)
{
    FakeTextures textures(0);
    const hui::gfx::Font face = tiny_face();
    EXPECT_EQ(hui::ui::upload_fallback_atlas(textures, face), 77u);
    EXPECT_EQ(textures.width_, 4);
    EXPECT_EQ(textures.height_, 2);
    ASSERT_EQ(textures.rgba_.size(), 32u);
    // The shaders read a slotless glyph's distance from the red channel.
    for (std::size_t i = 0; i < 8; ++i)
    {
        EXPECT_EQ(textures.rgba_[i * 4], face.atlas()[i]);
        EXPECT_EQ(textures.rgba_[i * 4 + 3], 255);
    }
}

} // namespace
