// GoldenNote - Personal bests shared by all singers on this console.
// Copyright (C) 2026 GoldenNote contributors
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once
#include "app/results_model.hpp"
#include "karaoke/file_system.hpp"
#include <map>
#include <tuple>

namespace hui::app
{
struct HighScore
{
    int score;
    std::int64_t seconds;
};

class HighScores
{
  public:
    // The file system must outlive this store. Without load(), keep scores in memory.
    void load(::karaoke::FileSystem &fs, const std::string &root);
    const HighScore *find(const std::string &id, const Part &part) const;
    void record(Results &results, std::int64_t seconds);

  private:
    using Key = std::tuple<std::string, size_t, ::karaoke::Difficulty>;
    std::map<Key, HighScore> scores_;
    ::karaoke::FileSystem *fs_ = nullptr;
    std::string path_;
    void save() const;
};
} // namespace hui::app
