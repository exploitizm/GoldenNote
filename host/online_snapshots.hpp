// GoldenNote - Deterministic host snapshots for all online room screens and states.
// Copyright (C) 2026 GoldenNote contributors
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

#include "app/app.hpp"
#include "app/screens.hpp"
#include "crowd_snapshots.hpp"
#include "fake_songs.hpp"
#include "online_test_access.hpp"
#include "online/client.hpp"
#include "online/names.hpp"

#include <functional>
#include <string>
#include <vector>

namespace hui::host
{

inline online::SingerIdentity make_id(int place, int first, int second, int number)
{
    online::SingerIdentity id;
    id.place = place;
    id.name = {first, second, number};
    return id;
}

inline void
run_online_snapshots(const std::function<std::unique_ptr<app::App>()> &make_app,
                     const std::function<void(app::App &, const std::string &)> &save_picture,
                     gfx::TextureHost &textures)
{
    using namespace hui::app;
    using namespace hui::online;

    const auto step =
        [](App &app, int frames, Direction nav = Direction::none, std::uint32_t press = 0)
    {
        InputFrame in;
        in.connected = true;
        in.nav = nav;
        in.pressed = press;
        for (int i = 0; i < frames; ++i)
        {
            app.update(in, 1.0f / 60.0f);
            in.nav = Direction::none;
            in.pressed = 0;
        }
    };

    // 1. Not available yet (empty server URL).
    {
        auto app = make_app();
        app->set_online_server("");
        app->show(kOnlineScreen);
        step(*app, 10);
        save_picture(*app, "11-online-unavailable");
    }

    // 2. First-time privacy disclosure screen.
    {
        auto app = make_app();
        app->set_online_server("wss://rooms.example.invalid");
        OnlineSnapshots::context(*app).settings.online_enabled = false;
        app->show(kOnlineScreen);
        step(*app, 10);
        save_picture(*app, "11-online-first-time");
    }

    // 3. Lobby & Joining 5-letter code grid.
    {
        auto app = make_app();
        app->set_online_server("wss://rooms.example.invalid");
        auto &ctx = OnlineSnapshots::context(*app);
        ctx.settings.online_enabled = true;
        OnlineSnapshots::set_names(*app->online_client(),
                                   {{{0, 0, 27}, {4, 12, 8}, {10, 20, 42}, {15, 30, 7}}});
        app->show(kOnlineScreen);
        step(*app, 10);
        save_picture(*app, "11-online-lobby");

        // Move to "Join room" and open the code grid, type "BCD".
        step(*app, 2, Direction::down);
        step(*app, 2, Direction::none, action_bit(Action::confirm));
        step(*app, 2, Direction::none, action_bit(Action::confirm)); // B
        step(*app, 2, Direction::right);
        step(*app, 2, Direction::none, action_bit(Action::confirm)); // C
        step(*app, 2, Direction::right);
        step(*app, 2, Direction::none, action_bit(Action::confirm)); // D
        save_picture(*app, "11-online-joining");
    }

    // 4. Room with 1, 2, and 4 consoles (including away state & long names).
    {
        auto app = make_app();
        app->set_online_server("wss://rooms.example.invalid");
        auto &ctx = OnlineSnapshots::context(*app);
        ctx.settings.online_enabled = true;
        auto *oc = app->online_client();

        RoomSnapshot r1;
        r1.phase = RoomPhase::choosing;
        r1.host = 1;
        r1.consoles.push_back({1, true, "0.1.0", ConsoleState::idle, {make_id(1, 0, 0, 27)}});
        OnlineSnapshots::set_room(*oc, r1, "KPMZQ", 1);
        app->show(kOnlineScreen);
        step(*app, 10);
        save_picture(*app, "11-online-room-1");

        RoomSnapshot r2 = r1;
        r2.consoles.push_back({2,
                               true,
                               "0.1.0",
                               ConsoleState::idle,
                               {make_id(1, 10, 20, 42), make_id(2, 15, 30, 7)}});
        OnlineSnapshots::set_room(*oc, r2, "KPMZQ", 1);
        step(*app, 4);
        save_picture(*app, "11-online-room-2");

        RoomSnapshot r4 = r2;
        r4.consoles.push_back(
            {3, false, "0.1.0", ConsoleState::idle, {make_id(1, 25, 40, 99)}}); // Away
        r4.consoles.push_back({4,
                               true,
                               "0.1.0",
                               ConsoleState::idle,
                               {make_id(1, 50, 60, 11), make_id(2, 70, 80, 88)}});
        OnlineSnapshots::set_room(*oc, r4, "KPMZQ", 1);
        step(*app, 4);
        save_picture(*app, "11-online-room-4");
    }

    // 5. Missing song screen.
    {
        auto app = make_app();
        app->set_online_server("wss://rooms.example.invalid");
        OnlineSnapshots::context(*app).settings.online_enabled = true;
        auto *oc = app->online_client();

        RoomSnapshot rm;
        rm.phase = RoomPhase::preparing;
        rm.host = 1;
        rm.round = RoundInfo{
            1, "0123456789abcdef0123456789abcdef", std::nullopt, std::nullopt, std::nullopt, {}};
        rm.consoles.push_back({1, true, "0.1.0", ConsoleState::ready, {make_id(1, 0, 0, 27)}});
        rm.consoles.push_back({2, true, "0.1.0", ConsoleState::missing, {make_id(1, 10, 20, 42)}});
        OnlineSnapshots::set_room(*oc, rm, "KPMZQ", 2);
        app->show(kOnlineScreen);
        step(*app, 10);
        save_picture(*app, "11-online-missing-song");
    }

    // 6. Error screen.
    {
        auto app = make_app();
        app->set_online_server("wss://rooms.example.invalid");
        OnlineSnapshots::context(*app).settings.online_enabled = true;
        auto *oc = app->online_client();
        OnlineSnapshots::set_state(*oc, ConnectionState::failed,
                                   "The room is full (maximum 4 consoles).");
        app->show(kOnlineScreen);
        step(*app, 10);
        save_picture(*app, "11-online-error");
    }

    // 7. Song setup with others (ready / choosing / missing).
    {
        HeldFileSystem fs(static_cast<std::size_t>(-1));
        fs.memory.add_directory("/fake/songs");
        fs.memory.add_file("/fake/songs/duet/song.txt", crowd_chart(true));
        auto app = make_app();
        app->set_online_server("wss://rooms.example.invalid");
        auto cfg = console_song_library_config(fs, "/fake/cache");
        cfg.roots = {"/fake/songs"};
        app->set_song_library(std::make_unique<SongLibrary>(std::move(cfg)));
        app->song_library().start();
        while (!app->song_library().scanned())
            app->song_library().update();
        auto &ctx = OnlineSnapshots::context(*app);
        ctx.settings.online_enabled = true;
        ctx.song_id = app->song_library().library()->songs().front().id;
        auto *oc = app->online_client();

        RoomSnapshot rp;
        rp.phase = RoomPhase::preparing;
        rp.host = 1;
        rp.round = RoundInfo{1,
                             app->song_library().library()->songs().front().fingerprint,
                             std::nullopt,
                             std::nullopt,
                             std::nullopt,
                             {}};
        rp.consoles.push_back({1, true, "0.1.0", ConsoleState::ready, {make_id(1, 0, 0, 27)}});
        rp.consoles.push_back({2, true, "0.1.0", ConsoleState::ready, {make_id(1, 10, 20, 42)}});
        rp.consoles.push_back({3, true, "0.1.0", ConsoleState::missing, {make_id(1, 25, 40, 99)}});
        rp.consoles.push_back({4, false, "0.1.0", ConsoleState::asked, {make_id(1, 50, 60, 11)}});
        OnlineSnapshots::set_room(*oc, rp, "KPMZQ", 1);
        CrowdVideo fake_vid;
        app->set_song_video(&fake_vid);
        app->show(kSongSetupScreen);
        step(*app, 10);
        save_picture(*app, "11-online-setup-others");
        app->set_song_video(nullptr);
    }

    // 8. Singing online with 1, 2, 3, and 4 local singers + up to 7 remote singers (incl. away &
    //    long names) across solo and duet charts.
    struct SingCase
    {
        const char *name;
        int local_count;
        bool duet;
        int remote_count;
        bool with_away;
    };
    const SingCase sing_cases[] = {
        {"11-online-sing-1-solo", 1, false, 7, false},
        {"11-online-sing-2-duet", 2, true, 6, false},
        {"11-online-sing-3-solo", 3, false, 5, false},
        {"11-online-sing-4-duet", 4, true, 4, true},
    };
    for (const SingCase &sc : sing_cases)
    {
        HeldFileSystem fs(static_cast<std::size_t>(-1));
        fs.memory.add_directory("/fake/songs");
        fs.memory.add_file("/fake/songs/song/song.txt", crowd_chart(sc.duet));
        auto app = make_app();
        app->set_online_server("wss://rooms.example.invalid");
        auto cfg = console_song_library_config(fs, "/fake/cache");
        cfg.roots = {"/fake/songs"};
        app->set_song_library(std::make_unique<SongLibrary>(std::move(cfg)));
        app->song_library().start();
        while (!app->song_library().scanned())
            app->song_library().update();

        Crowd crowd(*app, textures);
        for (int p = 0; p < sc.local_count; ++p)
            crowd.join(p);
        auto &ctx = OnlineSnapshots::context(*app);
        ctx.settings.online_enabled = true;
        ctx.song_id = app->song_library().library()->songs().front().id;
        std::array<online::SingerName, online::kMaxLocalSingers> local_names{};
        for (std::size_t i = 0; i < kMaxSingers; ++i)
        {
            ctx.parts[i].on = static_cast<int>(i) < sc.local_count;
            ctx.parts[i].track = (sc.duet && (i % 2 == 1)) ? 1 : 0;
            ctx.parts[i].difficulty = ::karaoke::Difficulty::Normal;
            local_names[i] = {static_cast<int>(i * 7), static_cast<int>(i * 11),
                              10 + static_cast<int>(i)};
        }
        OnlineSnapshots::set_names(*app->online_client(), local_names);

        // Build room with local console + remote consoles carrying `sc.remote_count` singers.
        RoomSnapshot rs;
        rs.phase = RoomPhase::singing;
        rs.host = 1;
        rs.round = RoundInfo{1,
                             app->song_library().library()->songs().front().fingerprint,
                             std::nullopt,
                             std::nullopt,
                             std::nullopt,
                             {}};
        RoomConsole c1{1, true, "0.1.0", ConsoleState::singing, {}};
        for (int i = 0; i < sc.local_count; ++i)
        {
            c1.singers.push_back({i + 1, local_names[static_cast<std::size_t>(i)]});
            rs.round->singers.push_back({1, i + 1, (sc.duet && (i % 2 == 1)) ? 2 : 1, 1});
        }
        rs.consoles.push_back(std::move(c1));

        std::vector<RemoteSingerState> remotes;
        const std::int64_t now_ms = steady_now_ms();
        int rem_left = sc.remote_count;
        int seat = 2;
        int idx = 0;
        while (rem_left > 0 && seat <= 4)
        {
            const int take = std::min(rem_left, seat == 4 ? rem_left : 3);
            const bool away = sc.with_away && seat == 3;
            RoomConsole rc{seat, !away, "0.1.0", ConsoleState::singing, {}};
            for (int p = 1; p <= take; ++p)
            {
                // Pick long word indices on some entries to exercise truncation.
                const int w1 = (idx * 17 + 3) % static_cast<int>(first_word_count());
                const int w2 = (idx * 23 + 5) % static_cast<int>(second_word_count());
                rc.singers.push_back(make_id(p, w1, w2, 10 + idx * 11));
                rs.round->singers.push_back({seat, p, 1, 1});
                RemoteSingerState st;
                st.seat = seat;
                st.place = p;
                st.score = 8400 - idx * 650;
                st.pos_ms = 11000;
                st.last_heard_ms = away ? (now_ms - 6000) : now_ms;
                st.has_live = true;
                remotes.push_back(st);
                ++idx;
            }
            rs.consoles.push_back(std::move(rc));
            rem_left -= take;
            ++seat;
        }
        OnlineSnapshots::set_room(*app->online_client(), std::move(rs), "KPMZQ", 1,
                                  std::move(remotes));
        app->show(kKaraokeScreen);
        crowd.video.clock_s = 11.2;
        step(*app, 12);
        save_picture(*app, sc.name);
        if (&sc != &sing_cases[0])
            continue;
        // The menu and the lyrics timing while the others sing on: nothing may stop.
        const auto input = [&](Direction nav, std::uint32_t pressed)
        {
            InputFrame in;
            in.connected = true;
            in.nav = nav;
            in.pressed = pressed;
            app->update(in, .016f);
            if (crowd.video.paused)
                std::fprintf(stderr, "Online: the song stopped: failed\n");
        };
        input(Direction::none, action_bit(Action::menu));
        input(Direction::down, 0);
        save_picture(*app, "11-online-sing-menu");
        input(Direction::right, 0);
        save_picture(*app, "11-online-sing-timing");
        if (app->settings().lyrics_ms != 10)
            std::fprintf(stderr, "Online: lyrics timing: failed\n");
        input(Direction::left, 0);
    }

    // 9. Online results for 8 singers (tied 1st place in gold, own in their colours, 1 incomplete).
    {
        auto app = make_app();
        auto &ctx = OnlineSnapshots::context(*app);
        ctx.results = Results{};
        ctx.results.title = "Two Lanterns";
        ctx.results.artist = "Paper Harbor";
        ctx.results.online = {
            {1, 1, 1, 0, "Neon Fox 27", 9420, true},
            {1, 2, 1, -1, "Velvet Thunder 84", 9420, true},
            {3, 1, 2, 1, "Silver Comet 12", 8540, true},
            {4, 3, 1, -1, "Electric Flamingo 99", 7830, true},
            {5, 2, 2, -1, "Golden Sparrow 05", 7210, true},
            {6, 4, 1, -1, "Crystal Dolphin 44", 6690, true},
            {7, 3, 2, -1, "Cosmic Penguin 71", 5120, true},
            {8, 4, 2, -1, "Misty Badger 33", 2940, false},
        };
        app->show(kResultsScreen);
        step(*app, 10);
        save_picture(*app, "11-online-results-8");
    }

    // 10. Late joiner during preparing ("You're in from the next song").
    {
        auto app = make_app();
        app->set_online_server("wss://rooms.example.invalid");
        OnlineSnapshots::context(*app).settings.online_enabled = true;
        RoomSnapshot r;
        r.phase = RoomPhase::preparing;
        r.host = 1;
        r.round = RoundInfo{
            1, "0123456789abcdef0123456789abcdef", std::nullopt, std::nullopt, std::nullopt, {}};
        r.consoles.push_back({1, true, "0.1.0", ConsoleState::ready, {make_id(1, 0, 0, 27)}});
        r.consoles.push_back({2, true, "0.1.0", ConsoleState::idle, {make_id(1, 10, 20, 42)}});
        OnlineSnapshots::set_room(*app->online_client(), std::move(r), "KPMZQ", 2);
        app->show(kOnlineScreen);
        step(*app, 10);
        save_picture(*app, "11-online-next-song");
    }

    // 11. One of three sits out: song setup with that singer off, the room for somebody who
    //     watches, and the results.
    {
        HeldFileSystem fs(static_cast<std::size_t>(-1));
        fs.memory.add_directory("/fake/songs");
        fs.memory.add_file("/fake/songs/duet/song.txt", crowd_chart(true));
        auto app = make_app();
        app->set_online_server("wss://rooms.example.invalid");
        auto cfg = console_song_library_config(fs, "/fake/cache");
        cfg.roots = {"/fake/songs"};
        app->set_song_library(std::make_unique<SongLibrary>(std::move(cfg)));
        app->song_library().start();
        while (!app->song_library().scanned())
            app->song_library().update();
        const auto &song = app->song_library().library()->songs().front();
        Crowd crowd(*app, textures);
        for (int phone = 0; phone < 3; ++phone)
            crowd.join(phone);
        auto &ctx = OnlineSnapshots::context(*app);
        ctx.settings.online_enabled = true;
        ctx.song_id = song.id;
        auto *oc = app->online_client();
        OnlineSnapshots::set_names(*oc, {{{0, 0, 27}, {4, 12, 8}, {10, 20, 42}, {15, 30, 7}}});

        RoomSnapshot room;
        room.phase = RoomPhase::preparing;
        room.host = 1;
        room.consoles = {{1,
                          true,
                          "0.1.0",
                          ConsoleState::have,
                          {make_id(1, 0, 0, 27), make_id(2, 4, 12, 8), make_id(3, 10, 20, 42)}},
                         {2,
                          true,
                          "0.1.0",
                          ConsoleState::ready,
                          {make_id(1, 25, 40, 99), make_id(2, 50, 60, 11), make_id(3, 70, 80, 88)}},
                         {3, true, "0.1.0", ConsoleState::missing, {make_id(1, 15, 30, 7)}}};
        room.round = RoundInfo{1,
                               song.fingerprint,
                               std::nullopt,
                               std::nullopt,
                               std::nullopt,
                               {{2, 1, 1, 1}, {2, 3, 2, 2}}};
        OnlineSnapshots::set_room(*oc, room, "KPMZQ", 1);
        app->show(kSongSetupScreen);
        crowd.wait(10);
        crowd.go(Direction::up, 3);
        crowd.press(Action::west);
        crowd.wait(40);
        save_picture(*app, "11-online-setup-one-off");

        // The song runs: the choice above is in the round.
        room.phase = RoomPhase::singing;
        room.round->singers = {{1, 1, 1, 1}, {1, 3, 1, 1}, {2, 1, 1, 1}, {2, 3, 2, 2}};
        room.consoles[0].state = room.consoles[1].state = ConsoleState::singing;
        room.consoles[2].state = ConsoleState::out;
        std::vector<RemoteSingerState> scores;
        int points = 4200;
        for (const RoundSinger &singer : room.round->singers)
        {
            RemoteSingerState state;
            state.seat = singer.seat;
            state.place = singer.place;
            state.score = points -= 350;
            state.pos_ms = 11000;
            state.last_heard_ms = steady_now_ms() + 60000;
            state.has_live = true;
            scores.push_back(state);
        }
        const RoomSnapshot song_over = [&]
        {
            RoomSnapshot over = room;
            over.phase = RoomPhase::choosing;
            over.round.reset();
            for (RoomConsole &console : over.consoles)
                console.state = ConsoleState::idle;
            over.last = LastRoundInfo{1,
                                      song.fingerprint,
                                      LastReason::sung,
                                      {{1, 1, 1, 1, {0, 0, 27}, 9120, true},
                                       {1, 3, 1, 1, {10, 20, 42}, 7430, true},
                                       {2, 1, 1, 1, {25, 40, 99}, 8260, true},
                                       {2, 3, 2, 2, {70, 80, 88}, 5980, true}}};
            return over;
        }();
        {
            // Console 3 hasn't got the song and watches.
            auto watching = make_app();
            watching->set_online_server("wss://rooms.example.invalid");
            OnlineSnapshots::context(*watching).settings.online_enabled = true;
            OnlineSnapshots::set_room(*watching->online_client(), room, "KPMZQ", 3, scores);
            watching->show(kOnlineScreen);
            step(*watching, 10);
            save_picture(*watching, "11-online-room-one-out");
        }
        scores.erase(scores.begin(), scores.begin() + 2);
        OnlineSnapshots::set_room(*oc, room, "KPMZQ", 1, std::move(scores));
        crowd.wait(20);
        OnlineSnapshots::set_room(*oc, song_over, "KPMZQ", 1);
        crowd.wait(40);
        save_picture(*app, "11-online-results-one-out");
    }
}

} // namespace hui::host
