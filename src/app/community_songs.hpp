// GoldenNote - Verified community charts available to the library worker.
// Copyright (C) 2026 GoldenNote contributors
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

#include "karaoke/file_system.hpp"

#include <atomic>
#include <string>
#include <unordered_map>

namespace hui::app
{

// Only verified revisions enter the local catalogue.
// The worker owns this state and filters directory listings against it.
struct CommunitySongs
{
    std::string folder;

    struct Entry
    {
        std::string path, hash, fingerprint;
        std::size_t size;
        std::string original;
    };
    std::unordered_map<std::string, Entry> revisions;
    // Current hash filename -> original filename used for scores and play history.
    std::unordered_map<std::string, std::string> identities;
    std::size_t failed = 0;
    std::atomic<std::size_t> total{0}, done{0};
    std::size_t added = 0, updated = 0, removed = 0;
    bool success = false;
    bool storage_error = false;

    void prepare_storage(karaoke::FileSystem &fs, const std::string &previous,
                         const std::atomic<bool> &cancel);

    void load(::karaoke::FileSystem &fs, const std::atomic<bool> &cancel);
    // True when the scanner needs to refresh its view.
    bool refresh(::karaoke::FileSystem &fs, const std::atomic<bool> &cancel);
};

} // namespace hui::app
