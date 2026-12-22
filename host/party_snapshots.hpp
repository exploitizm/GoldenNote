// GoldenNote - Local karaoke parties and singer profiles.
// Copyright (C) 2026 GoldenNote contributors
// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "app/app.hpp"
#include "app/song_library.hpp"
#include "app/screens.hpp"
#include <cstdio>
namespace hui::app
{
struct PartySnapshots
{
    static bool first_frame(App &app)
    {
        // Home changes screens at the end of update. Draw before Party gets its first update.
        app.show(kHomeScreen);
        InputFrame in;
        in.connected = true;
        in.nav = Direction::down;
        for (int i = 0; i < 4; ++i)
            app.update(in, .016f);
        in.nav = Direction::none;
        in.pressed = action_bit(Action::confirm);
        app.update(in, .016f);
        if (app.current_screen() != kPartyScreen || app.context_.party.page != party::Page::create)
            return false;
        app.rehearse();
        app.show(kHomeScreen);
        return true;
    }

    static bool render(App &app, auto save, auto &video)
    {
        using namespace party;
        auto &ctl = app.context_.party;
        auto &s = ctl.state;
        bool ok = false;
        auto show = [&](Page p, const char *name)
        {
            app.show(kHomeScreen);
            ctl.page = p;
            app.show(kPartyScreen);
            for (int i = 0; i < 24; i++)
                app.update({}, 1.f / 60);
            save(app, name);
        };
        auto a = s.create("Alex", false), b = s.create("Jamie", false);
        show(Page::profiles, "party-profiles");
        InputFrame in;
        in.pressed = action_bit(Action::confirm);
        in.nav = Direction::down;
        app.update(in, .02f);
        in.nav = Direction::none;
        app.update(in, .02f);
        for (int i = 0; i < 24; ++i)
            app.update({}, .016f);
        save(app, "party-new-profile");
        show(Page::create, "party-create");
        s.begin();
        net::ServerStatus demo;
        demo.state = net::ServerState::running;
        // Reserved .invalid address keeps captures independent of the machine and LAN.
        std::snprintf(demo.link, sizeof(demo.link), "https://party.invalid:8443/?c=ABCDEFGH");
        app.context_.voice->sync(demo);
        s.player(a)->here = s.player(b)->here = s.player(a)->joined = s.player(b)->joined = true;
        for (auto &song : app.song_library().library()->songs())
        {
            s.request(song, b, {a, b});
            if (s.queue.size() == 6)
                break;
        }
        if (s.queue.size() >= 2)
        {
            s.start(s.next());
            s.complete(s.current.id, {8170, 9160}, 218);
            show(Page::recovery, "party-recovery");
            show(Page::dashboard, "party-dashboard");
            s.queue.back().pending = true;
            show(Page::pending, "party-requests");
            s.queue.back().pending = false;
            show(Page::queue, "party-queue");
            in.nav = Direction::down;
            app.update(in, .02f);
            app.update(in, .02f);
            in.nav = Direction::none;
            app.update(in, .02f);
            save(app, "party-assignment");
            s.options.scoring = false;
            show(Page::up, "party-next");
            show(Page::results, "party-results");
            show(Page::board, "party-board");
            // Exercise the real screen transitions without media access.
            s.options.countdown = 1;
            ctl.page = Page::up;
            app.show(kHomeScreen);
            app.show(kPartyScreen);
            auto tick = [&](int n)
            {
                for (int i = 0; i < n; ++i)
                    app.update({}, .016f);
            };
            tick(68);
            ok = video.opened && app.current_screen() == kKaraokeScreen;
            save(app, "party-playback");
            video.state = Playback::failed;
            tick(325);
            ok &= !video.opened && s.history.size() == 1;
            tick(65);
            ok &= video.opened;
            video.state = Playback::ready;
            tick(2);
            auto tap = [&](Action a)
            {
                InputFrame frame;
                frame.pressed = action_bit(a);
                app.update(frame, .016f);
            };
            tap(Action::menu);
            tap(Action::page_next);
            tick(15);
            ok &= video.opened && video.paused && ctl.page == Page::dashboard;
            save(app, "party-controls");
            tap(Action::back);
            tap(Action::menu);
            ok &= video.opened && !video.paused;
            video.state = Playback::ended;
            tick(50);
            ok &= s.history.size() == 2 && app.current_screen() == kPartyScreen && !video.opened;
            if (!ok)
                std::fprintf(stderr,
                             "Party transitions failed screen %zu history %zu remaining %zu\n",
                             app.current_screen(), s.history.size(), s.queue.size());
            s.end();
            show(Page::summary, "party-summary");
        }
        app.context_.voice->sync({});
        ctl = {};
        app.show(kHomeScreen);
        return ok;
    }
};
} // namespace hui::app
