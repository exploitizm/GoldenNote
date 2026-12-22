// GoldenNote - What differs between Linux and Windows around the window and the game.
// Copyright (C) 2026 GoldenNote contributors
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once
#include <SDL3/SDL.h>
#include <string>
#include <vector>

// Linux: pc/shell.cpp. Windows: pc/windows/shell.cpp.
namespace hui::pc
{
struct Folders
{
    std::string songs, data; // empty when the system doesn't say
    std::vector<std::string> song_roots;
};

std::vector<std::string> arguments(int argc, char **argv); // UTF-8, without the program
Folders default_folders();
// A folder from the command line, meant from where the program was started.
std::string absolute(const std::string &folder);
bool make_folder(const std::string &folder);
// Whether the system's privacy settings keep microphones from programs like this one.
bool microphones_refused();
// Once the command line is understood. Windows: from here on the current folder is the
// program's own, where assets/ lies; saves that were cut short are finished.
bool prepare(const Folders &folders);
// Tells the user why the game can't start, also when there is no console to write to.
void fail(const std::string &why);
SDL_Point window_size();
// After the context is made. The name of a function the driver lacks, or null.
const char *load_opengl();
} // namespace hui::pc
