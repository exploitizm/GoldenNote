// GoldenNote - Custom Championship preset store (atomic checksummed persistence).
// Copyright (C) 2026 GoldenNote contributors
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

#include "app/championship.hpp"
#include "karaoke/file_system.hpp"
#include "karaoke/library.hpp"

namespace hui::app::champ
{

struct ValidationIssue
{
    int round_index = -1; // -1 = event-level
    bool blocking = false;
    string message;
};

class PresetStore
{
  public:
    vector<CustomPreset> presets;

    // Create / load / rename / duplicate / delete presets (bounded to kMaxCustomPresets).
    string create_preset(const string &name, const Config &cfg);
    CustomPreset *find(const string &id);
    const CustomPreset *find(const string &id) const;
    bool rename(const string &id, const string &new_name);
    string duplicate(const string &id);
    bool erase(const string &id);

    // Validate a custom configuration against current game capabilities, songs, mics & singers.
    static vector<ValidationIssue> validate_config(const Config &cfg, int participant_count,
                                                   int available_mics,
                                                   const ::karaoke::Library *library = nullptr);

    // Atomic checksummed load/save (championships.dat). Never overwrites valid data on failure.
    bool save(::karaoke::FileSystem &fs, const string &path) const;
    bool load(::karaoke::FileSystem &fs, const string &path);
};

} // namespace hui::app::champ
