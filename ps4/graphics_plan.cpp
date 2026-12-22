// GoldenNote - Which Piglet modules and which of its configurations the PS4 version tries.
// Copyright (C) 2026 GoldenNote contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// The folder /data/self/system/common/lib, the flags and the sizes of configurations 1 to 6 are
// those of Ps4Platform.cpp in libultraship's PS4 branch (the port of Ship of Harkinian), which
// found them on a console: Copyright (c) 2022 kenix3, Copyright (c) 2026 Ship of Harkinian PS4
// port contributors, MIT License (licences/shipofharkinian-ps4.txt).

#include "graphics_plan.hpp"

#include <algorithm>
#include <cstdio>
#include <iterator>
#include <utility>

namespace hui::ps4
{

namespace
{

// The names in OpenOrbis' Pigletv2VSH.h, which the PC does not have. 0x20 has none there, but
// its sample sets it as well.
constexpr std::uint32_t kComposite = 0x08;
constexpr std::uint32_t kUnnamed = 0x20;
constexpr std::uint32_t kTiled = 0x40;
constexpr std::uint32_t kFlexible = 0x80; // "should be used with ..._USE_COMPOSITE_EXT"
constexpr std::uint32_t kUsual = kComposite | kUnnamed | kTiled;

constexpr PigletConfig kConfigs[] = {
    {1, kUsual | kFlexible, 128, 512, 236, 4, 700},
    {2, kUsual | kFlexible, 128, 512, 208, 4, 700},
    {3, kUsual | kFlexible, 128, 512, 208, 1, 700},
    {4, kUsual | kFlexible, 64, 128, 208, 1, 192},
    {5, kUsual | kFlexible, 64, 128, 176, 1, 192},
    {6, kUsual | kFlexible, 64, 128, 64, 1, 192},
    // Without the flexible memory, should that be what fails.
    {7, kUsual, 64, 256, 0, 1, 320},
    // OpenOrbis' own sample.
    {8, kUsual | kFlexible, 250, 512, 170, 1, 762},
    // What the first test on a console had (it failed, but with our heap in the way).
    {9, kTiled | kFlexible, 64, 128, 64, 1, 192},
};

constexpr std::size_t kMiB = std::size_t{1024} * 1024;

std::string_view trim(std::string_view text)
{
    const auto blank = [](char c) { return c == ' ' || c == '\t' || c == '\r'; };
    while (!text.empty() && blank(text.front()))
        text.remove_prefix(1);
    while (!text.empty() && blank(text.back()))
        text.remove_suffix(1);
    return text;
}

int digit(std::string_view text)
{
    return text.size() == 1 && text[0] >= '0' && text[0] <= '9' ? text[0] - '0' : -1;
}

ErrorText with_words(std::int32_t code, const char *words)
{
    ErrorText out;
    std::snprintf(out.text, sizeof(out.text), "0x%08x (%s)", static_cast<unsigned>(code), words);
    return out;
}

const char *kernel_words(unsigned number)
{
    // FreeBSD's error numbers: the kernel adds 0x80020000.
    switch (number)
    {
    case 1:
        return "not permitted";
    case 2:
        return "no such file";
    case 5:
        return "input/output error";
    case 8:
        return "not a module this console can run";
    case 9:
        return "bad handle";
    case 12:
        return "out of memory";
    case 13:
        return "refused: no permission, or the file is damaged";
    case 14:
        return "bad address";
    case 16:
        return "busy";
    case 17:
        return "exists already";
    case 22:
        return "invalid argument";
    case 35:
        return "try again";
    case 60:
        return "timed out";
    case 78:
        return "not there on this console";
    default:
        return "system error";
    }
}

} // namespace

std::vector<std::string> parse_shader_skip(std::string_view text)
{
    std::vector<std::string> out;
    while (!text.empty())
    {
        const std::size_t end = text.find('\n');
        const std::string_view line = trim(text.substr(0, end));
        text = end == std::string_view::npos ? std::string_view{} : text.substr(end + 1);
        if (line.empty() || line.front() == '#')
            continue;
        if (std::find(out.begin(), out.end(), line) == out.end())
            out.emplace_back(line);
    }
    return out;
}

std::string format_shader_skip(const std::vector<std::string> &names)
{
    std::string out;
    for (const std::string &name : names)
    {
        if (name.empty())
            continue;
        out += name;
        out += '\n';
    }
    return out;
}

GraphicsOverrides parse_overrides(std::string_view text)
{
    GraphicsOverrides out;
    while (!text.empty())
    {
        const std::size_t end = text.find('\n');
        const std::string_view line = text.substr(0, end);
        text = end == std::string_view::npos ? std::string_view{} : text.substr(end + 1);
        const std::size_t equals = line.find('=');
        if (equals == std::string_view::npos)
            continue;
        const std::string_view key = trim(line.substr(0, equals));
        const std::string_view value = trim(line.substr(equals + 1));
        const int number = digit(value);
        if (key == "config" && number >= 1 && number <= static_cast<int>(std::size(kConfigs)))
            out.config = number;
        else if (key == "swap" && (number == 0 || number == 1))
            out.swap_interval = number;
        else if (key == "modules" && !value.empty() && value.front() == '/')
            out.modules = value;
    }
    return out;
}

std::vector<std::string> module_folders(const char *sandbox_word, const std::string &first)
{
    std::vector<std::string> out;
    if (!first.empty())
        out.push_back(first);
    // Legacy PS4Karoke and PS5Karoke module folders stay searchable without moving files (D-041).
    for (const char *folder :
         {"/app0/sce_module", "/data/GoldenNote/modules", "/data/PS4Karoke/modules",
          "/data/PS5Karoke/modules", "/data/piglet", "/data/self/system/common/lib"})
        out.emplace_back(folder);
    if (sandbox_word != nullptr && *sandbox_word != '\0')
        out.push_back(std::string("/") + sandbox_word + "/common/lib");
    out.emplace_back("/system/common/lib");
    return out;
}

std::vector<ModuleChoice> module_choices(const std::vector<std::string> &folders,
                                         const std::function<bool(const std::string &)> &exists)
{
    std::vector<ModuleChoice> pairs;
    std::vector<ModuleChoice> alone;
    for (const std::string &folder : folders)
    {
        if (!exists(folder + "/" + kPigletFile))
            continue;
        const bool compiler = exists(folder + "/" + kCompilerFile);
        (compiler ? pairs : alone).push_back({folder, compiler});
    }
    pairs.insert(pairs.end(), alone.begin(), alone.end());
    return pairs;
}

std::vector<PigletConfig> piglet_configs(std::size_t free_direct, std::size_t free_flexible,
                                         int first)
{
    std::vector<PigletConfig> out(std::begin(kConfigs), std::end(kConfigs));
    std::stable_partition(out.begin(), out.end(),
                          [&](const PigletConfig &config)
                          {
                              return config.needs_direct_mib * kMiB <= free_direct &&
                                     config.flexible_mib * kMiB <= free_flexible;
                          });
    std::stable_partition(out.begin(), out.end(),
                          [&](const PigletConfig &config) { return config.number == first; });
    return out;
}

ErrorText system_error(std::int32_t code)
{
    const auto bits = static_cast<std::uint32_t>(code);
    if (code >= 0)
        return with_words(code, "no error");
    if ((bits & 0xffff0000u) == 0x80020000u)
        return with_words(code, kernel_words(bits & 0xffffu));
    if (bits == 0x805a1000u)
        return with_words(code, "no such system module");
    if (bits == 0x805a1001u)
        return with_words(code, "system module not loaded");
    if (bits == 0x80960003u)
        return with_words(code, "started already");
    return with_words(code, "unknown error");
}

ErrorText egl_error(std::int32_t code)
{
    static constexpr const char *kWords[] = {
        "EGL_SUCCESS: no error given",
        "EGL_NOT_INITIALIZED",
        "EGL_BAD_ACCESS",
        "EGL_BAD_ALLOC: out of memory",
        "EGL_BAD_ATTRIBUTE",
        "EGL_BAD_CONFIG",
        "EGL_BAD_CONTEXT",
        "EGL_BAD_CURRENT_SURFACE",
        "EGL_BAD_DISPLAY",
        "EGL_BAD_MATCH",
        "EGL_BAD_NATIVE_PIXMAP",
        "EGL_BAD_NATIVE_WINDOW",
        "EGL_BAD_PARAMETER",
        "EGL_BAD_SURFACE",
        "EGL_CONTEXT_LOST",
    };
    const std::int32_t index = code - 0x3000;
    const bool known = index >= 0 && index < static_cast<std::int32_t>(std::size(kWords));
    return with_words(code, known ? kWords[index] : "unknown EGL error");
}

} // namespace hui::ps4
