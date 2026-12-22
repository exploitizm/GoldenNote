// GoldenNote - Party games: what the host device does for a competition.
// Copyright (C) 2026 GoldenNote contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// Between the Session (plain state, saved) and the screens: the choices on the setup pages,
// finding songs, starting a song, taking its result, and what the phones are told. No drawing
// and no Context, so the tests play whole evenings with it.

#pragma once

#include "app/cooperative.hpp"
#include "app/game.hpp"
#include "app/game_referee.hpp"
#include "app/modifier_session.hpp"
#include "app/sing_session.hpp"
#include "karaoke/library.hpp"

#include <functional>
#include <memory>

namespace hui::app::party
{
struct State;
}
namespace hui::app::game
{
enum class Page
{
    hub,
    setup,
    people,
    teams,
    song,
    intro,
    results,
    standings,
    interrupted,
    finished,
    confirm,
};
// The page that shows where a competition stands.
Page page_for(const Session &game);

// What the host chose but has not started yet. Each mode keeps its own rules.
struct Draft
{
    Mode mode = Mode::pass;
    std::array<Rules, kModes> rules = first_rules();
    vector<Id> ids; // in order
    vector<int> team;
    std::array<Team, 2> teams{Team{"Electric Blue", 0, 0, 0}, Team{"Neon Pink", 1, 0, 0}};
    static std::array<Rules, kModes> first_rules()
    {
        std::array<Rules, kModes> all;
        all[std::size_t(Mode::battle)].source = 1;
        all[std::size_t(Mode::king)].tie = int(Tie::keep);
        all[std::size_t(Mode::save_show)].lives = 1;
        all[std::size_t(Mode::harmony)].songs = 1;
        all[std::size_t(Mode::relay)].songs = 1;
        all[std::size_t(Mode::relay)].lives = 1;
        return all;
    }
    Rules &rule()
    {
        return rules[std::size_t(mode)];
    }
    int team_of(Id id) const;
    void toggle(Id id);
    void move(Id id); // to the other team
};

// What a screen can save after a song.
struct Performance
{
    Id id = 0;
    int slot = 0, track = 0, level = 1, score = 0;
};

class Host
{
  public:
    using Read = std::function<bool(const string &id, string &bytes)>;
    enum class Found
    {
        looking, // ask again next frame
        found,
        none,
    };

    Page page = Page::hub;
    Draft draft;
    bool picking = false;                               // the song browser is open for the game
    string picked;                                      // what the host chose there
    std::unique_ptr<Referee> referee;                   // while a song of the game is on
    std::unique_ptr<mods::ModifierSession> mod_session; // while gameplay modifiers are active
    std::unique_ptr<coop::RuntimeSession> coop_session; // while a cooperative song is on
    bool mystery_revealed = true;
    double position = 0; // of that song

    // Singers who left or came since; true when something changed.
    bool sync(party::State &s);
    // Drops singers from the draft who are no longer here, and fills an empty one.
    void suggest(party::State &s);
    void balance(party::State &s);
    void shuffle(party::State &s, std::uint64_t seed);
    void apply_coop_preset(party::State &s, const coop::Preset &preset);
    bool begin(party::State &s, int mics, std::uint64_t seed);

    // Takes this song for the round, or says why not.
    string choose(party::State &s, const ::karaoke::Library &library, const string &id,
                  const Read &read);
    // Looks for a song by the game's rules: a few charts per call, so that it never holds up a
    // frame. Songs already sung are left out while there are others.
    Found search(party::State &s, const ::karaoke::Library &library,
                 const ::karaoke::Favourites &hearts, const Read &read);
    void reset_search()
    {
        tries_ = 0;
        pool_.clear();
        again_.clear();
    }
    // The song of a mystery round comes from nobody; otherwise the rules say.
    static bool host_picks(const Session &game);

    // Stage::intro -> loading.
    bool perform(party::State &s);
    // With the chart open. Empty, or why it can't be sung.
    string referee_for(party::State &s, const ::karaoke::Chart &chart);
    Parts parts(const Session &game) const;
    // Feeds the referee from the session, once a frame after SingSession::update.
    void judge(const SingSession &song, const std::array<VoiceBatch, kMaxSingers> &voices);
    // The song ended: brings the result in and records whole, undisturbed performances in the
    // singers' profiles. Returns those. Nothing is counted twice.
    vector<Performance> complete(party::State &s, const SingSession &song,
                                 const std::array<VoiceBatch, kMaxSingers> &voices, int seconds);
    // The song broke off.
    void stop(party::State &s, const string &why);
    // After anything that may have ended the competition: one trophy for it.
    void award(party::State &s);

    // For one phone, JSON. `known` is the revision it has: then only the live numbers go out.
    string phone(const party::State &s, Id me, unsigned known) const;

  private:
    vector<std::size_t> pool_;  // candidates in the library, by index: not sung yet
    vector<std::size_t> again_; // and those that were
    const void *pool_of_ = nullptr;
    Id pool_round_ = 0;
    int tries_ = 0;
};
} // namespace hui::app::game
