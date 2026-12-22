// GoldenNote - Local karaoke parties and singer profiles.
// Copyright (C) 2026 GoldenNote contributors
// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "app/championship_host.hpp"
#include "app/game_host.hpp"
#include "app/party.hpp"
#include "net/companion.hpp"
#include <map>
namespace hui::app
{
struct Context;
namespace party
{
enum class Page
{
    profiles,
    profile,
    create,
    dashboard,
    queue,
    pending,
    edit,
    settings,
    people,
    board,
    up,
    results,
    recovery,
    summary,
    history,
    choose,
    setup,
    confirm,
    stats,
    audience,
    highlights
};
struct Phone
{
    Id player = 0;
    int sequence = 0;
    std::int64_t seen = 0;
    string message;
    Id request = 0;
};
struct Controller
{
    State state;
    std::shared_ptr<net::Companion> channel = std::make_shared<net::Companion>();
    std::map<string, Phone> phones;
    Id phoneSession = 0;
    void pump(std::shared_ptr<const ::karaoke::Library> library);
    void handle(net::PartyCall &call, std::shared_ptr<const ::karaoke::Library> library);
    Page page = Page::create;
    std::array<Id, 4> local{};
    bool browsing = false, recover = false, dirty = false, locked = false;
    int position = 0;
    game::Host games;
    champ::Host championships;
    // A song of this party or of its game is on.
    bool performing() const
    {
        return state.current.id || games.referee;
    }
    ::karaoke::FileSystem *fs = nullptr;
    string path, fallback;
    float retry = 0;
    void open(::karaoke::FileSystem &disk, const string &root, const string &alternate = {});
    bool flush();
    void save(Context &c, float dt);
    void finished(Context &c, int seconds);
    void select(Context &c, Id id);
};
} // namespace party
} // namespace hui::app
