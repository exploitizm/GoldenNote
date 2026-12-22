// GoldenNote - The few POSIX calls the tests themselves use, for the Windows test program.
// Copyright (C) 2026 GoldenNote contributors
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once
#if defined(_WIN32)
#include <cstdarg>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <direct.h>
#include <io.h>
#include <string>
#include <sys/stat.h>

inline int dprintf(int fd, const char *format, ...)
{
    char text[1024];
    va_list arguments;
    va_start(arguments, format);
    const int size = std::vsnprintf(text, sizeof(text), format, arguments);
    va_end(arguments);
    return _write(fd, text, static_cast<unsigned>(size));
}

// "/tmp/name-XXXXXX" becomes "./name-XXXXXX": the program is started in a folder of its own.
inline char *mkdtemp(char *pattern)
{
    if (std::strncmp(pattern, "/tmp/", 5) == 0)
    {
        std::memmove(pattern + 2, pattern + 5, std::strlen(pattern + 5) + 1);
        pattern[0] = '.';
    }
    return _mktemp(pattern) != nullptr && _mkdir(pattern) == 0 ? pattern : nullptr;
}

// Symbolic links need a privilege on Windows; junctions do the same for folders.
inline int symlink(const char *target, const char *link)
{
    std::string command = "mklink /J \"" + std::string(link) + "\" \"" + target + "\" >nul 2>nul";
    for (char &c : command)
        c = c == '/' && command.compare(&c - command.data(), 2, "/J") != 0 ? '\\' : c;
    return std::system(command.c_str());
}

constexpr int FTW_DEPTH = 1, FTW_PHYS = 2;
struct FTW;
// The tests only use it to delete a folder; rmdir doesn't follow junctions.
inline int nftw(const char *path, int (*)(const char *, const struct stat *, int, struct FTW *),
                int, int)
{
    std::string name = path;
    for (char &c : name)
        c = c == '/' ? '\\' : c;
    return std::system(("rmdir /s /q \"" + name + "\"").c_str());
}
#endif
