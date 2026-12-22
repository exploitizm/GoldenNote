// GoldenNote - The Linux side of pc/shell.hpp.
// Copyright (C) 2026 GoldenNote contributors
// SPDX-License-Identifier: GPL-3.0-or-later

#if !defined(_WIN32)
#include "shell.hpp"
#include "core/folders.hpp"
#include "karaoke/file_system.hpp"
#include "platform/ps5/system.hpp"
#include <cstdlib>
#include <filesystem>

namespace hui::pc
{
std::vector<std::string> arguments(int argc, char **argv)
{
    return {argv + 1, argv + argc};
}

Folders default_folders()
{
    Folders folders;
    const char *home = std::getenv("HOME"), *xdg = std::getenv("XDG_DATA_HOME");
    ::karaoke::PosixFileSystem fs;
    const auto resolved = folders::resolve_linux(fs, home ? home : "", xdg ? xdg : "");
    folders.songs = resolved.songs.primary;
    folders.song_roots = resolved.songs.roots;
    folders.data = resolved.data;
    return folders;
}

std::string absolute(const std::string &folder)
{
    std::error_code error;
    auto path = std::filesystem::absolute(folder, error);
    return error ? std::string{} : path.string();
}

bool make_folder(const std::string &folder)
{
    std::error_code error;
    std::filesystem::create_directories(folder, error);
    if (error)
        sys::log("%s: %s", folder.c_str(), error.message().c_str());
    return !error;
}

bool microphones_refused()
{
    return false; // no such switch
}

bool prepare(const Folders &)
{
    // The installed game has assets beside the binary. Developer builds use the repo root.
    std::error_code error;
    const auto program = std::filesystem::read_symlink("/proc/self/exe", error);
    if (error || !std::filesystem::is_directory(program.parent_path() / "assets", error))
        return true;
    std::filesystem::current_path(program.parent_path(), error);
    return !error;
}

void fail(const std::string &why)
{
    sys::log("%s", why.c_str());
}

SDL_Point window_size()
{
    return {1280, 720};
}

const char *load_opengl()
{
    return nullptr; // linked
}
} // namespace hui::pc
#endif
