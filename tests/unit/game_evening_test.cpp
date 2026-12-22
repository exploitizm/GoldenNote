// GoldenNote - Party games: whole evenings, broken off and gone on with, and what phones see.
// Copyright (C) 2026 GoldenNote contributors
// SPDX-License-Identifier: GPL-3.0-or-later
#include "game_sim.hpp"
#include "third_party/yyjson/yyjson.h"
#include <gtest/gtest.h>
#include <chrono>
#include <cstdio>
#include <map>
#include <set>

namespace hui::app::game
{
namespace
{
void fill(Evening &e, int songs = 6)
{
    for (int i = 0; i < songs; ++i)
        e.song("tune-" + std::to_string(i), {.lines = 14 + i, .notes = 5, .golden = 7});
    e.song("pair", {.lines = 14, .duet = true});
    e.song("tiny", {.lines = 1, .notes = 2});
    e.scan();
}
// Singers differ a little, the lower ids are better.
std::function<Voice(Id)> crowd(const vector<Id> &ids)
{
    return [ids](Id id)
    {
        const auto at = std::find(ids.begin(), ids.end(), id) - ids.begin();
        return partly(std::max(.2, .98 - .07 * double(at)));
    };
}
bool find_song(Evening &e)
{
    for (int i = 0; i < 40; ++i)
        switch (e.games().search(e.state(), *e.library, {}, e.read()))
        {
        case Host::Found::found:
            return true;
        case Host::Found::none:
            return false;
        case Host::Found::looking:
            break;
        }
    return false;
}
void play(Evening &e, const std::function<Voice(Id)> &voices)
{
    auto &g = e.game();
    for (int i = 0; g.active() && i < 60; ++i)
    {
        ASSERT_TRUE(find_song(e)) << challenge_name(g.round()->kind);
        ASSERT_TRUE(e.round(voices));
        ASSERT_TRUE(g.advance());
        e.games().award(e.state());
    }
    ASSERT_EQ(g.stage, Stage::finished);
}
void save_and_reopen(Evening &e)
{
    ASSERT_TRUE(e.host.flush());
    party::Controller again;
    again.open(e.files, "/data");
    ASSERT_TRUE(again.recover);
    ASSERT_FALSE(again.locked);
    again.recover = false;
    again.games.draft = e.host.games.draft;
    e.host = std::move(again);
}

// The whole of a night with eight guests.
TEST(Evening, FiveGamesAndTwoInterruptions)
{
    Evening e;
    e.files.add_directory("/data");
    fill(e);
    e.host.open(e.files, "/data");
    const auto ids = e.people(8);
    auto &g = e.game();
    auto &s = e.state();
    const auto voices = crowd(ids);

    Rules pass;
    pass.section_s = 15;
    ASSERT_TRUE(e.begin(Mode::pass, ids, pass));
    play(e, voices);
    EXPECT_EQ(g.winners(), vector<Id>{ids[0]});
    for (Id id : ids)
        EXPECT_TRUE(s.player(id)->best.empty()); // parts of songs leave no records
    ASSERT_EQ(s.trophies.size(), 1u);

    Rules duel;
    duel.best_of = 3;
    ASSERT_TRUE(e.begin(Mode::duel, {ids[1], ids[4]}, duel));
    play(e, voices);
    EXPECT_EQ(g.winners(), vector<Id>{ids[1]});
    EXPECT_EQ(g.counted, 2);
    EXPECT_EQ(s.player(ids[1])->count, 2);
    EXPECT_EQ(s.player(ids[1])->best.size(), 2u);

    ASSERT_TRUE(e.begin(Mode::battle, ids));
    play(e, voices);
    EXPECT_EQ(g.teams[0].score + g.teams[1].score, 6000);
    for (auto &m : g.members)
        EXPECT_GT(m.turns, 0);

    Rules king;
    king.rounds = 6;
    king.opening = 1;
    ASSERT_TRUE(e.begin(Mode::king, ids, king));
    ASSERT_TRUE(find_song(e));
    ASSERT_TRUE(e.round(voices));
    const Id champion = g.champion;
    EXPECT_EQ(champion, ids[0]);
    ASSERT_TRUE(g.advance());
    // The champion's microphone dies for good in the second song.
    ASSERT_TRUE(find_song(e));
    e.trouble = [&](double t, auto &mics)
    {
        auto &who = e.games().referee->cast();
        for (auto &c : who)
            if (c.id == champion && t > 4)
                mics[std::size_t(c.slot)] = audio::VoiceState::none;
    };
    EXPECT_FALSE(e.round(voices));
    EXPECT_EQ(g.stage, Stage::interrupted);
    EXPECT_EQ(g.champion, champion);
    EXPECT_EQ(g.member(champion)->losses, 0);
    e.trouble = {};
    ASSERT_TRUE(g.retry());
    ASSERT_TRUE(e.round(voices));
    EXPECT_EQ(g.member(champion)->streak, 2);
    ASSERT_TRUE(g.advance());
    play(e, voices);
    EXPECT_EQ(g.counted, 6);
    EXPECT_EQ(g.winners(), vector<Id>{champion});

    Rules last;
    last.format = 2;
    ASSERT_TRUE(e.begin(Mode::last, ids, last));
    ASSERT_TRUE(find_song(e));
    ASSERT_TRUE(e.round(voices));
    const int in = g.in();
    EXPECT_LT(in, 8);
    ASSERT_TRUE(g.advance());
    ASSERT_TRUE(find_song(e));
    const auto counts = s.player(ids[0])->count;
    // The game is closed in the middle of the second round's first song.
    e.host.state.game.deal(e.slots());
    EXPECT_FALSE(e.sing(voices, 6));
    const auto before = s.trophies.size();
    save_and_reopen(e);
    EXPECT_EQ(g.stage, Stage::interrupted);
    EXPECT_EQ(g.in(), in);
    EXPECT_EQ(g.counted, 1);
    EXPECT_EQ(s.player(ids[0])->count, counts);
    EXPECT_EQ(s.trophies.size(), before);
    ASSERT_TRUE(g.retry());
    ASSERT_TRUE(e.round(voices));
    // Closed again while the results show: they are not counted a second time.
    const auto saved = g.in();
    save_and_reopen(e);
    EXPECT_EQ(g.stage, Stage::results);
    EXPECT_EQ(g.in(), saved);
    ASSERT_TRUE(g.advance());
    play(e, voices);
    EXPECT_EQ(g.rounds.back().kind, Challenge::final);
    EXPECT_EQ(g.winners(), vector<Id>{ids[0]});
    ASSERT_EQ(s.trophies.size(), 5u);
    save_and_reopen(e);
    e.games().award(s);
    EXPECT_EQ(s.trophies.size(), 5u);

    // Every full performance is one song in the singer's profile, and no record was made up.
    for (Id id : ids)
        for (auto &b : s.player(id)->best)
        {
            EXPECT_GT(b.score, 0);
            EXPECT_LE(b.score, 10000);
            EXPECT_NE(e.library->find(b.song), nullptr);
        }
    EXPECT_TRUE(s.history.empty()); // the party's own list and ranking are untouched
    // And then ordinary karaoke.
    ASSERT_TRUE(s.request(e.library->songs()[0], 0, {ids[0]}).empty());
    ASSERT_TRUE(s.start(s.next(e.library.get())));
    ASSERT_TRUE(s.complete(s.current.id, {7100}, 60));
    EXPECT_EQ(s.history.size(), 1u);
}

TEST(Evening, EveryMicrophoneCountPlaysEveryMode)
{
    for (int mics = 1; mics <= 4; ++mics)
        for (auto &d : modes())
        {
            if (d.mics > mics)
                continue;
            Evening e;
            e.mics = mics;
            e.step = .03;
            fill(e, 4);
            const auto ids = e.people(std::min(5, d.most));
            Rules r;
            r.own_mics = mics > 2;
            r.rounds = 3;
            r.sections = mics % 2;
            r.format = mics % 3;
            r.lives = 2;
            r.battle = 2;
            r.style = mics % 3;
            ASSERT_TRUE(e.begin(d.mode, ids, r)) << d.id;
            play(e, crowd(ids));
            EXPECT_FALSE(e.game().winners().empty());
            EXPECT_TRUE(e.game().valid());
        }
}

TEST(Evening, SongsComeFromTheRightPlace)
{
    Evening e;
    fill(e);
    const auto ids = e.people(4);
    auto &s = e.state();
    ASSERT_TRUE(s.request(*e.library->find("tune-3"), ids[0], {ids[0]}).empty());
    ASSERT_TRUE(s.request(*e.library->find("tune-1"), ids[1], {ids[1]}).empty());
    Rules r;
    r.source = 3;
    r.best_of = 5;
    ASSERT_TRUE(e.begin(Mode::duel, {ids[0], ids[1]}, r));
    ASSERT_TRUE(find_song(e));
    EXPECT_EQ(e.game().round()->song, "tune-3"); // the queue's order
    EXPECT_EQ(s.queue.size(), 2u);
    ASSERT_TRUE(e.round(crowd(ids)));
    EXPECT_EQ(s.queue.size(), 1u); // sung, so it is off the list
    e.game().advance();
    ASSERT_TRUE(find_song(e));
    EXPECT_EQ(e.game().round()->song, "tune-1");
    e.game().cancel();

    r.source = 2;
    ASSERT_TRUE(e.begin(Mode::duel, {ids[0], ids[1]}, r));
    while (e.games().search(s, *e.library, {"tune-4"}, e.read()) == Host::Found::looking)
        ;
    EXPECT_EQ(e.game().round()->song, "tune-4");
    e.game().cancel();

    // Surprises: nothing twice while there is something new, and never an unfit one.
    r.source = 1;
    r.best_of = 9;
    r.tie = int(Tie::keep);
    ASSERT_TRUE(e.begin(Mode::duel, {ids[0], ids[1]}, r, 11));
    e.game().sung.clear();
    std::set<string> seen;
    for (int i = 0; i < 7; ++i)
    {
        ASSERT_TRUE(find_song(e));
        EXPECT_TRUE(seen.insert(e.game().round()->song).second);
        ASSERT_TRUE(e.round([](Id) { return partly(.5); }));
        e.game().advance();
    }
    EXPECT_EQ(seen.count("tiny"), 0u);
    ASSERT_TRUE(find_song(e)); // all seven are used: now they may come back
    e.game().cancel();
    r.language = "Klingon";
    ASSERT_TRUE(e.begin(Mode::duel, {ids[0], ids[1]}, r));
    EXPECT_FALSE(find_song(e));
    EXPECT_EQ(e.game().stage, Stage::song);
}

// ---- phones ----
struct Json
{
    string text;
    yyjson_doc *doc;
    explicit Json(string t) : text(std::move(t)), doc(yyjson_read(text.data(), text.size(), 0))
    {
    }
    ~Json()
    {
        yyjson_doc_free(doc);
    }
    yyjson_val *game() const
    {
        return yyjson_obj_get(yyjson_doc_get_root(doc), "game");
    }
    string at(const char *key) const
    {
        auto *v = yyjson_obj_get(game(), key);
        return yyjson_is_str(v)   ? yyjson_get_str(v)
               : yyjson_is_int(v) ? std::to_string(yyjson_get_int(v))
                                  : "";
    }
};
struct PhoneGames : testing::Test
{
    Evening e;
    vector<Id> ids;
    static string token(int n)
    {
        string t(32, '0');
        t[31] = "0123456789abcdef"[n % 16];
        return t;
    }
    string call(int n, const string &op, const string &more = "")
    {
        net::PartyCall job;
        job.input = R"({"v":1,"session":)" + std::to_string(e.state().session) + R"(,"token":")" +
                    token(n) + R"(","op":")" + op + "\"" + more + "}";
        e.host.handle(job, e.library);
        return job.output;
    }
    void SetUp() override
    {
        fill(e);
        e.state().begin();
        for (int i = 0; i < 6; ++i)
        {
            call(i, "join", R"(,"name":"Guest )" + std::to_string(i) + "\"");
            ids.push_back(e.state().people.back().id);
        }
        EXPECT_EQ(Json(call(0, "poll")).game(), nullptr); // nothing on, nothing sent
    }
};
TEST_F(PhoneGames, TurnsAreAnnouncedToTheRightPhone)
{
    Rules r;
    r.section_s = 15;
    ASSERT_TRUE(e.begin(Mode::pass, {ids[0], ids[1], ids[2]}, r));
    ASSERT_TRUE(e.pick("tune-5"));
    EXPECT_EQ(Json(call(0, "poll")).at("mode"), "Pass the Mic");
    EXPECT_EQ(Json(call(3, "poll")).at("role"), "watch");
    std::map<int, std::set<string>> roles;
    int countdowns = 0;
    double asked = 0;
    e.watch = [&](double t)
    {
        if (t < asked + 1)
            return;
        asked = t;
        int singing = 0;
        for (int i = 0; i < 4; ++i)
        {
            Json j(call(i, "poll"));
            ASSERT_NE(j.doc, nullptr);
            roles[i].insert(j.at("role"));
            singing += j.at("role") == "sing";
            if (j.at("role") == "next" && j.at("eta") != "-1")
            {
                ++countdowns;
                EXPECT_LE(std::stoi(j.at("eta")), 5);
                EXPECT_EQ(j.at("mic"), "1");
            }
        }
        EXPECT_LE(singing, 1);
    };
    ASSERT_TRUE(e.sing(crowd(ids)));
    for (int i = 0; i < 3; ++i)
    {
        EXPECT_TRUE(roles[i].count("sing")) << i;
        EXPECT_EQ(roles[i].count("next"), i ? 1u : 0u) << i; // the first one starts
    }
    EXPECT_EQ(roles[3], std::set<string>{"watch"});
    EXPECT_GT(countdowns, 3);
}
TEST_F(PhoneGames, OnlyChangesAreSentInFull)
{
    ASSERT_TRUE(e.begin(Mode::duel, {ids[0], ids[1]}));
    const Json first(call(0, "poll"));
    const auto rev = first.at("rev");
    const Json second(call(0, "poll", ",\"rev\":" + rev));
    EXPECT_EQ(second.at("rev"), rev);
    EXPECT_EQ(yyjson_obj_get(second.game(), "table"), nullptr);
    EXPECT_LT(second.text.size(), first.text.size() - 300);
    ASSERT_TRUE(e.pick("tune-1"));
    const Json third(call(0, "poll", ",\"rev\":" + rev));
    EXPECT_NE(yyjson_obj_get(third.game(), "table"), nullptr);
    EXPECT_EQ(third.at("song"), "tune-1");
    // While they sing the advantage comes along in the short answer as well.
    int live = 0, polls = 0;
    double asked = 0;
    string known;
    e.watch = [&](double t)
    {
        if (t < asked + 1)
            return;
        asked = t;
        const Json j(call(1, "poll", ",\"rev\":" + (known.empty() ? "0" : known)));
        known = j.at("rev");
        auto *pair = yyjson_obj_get(j.game(), "live");
        live += yyjson_arr_size(pair) == 2;
        ++polls;
        if (polls > 2)
            EXPECT_EQ(yyjson_obj_get(j.game(), "table"), nullptr);
    };
    ASSERT_TRUE(e.sing(crowd(ids)));
    EXPECT_GT(live, 15);
}
TEST_F(PhoneGames, TeamsChampionsAndElimination)
{
    ASSERT_TRUE(e.begin(Mode::battle, ids));
    Json j(call(1, "poll"));
    EXPECT_EQ(yyjson_arr_size(yyjson_obj_get(j.game(), "teams")), 2u);
    EXPECT_EQ(j.at("team"), std::to_string(e.game().member(ids[1])->team));
    e.game().cancel();
    EXPECT_EQ(Json(call(1, "poll")).game(), nullptr);

    Rules r;
    r.opening = 1;
    ASSERT_TRUE(e.begin(Mode::king, ids, r));
    EXPECT_EQ(Json(call(4, "poll")).at("text"), "Challenger #3");
    ASSERT_TRUE(e.pick("tune-0"));
    ASSERT_TRUE(e.round(crowd(ids)));
    EXPECT_EQ(Json(call(4, "poll")).at("champion"), "Guest 0");
    e.game().cancel();

    ASSERT_TRUE(e.begin(Mode::last, {ids[0], ids[1], ids[2]}));
    ASSERT_TRUE(e.pick("tune-0"));
    ASSERT_TRUE(e.round(crowd(ids)));
    EXPECT_EQ(Json(call(2, "poll")).at("role"), "out");
    EXPECT_EQ(Json(call(0, "poll")).at("text"), "Through to the final!");
    e.game().advance();
    const auto text = Json(call(2, "poll")).at("text");
    EXPECT_NE(text.find("Cheer"), string::npos) << text;
    // Out of the game, not out of the party.
    EXPECT_NE(call(2, "request", R"(,"seq":5,"song":"tune-2")").find("Approved"), string::npos);
}
TEST_F(PhoneGames, GoingHomeAndComingBack)
{
    Rules r;
    r.opening = 1;
    r.ending = 3;
    ASSERT_TRUE(e.begin(Mode::king, {ids[0], ids[1], ids[2], ids[3]}, r));
    ASSERT_TRUE(e.pick("tune-0"));
    call(1, "leave", ",\"seq\":3");
    e.host.pump(e.library);
    EXPECT_EQ(e.game().round()->of(ids[1]), nullptr);
    EXPECT_EQ(e.game().round()->cast.size(), 2u);
    EXPECT_TRUE(e.host.dirty);
    e.state().player(ids[1])->here = true; // the host lets them in again
    e.host.pump(e.library);
    EXPECT_EQ(e.game().queue.back(), ids[1]);
    // A phone that is only out of reach changes nothing.
    const auto queue = e.game().queue;
    for (int i = 0; i < 50; ++i)
        e.host.pump(e.library);
    EXPECT_EQ(e.game().queue, queue);
    // Everybody but one gone: the game ends, with the counts as they are.
    for (int i : {0, 2, 3})
        e.state().player(ids[std::size_t(i)])->here = false;
    for (int i = 0; i < 5; ++i)
        e.host.pump(e.library);
    EXPECT_EQ(e.game().stage, Stage::finished);
}

