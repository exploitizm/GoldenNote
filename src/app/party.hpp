// GoldenNote - Local karaoke parties and singer profiles.
// Copyright (C) 2026 GoldenNote contributors
// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "app/audience.hpp"
#include "app/championship.hpp"
#include "app/cooperative.hpp"
#include "app/game.hpp"
#include "app/modifiers.hpp"
#include "karaoke/library.hpp"
#include <array>
#include <algorithm>
#include <ctime>
namespace hui::app::party
{
using std::string;
using std::vector;
using Id = int;
struct Best
{
    string song;
    int level = 1, part = 0, score = 0;
    template <class A> void fields(A &a)
    {
        a(song, level, part, score);
    }
};
struct Player
{
    Id id = 0;
    string name;
    int color = 0, icon = 0, level = 1, count = 0;
    std::int64_t seconds = 0, created = 0, active = 0;
    bool guest = false, joined = false, here = false, spectator = false;
    vector<Best> best;
    vector<string> recent;
    bool record(Best b, int duration);
    template <class A> void fields(A &a)
    {
        a(id, name, color, icon, level, count, seconds, created, active, guest, joined, here,
          spectator, best, recent);
    }
};
struct Slot
{
    Id id = 0;
    int level = 1, part = 0, score = -1;
    bool pb = false;
    template <class A> void fields(A &a)
    {
        a(id, level, part, score, pb);
    }
};
struct Entry
{
    Id id = 0, owner = 0;
    string song, revision, title, artist;
    std::int64_t requested = 0;
    int duration = 0;
    bool duet = false, pending = false, pinned = false, unscored = false;
    std::array<Slot, 4> slots{};
    vector<Id> votes, cheers;
    bool has(Id p) const;
    bool vote(Id p, bool reaction = false);
    template <class A> void fields(A &a)
    {
        a(id, owner, song, revision, title, artist, requested, duration, duet, pending, pinned,
          unscored, slots, votes, cheers);
    }
};
struct Options
{
    string name = "Golden night";
    int rotation = 1, countdown = 15, limit = 3, ranking = 0;
    bool approval = false, automatic = true, duplicates = false, guests = true, scoring = true,
         board = true, voting = true, closed = false;
    template <class A> void fields(A &a)
    {
        a(name, rotation, countdown, limit, ranking, approval, automatic, duplicates, guests,
          scoring, board, voting, closed);
    }
};
struct Row
{
    Id id = 0;
    int level = 1, rank = 0, count = 0, total = 0, best = 0, pbs = 0;
    int average() const
    {
        return total / std::max(1, count);
    }
    int value(int mode) const
    {
        return mode == 0 ? best : mode == 1 ? average() : total;
    }
};
bool valid_name(const string &name);
struct State
{
    Id serial = 0, session = 0;
    bool live = false, paused = false;
    std::int64_t started = 0, ended = 0;
    Options options;
    vector<Player> people;
    vector<Entry> queue, history;
    Entry current;
    vector<string> requests;
    // The party game that is on or was last, and what was won tonight. Kept in the same file,
    // so that a result and the records it made are saved together.
    game::Session game;
    vector<game::Trophy> trophies;
    // Phase 3B gameplay modifiers & challenge records (omitted from v1/v2 saves when empty).
    mods::ModifierConfig modifiers;
    vector<mods::ChallengeRecord> challenge_records;
    // Phase 3C cooperative game state & records (omitted from v1..v3 saves when unused).
    coop::SavedState coop;
    vector<coop::CoopRecord> coop_records;
    // Phase 3E / 2.2: Multi-act cooperative accumulator within a single round (party.dat v7).
    coop::HeatAggregate coop_act_agg;
    // Phase 3D championship session & separate history (omitted from v1..v4 saves when unused).
    champ::Session championship;
    vector<champ::HistoryEntry> championship_history;
    // Phase 3E audience participation, polls, predictions & awards (party.dat v7).
    audience::State audience;
    Player *player(Id id);
    string name(Id id) const;
    Id create(string name, bool guest);
    bool erase(Id id);
    void begin();
    void end();
    Entry *entry(Id id);
    string request(const ::karaoke::SongInfo &song, Id owner, std::array<Id, 4> singers,
                   bool next = false);
    bool move(Id id, int position);
    bool remove(Id id, Id actor = 0);
    bool available(const Entry &e) const;
    Id next(const ::karaoke::Library *library = nullptr) const;
    bool start(Id id);
    bool complete(Id id, std::array<int, 4> scores, int seconds);
    vector<Row> board(size_t limit = SIZE_MAX) const;
    vector<string> awards() const;
    template <class A> void fields(A &a)
    {
        a(serial, session, live, paused, started, ended, options, people, queue, history, current,
          requests);
    }
    // Files without games keep the first format, which older versions read.
    bool has_games() const
    {
        return game.exists() || !trophies.empty();
    }
    template <class A> void game_fields(A &a)
    {
        a(game, trophies);
    }
    bool has_modifiers() const
    {
        return modifiers.any() || !challenge_records.empty();
    }
    template <class A> void modifier_fields(A &a)
    {
        a(modifiers, challenge_records);
    }
    bool has_cooperative() const
    {
        return coop.active || !coop_records.empty() || game::is_cooperative(game.mode);
    }
    template <class A> void coop_fields(A &a)
    {
        a(coop, coop_records);
    }
    bool has_championship() const
    {
        return championship.exists() || !championship_history.empty();
    }
    template <class A> void championship_fields(A &a)
    {
        a(championship, championship_history);
    }
    template <class A> void championship_v6_fields(A &a)
    {
        championship.fields_v6(a);
    }
    bool has_audience() const
    {
        return audience.has_persisted_data();
    }
    template <class A> void championship_v7_fields(A &a)
    {
        championship.fields_v7(a);
        a(coop_act_agg, audience);
    }
    bool save(::karaoke::FileSystem &fs, const string &path);
    bool load(::karaoke::FileSystem &fs, const string &path);
};
inline constexpr const char *levels[] = {"Easy", "Normal", "Hard"};
inline constexpr const char *icons[] = {"Star", "Moon", "Sun", "Vinyl", "Heart", "Bolt"};
inline constexpr const char *ranks[] = {"Best score", "Average", "Total points"};
inline constexpr const char *modes[] = {"First come", "Fair turns", "Manual"};
} // namespace hui::app::party
