// GoldenNote - Test-only accessors for injecting online room snapshots on the host.
// Copyright (C) 2026 GoldenNote contributors
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

#include "app/app.hpp"
#include "online/client.hpp"

#include <array>
#include <string>
#include <utility>
#include <vector>

namespace hui::app
{
struct OnlineSnapshots
{
    static Context &context(App &app)
    {
        return app.context_;
    }
    // The current screen's controls line, as the hint bar says it.
    static std::string hint(App &app)
    {
        return app.screens_[app.current_]->hint();
    }
    static void set_state(online::OnlineClient &oc, online::ConnectionState st,
                          std::string status_msg = {}, std::string code = {}, int seat = 1)
    {
        oc.state_ = st;
        oc.status_message_ = std::move(status_msg);
        oc.room_code_ = std::move(code);
        oc.my_seat_ = seat;
        oc.has_room_ = false;
        oc.remote_singers_.clear();
    }
    static void set_names(online::OnlineClient &oc,
                          const std::array<online::SingerName, online::kMaxLocalSingers> &names)
    {
        oc.data_.names = names;
        oc.data_.has_names = true;
    }
    static void set_room(online::OnlineClient &oc, online::RoomSnapshot room, std::string code,
                         int seat, std::vector<online::RemoteSingerState> remotes = {})
    {
        oc.state_ = online::ConnectionState::connected;
        oc.room_code_ = std::move(code);
        oc.my_seat_ = seat;
        oc.has_room_ = true;
        oc.room_ = std::move(room);
        oc.remote_singers_ = std::move(remotes);
        oc.status_message_.clear();
    }
};
} // namespace hui::app
