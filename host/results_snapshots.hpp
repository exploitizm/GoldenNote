// GoldenNote - Inspect the actual handoff and stage score combinations offline.
// Copyright (C) 2026 GoldenNote contributors
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once
#include "app/app.hpp"
#include "app/screens.hpp"
#include "fake_song_video.hpp"
#include "fake_mic.hpp"
#include <algorithm>

namespace hui::app
{
struct ResultsSnapshots
{
    static bool on(App &game, size_t index)
    {
        return game.current_ == index;
    }
    static Results &results(App &game)
    {
        return game.context_.results;
    }
    static void change_before_exit(App &game)
    {
        game.settings_.automatic_song_updates = false;
        game.settings_changed_ = true;
    }
    static Settings &settings(App &game)
    {
        return game.context_.settings;
    }
    static audio::VoiceInput &voice(App &game)
    {
        return game.voice_;
    }
    static bool records(App &game, ::karaoke::MemoryFileSystem &fs, auto capture, int &best)
    {
        host::FakeMic mic(0);
        host::FakeSongVideo video;
        game.set_mic(&mic);
        game.set_song_video(&video);
        auto &c = game.context_;
        c.high_scores.load(fs, "/fake");
        c.settings.difficulty = ::karaoke::Difficulty::Normal;
        auto tick = [&](Direction nav = Direction::none, uint32_t button = 0)
        {
            InputFrame in;
            in.connected = true;
            in.nav = nav;
            in.pressed = button;
            game.update(in, .016f);
        };
        auto confirm = [&] { tick(Direction::none, action_bit(Action::confirm)); };
        auto picture = [&](const char *name)
        {
            for (int i = 0; i < 50; ++i)
                tick();
            capture(game, std::string("record-") + name);
        };
        game.show(kSongBrowserScreen);
        tick();
        confirm();
        bool ok = on(game, kSongSetupScreen);
        if (best)
        {
            auto stored = c.high_scores.find(c.song_id, {});
            ok &= stored && stored->score == best;
            picture("restart");
        }
        else
        {
            picture("empty");
            auto sing = [&](int frames)
            {
                confirm();
                ok &= on(game, kKaraokeScreen);
                video.state = Playback::ready;
                for (int i = 0; i < 640 && on(game, kKaraokeScreen); ++i)
                {
                    mic.set_silent(i < frames ? 0 : 4);
                    video.clock_s += .016;
                    tick();
                }
                mic.set_silent(0);
                for (int i = 0; i < 200; ++i)
                    tick();
                return ok && on(game, kResultsScreen) && c.results.singers.size() == 1;
            };
            for (int frames : {170, 100, 230})
            {
                ok &= sing(frames);
                if (!ok)
                    break;
                auto &s = c.results.singers.front();
                int score = s.points.score;
                if (!best)
                    ok &= score > 0 && s.record == Record::first;
                else if (frames == 100)
                    ok &= score < best && s.record == Record::held && s.best == best;
                else
                    ok &= score > best && s.record == Record::improved && s.best == best;
                picture(!best ? "first" : frames == 100 ? "held" : "improved");
                best = std::max(best, score);
            }
            tick(Direction::right);
            confirm();
            ok &= on(game, kSongSetupScreen);
            picture("normal");
            for (int i = 0; i < 3; ++i)
                tick(Direction::up);
            tick(Direction::right);
            picture("hard");
            ok &= c.settings.difficulty == ::karaoke::Difficulty::Hard &&
                  !c.high_scores.find(c.song_id, {true, 0, ::karaoke::Difficulty::Hard});
            tick(Direction::left);
            tick(Direction::left);
            for (int i = 0; i < 3; ++i)
                tick(Direction::down);
            if (sing(130))
            {
                auto &s = c.results.singers.front();
                ok &= s.record == Record::first && s.part.difficulty == ::karaoke::Difficulty::Easy;
                tick(Direction::right);
                confirm();
                picture("easy");
                for (int i = 0; i < 3; ++i)
                    tick(Direction::up);
                tick(Direction::right);
            }
            else
                ok = false;
            tick(Direction::down);
            tick(Direction::right);
            picture("other-part");
        }
        game.show(kHomeScreen);
        game.set_mic(nullptr);
        game.set_song_video(nullptr);
        return ok;
    }
    static SingerResult singer(int number, int score, int count = 80)
    {
        SingerResult s;
        s.number = number;
        s.color = singer_color(number);
        s.points.score = score;
        s.points.scorable = s.heard = true;
        s.rating = ::karaoke::rating_word(score, {});
        for (int i = 0; i < count; ++i)
        {
            double accuracy =
                std::clamp(score / 10000. + ((i * 17 + number * 3) % 29 - 15) * .025, .01, .99);
            s.lines.push_back({{accuracy, 1. + i % 3}, "Hold the light for me"});
        }
        s.lines[2] = {{1, 4}, "Follow the tide"};
        return s;
    }
    static void picture(App &game, auto capture, auto tick, const char *name, bool middle)
    {
        game.context_.settings.reduced_motion = !middle;
        game.show(kSongBrowserScreen);
        game.show(kResultsScreen);
        if (middle)
            for (int i = 0; i < 94; ++i)
                tick();
        capture(game, std::string("results-") + name);
    }
    static void pictures(App &game, auto capture, auto tick)
    {
        auto &r = results(game);
        auto saved = r;
        auto &reduced = game.context_.settings.reduced_motion;
        bool previous = reduced;
        const auto show = [&](const char *name, bool middle = false)
        { picture(game, capture, tick, name, middle); };
        r.singers = {singer(1, 1420, 7)};
        show("low");
        r.singers = {singer(1, 5316)};
        show("middle");
        r.singers[0].lines[2].lyric = "Ночь над рекой";
        show("cyrillic");
        r.singers = {singer(1, 9620)};
        show("counting", true);
        show("legendary");
        r.singers.push_back(singer(2, 7100));
        show("winner");
        auto original = r;
        HighScores scores;
        r.finished = true;
        r.singers = {singer(1, 6120)};
        scores.record(r, 1);
        r.singers = {singer(1, 7120), singer(2, 8450)};
        scores.record(r, 2);
        show("record-two");
        r = std::move(original);
        r.singers[1] = singer(2, 9620);
        show("draw");
        r.singers[0] = singer(1, 10000);
        r.singers[0].lines[2].lyric = "Hold the light for me";
        r.singers[1] = singer(2, 3540, 7);
        show("duet");
        r.singers.push_back(singer(3, 6734));
        r.singers.push_back(singer(4, 1820));
        show("four");
        r.singers.resize(1);
        r.title =
            "Every little window on the waterfront is glowing while the last boat drifts away";
        show("long");
        game.show(kSongBrowserScreen);
        reduced = previous;
        r = std::move(saved);
    }
    // Three and four singers: draws, silence and records.
    static void crowd(App &game, auto capture, auto tick)
    {
        auto &r = results(game);
        auto saved = r;
        const bool previous = game.context_.settings.reduced_motion;
        const auto show = [&](const char *name, bool middle = false)
        { picture(game, capture, tick, name, middle); };
        HighScores scores;
        r.finished = true;
        r.singers = {singer(1, 10000), singer(2, 3540, 7), singer(3, 6734), singer(4, 1820)};
        show("four-counting", true);
        r.singers[2] = singer(3, 10000);
        show("four-draw");
        r.singers[1] = singer(2, 10000);
        show("four-draw-three");
        r.singers[3] = singer(4, 10000);
        show("four-draw-all");
        r.singers[0].heard = false;
        r.singers[0].mic = audio::VoiceState::none;
        r.singers[2] = singer(3, 8640);
        r.singers[3].heard = false;
        r.singers[3].mic = audio::VoiceState::connected;
        show("four-two-unheard");
        r.singers = {singer(1, 7120), singer(2, 8450), singer(3, 2950), singer(4, 5030)};
        scores.record(r, 1);
        r.singers[1] = singer(2, 10000);
        r.singers[0].record = r.singers[2].record = r.singers[3].record = Record::none;
        scores.record(r, 2);
        show("record-four");
        r.singers.pop_back();
        show("three");
        for (auto &s : r.singers)
            s.heard = false;
        show("three-unheard");
        game.show(kSongBrowserScreen);
        game.context_.settings.reduced_motion = previous;
        r = std::move(saved);
    }
};
} // namespace hui::app
