// GoldenNote - Party games: the modes, their rules and the state of one competition.
// Copyright (C) 2026 GoldenNote contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// A Session is plain data that party.dat keeps (party_store.cpp). It knows who plays, what was
// sung and what comes next, but nothing about charts, microphones or screens: the referee
// (game_referee.hpp) turns singing into Cast results, the host (game_host.hpp) finds songs.
// Everything counts in integers, so a saved competition goes on exactly where it stopped.
//
// A competition is a list of rounds. A round has one song and one or more acts, one after the
// other when there are more singers than microphones. Only finish_act() brings results in, and
// only for the act that is on, so nothing can count twice.

#pragma once

#include <array>
#include <cstdint>
#include <string>
#include <vector>

namespace hui::app::game
{
using std::string;
using std::vector;
using Id = int;

enum class Mode
{
    pass,
    duel,
    battle,
    king,
    last,
    save_show,
    harmony,
    relay,
};
inline constexpr int kModes = 8;
inline bool is_cooperative(Mode m)
{
    return m == Mode::save_show || m == Mode::harmony || m == Mode::relay;
}

enum class Stage
{
    setup,       // nothing runs; the host chooses rules, singers and teams
    song,        // the next round is drawn up and waits for its song
    intro,       // the act is introduced; microphones are checked
    loading,     // the video is being prepared
    playing,     // singing, the countdown and instrumental breaks included
    paused,      //
    interrupted, // the act broke off; nothing of it counts until the host decides
    results,     // the round is settled
    finished,    // somebody has won
    cancelled,
};
const char *stage_name(Stage stage);
// Every way from one stage to the next. A repeated event asks for the stage that is already
// there, which is not a way, and is ignored.
bool may_go(Stage from, Stage to);

// What a round asks of its singers.
enum class Challenge
{
    pass,    // everybody takes turns in one song
    duel,    // two singers, one song
    crown,   // the champion and a challenger
    all,     // everybody still in, the same song
    singoff, // only those who tied for last place
    final,   // the last two
    solo,    // battle: one singer from each team
    relay,   // battle: both teams take turns in one song
    mystery, // battle: solo, with a song nobody chose
    duet,    // battle: two from each team
    captain, // battle: solo, with a captain's song
    finale,  // battle: a relay worth double
    tiebreak,
    save_show,  // cooperative: keep the concert crowd energy alive
    harmony,    // cooperative: synchronized vocal performance
    coop_relay, // cooperative: shared team relay
};
inline constexpr int kChallenges = 16;
const char *challenge_name(Challenge kind);
const char *challenge_help(Challenge kind);

enum class Tie
{
    decide, // another song decides
    keep,   // the draw stands
    share,  // both get something, see each mode
};

// Every choice a host has. One struct for all modes: a mode shows the options it uses
// (options()), the others keep their defaults.
struct Rules
{
    int level = 1;       // 0 easy, 1 normal, 2 hard: the same for everybody
    int progressive = 0; // last: easy at first, hard at the end
    int source = 0;      // 0 host picks, 1 surprise, 2 favourites, 3 party queue
    int length = 0;      // 0 any, else as SongQuery::duration
    string language;     // empty: any
    // Turns within one song
    int style = 0;      // 0 classic, 1 chaos, 2 surprise
    int own_mics = 0;   // 0 one microphone is passed on, 1 a microphone each
    int section_s = 22; // classic and surprise
    int warning_s = 5;
    int grace_ms = 800;
    int shuffle = 0; // 0 in the chosen order, 1 random
    int songs = 1;
    // Matches
    int best_of = 1;
    int tie = 0; // Tie
    // King of the stage
    int opening = 0; // 0 random pair, 1 the chosen order
    int limit = 0;   // wins in a row before a champion steps down; 0 none
    int ending = 0;  // 0 rounds, 1 streak, 2 time, 3 endless
    int rounds = 8;
    int target = 3;
    int minutes = 30;
    // Last singer standing
    int format = 0; // 0 classic, 1 lives, 2 knockout
    int lives = 3;
    int percent = 33;
    int sections = 0; // 0 the whole song, 1 a section each
    // Battle of the bands
    int battle = 1;  // 0 quick, 1 classic, 2 championship, 3 custom
    int custom = 5;  // rounds of a custom battle
    int kinds = 0xf; // of a custom battle: solo, relay, mystery, duet, captain (bits)

