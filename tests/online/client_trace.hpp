// GoldenNote - What an OnlineClient saw, in lines for a failed test. No room codes, no secrets.
// Copyright (C) 2026 GoldenNote contributors
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

#include "online/client.hpp"

#include <string>

namespace hui::online::test
{

inline const char *name_of(ConnectionState state)
{
    constexpr const char *kNames[] = {"idle", "connecting", "connected", "reconnecting", "failed"};
    return kNames[static_cast<int>(state)];
}

inline const char *name_of(RoomPhase phase)
{
    constexpr const char *kNames[] = {"choosing", "preparing", "singing", "unknown"};
    return kNames[static_cast<int>(phase)];
}

inline const char *name_of(ConsoleState state)
{
    constexpr const char *kNames[] = {"idle",    "asked", "have",    "missing", "ready",
                                      "singing", "done",  "gave_up", "out"};
    return kNames[static_cast<int>(state)];
}

// "reconnecting (http 429 wait) "Too many ..." seat 1, host 1, singing round 2: 1 singing, 2 away"
inline std::string describe(const OnlineClient &c)
{
    std::string out = name_of(c.state());
    if (!c.last_answer().empty())
        out += " (last answer: " + c.last_answer() + ")";
    if (!c.status_message().empty())
        out += " \"" + c.status_message() + "\"";
    if (!c.has_room())
        return out + " no room";
    const RoomSnapshot &room = c.room();
    out += " seat " + std::to_string(c.my_seat()) + ", host " + std::to_string(room.host) + ", " +
           name_of(room.phase);
    if (room.round)
        out += " round " + std::to_string(room.round->round);
    out += ":";
    for (const RoomConsole &console : room.consoles)
        out += " " + std::to_string(console.seat) + " " + name_of(console.state) +
               (console.online ? "," : " away,");
    if (room.last)
        out += " results of round " + std::to_string(room.last->round);
    return out;
}

} // namespace hui::online::test