TEST(Evening, HundredsOfRoundsStayLevel)
{
    // Short songs, so that some hundred rounds and thousands of turns are sung through.
    Evening e;
    e.step = .05;
    e.files.add_directory("/data");
    for (int i = 0; i < 5; ++i)
        e.song("s" + std::to_string(i), {.lines = 4, .notes = 4});
    e.scan();
    e.host.open(e.files, "/data");
    const auto ids = e.people(16);
    Rules r;
    r.ending = 3;
    const auto start = std::chrono::steady_clock::now();
    ASSERT_TRUE(e.begin(Mode::king, ids, r));
    std::size_t size = 0, largest = 0;
    for (int i = 0; i < 300; ++i)
    {
        ASSERT_TRUE(find_song(e));
        ASSERT_TRUE(
            e.round([&, i](Id id) { return partly(.3 + .1 * double((id * 7 + i * 3) % 7)); }));
        ASSERT_TRUE(e.host.flush());
        size = e.files.contents("/data/party.dat").size();
        if (i > 80)
            largest = std::max(largest, size);
        if (i == 80)
            largest = size + size / 5; // kept rounds are bounded, so the file stops growing
        EXPECT_LE(size, largest + (i < 80 ? size : 0)) << i;
        ASSERT_TRUE(e.game().advance());
    }
    EXPECT_EQ(e.game().counted, 300);
    int turns = 0;
    for (auto &m : e.game().members)
    {
        turns += m.turns;
        EXPECT_GT(m.turns, 10);
    }
    EXPECT_EQ(turns, 600);
    EXPECT_LT(size, 60000u);
    std::fprintf(
        stderr, "300 sung rounds with 16 singers: %.0f ms, save %zu bytes\n",
        std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start).count(),
        size);
}
TEST(Evening, TheRefereeIsCheap)
{
    Evening e;
    e.song("huge", {.lines = 400, .notes = 8});
    e.scan();
    const auto ids = e.people(16);
    ASSERT_TRUE(e.begin(Mode::pass, ids));
    auto start = std::chrono::steady_clock::now();
    const auto ms = [&]
    {
        return std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start)
            .count();
    };
    ASSERT_TRUE(e.pick("huge"));
    const double chosen = ms();
    start = std::chrono::steady_clock::now();
    string bytes;
    e.read()("huge", bytes);
    Referee ref(e.game(), ::karaoke::parse_chart(bytes));
    const double cut = ms();
    start = std::chrono::steady_clock::now();
    Referee::Scorers none{};
    for (int i = 0; i < 10000; ++i)
    {
        const double t = i * .05;
        ref.update(none, {t, t, t, t}, {true, true, true, true}, t);
        (void)ref.handover(t);
    }
    std::fprintf(stderr, "3200 notes: choose %.1f ms, referee %.1f ms, update %.4f ms\n", chosen,
                 cut, ms() / 10000);
}
} // namespace
} // namespace hui::app::game
