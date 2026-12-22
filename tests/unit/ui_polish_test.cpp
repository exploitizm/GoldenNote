// GoldenNote - Unit tests for T-029 UI polish helpers: plain loading stages,
// plain skipped-song reasons, UTF-8 shortening, Settings scroll edges and
// swapped confirm/back button glyphs.
// Copyright (C) 2026 GoldenNote contributors
// SPDX-License-Identifier: GPL-3.0-or-later

#include "app/karaoke_layout.hpp"
#include "app/settings_screen.hpp"
#include "app/song_video.hpp"
#include "core/save_file.hpp"
#include "gfx/font.hpp"
#include "karaoke/chart.hpp"
#include "karaoke/file_system.hpp"
#include "karaoke/library.hpp"

#include <atomic>
#include <gtest/gtest.h>
#include <string>
#include <string_view>

namespace
{

bool valid_utf8(std::string_view s)
{
    std::size_t i = 0;
    while (i < s.size())
    {
        const unsigned char c = static_cast<unsigned char>(s[i]);
        if (c < 0x80)
        {
            ++i;
        }
        else if ((c & 0xE0) == 0xC0)
        {
            if (i + 1 >= s.size() || (static_cast<unsigned char>(s[i + 1]) & 0xC0) != 0x80)
                return false;
            i += 2;
        }
        else if ((c & 0xF0) == 0xE0)
        {
            if (i + 2 >= s.size() || (static_cast<unsigned char>(s[i + 1]) & 0xC0) != 0x80 ||
                (static_cast<unsigned char>(s[i + 2]) & 0xC0) != 0x80)
                return false;
            i += 3;
        }
        else if ((c & 0xF8) == 0xF0)
        {
            if (i + 3 >= s.size() || (static_cast<unsigned char>(s[i + 1]) & 0xC0) != 0x80 ||
                (static_cast<unsigned char>(s[i + 2]) & 0xC0) != 0x80 ||
                (static_cast<unsigned char>(s[i + 3]) & 0xC0) != 0x80)
                return false;
            i += 4;
        }
        else
        {
            return false;
        }
    }
    return true;
}

TEST(UiPolish, PlainLoadingStagesHideTechnicalTerms)
{
    using hui::app::plain_loading_stage;
    EXPECT_STREQ(plain_loading_stage(""), "Getting ready\u2026");
    EXPECT_STREQ(plain_loading_stage("Getting ready"), "Getting ready\u2026");
    EXPECT_STREQ(plain_loading_stage("Player info"), "Getting the video\u2026");
    EXPECT_STREQ(plain_loading_stage("Streams"), "Loading the video\u2026");
    EXPECT_STREQ(plain_loading_stage("Decoder"), "Preparing playback\u2026");
    EXPECT_STREQ(plain_loading_stage("Positioning"), "Jumping to the start\u2026");
    EXPECT_STREQ(plain_loading_stage("UnknownInternalStage"), "Loading the video\u2026");
}

TEST(UiPolish, SkippedReasonsUsePlainLanguageAndKeepTags)
{
    karaoke::MemoryFileSystem fs;
    fs.add_directory("/songs");
    fs.add_file("/songs/no_bpm.txt",
                "#TITLE:No Tempo\n#ARTIST:Test\n#VIDEO:v=PKtest00001\n: 0 4 60 La\nE\n");
    fs.add_file("/songs/no_notes.txt",
                "#TITLE:Empty\n#ARTIST:Test\n#BPM:120\n#VIDEO:v=PKtest00002\nE\n");
    fs.add_file("/songs/no_video.txt", "#TITLE:No Video\n#ARTIST:Test\n#BPM:120\n: 0 4 60 La\nE\n");
    fs.add_file("/songs/good.txt",
                "#TITLE:Good\n#ARTIST:Test\n#BPM:120\n#VIDEO:v=PKtest00003\n: 0 4 60 La\nE\n");
    fs.add_file("/songs/sub/dup.txt",
                "#TITLE:Good\n#ARTIST:Test\n#BPM:120\n#VIDEO:v=PKtest00003\n: 0 4 60 La\nE\n");

    karaoke::ScanOptions opts;
    opts.max_file_bytes = 4 * 1024 * 1024;
    std::atomic<bool> cancel{false};
    const auto scanned = karaoke::scan(fs, {"/songs"}, opts, nullptr, nullptr, cancel);
    ASSERT_TRUE(scanned.has_value());
    const karaoke::Library &lib = *scanned;

    auto find_msg = [&](std::string_view path) -> std::string
    {
        for (const auto &s : lib.skipped())
            if (s.path == path)
                return s.message;
        return {};
    };

    EXPECT_EQ(find_msg("no_bpm.txt"), "The file has no tempo (#BPM)");
    EXPECT_EQ(find_msg("no_notes.txt"), "The file has no notes");
    EXPECT_EQ(find_msg("no_video.txt"), "The file has no YouTube video (#VIDEO)");
    EXPECT_EQ(find_msg("sub/dup.txt"), "Duplicate of good.txt");
    for (const auto &s : lib.skipped())
        EXPECT_EQ(s.message.find("chart"), std::string::npos) << s.message;
}

TEST(UiPolish, SettingsScrollEdgeKeepsFocusInSafeBandAndFadesAtEdges)
{
    using hui::app::ScrollEdge;
    using hui::app::settings_scroll_edge;

    // Content fits: no scrolling and no fades.
    const ScrollEdge fits = settings_scroll_edge(0.0f, 74.0f, 500.0f, 768.0f, 0.0f, 0.0f, 56.0f);
    EXPECT_FLOAT_EQ(fits.max_scroll, 0.0f);
    EXPECT_FLOAT_EQ(fits.target, 0.0f);
    EXPECT_FLOAT_EQ(fits.top_fade, 0.0f);
    EXPECT_FLOAT_EQ(fits.bottom_fade, 0.0f);

    // At rest at top of a tall list: no top fade, full bottom fade.
    const ScrollEdge at_top =
        settings_scroll_edge(0.0f, 138.0f, 1600.0f, 768.0f, 0.0f, 0.0f, 56.0f);
    EXPECT_FLOAT_EQ(at_top.target, 0.0f);
    EXPECT_FLOAT_EQ(at_top.top_fade, 0.0f);
    EXPECT_FLOAT_EQ(at_top.bottom_fade, 1.0f);

    // Mid-scroll movement: both clip edges have full opaque fade masks so no row slices show.
    const ScrollEdge mid =
        settings_scroll_edge(800.0f, 874.0f, 1600.0f, 768.0f, 200.0f, 250.5f, 56.0f);
    EXPECT_FLOAT_EQ(mid.top_fade, 1.0f);
    EXPECT_FLOAT_EQ(mid.bottom_fade, 1.0f);
    EXPECT_GE(800.0f - mid.target, 56.0f);
    EXPECT_LE(874.0f - mid.target, 768.0f - 56.0f);

    // At rest at bottom: full top fade, no bottom fade.
    const ScrollEdge at_bottom =
        settings_scroll_edge(1526.0f, 1600.0f, 1600.0f, 768.0f, 600.0f, 832.0f, 56.0f);
    EXPECT_FLOAT_EQ(at_bottom.target, 832.0f);
    EXPECT_FLOAT_EQ(at_bottom.top_fade, 1.0f);
    EXPECT_FLOAT_EQ(at_bottom.bottom_fade, 0.0f);
}

TEST(UiPolish, ShorteningWithEllipsisFitsLatinGreekAndCyrillic)
{
    std::string primary_bytes;
    std::string fallback_bytes;
    ASSERT_TRUE(hui::save::read_file(
        std::string(HUI_SOURCE_DIR) + "/assets/fonts/google-sans-medium.huifont", &primary_bytes));
    ASSERT_TRUE(hui::save::read_file(
        std::string(HUI_SOURCE_DIR) + "/assets/fonts/noto-sans-medium.huifont", &fallback_bytes));
    hui::gfx::Font primary;
    hui::gfx::Font fallback;
    ASSERT_TRUE(primary.load(primary_bytes));
    ASSERT_TRUE(fallback.load(fallback_bytes));
    primary.add_fallback(&fallback, 2);

    const char *samples[] = {
        "Chasing Every Last Reflection Across the Water Until Morning",
        "Αστέρια πάνω από το λιμάνι τη νύχτα με το φως της πόλης",
        "Белые Окна — Ночной город и длинное название песни",
    };
    const float max_w = 340.0f;
    for (const char *text : samples)
    {
        const std::string fitted = primary.fit(text, 28.0f, max_w);
        EXPECT_TRUE(valid_utf8(fitted)) << fitted;
        EXPECT_LE(primary.measure(fitted, 28.0f), max_w + 0.5f) << fitted;
        ASSERT_GE(fitted.size(), 3u);
        EXPECT_EQ(fitted.substr(fitted.size() - 3), "\u2026") << fitted;
    }
}

TEST(UiPolish, SwappedConfirmButtonUpdatesGlyphsAndNames)
{
    hui::Settings normal;
    normal.swap_confirm = false;
    EXPECT_EQ(hui::app::karaoke::confirm_button(normal), hui::ui::Button::cross);
    EXPECT_EQ(hui::app::karaoke::back_button(normal), hui::ui::Button::circle);
    EXPECT_STREQ(hui::app::karaoke::confirm_name(normal), "Cross");
    EXPECT_STREQ(hui::app::karaoke::back_name(normal), "Circle");

    hui::Settings swapped;
    swapped.swap_confirm = true;
    EXPECT_EQ(hui::app::karaoke::confirm_button(swapped), hui::ui::Button::circle);
    EXPECT_EQ(hui::app::karaoke::back_button(swapped), hui::ui::Button::cross);
    EXPECT_STREQ(hui::app::karaoke::confirm_name(swapped), "Circle");
    EXPECT_STREQ(hui::app::karaoke::back_name(swapped), "Cross");
}

} // namespace
