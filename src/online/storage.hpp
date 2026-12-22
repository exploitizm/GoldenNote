// GoldenNote - Local persistence for online singer names and saved room seat (never logged).
// Copyright (C) 2026 GoldenNote contributors
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

#include "online/names.hpp"
#include "online/protocol.hpp"

#include <array>
#include <optional>
#include <string>

namespace hui::online
{

struct SavedRoom
{
    std::string code;
    int seat = 0;
    std::string secret; // 32 hex chars; kept only in data_root, never shown or logged
};

struct OnlineData
{
    std::array<SingerName, kMaxLocalSingers> names{};
    bool has_names = false;
    std::optional<SavedRoom> room;
};

// Path inside data_root ("<data_root>/online.json").
std::string online_data_path(const std::string &data_root);

OnlineData load_online_data(const std::string &data_root);
bool save_online_data(const std::string &data_root, const OnlineData &data);
void delete_online_data(const std::string &data_root);

// Ensures all 4 singer slots have valid generated names; returns true if any were generated.
bool ensure_names(OnlineData &data, std::uint64_t *rng_state);

} // namespace hui::online
