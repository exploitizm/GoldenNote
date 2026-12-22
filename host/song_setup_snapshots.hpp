// GoldenNote - Song setup.
// Copyright (C) 2026 GoldenNote contributors
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once
#include "karaoke_snapshots.hpp"
#include "karaoke/timing.hpp"

namespace hui::app
{
struct SetupSnapshots
{
    static Context &context(App &game)
    {
        return game.context_;
    }
    static bool run(App &game, ::karaoke::MemoryFileSystem &fs, auto capture, auto wait)
    {
        host::FakeMic mic(0);
        host::FakeSongVideo video;
        game.set_mic(&mic);
        game.set_song_video(&video);
        auto &c = game.context_;
        auto &songs = game.song_library();
        auto tick = [&](Direction nav = Direction::none, uint32_t button = 0)
        {
            InputFrame in;
            in.connected = true;
            in.pressed = button;
            in.nav = nav;
            game.update(in, .016f);
        };
        auto press = [&](Action a) { tick(Direction::none, action_bit(a)); };
        auto confirm = [&] { press(Action::confirm); };
        auto snap = [&](const char *suffix)
        {
            for (int i = 0; i < 50; ++i)
                tick();
            capture(game, std::string("setup-") + suffix);
        };
        bool ok = true;
        using State = SongPreview::State;
        for (State state : {State::waiting, State::loading, State::playing, State::fading})
        {
            game.show(kHomeScreen);
            game.update({}, 4.f);
            game.show(kSongBrowserScreen);
            tick();
            if (state >= State::loading)
            {
                game.update({}, 1.f);
                ok &= video.opened && video.cap == 360 && video.clock_s == 50.75;
            }
            if (state >= State::playing)
            {
                video.state = Playback::ready;
                tick();
                game.update({}, .5f);
            }
            if (state == State::fading)
                game.update({}, 29.25f);
            ok &= c.preview.state() == state;
            confirm();
            ok &= !video.opened && game.current_ == kSongSetupScreen;
            confirm();
            ok &= game.current_ == kKaraokeScreen && video.opened && video.cap == 0 &&
                  video.video_id == "PKfake91000" && video.clock_s == 2 &&
                  game.video_gain() == Settings::gain(game.settings().video_volume);
            std::fprintf(stderr, "Preview X state %d: %s\n", static_cast<int>(state),
                         ok ? "ok" : "failed");
        }
        game.show(kSongBrowserScreen);
        tick();
        confirm();
        snap("solo");
        tick(Direction::up);
        snap("solo-singer2");
        tick(Direction::up);
        snap("solo-singer1");
        tick(Direction::up);
        snap("solo-difficulty");
        tick(Direction::left);
        snap("easy");
        tick(Direction::right);
        for (int i = 0; i < 3; ++i)
            tick(Direction::down);
        mic.set_silent(4);
        snap("muted");
        mic.set_silent(1);
        snap("no-mic");
        confirm();
        ok &= game.current_ == kKaraokeScreen && video.opened && c.parts[0].on;
        game.show(kSongBrowserScreen);
        confirm();
        mic.set_silent(0);
        press(Action::back);
        tick(Direction::right);
        confirm();
        auto id = c.song_id;
        auto *info = songs.library()->find(id);
        ok = ok && info && info->duet && game.current_ == kSongSetupScreen;
        snap("duet");
        // VoiceInput is mono. Feed the setup screen a second live meter for this picture.
        c.mics.singer[1] = ui::MicState::connected;
        c.mics.level[1] = .45f;
        game.screens_[kSongSetupScreen]->update({}, .016f, game.feedback_);
        capture(game, "setup-two");
        // Keep both meters connected while focus moves through the duet.
        auto &setup = *game.screens_[kSongSetupScreen];
        for (const auto *name :
             {"setup-duet-singer2", "setup-duet-singer1", "setup-duet-difficulty"})
        {
            InputFrame up;
            up.nav = Direction::up;
            setup.update(up, .016f, game.feedback_);
            for (int i = 0; i < 50; ++i)
                setup.update({}, .016f, game.feedback_);
            capture(game, name);
        }
        auto button = [&](Action action)
        {
            InputFrame in;
            in.pressed = action_bit(action);
            setup.update(in, .016f, game.feedback_);
        };
        InputFrame down;
        down.nav = Direction::down;
        setup.update(down, .016f, game.feedback_);
        button(Action::west);
        ok &= std::string_view(setup.hint()).find("Square") == std::string_view::npos;
        button(Action::confirm);
        ok &= std::string_view(setup.hint()).find("change part") == std::string_view::npos;
        button(Action::confirm);
        press(Action::back);
        ok = ok && game.current_ == kSongBrowserScreen;
        confirm();
        ok = ok && game.current_ == kSongSetupScreen && c.song_id == id;
        for (int i = 0; i < 3; ++i)
            tick(Direction::up);
        tick(Direction::right);
        snap("hard");
        tick(Direction::down);
        tick(Direction::right);
        tick(Direction::down);
        tick(Direction::down);
        confirm();
        tick();
        ok = ok && video.opened && game.current_ == kKaraokeScreen;
        std::string bytes;
        if (songs.read_chart(id, bytes))
        {
            SingSession session(::karaoke::parse_chart(bytes), c.parts);
            auto &scorer = session.singers[0].scorer;
            ok = ok && scorer && scorer->song().difficulty == ::karaoke::Difficulty::Hard &&
                 !scorer->song().notes.empty() && scorer->song().notes.front().chart_pitch == 13;
            if (scorer)
            {
                const float pitch = float(::karaoke::pitch_to_hz(13));
                for (int i = 0; i < 200; ++i)
                    scorer->push({i * .005, pitch, 1, -12, true}, 0);
                scorer->finish();
                ok = ok && scorer->running_score() > 9000;
            }
        }
        else
            ok = false;
        video.state = Playback::ready;
        tick();
        press(Action::menu);
        tick(Direction::down);
        tick(Direction::down);
        tick(Direction::down);
        confirm();
        ok = ok && game.current_ == kSongBrowserScreen && !video.opened;
        confirm();
        ok = ok && game.current_ == kSongSetupScreen && c.song_id == id;
        press(Action::back);
        tick(Direction::right);
        confirm();
        snap("long");
        press(Action::back);
        tick(Direction::right);
        confirm();
        snap("cyrillic");
        // No sockets or live links in snapshots.
        press(Action::north);
        ok &= game.current_ == kMicrophonesScreen;
        press(Action::north);
        ok &= game.current_ == kJoinScreen;
        net::ServerStatus status;
        using Phones = net::ServerState;
        auto join = [&](Phones state, const char *suffix)
        {
            status.state = state;
            c.voice->sync(status);
            tick();
            capture(game, std::string("phones-") + suffix);
        };
        join(Phones::stopped, "off");
        join(Phones::starting, "starting");
        join(Phones::unsafe, "unsafe");
        join(Phones::failed, "failed");
        join(Phones::no_network, "network");
        join(Phones::no_port, "port");
        std::snprintf(status.link, sizeof(status.link), "https://192.0.2.1:8443/?c=ABCDEFGH");
        join(Phones::running, "waiting");
        for (int i : {0, 1})
        {
            auto &p = status.phones[i];
            p.used = p.connected = true;
            p.generation = 1;
            p.db = -22 - i * 9;
            p.frames = 1;
            p.last_seen_ns = INT64_MAX / 2;
        }
        join(Phones::running, "connected");
        status.phones[1].connected = false;
        join(Phones::running, "away");
        status.phones[1].connected = true;
        c.voice->sync(status);
        press(Action::back);
        ok &= game.current_ == kMicrophonesScreen;
        press(Action::back);
        ok &= game.current_ == kSongSetupScreen;
        snap("phones"); // and offers to calibrate them
        press(Action::north);
        ok &= c.voice->offered(0) && c.voice->offered(1);
        press(Action::back);
        ok &= game.current_ == kSongSetupScreen;
        snap("phones-again"); // once
        tick(Direction::up);
        confirm();
        confirm();
        snap("phone-controller");
        game.show(kHomeScreen);
        for (int i = 0; i < 50; i++)
            tick();
        capture(game, "home-phones");
        game.show(kSongSetupScreen);
        tick();
        confirm();
        video.state = Playback::ready;
        status.phones[0].connected = false;
        c.voice->sync(status);
        tick();
        capture(game, "sing-phone-away");
        game.stop_phones();
        game.show(kSongSetupScreen);
        fs.remove("/fake/songs/3.txt");
        auto scans = songs.scans_done();
        songs.rescan();
        ok =
            wait(songs, [&] { return songs.scans_done() > scans && !songs.progress().scanning; }) &&
            ok;
        confirm();
        snap("vanished");
        ok = ok && game.current_ == kSongSetupScreen && !songs.library()->find(c.song_id);
        press(Action::back);
        game.set_song_video(nullptr);
        game.set_mic(nullptr);
        return ok && game.current_ == kSongBrowserScreen;
    }
};
} // namespace hui::app