    template <class A> void fields(A &a)
    {
        a(level, progressive, source, length, language, style, own_mics, section_s, warning_s,
          grace_ms, shuffle, songs, best_of, tie, opening, limit, ending, rounds, target, minutes,
          format, lives, percent, sections, battle, custom, kinds);
    }
};

// One row of the setup page. `values` are all that a host can choose, in order.
struct Option
{
    const char *label;
    int Rules::*field;
    vector<std::pair<int, const char *>> values;
    const char *help;
    // Shown only while another rule has this value (nullptr: always).
    int Rules::*when = nullptr;
    int is = 0;
};
const vector<Option> &options(Mode mode);

struct Definition
{
    Mode mode;
    const char *id, *title, *line;
    std::array<const char *, 4> how; // how to play
    const char *win;
    std::uint32_t accent, accent2;
    int least, most; // singers
    int mics;        // it can't start with fewer
    bool teams;
    bool cooperative = false;
};
// In the order of the menu. Other code asks this table and never counts modes itself.
const std::array<Definition, kModes> &modes();
const Definition &definition(Mode mode);

// Song time sung right and song time on offer, weighted as the scorer weighs notes, in
// microseconds. The quotient is the accuracy; nobody gains by a longer part.
struct Tally
{
    std::int64_t got = 0, out = 0, gold = 0, gold_out = 0;
    void add(const Tally &t)
    {
        got += t.got;
        out += t.out;
        gold += t.gold;
        gold_out += t.gold_out;
    }
    // 0..10000, rounded to nearest.
    int points() const
    {
        return out > 0 ? int((got * 10000 + out / 2) / out) : 0;
    }
    template <class A> void fields(A &a)
    {
        a(got, out, gold, gold_out);
    }
};

// One singer in one act: first who sings, where, then what came of it.
struct Cast
{
    Id id = 0;
    int side = 0; // duels and teams: 0 or 1
    int act = 0;  // index into Round::acts
    int slot = 0; // microphone
    int track = 0;
    bool done = false, valid = false, heard = false;
    Tally tally;
    int points = 0;    // 0..10000
    int standard = -1; // the ordinary karaoke score, when the whole song was sung undisturbed
    int sections = 0, best = 0, notes = 0;
    template <class A> void fields(A &a)
    {
        a(id, side, act, slot, track, done, valid, heard, tally, points, standard, sections, best,
          notes);
    }
};
struct Act
{
    Id id = 0;
    bool relay = false; // in turns, else together
    bool done = false;
    int leads = 0;     // how often the lead changed
    vector<int> curve; // the advantage through the song, at most kCurve samples
    template <class A> void fields(A &a)
    {
        a(id, relay, done, leads, curve);
    }
};
inline constexpr int kCurve = 64;

struct Round
{
    Id id = 0;
    Challenge kind = Challenge::pass;
    int number = 0;
    string song, title, artist;
    bool duet = false; // a chart with two parts
    int level = 1;
    int prize = 0; // battle
    Id captain = 0;
    vector<Cast> cast;
    vector<Act> acts;
    bool relay = false;                 // singers take turns in one song
    bool settled = false, off = false;  // off: called off, nothing counted
    bool draw = false, retired = false; // retired: the champion reached the limit here
    Id winner = 0;                      // a singer, or side + 1 in a battle
    std::array<int, 2> award{};         // points a round gave the teams
    vector<Id> lost;                    // who lost a life here
    vector<Id> left;                    // who was eliminated here
    const Cast *of(Id id) const;
    int side_points(int side) const;
    // The act that is on or comes next; nullptr when all are done.
    const Act *act() const;
    int act_index() const;
    bool sided() const
    {
        return !relay && kind != Challenge::all && kind != Challenge::singoff &&
               kind != Challenge::save_show && kind != Challenge::harmony &&
               kind != Challenge::coop_relay;
    }
    template <class A> void fields(A &a)
    {
        a(id, kind, number, song, title, artist, duet, level, prize, captain, cast, acts, relay,
          settled, off, draw, retired, winner, award, lost, left);
    }
};

struct Member
{
    Id id = 0;
    int team = 0;
    bool away = false; // left the competition
    int lives = 1;
    int out = 0;             // the round that eliminated this singer, 0 while in
    int turns = 0, last = 0; // performances, and the round of the newest
    int wins = 0, losses = 0, draws = 0, streak = 0, record = 0; // record: longest streak
    int met = 0;                                                 // challengers faced
    Tally tally;                                                 // everything sung
    int sum = 0, low = 10000, high = 0;                          // points of the performances
    int sections = 0, best = 0;
    int slot = -1; // the microphone this singer had last
    int average() const
    {
        return turns ? (sum + turns / 2) / turns : 0;
    }
    bool in() const
    {
        return !away && !out;
    }
    template <class A> void fields(A &a)
    {
        a(id, team, away, lives, out, turns, last, wins, losses, draws, streak, record, met, tally,
          sum, low, high, sections, best, slot);
    }
};
struct Team
{
    string name;
    int color = 0;
    int score = 0, wins = 0;
    template <class A> void fields(A &a)
    {
        a(name, color, score, wins);
    }
};
struct Standing
{
    Id id = 0;
    int rank = 0; // ties share one; 0: not enough sung to be ranked
    int value = 0;
};

// Points closer together than this are a tie: less than what a single short note is worth.
inline constexpr int kTieMargin = 10;
// Less eligible singing than this can't be compared (weighted microseconds).
inline constexpr std::int64_t kLeastSong = 2000000;
// After so many undecided songs in a row the mode's shared result stands.
inline constexpr int kMostDeciders = 3;
inline constexpr int kMostSingers = 16;
// Rounds kept with all details. The counts live in Member and Team, so dropping old ones
// changes no result.
inline constexpr std::size_t kKeptRounds = 60;

struct Session
{
    Mode mode = Mode::pass;
    Stage stage = Stage::setup;
    Rules rules;
    Id serial = 0;     // ids of rounds and acts
    int number = 0;    // rounds drawn up, the current one included
    int counted = 0;   // rounds settled, without those called off
    int undecided = 0; // ties in a row
    int elapsed = 0;   // seconds
    std::uint64_t seed = 1, drawn = 0;
    vector<Member> members;
    std::array<Team, 2> teams;
    vector<int> plan; // battle: the challenges to come, first one next
    int planned = 0;  // battle: how many rounds there are in all
    Id champion = 0;
    Id previous = 0;      // king: the champion's last opponent
    vector<Id> queue;     // king: challengers, next one first
    vector<Id> tied;      // who sings off
    vector<string> sung;  // songs used, newest last
    bool shared = false;  // ended undecided
    bool awarded = false; // its trophy has been handed out
    string trouble;       // why the act broke off
    vector<Round> rounds; // newest last

