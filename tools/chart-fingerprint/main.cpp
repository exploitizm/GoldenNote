// GoldenNote - Host tool: print the fingerprint of every chart in a folder.
// Copyright (C) 2026 GoldenNote contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// chart-fingerprint <chart.txt | folder>...
//     One line per song, "<fingerprint>  <path>", in path order. Everything else goes to
//     stderr: charts the game would skip, and a summary that counts charts sharing a
//     fingerprint. `chart-fingerprint songs | sort | uniq -w32 -D` lists those.
// chart-fingerprint --bytes <chart.txt>
//     The hashed byte string as hex, to debug another implementation.
// Only reads. Build with tools/build-chart-fingerprint.sh.

#include "karaoke/fingerprint.hpp"
#include "karaoke/library.hpp"

#include <algorithm>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <map>
#include <string>
#include <system_error>
#include <vector>

namespace
{

namespace fs = std::filesystem;

bool read_file(const std::string &path, std::string &out)
{
    std::ifstream file(path, std::ios::binary);
    if (!file)
    {
        return false;
    }
    out.assign(std::istreambuf_iterator<char>(file), std::istreambuf_iterator<char>());
    return !file.bad();
}

bool is_txt(const fs::path &path)
{
    std::string extension = path.extension().string();
    std::transform(extension.begin(), extension.end(), extension.begin(),
                   [](char c) { return c >= 'A' && c <= 'Z' ? static_cast<char>(c + 32) : c; });
    return extension == ".txt";
}

bool collect(const std::string &argument, std::vector<std::string> &files)
{
    std::error_code error;
    if (!fs::is_directory(argument, error))
    {
        files.push_back(argument); // a missing file is reported when it is read
        return true;
    }
    fs::recursive_directory_iterator it(argument, error);
    for (; !error && it != fs::recursive_directory_iterator(); it.increment(error))
    {
        std::error_code ignored;
        if (is_txt(it->path()) && it->is_regular_file(ignored))
        {
            files.push_back(it->path().string());
        }
    }
    if (error)
    {
        std::fprintf(stderr, "chart-fingerprint: %s: %s\n", argument.c_str(),
                     error.message().c_str());
    }
    return !error;
}

int usage()
{
    std::fprintf(stderr, "usage: chart-fingerprint <chart.txt | folder>...\n"
                         "       chart-fingerprint --bytes <chart.txt>\n");
    return 2;
}

int print_bytes(const char *path)
{
    std::string text;
    if (!read_file(path, text))
    {
        std::fprintf(stderr, "chart-fingerprint: cannot read %s\n", path);
        return 1;
    }
    for (const char c : karaoke::fingerprint_bytes(karaoke::parse_chart(text)))
    {
        std::printf("%02x", static_cast<unsigned>(static_cast<unsigned char>(c)));
    }
    std::printf("\n");
    return 0;
}

} // namespace

int main(int argc, char **argv)
{
    if (argc < 2)
    {
        return usage();
    }
    if (std::strcmp(argv[1], "--bytes") == 0)
    {
        return argc == 3 ? print_bytes(argv[2]) : usage();
    }
    bool ok = true;
    std::vector<std::string> files;
    for (int i = 1; i < argc; ++i)
    {
        ok = collect(argv[i], files) && ok;
    }
    std::sort(files.begin(), files.end());

    std::map<std::string, std::size_t> seen;
    std::size_t songs = 0;
    std::string text;
    for (const std::string &path : files)
    {
        if (!read_file(path, text))
        {
            std::fprintf(stderr, "unreadable: %s\n", path.c_str());
            ok = false;
            continue;
        }
        karaoke::SkipReason reason = karaoke::SkipReason::Unreadable;
        std::string message;
        const auto song =
            karaoke::describe_chart(karaoke::parse_chart(text), path, reason, message);
        if (!song)
        {
            std::fprintf(stderr, "skipped (%s): %s\n", message.c_str(), path.c_str());
            continue;
        }
        std::printf("%s  %s\n", song->fingerprint.c_str(), path.c_str());
        ++songs;
        ++seen[song->fingerprint];
    }
    std::size_t shared = 0;
    for (const auto &entry : seen)
    {
        shared += entry.second > 1 ? entry.second : 0;
    }
    std::fprintf(stderr, "%zu files, %zu songs, %zu fingerprints, %zu songs share one\n",
                 files.size(), songs, seen.size(), shared);
    return ok ? 0 : 1;
}
