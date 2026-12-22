// GoldenNote - Cover downloads across browser visits, without a network or GPU.
// Copyright (C) 2026 GoldenNote contributors
// SPDX-License-Identifier: GPL-3.0-or-later

#include "app/thumbs.hpp"
#include "gfx/render_backend.hpp"
#include "http_stub.hpp"

#include <gtest/gtest.h>

#include <atomic>
#include <chrono>
#include <thread>

namespace
{
using namespace std::chrono_literals;

class Covers : public ::testing::Test, public hui::gfx::TextureHost
{
  public:
    std::uint32_t create_font_texture(const hui::gfx::Font &) override
    {
        return 0;
    }
    std::uint32_t create_texture(int, int, const std::uint8_t *) override
    {
        return ++uploads;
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

    void TearDown() override
    {
        stub.clear();
    }

    hui::testing::HttpStub &stub = hui::testing::HttpStub::instance();
    std::uint32_t uploads = 0;
};

const yt::http::Response image{200, "P6\n1 1\n255\nRGB", {}};

TEST_F(Covers, ShutdownCancelsActiveDownload)
{
    std::atomic<bool> started{false}, cancelled{false};
    const auto deadline = std::chrono::steady_clock::now() + 5s;
    stub.set_handler(
        [&](const auto &request)
        {
            started = true;
            while (request.cancel && !request.cancel->load() &&
                   std::chrono::steady_clock::now() < deadline)
                std::this_thread::yield();
            cancelled = request.cancel && request.cancel->load();
            return image;
        });
    {
        hui::app::ThumbCache cache(*this);
        cache.texture("slow");
        while (!started && std::chrono::steady_clock::now() < deadline)
            std::this_thread::yield();
    }
    EXPECT_TRUE(cancelled);
}

TEST_F(Covers, ReturningToBrowserRetriesMissingCoversAndKeepsGoodTextures)
{
    std::atomic<int> attempts{0};
    stub.set_handler(
        [&](const auto &request)
        {
            if (request.url == "missing" && ++attempts == 1)
                return yt::http::Response{503, {}, {}};
            return image;
        });
    hui::app::ThumbCache cache(*this);
    const auto deadline = std::chrono::steady_clock::now() + 5s;
    while (!cache.texture("good") && std::chrono::steady_clock::now() < deadline)
    {
        cache.pump();
        std::this_thread::yield();
    }
    ASSERT_EQ(cache.texture("good"), 1u);
    while (!cache.texture("missing") && std::chrono::steady_clock::now() < deadline)
    {
        cache.pump();
        cache.retry_failed();
        std::this_thread::yield();
    }
    EXPECT_EQ(cache.texture("missing"), 2u);
    EXPECT_EQ(cache.texture("good"), 1u);
    EXPECT_EQ(attempts, 2);
    EXPECT_EQ(stub.exchanges().size(), 3u);
}

TEST_F(Covers, ScrollingDropsQueuedOffscreenWorkAndAllowsRevisiting)
{
    std::atomic<bool> hold{true};
    stub.set_handler(
        [&](const auto &)
        {
            while (hold)
                std::this_thread::yield();
            return image;
        });
    hui::app::ThumbCache cache(*this);
    cache.texture("first");
    cache.texture("second");
    cache.texture("skipped");
    cache.pump();
    cache.texture("first");
    cache.texture("second");
    cache.texture("visible");
    cache.pump();
    hold = false;
    const auto deadline = std::chrono::steady_clock::now() + 5s;
    while (!cache.texture("visible") && std::chrono::steady_clock::now() < deadline)
    {
        cache.pump();
        std::this_thread::yield();
    }
    ASSERT_NE(cache.texture("visible"), 0u);
    for (const auto &call : stub.exchanges())
        EXPECT_NE(call.request.url, "skipped");
    while (!cache.texture("skipped") && std::chrono::steady_clock::now() < deadline)
    {
        cache.pump();
        std::this_thread::yield();
    }
    EXPECT_NE(cache.texture("skipped"), 0u);
}
} // namespace
