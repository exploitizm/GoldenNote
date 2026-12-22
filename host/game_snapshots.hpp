// GoldenNote - Party games in the whole app: every mode from its setup to its winner, with four
// made-up phones singing. Checks what comes out as well as taking the pictures.
// Copyright (C) 2026 GoldenNote contributors
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once
#include "app/game_host.hpp"
#include "crowd_snapshots.hpp"
#include <cstdio>
#include <cstdlib>
#include <set>

namespace hui::host
{
struct GameSong
{
    const char *title, *artist;
    bool duet;
};
inline constexpr GameSong kGameSongs[] = {
    {"Paper Lanterns", "Harbor Lights", false},   {"Seventeen Summers", "The Night Ferries", false},
    {"Golden Hour Radio", "Sunset Motel", false}, {"Northern Line", "Ivy & The Satellites", false},
    {"Two of a Kind", "Luna and Sol", true},      {"Neon Heartbeat", "The Velvet Static", false},
    {"Kites over Kiel", "Hafenlicht", false},     {"Slow Carousel", "Mira Okafor", false},
};
inline std::string game_chart(int number)
{
    const auto &song = kGameSongs[number];
    std::string text = std::string("#TITLE:") + song.title + "\n#ARTIST:" + song.artist +
                       "\n#LANGUAGE:English\n#BPM:140\n#GAP:3500\n#VIDEO:v=PKfake9400" +
                       std::to_string(number) + "\n";
    if (song.duet)
        text += "#P1:Luna\n#P2:Sol\n";
    constexpr const char *lines[][7] = {
        {"Hang", " a", " light", " in", " eve", "ry", " window"},
        {"Let", " the", " har", "bor", " sing", " it", " home"},
        {"We", " were", " on", "ly", " pass", "ing", " strangers"},
        {"Till", " the", " mu", "sic", " came", " a", "long"},
    };
    constexpr int steps[] = {4, 7, 9, 11, 9, 7, 4, 2, 5, 9, 12, 11};
    for (int part = 0; part < (song.duet ? 2 : 1); ++part)
    {
        if (song.duet)
            text += "P" + std::to_string(part + 1) + "\n";
        int beat = 0;
        for (int l = 0; l < 14; ++l)
        {
            for (int n = 0; n < 7; ++n)
            {
                const int length = n == 6 ? 6 : 3;
                text += std::string(n == 4 ? "* " : ": ") + std::to_string(beat) + " " +
                        std::to_string(length) + " " +
                        std::to_string(steps[(l * 5 + n + number) % 12] + 3 * part) + " " +
                        lines[(l + number) % 4][n] + "\n";
                beat += length;
            }
            text += "- " + std::to_string(beat) + "\n";
            beat += l == 6 ? 60 : 5;
        }
    }
    return text + "E\n";
}
inline void add_game_songs(::karaoke::MemoryFileSystem &fs)
{
    fs.add_directory("/fake/songs");
    for (int i = 0; i < int(std::size(kGameSongs)); ++i)
        fs.add_file("/fake/songs/game" + std::to_string(i) + ".txt", game_chart(i));
}

inline bool games(app::App &app, gfx::TextureHost &textures, auto capture)
{
    using namespace app::game;
    bool ok = true;
    const auto expect = [&](bool right, const std::string &what)
    {
        if (!right)
            std::fprintf(stderr, "Games: %s: failed\n", what.c_str());
        ok &= right;
    };
    Crowd crowd(app, textures);
    crowd.picture("dark");
    auto &c = crowd.context();
    auto &ctl = c.party;
    auto &s = ctl.state;
    auto &g = s.game;
    const auto snap = [&](const std::string &name) { capture(app, "games-" + name); };
    const auto on = [&](std::size_t screen) { return app.current_screen() == screen; };
    const auto press = [&](Action a) { crowd.press(a); };
    const auto show = [&](Page page)
    {
        app.show(app::kHomeScreen);
        ctl.games.page = page;
        app.show(app::kGamesScreen);
        crowd.wait(8);
    };

    s.begin();
    constexpr const char *people[] = {"Alex", "Jamie", "Sam",     "Robin",
                                      "Kim",  "Noa",   "Charlie", "Toni"};
    std::vector<int> ids;
    for (int i = 0; i < 8; ++i)
    {
        ids.push_back(s.create(people[i], true));
        s.player(ids.back())->color = i % 4;
        s.player(ids.back())->icon = i % 6;
    }
    // How well each one sings: Alex best, Toni last.
    const auto skill = [&](int id)
    {
        for (std::size_t i = 0; i < ids.size(); ++i)
            if (ids[i] == id)
                return .95 - .07 * double(i);
        return .5;
    };
    const auto chart = [&](const std::string &id)
    {
        std::string bytes;
        c.songs->read_chart(id, bytes);
        return bytes;
    };
    // From the introduction to the end of the act, with a picture at some moments.
    const auto sing = [&](std::vector<std::pair<double, std::string>> moments = {})
    {
        crowd.wait(3);
        expect(on(app::kGamesScreen) && g.stage == Stage::intro, "introduction");
        press(Action::confirm);
        expect(on(app::kKaraokeScreen), "the song starts");
        auto *ref = ctl.games.referee.get();
        if (!ref)
        {
            expect(false, "a referee");
            return;
        }
        crowd.follow(chart(g.round()->song), ctl.games.parts(g),
                     [&, ref](int slot, double t) -> std::optional<double>
                     {
                         if (!ctl.games.referee)
                             return {};
                         const int who = ref->singer_of(slot, t);
                         if (who < 0)
                             return {};
                         const double beat = t * 1.7 - std::floor(t * 1.7);
                         if (beat > skill(ref->cast()[std::size_t(who)].id))
                             return {};
                         return .25 * std::sin(t * 6 + who);
                     });
        for (auto &[at, name] : moments)
        {
            while (crowd.video.clock_s < at && on(app::kKaraokeScreen) && !crowd.video.paused)
                crowd.tick();
            if (!name.empty())
                snap(name);
            // GAME_DEMO=pass-handover,duel-singing: six seconds from there on, 30 a second.
            const char *demo = std::getenv("GAME_DEMO");
            if (demo && !name.empty() && std::string(demo).find(name) != std::string::npos)
                for (int i = 0; i < 180 && on(app::kKaraokeScreen); ++i)
                {
                    char number[16];
                    std::snprintf(number, sizeof(number), "-%04d", i);
                    snap("demo-" + name + number);
                    crowd.wait(2);
                }
        }
        for (int i = 0; i < 8000 && on(app::kKaraokeScreen) && g.stage != Stage::paused; ++i)
            crowd.tick();
        expect(on(app::kGamesScreen), "back after the song");
    };
    const auto pick = [&]
    {
        // "Choose a song" opens the browser; the first one there.
        crowd.wait(3);
        if (g.stage != Stage::song)
            return;
        if (Host::host_picks(g))
        {
            press(Action::confirm);
            expect(on(app::kSongBrowserScreen), "the browser opens");
            crowd.wait(5);
            crowd.go(Direction::right, g.number % 4);
            press(Action::confirm);
        }
        for (int i = 0; i < 120 && g.stage == Stage::song; ++i)
            crowd.tick();
        expect(on(app::kGamesScreen) && g.stage == Stage::intro, "a song is chosen");
        crowd.wait(60);
    };
    const auto start = [&](Mode mode, std::vector<int> who, Rules rules)
    {
        auto &d = ctl.games.draft;
        d.mode = mode;
        d.rule() = rules;
        d.ids = std::move(who);
        d.team = split_teams(d.ids, {});
        show(Page::setup);
    };
    const auto begin = [&]
    {
        press(Action::confirm);
        expect(g.active(), "the game begins");
        crowd.wait(3);
    };
    const auto round = [&](const std::string &name = "")
    {
        pick();
        if (!name.empty())
            snap(name + "-intro");
        for (int i = 0; i < 16 && g.stage == Stage::intro; ++i)
            sing();
        expect(g.stage == Stage::results, "the round is settled");
        crowd.wait(230);
        if (!name.empty())
            snap(name + "-results");
    };
    const auto next = [&]
    {
        press(Action::confirm);
        crowd.wait(2);
    };

    // ---- the menu ----
    show(Page::hub);
    snap("menu-no-mics");
    for (int i = 0; i < 4; ++i)
        crowd.join(i);
    crowd.wait(4);
    crowd.go(Direction::right);
    crowd.wait(10);
    snap("menu");
    crowd.go(Direction::down);
    crowd.wait(10);
    snap("menu-king");

    // ---- Pass the Mic, all the way through the pages ----
    show(Page::hub);
    press(Action::confirm);
    expect(ctl.games.page == Page::setup, "the details open");
    snap("pass-details");
    crowd.go(Direction::down, 3);
    crowd.go(Direction::right);
    expect(ctl.games.draft.rule().style == 1, "an option changes");
    ctl.games.draft.rule() = {};
    ctl.games.draft.rule().section_s = 15;
    show(Page::people);
    crowd.go(Direction::down, 2);
    snap("singers");
    ctl.games.draft.ids = {ids[0], ids[1], ids[2], ids[3]};
    show(Page::setup);
    begin();
    snap("pass-song");
    pick();
    snap("pass-intro");
    crowd.picture("busy");
    const auto first = [&]
    {
        Session copy = g;
        std::string bytes = chart(g.round()->song);
        Referee ref(copy, ::karaoke::parse_chart(bytes));
        return ref.sections();
    }();
    expect(first.size() >= 4, "turns for four");
    sing({{first[0].from + 3, "pass-singing"},
          {first[1].from - 2.4, "pass-handover"},
          {first[1].from + 2, "pass-changed"},
          {first[2].from - 1.1, "pass-handover-last"}});
    expect(g.round()->of(ids[0])->points > g.round()->of(ids[3])->points, "the better part wins");
    crowd.wait(100);
    snap("pass-results");
    next();
    expect(g.stage == Stage::finished && g.winners() == std::vector<int>{ids[0]}, "Pass winner");
    crowd.wait(90);
    snap("pass-winner");
    expect(s.player(ids[0])->count == 0, "parts are no performances");

    // ---- Golden Duel, best of three, with a broken microphone ----
    crowd.picture("dark");
    Rules duel;
    duel.best_of = 3;
    start(Mode::duel, {ids[1], ids[2]}, duel);
    snap("duel-details");
    begin();
    pick();
    snap("duel-intro");
    sing({{6, "duel-start"}, {24, "duel-break"}, {33, "duel-singing"}});
    crowd.wait(170);
    snap("duel-results");
    next();
    pick();
    // Jamie's phone goes out of reach: the song waits, and nobody loses by it.
    press(Action::confirm);
    expect(on(app::kKaraokeScreen), "second song");
    crowd.picture("bright");
    crowd.wait(400);
    snap("duel-bright");
    const int slot = ctl.games.referee->cast()[0].slot;
    crowd.connect(c.voice->source(std::size_t(slot)), false);
    crowd.wait(3);
    expect(crowd.video.paused && g.stage == Stage::paused, "a lost microphone pauses");
    snap("duel-mic-gone");
    crowd.connect(c.voice->source(std::size_t(slot)), true);
    crowd.wait(3);
    snap("duel-mic-back");
    press(Action::confirm);
    expect(!crowd.video.paused && g.stage == Stage::playing, "and goes on");
    press(Action::menu);
    snap("duel-pause");
    crowd.go(Direction::up);
    press(Action::confirm);
    expect(on(app::kGamesScreen) && g.stage == Stage::interrupted, "stopped by the host");
    crowd.wait(5);
    snap("interrupted");
    press(Action::confirm);
    expect(g.stage == Stage::intro, "again");
    crowd.picture("dark");
    crowd.wait(30);
    sing();
    crowd.wait(60);
    next();
    for (int i = 0; i < 3 && g.active(); ++i)
    {
        round();
        next();
    }
    expect(g.winners() == std::vector<int>{ids[1]}, "Duel winner");
    crowd.wait(90);
    snap("duel-winner");
    expect(s.player(ids[1])->best.size() >= 1, "whole songs are performances");

    // ---- Battle of the Bands ----
    Rules battle;
    battle.battle = 1;
    start(Mode::battle, ids, battle);
    snap("battle-details");
    show(Page::teams);
    snap("teams");
    show(Page::setup);
    begin();
    for (int i = 0; i < 5 && g.active(); ++i)
    {
        const bool relay = g.round()->relay;
        if (relay && i == 1)
        {
            pick();
            snap("battle-relay-intro");
            crowd.picture("busy");
            sing({{9, "battle-relay"}});
            crowd.picture("dark");
            crowd.wait(230);
            snap("battle-relay-results");
        }
        else if (g.round()->kind == Challenge::duet)
        {
            pick();
            snap("battle-duet-intro");
            sing({{12, "battle-duet"}});
            crowd.wait(230);
            snap("battle-duet-results");
        }
        else
            round(i == 0 ? "battle" : i == 4 ? "battle-finale" : "");
        next();
    }
    expect(g.stage == Stage::finished, "Battle ends");
    expect(g.teams[0].score + g.teams[1].score == 6000, "all points given");
    crowd.wait(150);
    snap("battle-winner");
    show(Page::standings);
    snap("battle-standings");

    // ---- King of the Stage ----
    Rules king;
    king.source = 1;
    king.rounds = 3;
    king.opening = 1;
    king.tie = int(Tie::keep);
    start(Mode::king, {ids[1], ids[3], ids[0], ids[4], ids[6]}, king);
    begin();
    round("king-first");
    next();
    pick();
    snap("king-challenger");
    sing({{12, "king-singing"}});
    crowd.wait(170);
    snap("king-dethroned");
    show(Page::standings);
    snap("king-queue");
    show(Page::results);
    next();
    round();
    next();
    expect(g.stage == Stage::finished && g.winners() == std::vector<int>{ids[0]}, "King winner");
    crowd.wait(90);
    snap("king-winner");

    // ---- Last Singer Standing, closed and gone on with ----
    Rules last;
    last.source = 1;
    last.format = 1;
    last.lives = 2;
    last.progressive = 1;
    start(Mode::last, {ids[0], ids[2], ids[5], ids[7]}, last);
    snap("last-details");
    begin();
    pick();
    snap("last-intro");
    sing({{12, "last-singing"}});
    crowd.wait(120);
    snap("last-at-risk");
    crowd.wait(120);
    snap("last-lives");
    next();
    round();
    expect(!g.round()->left.empty(), "somebody is out");
    snap("last-elimination");
    next();
    show(Page::standings);
    snap("last-standings");
    show(page_for(g));
    pick();
    // The game is closed in the middle of the song and opened again.
    press(Action::confirm);
    crowd.wait(200);
    app.show(app::kHomeScreen);
    g.recover();
    expect(g.stage == Stage::interrupted && g.counted == 2, "recovered");
    ctl.recover = true;
    ctl.page = app::party::Page::recovery;
    app.show(app::kPartyScreen);
    crowd.wait(4);
    snap("party-recovery");
    press(Action::confirm);
    crowd.wait(4);
    expect(on(app::kGamesScreen) && !ctl.recover, "the party goes on with its game");
    snap("recovery");
    press(Action::confirm);
    for (int i = 0; i < 8 && g.active(); ++i)
    {
        const bool final = g.in() == 2;
        round(final && i > 1 && g.member(ids[2])->lives == 1 ? "final" : "");
        next();
    }
    expect(g.stage == Stage::finished && g.winners() == std::vector<int>{ids[0]}, "Last winner");
    crowd.wait(90);
    snap("last-winner");
    show(Page::hub);
    snap("menu-tonight");
    expect(s.trophies.size() == 5, "five games tonight");

    // ---- sixteen singers, and reduced motion ----
    for (int i = 8; i < 16; ++i)
        ids.push_back(s.create("Guest " + std::to_string(i + 1), true));
    Rules many;
    many.source = 1;
    c.settings.reduced_motion = true;
    start(Mode::battle, ids, many);
    show(Page::teams);
    snap("teams-sixteen");
    start(Mode::last, ids, many);
    begin();
    for (int i = 0; i < 120 && g.stage == Stage::song; ++i)
        crowd.tick();
    g.deal({0, 1, 2, 3});
    show(page_for(g));
    snap("last-sixteen-intro");
    for (int acts = 0; acts < 8 && g.stage == Stage::intro; ++acts)
    {
        g.go(Stage::loading);
        g.go(Stage::playing);
        std::vector<Cast> results;
        for (auto &x : g.round()->cast)
            if (!x.done && x.act == g.round()->act_index())
            {
                results.push_back(x);
                results.back().valid = true;
                results.back().tally.out = 10000000;
                results.back().tally.got =
                    std::int64_t(std::max(.1, skill(x.id)) * 1e7) - x.id * 10000;
            }
        g.finish_act(g.round()->act()->id, results);
    }
    show(page_for(g));
    snap("last-sixteen-results");
    show(Page::standings);
    snap("sixteen-standings");
    c.settings.reduced_motion = false;
    app.show(app::kHomeScreen);

    // Ordinary karaoke is as it was.
    g.cancel();
    const auto &song = c.songs->library()->songs().front();
    crowd.sing_chart(chart(song.id), song.id, {app::Part{true}, app::Part{}},
                     [](int, double) -> std::optional<double> { return 0.; });
    for (int i = 0; i < 8000 && on(app::kKaraokeScreen); ++i)
        crowd.tick();
    expect(on(app::kResultsScreen), "ordinary results");
    s.end();
    ctl = {};
    app.show(app::kHomeScreen);
    return ok;
}
} // namespace hui::host
