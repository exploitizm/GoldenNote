// GoldenNote - Exercise the decoder's flexible workspace without console calls.
// Copyright (C) 2026 GoldenNote contributors
// SPDX-License-Identifier: GPL-3.0-or-later

#include "platform/ps5/videodec.hpp"

#include <gtest/gtest.h>
#include <algorithm>
#include <array>

namespace
{
class DecoderWorkspaceTest : public testing::Test
{
  protected:
    hui::ps5::detail::DecoderWorkspace workspace;
    std::array<unsigned char, 128> storage{};
    int maps = 0, unmaps = 0;
    std::size_t mapped = 0;
    bool fail_map = false, fail_unmap = false;

    void *prepare(std::size_t bytes)
    {
        const auto map = [&](std::size_t size) -> void *
        {
            ++maps;
            EXPECT_EQ(mapped, 0u);
            EXPECT_EQ(size, bytes);
            if (fail_map)
                return nullptr;
            mapped = size;
            return storage.data();
        };
        const auto unmap = [&](void *address, std::size_t size)
        {
            ++unmaps;
            EXPECT_EQ(address, storage.data());
            EXPECT_EQ(size, mapped);
            if (fail_unmap)
                return false;
            mapped = 0;
            return true;
        };
        return workspace.prepare(bytes, map, unmap);
    }
};

TEST_F(DecoderWorkspaceTest, FiftySessionsShareOneClearedMapping)
{
    for (int i = 0; i < 50; ++i)
    {
        ASSERT_TRUE(workspace.claim());
        ASSERT_EQ(prepare(storage.size()), storage.data());
        EXPECT_TRUE(std::all_of(storage.begin(), storage.end(), [](auto b) { return b == 0; }));
        storage.fill(42);
        workspace.release();
    }
    EXPECT_EQ(maps, 1);
    EXPECT_EQ(unmaps, 0);
}

TEST_F(DecoderWorkspaceTest, GrowsOnceAndKeepsTheLargerMapping)
{
    for (auto bytes : {64u, 128u, 32u, 128u})
    {
        ASSERT_TRUE(workspace.claim());
        ASSERT_NE(prepare(bytes), nullptr);
        workspace.release();
    }
    EXPECT_EQ(maps, 2);
    EXPECT_EQ(unmaps, 1);
    EXPECT_EQ(mapped, 128u);
}

TEST_F(DecoderWorkspaceTest, FailedGrowthAllowsSoftwareThenRetriesWithoutDoubleUnmap)
{
    ASSERT_TRUE(workspace.claim());
    ASSERT_NE(prepare(64), nullptr);
    workspace.release();

    fail_map = true;
    ASSERT_TRUE(workspace.claim());
    EXPECT_EQ(prepare(128), nullptr);
    EXPECT_EQ(workspace.size(), 0u);
    workspace.release();

    fail_map = false;
    ASSERT_TRUE(workspace.claim());
    EXPECT_NE(prepare(128), nullptr);
    workspace.release();
    EXPECT_EQ(maps, 3);
    EXPECT_EQ(unmaps, 1);
}

TEST_F(DecoderWorkspaceTest, FailedUnmapPreservesOldMapping)
{
    ASSERT_TRUE(workspace.claim());
    ASSERT_NE(prepare(64), nullptr);
    workspace.release();
    fail_unmap = true;
    ASSERT_TRUE(workspace.claim());
    EXPECT_EQ(prepare(128), nullptr);
    workspace.release();
    ASSERT_TRUE(workspace.claim());
    EXPECT_NE(prepare(64), nullptr);
    workspace.release();
    EXPECT_EQ(maps, 1);
    EXPECT_EQ(unmaps, 1);
}

TEST_F(DecoderWorkspaceTest, SecondUserCannotTakeOrClearTheWorkspace)
{
    ASSERT_TRUE(workspace.claim());
    ASSERT_NE(prepare(64), nullptr);
    storage[0] = 42;
    EXPECT_FALSE(workspace.claim());
    EXPECT_FALSE(workspace.claim());
    EXPECT_EQ(storage[0], 42);
    workspace.release();
    EXPECT_TRUE(workspace.claim());
    workspace.release();
}
} // namespace
