// GoldenNote - Made-up UltraStar charts in memory, for the host snapshots and measurements.
// Copyright (C) 2026 GoldenNote contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// Every title, artist and lyric here is invented, and every video id follows one fake
// pattern ("PKfake" and five digits), so no real song or video is named and the snapshot
// run reads no file on the PC.

#pragma once

#include "karaoke/file_system.hpp"

#include <condition_variable>
#include <cstddef>
#include <mutex>
#include <string>

namespace hui::host
{

// The snapshot library: songs in seven languages (one Greek and one Russian title among
// them), two duets, and three charts the scan skips (no BPM, no video, a duplicate).
void add_fake_songs(karaoke::MemoryFileSystem &fs, const std::string &root);

// `count` generated songs for the large-library measurement.
void add_generated_songs(karaoke::MemoryFileSystem &fs, const std::string &root, int count);

// A MemoryFileSystem whose chart reads stop after a few, until open() is called: the scan
// then stays "in progress" for as long as a snapshot needs. The SongLibrary locks around
// every call, so the memory tree is never touched by two threads at once.
class HeldFileSystem final : public karaoke::FileSystem
{
  public:
    explicit HeldFileSystem(std::size_t reads_before_hold) : allowed_(reads_before_hold)
    {
    }
    karaoke::MemoryFileSystem memory;
    std::string unreadable_folder;

    void open();
    // True once a read waits at the hold.
    bool holding() const;

    bool stat(const std::string &path, karaoke::FileInfo &info) override;
    bool list_directory(const std::string &path, std::vector<karaoke::DirEntry> &entries) override;
    bool read_file(const std::string &path, std::size_t max_bytes, std::string &data) override;
    bool write_file_atomic(const std::string &path, std::string_view data) override;
    bool make_directory(const std::string &path) override;

  private:
    mutable std::mutex mutex_;
    std::condition_variable wake_;
    std::size_t allowed_;
    bool open_ = false;
    bool holding_ = false;
};

} // namespace hui::host
