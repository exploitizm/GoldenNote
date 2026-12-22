// GoldenNote - Unified folder resolution across GoldenNote and legacy PS5Karoke/PS4Karoke paths.
// Copyright (C) 2026 GoldenNote contributors
// SPDX-License-Identifier: GPL-3.0-or-later

#include "core/folders.hpp"

#include <algorithm>

namespace hui::folders
{

namespace
{

void push_unique(std::vector<std::string> &out, const std::string &path)
{
    if (path.empty())
        return;
    if (std::find(out.begin(), out.end(), path) == out.end())
        out.push_back(path);
}

std::string strip_trailing_slash(std::string path)
{
    while (path.size() > 1 && path.back() == '/')
        path.pop_back();
    return path;
}

} // namespace

bool is_directory(::karaoke::FileSystem &fs, const std::string &path)
{
    if (path.empty())
        return false;
    ::karaoke::FileInfo info;
    return fs.stat(path, info) && info.is_dir;
}

bool is_file(::karaoke::FileSystem &fs, const std::string &path)
{
    if (path.empty())
        return false;
    ::karaoke::FileInfo info;
    return fs.stat(path, info) && !info.is_dir;
}

bool has_entries(::karaoke::FileSystem &fs, const std::string &path)
{
    if (!is_directory(fs, path))
        return false;
    std::vector<::karaoke::DirEntry> entries;
    if (!fs.list_directory(path, entries))
        return false;
    for (const ::karaoke::DirEntry &entry : entries)
    {
        if (!entry.name.empty() && entry.name != "." && entry.name != "..")
            return true;
    }
    return false;
}

std::string choose_folder(::karaoke::FileSystem &fs, const std::string &preferred,
                          const std::vector<std::string> &legacy)
{
    // 1. Prefer a non-empty new folder.
    if (has_entries(fs, preferred))
        return preferred;
    // 2. Never let an empty new folder hide a non-empty legacy folder.
    for (const std::string &old : legacy)
    {
        if (has_entries(fs, old))
            return old;
    }
    // 3. Fall back to an existing (empty) new folder, then an existing legacy folder.
    if (is_directory(fs, preferred))
        return preferred;
    for (const std::string &old : legacy)
    {
        if (is_directory(fs, old))
            return old;
    }
    // 4. Neither exists: return the new folder so the caller creates it.
    return preferred;
}

std::string choose_file(::karaoke::FileSystem &fs, const std::string &preferred,
                        const std::vector<std::string> &legacy, const std::string &fallback)
{
    if (is_file(fs, preferred))
        return preferred;
    for (const std::string &old : legacy)
    {
        if (is_file(fs, old))
            return old;
    }
    return fallback.empty() ? preferred : fallback;
}

SongFolders resolve_song_folders(::karaoke::FileSystem &fs, const std::string &preferred,
                                 const std::vector<std::string> &legacy,
                                 const std::vector<std::string> &extra_roots)
{
    SongFolders out;
    out.primary = choose_folder(fs, preferred, legacy);
    // Keep `preferred` first so Rescan picks up charts added there later, and add every
    // existing legacy folder so songs in both old and new folders are always read.
    push_unique(out.roots, preferred);
    for (const std::string &old : legacy)
    {
        if (is_directory(fs, old))
            push_unique(out.roots, old);
    }
    for (const std::string &extra : extra_roots)
        push_unique(out.roots, extra);
    return out;
}

AppFolders resolve_ps5(::karaoke::FileSystem &fs, const std::string &data_root,
                       const std::string &data_prefix, const std::string &app_root)
{
    const std::string base = strip_trailing_slash(data_prefix);
    const std::string app = strip_trailing_slash(app_root);
    // Legacy PS5Karoke song folder stays readable without moving files (D-041).
    const std::string preferred = base + "/GoldenNote/songs";
    const std::string legacy = base + "/PS5Karoke/songs";
    const std::string bundled = app.empty() ? std::string() : app + "/songs";
    AppFolders out;
    out.data = data_root;
    out.songs = resolve_song_folders(fs, preferred, {legacy},
                                     bundled.empty() ? std::vector<std::string>{}
                                                     : std::vector<std::string>{bundled});
    return out;
}

Ps4Folders resolve_ps4(::karaoke::FileSystem &fs, const std::string &data_prefix)
{
    const std::string base = strip_trailing_slash(data_prefix);
    const std::string new_root = base + "/GoldenNote";
    // Legacy PS4Karoke / PS5Karoke folders stay readable without moving files (D-041).
    const std::string old_root = base + "/PS4Karoke";
    const std::string ps5_songs = base + "/PS5Karoke/songs";

    Ps4Folders out;
    out.root = choose_folder(fs, new_root, {old_root});
    out.data = choose_folder(fs, new_root + "/data", {old_root + "/data"});
    out.log = (out.root == old_root) ? (base + "/PS4Karoke.log") : (base + "/GoldenNote.log");
    out.graphics = choose_file(fs, new_root + "/graphics.txt", {old_root + "/graphics.txt"},
                               out.root + "/graphics.txt");
    out.shader_skip = choose_file(fs, new_root + "/shader_skip.txt",
                                  {old_root + "/shader_skip.txt"}, out.root + "/shader_skip.txt");
    out.songs = resolve_song_folders(fs, new_root + "/songs", {old_root + "/songs", ps5_songs});
    return out;
}

AppFolders resolve_linux(::karaoke::FileSystem &fs, const std::string &home,
                         const std::string &xdg_data_home)
{
    AppFolders out;
    const std::string h = strip_trailing_slash(home);
    if (!h.empty())
    {
        // Legacy PS5Karoke folders stay readable without moving files (D-041).
        out.songs = resolve_song_folders(fs, h + "/GoldenNote/songs", {h + "/PS5Karoke/songs"});
    }
    const bool use_xdg = !xdg_data_home.empty() && xdg_data_home.front() == '/';
    const std::string data_base =
        use_xdg ? strip_trailing_slash(xdg_data_home) : (h.empty() ? "" : h + "/.local/share");
    if (!data_base.empty())
    {
        // Legacy PS5Karoke data folder stays in place without moving files (D-041).
        out.data = choose_folder(fs, data_base + "/GoldenNote", {data_base + "/PS5Karoke"});
    }
    return out;
}

AppFolders resolve_windows(::karaoke::FileSystem &fs, const std::string &documents,
                           const std::string &local_app_data)
{
    AppFolders out;
    const std::string docs = strip_trailing_slash(documents);
    const std::string local = strip_trailing_slash(local_app_data);
    if (!docs.empty())
    {
        // Legacy PS5Karoke song folder stays readable without moving files (D-041).
        out.songs =
            resolve_song_folders(fs, docs + "/GoldenNote/songs", {docs + "/PS5Karoke/songs"});
    }
    if (!local.empty())
    {
        // Legacy PS5Karoke data folder stays in place without moving files (D-041).
        out.data = choose_folder(fs, local + "/GoldenNote", {local + "/PS5Karoke"});
    }
    return out;
}

std::string format_display_path(const std::string &path)
{
#if defined(_WIN32)
    std::string out = path;
    std::replace(out.begin(), out.end(), '/', '\\');
    return out;
#else
    return path;
#endif
}

} // namespace hui::folders
