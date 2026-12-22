// GoldenNote - Party games: cuts a song into turns and judges what the singers earn.
// Copyright (C) 2026 GoldenNote contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// The referee never scores pitch itself. It reads each note's share from the ordinary scorers
// (karaoke::Scorer::note_share) once, when the song time that every microphone has reached is
// past the note's end, and adds it to whoever the note belongs to. So the result depends on the
// song alone: not on the frame rate, pauses, buffering or how late a microphone is, whose frames
// already lie on song time when the scorer gets them.

#pragma once

#include "app/game.hpp"
#include "karaoke/chart.hpp"
#include "karaoke/scoring.hpp"

#include <array>
#include <optional>
#include <span>
#include <string>
#include <vector>

namespace hui::app::game
{
// Lyric lines between which the singers may change.
struct Phrase
{
    double from = 0, to = 0;
    double weight = 0;     // weighted seconds that count
    std::size_t notes = 0; // scored notes
    bool joined = false;   // goes on in the middle of a word or note: no change before it
};
vector<Phrase> phrases(const ::karaoke::Chart &chart, std::size_t track,
                       const ::karaoke::PreparedSong &song);
// The part with the most to sing. Games that compare singers give everybody this one.
std::size_t lead_track(const ::karaoke::Chart &chart);

// One turn: phrases [first, last).
struct Section
{
    std::size_t first = 0, last = 0;
    double from = 0, to = 0;
    double open = 0; // notes that start earlier don't count: the microphone was moving
    int cast = 0;    // index into the act's singers
};
struct SectionRules
{
    double length = 22; // what a turn should last, for classic
    bool chaos = false; // two to five lines instead
    double grace = .8;  // after the turn before
};
SectionRules section_rules(const Rules &rules);
// `turns` sections that are as equal as the song allows, or none. Lines are never cut, and
// breaks are where the changes go first.
vector<Section> cut(const vector<Phrase> &lines, int turns, const SectionRules &rules);
// The sections for so many singers: as many rounds of turns as fit the wished length, at least
// one each. Empty when the song is too short for that.
vector<Section> turns_for(const vector<Phrase> &lines, int singers, const SectionRules &rules);
// The most singers (up to `most`) that a song has a fair turn for.
int room_for(const vector<Phrase> &lines, int most, const SectionRules &rules);
// Whose turn it is: in order, or at random, nobody twice in a row. Two sides alternate.
vector<int> turn_order(const vector<Cast> &cast, std::size_t sections, bool random, Session &dice);

// Why a chart can't be sung in this round, or nothing. `fits` gets the singers it has room for.
struct Suit
{
    string problem;
    int fits = 0;
    std::size_t track = 0;
};
Suit suits(const ::karaoke::Chart &chart, const Session &game);

class Referee
{
  public:
    enum class Event
    {
        handover, // another singer's turn began
        lead,     // the lead changed
        golden,   // a golden note was sung well
        lost,     // a microphone went away
        back,
    };
    struct News
    {
        Event event;
        int cast = 0;
        int points = 0;
    };
    using Scorers = std::array<const ::karaoke::Scorer *, 4>;

    // For the act that is on. Copies what it needs; the dice only deal the turns.
    Referee(Session &game, const ::karaoke::Chart &chart);
    // Why this act can't be judged after all (the chart changed since it was chosen).
    const string &problem() const
    {
        return problem_;
    }
    // A fresh start of the same song.
    void restart();
    // `heard`: the song time up to which a microphone's frames are in, per slot. `live`: which
    // microphones deliver. `now`: the song's position.
    void update(const Scorers &scorers, const std::array<double, 4> &heard,
                const std::array<bool, 4> &live, double now);
    void finish(const Scorers &scorers);
    bool done() const
    {
        return done_;
    }

    Id act() const
    {
        return act_;
    }
    bool relay() const
    {
        return relay_;
    }
    bool sided() const
    {
        return sided_;
    }
    const vector<Cast> &cast() const
    {
        return cast_;
    }
    const vector<Section> &sections() const
    {
        return sections_;
    }
    // Relay: whose note this is, by its index in the prepared song; -1 in other acts.
    int owner(std::size_t note) const
    {
        return note < owner_.size() ? owner_[note] : -1;
    }
    bool sings(int slot) const; // the microphone is needed in this act
    // Whose microphone it is right now; -1 for none. In a relay only one singer has the song.
    int singer_of(int slot, double now) const;
    // Relay: the section that is on or comes next.
    int section_at(double now) const;
    struct Handover
    {
        int cast = 0;
        double in = 0; // seconds to the first note
        bool same_mic = true;
    };
    std::optional<Handover> handover(double now) const;

    // 0..10000 so far: what is right of everything the singer could get in this act, so two
    // singers' points differ by the advantage. In a relay, of their own notes so far.
    int points(int cast) const;
    int side(int side) const;
    bool has_sung(int cast) const
    {
        return voices_[std::size_t(cast)].tally.out > 0;
    }
    // Side 0 over side 1. Nothing while only one of them has had a note.
    int advantage() const;
    // -1..1 for drawing: 1 is side 0 pulling all the way. Golden notes weigh double in it
    // because they weigh double in the scorer, and for no other reason.
    float meter() const;
    int leads() const
    {
        return leads_;
    }
    vector<int> curve() const;
    // Best first, as indices into cast().
    vector<int> order() const;
    std::span<const News> news() const // of the last update()
    {
        return {news_.data(), news_count_};
    }
    // Whether the standard score of a singer may count as an ordinary performance: the whole
    // song alone on one microphone that never went away.
    bool undisturbed(int cast) const;
    vector<Cast> results(const Scorers &scorers, const std::array<bool, 4> &heard) const;

  private:
    struct Note
    {
        std::size_t index = 0;
        double start = 0, end = 0;
        std::int64_t worth = 0; // weighted microseconds
        bool golden = false;
        bool lost = false;
        int section = -1;
    };
    struct Voice
    {
        Tally tally;
        std::int64_t whole = 0; // everything this singer could get
        int notes = 0;
        bool disturbed = false;
        int best = 0, sections = 0;
        Tally section;
    };
    void judge(std::size_t track, Note &note, const Scorers &scorers);
    void close_section(Voice &v);
    void tell(Event event, int cast, int points = 0);

    Id act_ = 0;
    bool relay_ = false, sided_ = false, done_ = false;
    string problem_;
    vector<Cast> cast_;
    vector<Section> sections_;
    vector<int> owner_;
    std::array<vector<Note>, 9> notes_; // by track, scored notes only
    std::array<std::size_t, 9> next_{};
    vector<Voice> voices_;
    std::array<bool, 4> live_{};
    std::array<double, 4> gone_{}; // song time a microphone went away at
    double start_ = 0, end_ = 1;
    int leader_ = -1, leads_ = 0;
    std::array<int, kCurve> curve_{};
    int sampled_ = 0;
    int turn_ = -1;
    double warning_ = 5;
    bool hidden_ = false;
    std::array<News, 16> news_{};
    std::size_t news_count_ = 0;
};
} // namespace hui::app::game
