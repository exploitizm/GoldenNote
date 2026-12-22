// GoldenNote - Loads the PS4's system modules and knows which functions are really there.
// Copyright (C) 2026 GoldenNote contributors
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

#include <cstdint>

namespace hui::ps4::modules
{

// Loads what the game calls, logs every module and every function that is missing. From then on
// the guarded functions (imports.inc) answer with an error when theirs is missing.
void load_system();

// Loads one file and logs its folder, its size and the result. Negative: the error.
std::int32_t load_file(const char *path);

// Whether all functions of Piglet's that the game calls are in this module.
bool piglet_complete(std::int32_t handle);

// What is in the process now: the system loads some modules by itself.
void list_loaded();

} // namespace hui::ps4::modules
