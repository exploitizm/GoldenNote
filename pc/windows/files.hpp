// GoldenNote - Files on Windows: names in all languages, long paths, replacing in one step.
// Copyright (C) 2026 GoldenNote contributors
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once
#include <string>
#include <string_view>
#include <vector>

namespace hui::windows
{
// The game's paths are UTF-8 with '/'. The Windows form is absolute and starts with \\?\, which
// lifts the limit of 260 characters without a setting in the registry. Empty when it can't be.
std::wstring wide(std::string_view utf8);
std::wstring long_path(const std::string &path);
// Empty for a name that isn't valid UTF-16: such a file could not be opened again.
std::string utf8(std::wstring_view wide);

// "" or what went wrong. The old file is there until the new one is complete and on the disk.
// While another program holds it, the data waits beside it as "<path>.new": read_file() finds
// it there, and finish_replacing() puts it in place at the next start.
std::string replace_file(const std::string &path, std::string_view data);
bool delete_file(const std::string &path); // true if removed or already missing
void finish_replacing(const std::string &directory);
bool read_file(const std::string &path, std::size_t max_bytes, std::string &data);
bool make_directory(const std::string &path); // also true when it is there already
bool make_directories(const std::string &path);
} // namespace hui::windows