    bool active() const
    {
        return stage != Stage::setup && stage != Stage::finished && stage != Stage::cancelled;
    }
    bool exists() const
    {
        return stage != Stage::setup && !members.empty();
    }
    const Definition &def() const
    {
        return definition(mode);
    }
    Member *member(Id id);
    const Member *member(Id id) const;
    int in() const; // singers still in
    Round *round()
    {
        return rounds.empty() ? nullptr : &rounds.back();
    }
    const Round *round() const
    {
        return rounds.empty() ? nullptr : &rounds.back();
    }

    // Empty when the game can start with these singers, else what is missing, for the host.
    static string trouble_with(Mode mode, const vector<Id> &ids, const vector<int> &team, int mics);
    // Draws up the first round. `team` gives each singer's side and may be empty.
    bool begin(Mode mode, const Rules &rules, const vector<Id> &ids, const vector<int> &team,
               std::uint64_t seed);
    bool go(Stage to);

    // Stage::song. `fits` is how many singers the song has a fair turn for (relays).
    bool choose_song(const string &id, const string &title, const string &artist, bool duet,
                     int fits);
    // How many singers the next song must have turns for, and how many it should have.
    int least_turns() const;
    // Back from the introduction to choosing.
    bool change_song();
    // Stage::intro: hands out microphones and cuts what is left of the round into acts. Keeps
    // finished acts. Call again whenever the microphones change.
    void deal(const vector<int> &slots);
    bool assign(Id id, int slot);
    // Another singer of the same team instead.
    bool swap(Id id);

