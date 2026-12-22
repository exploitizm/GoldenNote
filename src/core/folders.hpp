// GoldenNote - Unified folder resolution across GoldenNote and legacy PS5Karoke/PS4Karoke paths.
// Copyright (C) 2026 GoldenNote contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// One rule for every platform (D-041):
//   1. Use the new GoldenNote folder if it exists and is non-empty.
//   2. Else use an existing legacy folder where it is (never move, copy, rename or delete
//      the user's files). An empty new folder never hides a non-empty legacy folder.
//   3. Else if the new folder exists (empty), use it; else if a legacy folder exists, use it;
//      else return the new folder so the caller creates it.
//
// For songs, if both new and legacy folders exist, all of them are scanned (new first so it
// wins duplicates, while keeping every song from both folders without showing any song twice).

#pragma once

#include "karaoke/file_system.hpp"

#include <string>
#include <vector>

namespace hui::folders
{

// True if `path` exists as a directory.
bool is_directory(::karaoke::FileSystem &fs, const std::string &path);

// True if `path` exists as a regular file.
bool is_file(::karaoke::FileSystem &fs, const std::string &path);

// True if `path` exists as a directory containing at least one entry other than "." and "..".
bool has_entries(::karaoke::FileSystem &fs, const std::string &path);

// Applies the one folder rule across `preferred` and `legacy` (in priority order).
std::string choose_folder(::karaoke::FileSystem &fs, const std::string &preferred,
                          const std::vector<std::string> &legacy);

// Picks the first existing file among `preferred` and `legacy`, else `fallback` (or `preferred`
// when `fallback` is empty).
std::string choose_file(::karaoke::FileSystem &fs, const std::string &preferred,
                        const std::vector<std::string> &legacy, const std::string &fallback = {});

struct SongFolders
{
    std::string primary;            // folder shown in UI and created if missing
    std::vector<std::string> roots; // scanned in order: new first, then existing legacy, then extra
};

SongFolders resolve_song_folders(::karaoke::FileSystem &fs, const std::string &preferred,
                                 const std::vector<std::string> &legacy,
                                 const std::vector<std::string> &extra_roots = {});

struct AppFolders
{
    std::string data;
    SongFolders songs;
};

struct Ps4Folders
{
    std::string root;        // /data/GoldenNote or /data/PS4Karoke
    std::string data;        // /data/GoldenNote/data or /data/PS4Karoke/data
    std::string log;         // /data/GoldenNote.log or /data/PS4Karoke.log
    std::string graphics;    // graphics.txt (new if present, else legacy)
    std::string shader_skip; // shader_skip.txt (existing if present, else under root)
    SongFolders songs;
};

// PS5: data stays in `/download0/hui` (D-041); songs move from `/data/PS5Karoke/songs` to
// `/data/GoldenNote/songs`, with `/app0/songs` last.
AppFolders resolve_ps5(::karaoke::FileSystem &fs, const std::string &data_root = "/download0/hui",
                       const std::string &data_prefix = "/data",
                       const std::string &app_root = "/app0");

// PS4: `/data/GoldenNote` with fallback to `/data/PS4Karoke` (and `/data/PS5Karoke/songs` for
// songs).
Ps4Folders resolve_ps4(::karaoke::FileSystem &fs, const std::string &data_prefix = "/data");

// Linux: `~/GoldenNote/songs` and `$XDG_DATA_HOME/GoldenNote` (or `~/.local/share/GoldenNote`),
// with fallback to the matching `PS5Karoke` folders.
AppFolders resolve_linux(::karaoke::FileSystem &fs, const std::string &home,
                         const std::string &xdg_data_home = {});

// Windows: `<Documents>/GoldenNote/songs` and `<LocalAppData>/GoldenNote`, with fallback to
// the matching `PS5Karoke` folders.
AppFolders resolve_windows(::karaoke::FileSystem &fs, const std::string &documents,
                           const std::string &local_app_data);

// Formats a path for on-screen display (uses backslashes on Windows).
std::string format_display_path(const std::string &path);

} // namespace hui::folders
