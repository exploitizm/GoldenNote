// GoldenNote - Which Piglet modules and which of its configurations the PS4 version tries.
// Copyright (C) 2026 GoldenNote contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// Only decisions, no console calls: tests/unit/ps4_plan_test.cpp checks them on the PC.

#pragma once

#include <cstddef>
#include <cstdint>
#include <functional>
#include <string>
#include <string_view>
#include <vector>

namespace hui::ps4
{

inline constexpr const char *kPigletFile = "libScePigletv2VSH.sprx";
inline constexpr const char *kCompilerFile = "libSceShaccVSH.sprx";
inline constexpr const char *kShaderSkipFile = "/data/GoldenNote/shader_skip.txt";

// Optional shader skip list: written before trying each optional shader so a crash in
// libSceShaccVSH leaves its name behind and the next start skips it. Delete the file to retry all.
std::vector<std::string> parse_shader_skip(std::string_view text);
std::string format_shader_skip(const std::vector<std::string> &names);

// What the next test on a console can change without a new package: the text file
// /data/GoldenNote/graphics.txt with lines such as "config=4". Anything else in it is ignored.
struct GraphicsOverrides
{
    int config = 0;        // the configuration to try first, counted from 1; 0: the usual order
    int swap_interval = 0; // 1: the system waits for the picture; 0: our own timer does
    std::string modules;   // a folder to take both modules from, before all others
};
GraphicsOverrides parse_overrides(std::string_view text);

// The folders with the modules, the user's first, the console's own last.
std::vector<std::string> module_folders(const char *sandbox_word, const std::string &first);

struct ModuleChoice
{
    std::string folder;
    bool compiler = false; // false: Piglet alone, which cannot compile our shaders
};
// The two modules belong together, so both come from one folder. A folder that has only one of
// them is no choice, but Piglet alone stands at the end: how far it gets is worth a log.
std::vector<ModuleChoice> module_choices(const std::vector<std::string> &folders,
                                         const std::function<bool(const std::string &)> &exists);

struct PigletConfig
{
    int number = 0; // in the log and in graphics.txt
    std::uint32_t flags = 0;
    std::uint32_t system_mib = 0;   // direct memory
    std::uint32_t video_mib = 0;    // direct memory
    std::uint32_t flexible_mib = 0; // textures and render targets
    std::uint32_t command_mib = 0;  // each of the two command buffers
    std::uint32_t needs_direct_mib = 0;
};
// All configurations, those that fit into the free memory first. scePigletSetConfigurationVSH
// accepts what cannot work; eglGetDisplay then fails and the next one is tried.
std::vector<PigletConfig> piglet_configs(std::size_t free_direct, std::size_t free_flexible,
                                         int first);

// "0x8002000c (out of memory)": what a system call returned, for someone who reads the log.
// Without the heap, as a missing heap is one of the things to report.
struct ErrorText
{
    char text[96];
};
ErrorText system_error(std::int32_t code);
ErrorText egl_error(std::int32_t code);

} // namespace hui::ps4