    // Results of the act that is on, one entry per singer (id, tally, heard, ...). False, and
    // nothing happens, for any other act, a repeat, or when the stage is not `playing`.
    bool finish_act(Id act, const vector<Cast> &results, const vector<int> &curve = {},
                    int leads = 0);
    bool interrupt(const string &why);
    // Stage::interrupted: sing the act again, or let the round stand with whoever was not
    // affected; nobody loses anything through a round called off.
    bool retry();
    bool call_off();
    // Stage::results.
    bool advance();
    bool finish(); // the host ends it: the standings count as they are
    bool cancel();
    bool extend(); // king: go on after the end with everything kept
    void withdraw(Id id);
    void rejoin(Id id);
    void tick(int seconds)
    {
        if (active() && stage != Stage::paused && stage != Stage::interrupted)
            elapsed += seconds;
    }
    // After a restart of the game: whatever was on broke off.
    void recover();

    // Best first. Who has not sung enough for a fair comparison comes last, with rank 0.
    vector<Standing> standings() const;
    // Singers, or in a battle teams as 1 and 2. More than one: they share it.
    vector<Id> winners() const;
    int wins_needed() const
    {
        return rules.best_of / 2 + 1;
    }
    int final_rounds() const; // how many rounds there will be, 0 when nobody knows
    Id mvp(int team) const;
    Id steadiest() const;
    vector<Id> upcoming(std::size_t most) const;
    bool valid() const; // for data read from disk

    // The same numbers on every platform, unlike std::shuffle.
    std::uint32_t random(std::uint32_t n);
    void shuffle(vector<Id> &ids);

    template <class A> void fields(A &a)
    {
        a(mode, stage, rules, serial, number, counted, undecided, elapsed, seed, drawn, members,
          teams, plan, planned, champion, previous, queue, tied, sung, shared, awarded, trouble,
          rounds);
    }

  private:
    void draw_up();
    void settle();
    bool over() const;
    void field(Round &r, int fits);
    vector<Id> representatives(int team, int count) const;
    void enqueue(Id id, bool first = false);
    void clear_stage();
    void settle_duel(Round &r);
    void settle_king(Round &r);
    void settle_last(Round &r);
    void settle_battle(Round &r);
};

// Splits singers into two teams. `skill` (0 unknown) balances them, strongest first in turns
// A B B A; without it the order decides, so shuffle first for random teams.
vector<int> split_teams(const vector<Id> &ids, const vector<int> &skill);
// Minutes, for the setup page. Songs count three and a half minutes.
int estimate(Mode mode, const Rules &rules, int singers, int mics);
string rule_line(Mode mode, const Rules &rules);
// What the standings say about a singer: wins, accuracy, lives, ...
string standing_text(const Session &game, Id id);

// A finished competition, kept with the party.
struct Trophy
{
    Mode mode = Mode::pass;
    std::int64_t when = 0;
    int rounds = 0;
    vector<Id> winners;     // always singers: for a battle the whole team
    string note;            // the team's name
    std::uint64_t game = 0; // Session::seed, to know a competition that went on
    template <class A> void fields(A &a)
    {
        a(mode, when, rounds, winners, note, game);
    }
};
} // namespace hui::app::game
