// GoldenNote - Offline screen flow and drawing benchmark.
// Copyright (C) 2026 GoldenNote contributors
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once
#include "fake_song_video.hpp"
#include "fake_mic.hpp"
#include "online_test_access.hpp"
#include "results_snapshots.hpp"
#include "timing_snapshots.hpp"
#include "yt/service.hpp"
#include "app/app.hpp"
#include "app/screens.hpp"
#include "app/song_library.hpp"
#include <chrono>

namespace hui::host
{
inline std::string performance_chart()
{
    std::string chart = R"(#TITLE:Signal Bay
#ARTIST:The Night Ferries
#BPM:120
#GAP:2000
#VIDEO:v=PKfake91000
P1
: 0 4 9 Hold
* 4 4 9  the
: 8 4 12  light
R 12 4 14  for
F 16 4 7  me
: 20 4 9 ~
- 24
: 24 8 9 Every little window on the waterfront is glowing while the last boat drifts away
- 32
: 32 4 9 Ночь
: 36 4 14  над
: 40 4 16  рекой
- 44
)";
    for (int i = 0; i < 10000; ++i)
    {
        chart += ": " + std::to_string(44 + i * 2) + " 2 9  la\n";
        if (i % 8 == 7)
            chart += "- " + std::to_string(46 + i * 2) + "\n";
    }
    return chart + R"(P2
: 0 4 6 Follow
G 4 4 13  the
: 8 8 8  tide
- 16
: 16 8 8 All the way home
E
)";
}
// The others online (T-070), in others_snapshots.hpp, which crowd_snapshots.hpp brings in.
template <class Capture>
bool others(app::App &game, ::karaoke::MemoryFileSystem &fs, gfx::TextureHost &textures,
            Capture capture);
inline bool performances(app::App &game, ::karaoke::MemoryFileSystem &fs,
                         gfx::TextureHost &textures, auto capture)
{
    FakeSongVideo video;
    FakeMic mic(0);
    game.set_mic(&mic);
    game.set_song_video(&video);
    bool ok = true;
    auto tick = [&](std::uint32_t button = 0, Direction nav = Direction::none)
    {
        InputFrame in;
        in.connected = true;
        in.pressed = button;
        in.nav = nav;
        game.update(in, .016f);
    };
    auto press = [&](Action a) { tick(action_bit(a)); };
    auto snap = [&](const char *name) { capture(game, std::string("sing-") + name); };
    auto left = [&]() { ok = ok && !game.listening() && !video.opened && !game.wants_quit(); };
    auto start = [&](bool injected = false)
    {
        game.show(app::kSongBrowserScreen);
        press(Action::confirm);
        if (injected)
            game.show(app::kKaraokeScreen); // Keep the host-only sparse and extra slots.
        else
            press(Action::confirm);
        tick();
        ok = ok && video.opened && game.listening();
    };
    game.show(app::kKaraokeScreen);
    snap("no-song");
    press(Action::back);
    left();
    start();
    snap("loading");
    video.state = app::Playback::ready;
    auto play = [&](double target)
    {
        while (video.clock_s < target)
        {
            if (video.paused)
                return;
            video.clock_s += .016;
            tick();
        }
    };
    play(.4);
    snap("cue");
    play(2.85);
    snap("solo");
    // All three Note names settings on the exact same moment (also captured in PS4 GLES2).
    {
        auto &settings = app::ResultsSnapshots::settings(game);
        const auto saved = settings.note_names;
        for (const auto &[mode, tag] : {std::pair{NoteNames::off, "notes-off"},
                                        {NoteNames::song, "notes-song"},
                                        {NoteNames::song_and_sung, "notes-both"}})
        {
            settings.note_names = mode;
            tick();
            snap(tag);
        }
        settings.note_names = saved;
    }
    // Keep the clock still across the four backgrounds. Leave white up for
    // the pause, buffering and microphone checks.
    auto pictures = [&](std::string mode)
    {
        for (std::string scene : {"busy", "dark", "classic", "bright"})
        {
            video.width = 640;
            video.height = scene == "classic" ? 480 : 360;
            std::vector<std::uint8_t> pixels;
            pixels.reserve(video.width * video.height * 4);
            for (int y = 0; y < video.height; ++y)
                for (int x = 0; x < video.width; ++x)
                {
                    // Diagonal stripes against a checkerboard, a night skyline
                    // and a warm sunset with a round sun to check aspect ratio.
                    unsigned rgb = 0xffffff;
                    if (scene == "busy")
                        rgb = (x / 15 + y / 19) % 2
                                  ? ((x + y) % 23 < 10 ? 0xffffff : 0x060414)
                                  : ((x - y + 640) % 33 < 16 ? 0xffbb21 : 0x0063ac);
                    if (scene == "dark")
                        rgb = y > 245 + (x / 31 * 53) % 70
                                  ? (x % 13 < 4 && y % 17 < 5 ? 0xffcc78 : 0x060514)
                                  : 0x090824 + y / 9;
                    if (scene == "classic")
                        rgb = (x - 320) * (x - 320) + (y - 224) * (y - 224) < 90 * 90 ? 0xffefad
                              : y < 280 ? 0xb53166 + y / 4 * 0x10100
                                        : 0x27245c;
                    pixels.insert(pixels.end(), {std::uint8_t(rgb >> 16), std::uint8_t(rgb >> 8),
                                                 std::uint8_t(rgb), 255});
                }
            video.texture = textures.create_texture(video.width, video.height, pixels.data());
            ok = ok && video.texture != 0;
            capture(game, "sing-" + mode + "-" + scene);
            if (scene != "bright")
            {
                textures.release_texture(video.texture);
                video.texture = 0;
            }
        }
    };
    pictures("solo");
    snap("bright");
    press(Action::menu);
    snap("pause");
    ok = ok && video.paused && !game.wants_quit();
    press(Action::back);
    ok = ok && !video.paused;
    video.buffering = true;
    tick();
    snap("buffering");
    video.buffering = false;
    mic.set_silent(4);
    tick();
    snap("muted");
    mic.set_silent(0);
    textures.release_texture(video.texture);
    video.texture = 0;
    play(5.3);
    snap("long");
    play(6.7);
    snap("cyrillic");
    double ms = 0;
    for (int i = 0; i < 600; ++i)
    {
        video.clock_s += .016;
        auto before = std::chrono::steady_clock::now();
        tick();
        game.rehearse();
        ms += std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - before)
                  .count();
    }
    std::fprintf(stderr, "sing benchmark %zu notes, %.4f ms/update + draw lists (600 frames)\n",
                 ::karaoke::parse_chart(performance_chart()).note_count(), ms / 600);
    using Checks = app::ResultsSnapshots;
    auto finish = [&]
    {
        video.state = app::Playback::ended;
        for (int i = 0; i < 32; ++i)
            tick();
        left();
        ok = ok && Checks::on(game, app::kResultsScreen);
    };
    finish();
    auto &results = Checks::results(game);
    auto id = results.id;
    ok = ok && !game.song_library().played().empty() && results.singers.size() == 1 &&
         results.singers.front().points.score > 0 && !results.singers.front().lines.empty();
    press(Action::confirm);
    left();
    ok = ok && Checks::on(game, app::kResultsScreen);
    snap("end");
    press(Action::confirm);
    ok = ok && video.opened && game.listening() && !video.paused && video.clock_s == 0;
    mic.set_silent(4);
    video.state = app::Playback::ready;
    play(.5);
    finish();
    ok = ok && results.singers.size() == 1 && !results.singers.front().heard &&
         results.singers.front().points.score == 0 && results.singers.front().rating.empty();
    snap("unheard");
    tick(0, Direction::right);
    press(Action::confirm);
    ok = ok && Checks::on(game, app::kSongSetupScreen);
    for (bool circle : {false, true})
    {
        press(Action::confirm);
        video.state = app::Playback::ready;
        play(.5);
        finish();
        if (circle)
            press(Action::back);
        else
        {
            tick(0, Direction::right);
            tick(0, Direction::right);
            press(Action::confirm);
        }
        ok = ok && Checks::on(game, app::kSongBrowserScreen) && results.id == id;
        press(Action::confirm);
        ok = ok && Checks::on(game, app::kSongSetupScreen);
    }
    mic.set_silent(0);
    Checks::pictures(game, capture, tick);
    for (size_t track : {0u, 1u})
    {
        game.set_parts({app::Part{true}, app::Part{true, track}});
        start(true);
        video.state = app::Playback::ready;
        if (track)
        {
            play(.4);
            snap("duet-cue");
        }
        play(2.85);
        snap(track ? "duet" : "two");
        pictures(track ? "duet" : "two");
        textures.release_texture(video.texture);
        video.texture = 0;
        game.show(app::kSongBrowserScreen);
        left();
    }
    // Exercise overflow and sparse slots without asking VoiceInput for missing channels.
    app::Parts parts;
    parts.fill(app::Part{true});
    for (bool sparse : {false, true})
    {
        if (sparse)
        {
            parts[0].on = false;
            parts[1].on = false;
        }
        game.set_parts(parts);
        start(true);
        video.state = app::Playback::ready;
        play(.4);
        game.rehearse();
        game.show(app::kSongBrowserScreen);
        left();
    }
    game.set_parts({app::Part{true}, app::Part{}});
    start();
    video.state = app::Playback::ready;
    play(2.85);
    ok = timing_in_pause(game, video, tick, capture) && ok;
    game.show(app::kSongBrowserScreen);
    left();
    start();
    video.state = app::Playback::failed;
    video.detail = "network";
    tick();
    snap("network");
    press(Action::back);
    left();
    start();
    video.state = app::Playback::failed;
    video.detail = "login_required";
    tick();
    snap("login");
    press(Action::confirm);
    left();
    // ---- T-069: all three reasons on karaoke, setup, online setup, quiet hints & online login
    // ----
    {
        auto &ctx = app::OnlineSnapshots::context(game);
        const auto expect = [&](bool cond, const char *what)
        {
            if (!cond)
                std::fprintf(stderr, "T-069 flow check failed: %s\n", what);
            ok = ok && cond;
        };
        const auto settle_frames = [&](int n = 20)
        {
            for (int i = 0; i < n; ++i)
                tick();
        };

        // 1. Karaoke unavailable (network and login were already captured above).
        ctx.service.inject_signed_in(false);
        start();
        video.state = app::Playback::failed;
        video.detail = "Video unavailable";
        tick();
        snap("fail-unavailable");
        press(Action::back);
        left();

        for (const auto &[detail, name] : {std::pair{"http: status 403", "fail-forbidden"},
                                           std::pair{"incomplete_player", "fail-incomplete"}})
        {
            start();
            ctx.youtube_wants_sign_in = true;
            video.state = app::Playback::failed;
            video.detail = detail;
            tick();
            expect(!ctx.youtube_wants_sign_in, "new error clears the old sign-in hint");
            snap(name);
            press(Action::back);
            left();
        }

        // 1b. A refused preview raises the quiet line once; a song that plays takes it down
        // for good (previews rest for ten minutes after a refusal and must not raise it again).
        {
            auto &previews = ctx.settings.song_previews;
            const auto saved_previews = previews;
            previews = PreviewMode::on;
            ctx.youtube_wants_sign_in = false;
            game.show(app::kSongBrowserScreen);
            settle_frames(60); // the preview's rest on a tile
            expect(video.opened, "preview opens on the focused tile");
            video.state = app::Playback::failed;
            video.detail = "Sign in to confirm you're not a bot";
            tick();
            expect(ctx.youtube_wants_sign_in, "refused preview raises the line");
            settle_frames();
            snap("fail-browser-preview-refused");
            start();
            video.state = app::Playback::ready;
            settle_frames();
            expect(!ctx.youtube_wants_sign_in, "a song that plays takes the line down");
            game.show(app::kSongBrowserScreen);
            settle_frames(60);
            expect(!ctx.youtube_wants_sign_in, "browser after a played song: no line");
            snap("fail-browser-after-song");
            // YouTube asks again (this time for the song): the line is back in the browser.
            start();
            video.state = app::Playback::failed;
            video.detail = "login_required";
            tick();
            press(Action::back);
            left();
            game.show(app::kSongBrowserScreen);
            settle_frames(60);
            expect(ctx.youtube_wants_sign_in, "new refusal brings the line back");
            ctx.youtube_wants_sign_in = false;
            previews = saved_previews;
            game.show(app::kSongBrowserScreen);
            tick();
        }

        // 1c. Signed in, YouTube still says login_required: the song says so for this account
        // and offers no sign-in.
        ctx.service.inject_signed_in(true);
        settle_frames(300); // the sign-in backup toast fades
        start();
        video.state = app::Playback::failed;
        video.detail = "login_required";
        tick();
        expect(!ctx.youtube_wants_sign_in, "signed in: no quiet sign-in line");
        snap("fail-account");
        press(Action::confirm);
        expect(Checks::on(game, app::kKaraokeScreen), "signed in: Confirm opens no sign-in");
        press(Action::back);
        left();

        // 1d. The account arrived after the song asked for a sign-in: whoever presses
        // Sign in now is already signed in. Finishing that sign-in leads back and tries the
        // song again, although signed_in() never changes.
        ctx.service.inject_signed_in(false);
        start();
        video.state = app::Playback::failed;
        video.detail = "login_required";
        tick();
        ctx.service.inject_signed_in(true);
        tick();
        press(Action::confirm);
        expect(Checks::on(game, app::kLoginScreen), "song -> sign-in while signed in");
        {
            yt::LoginView waiting;
            waiting.state = yt::Load::loading;
            waiting.user_code = "ABCD-EFGH";
            waiting.verification_url = "https://www.google.com/device";
            ctx.service.inject_login(waiting);
            tick();
            expect(Checks::on(game, app::kLoginScreen), "waits while the code is open");
            const int opens = video.opens;
            yt::LoginView done;
            done.state = yt::Load::ready;
            ctx.service.inject_login(done);
            tick();
            expect(Checks::on(game, app::kKaraokeScreen), "signed in again -> back to the song");
            expect(video.opened && video.opens == opens + 1, "the song is tried again");
        }
        game.show(app::kSongBrowserScreen);
        left();
        settle_frames(300); // the sign-in backup toast fades
        ctx.service.inject_signed_in(false);

        // 2. Quiet sign-in hint in Song browser and Online screen while signed out.
        ctx.youtube_wants_sign_in = true;
        game.show(app::kSongBrowserScreen);
        settle_frames();
        snap("fail-browser-hint");

        const std::string saved_server = ctx.online_server;
        const bool saved_online = ctx.settings.online_enabled;
        ctx.online_server = "wss://example.invalid/ws";
        ctx.settings.online_enabled = true;
        game.show(app::kOnlineScreen);
        settle_frames();
        snap("fail-online-hint");

        // 3. Offline Song setup: all three reasons via prepare_error().
        game.show(app::kSongBrowserScreen);
        press(Action::confirm); // -> SongSetupScreen
        expect(Checks::on(game, app::kSongSetupScreen), "offline setup entered");
        for (const auto &[err, tag] : {std::pair{"login_required", "fail-setup-login"},
                                       std::pair{"Could not resolve host", "fail-setup-offline"},
                                       std::pair{"unavailable", "fail-setup-unavailable"}})
        {
            ctx.service.inject_prepare_error(err);
            settle_frames();
            snap(tag);
        }
        // Offline login_required -> Confirm opens LoginScreen; signing in returns to setup.
        ctx.service.inject_prepare_error("login_required");
        settle_frames();
        press(Action::confirm);
        expect(Checks::on(game, app::kLoginScreen), "offline setup -> login");
        yt::LoginView lv;
        lv.state = yt::Load::loading;
        lv.verification_url = "https://www.google.com/device";
        lv.user_code = "ABCD-EFGH";
        ctx.service.inject_login(lv);
        settle_frames();
        snap("fail-login-screen");
        ctx.service.inject_prepare_error("");
        ctx.service.inject_signed_in(true);
        tick();
        expect(Checks::on(game, app::kSongSetupScreen), "offline login -> back to setup");
        expect(!ctx.youtube_wants_sign_in, "sign-in clears sticky hint");

        // 3b. Offline setup, signed in and still refused: the account wording, "Try again".
        settle_frames(300);
        ctx.service.inject_prepare_error("login_required");
        settle_frames();
        snap("fail-setup-account");
        {
            const std::string hint = app::OnlineSnapshots::hint(game);
            expect(hint.find("sign in") == std::string::npos, "signed in setup: no Sign in");
        }
        expect(!ctx.youtube_wants_sign_in, "signed in setup: no quiet line");
        ctx.service.inject_prepare_error("");

        // 4. Online Song setup: all three reasons + all 5 online sign-in return flows.
        ctx.service.inject_signed_in(false);
        const std::string song_fp = !game.song_library().library()->songs().empty()
                                        ? game.song_library().library()->songs().front().fingerprint
                                        : std::string("fp-signal");
        const auto make_preparing_room = [&](int round_num, online::RoomPhase phase)
        {
            online::RoomSnapshot room;
            room.phase = phase;
            room.host = 2;
            room.round = online::RoundInfo{};
            room.round->round = round_num;
            room.round->song = song_fp;

            online::RoomConsole me;
            me.seat = 1;
            me.online = true;
            me.state = phase == online::RoomPhase::preparing ? online::ConsoleState::have
                                                             : online::ConsoleState::out;
            me.singers.push_back({1, {0, 0, 0}});
            online::RoomConsole host_con;
            host_con.seat = 2;
            host_con.online = true;
            host_con.state = phase == online::RoomPhase::preparing ? online::ConsoleState::ready
                                                                   : online::ConsoleState::singing;
            host_con.singers.push_back({1, {1, 1, 0}});
            room.consoles.push_back(me);
            room.consoles.push_back(host_con);
            return room;
        };

        auto enter_online_setup_failure =
            [&](int round_num, const char *err, bool signed_in = false)
        {
            ctx.service.inject_signed_in(signed_in);
            app::OnlineSnapshots::set_room(
                *ctx.online, make_preparing_room(round_num, online::RoomPhase::preparing), "KROK7",
                1);
            game.show(app::kOnlineScreen);
            game.show(app::kSongSetupScreen);
            video.state = app::Playback::failed;
            video.detail = err;
            settle_frames();
        };

        // 4a. Online login_required -> picture, Sign in, back in time -> returns to setup.
        settle_frames(300); // let sign-in toasts from step 3 finish fading out
        enter_online_setup_failure(1, "login_required");
        snap("fail-online-login");
        press(Action::confirm);
        expect(Checks::on(game, app::kLoginScreen), "online setup -> login (in time)");
        ctx.service.inject_signed_in(true);
        tick();
        expect(Checks::on(game, app::kSongSetupScreen), "online login in time -> setup");
        expect(video.opened, "online login in time -> video retried automatically");

        // 4b. Online login_required -> too late (song begun while on LoginScreen) -> room.
        enter_online_setup_failure(2, "login_required");
        press(Action::confirm);
        expect(Checks::on(game, app::kLoginScreen), "online setup -> login (too late)");
        app::OnlineSnapshots::set_room(
            *ctx.online, make_preparing_room(2, online::RoomPhase::singing), "KROK7", 1);
        tick();
        expect(Checks::on(game, app::kLoginScreen), "stays on login while song starts");
        ctx.service.inject_signed_in(true);
        tick();
        expect(Checks::on(game, app::kOnlineScreen), "online login too late -> room");

        // 4c. Online login_required -> host changes song while on LoginScreen -> room.
        enter_online_setup_failure(3, "login_required");
        press(Action::confirm);
        expect(Checks::on(game, app::kLoginScreen), "online setup -> login (song changed)");
        app::OnlineSnapshots::set_room(
            *ctx.online, make_preparing_room(4, online::RoomPhase::preparing), "KROK7", 1);
        tick();
        expect(Checks::on(game, app::kLoginScreen), "stays on login when host changes song");
        ctx.service.inject_signed_in(true);
        tick();
        expect(Checks::on(game, app::kOnlineScreen), "online login song changed -> room");

        // 4d. Online login_required -> room gone while on LoginScreen -> Online screen.
        enter_online_setup_failure(5, "login_required");
        press(Action::confirm);
        expect(Checks::on(game, app::kLoginScreen), "online setup -> login (room gone)");
        app::OnlineSnapshots::set_state(*ctx.online, online::ConnectionState::failed,
                                        "Room closed");
        tick();
        ctx.service.inject_signed_in(true);
        tick();
        expect(Checks::on(game, app::kOnlineScreen), "online login room gone -> online screen");

        // 4e. Online login_required -> sign-in cancelled (Back) -> back to same setup.
        enter_online_setup_failure(6, "login_required");
        press(Action::confirm);
        expect(Checks::on(game, app::kLoginScreen), "online setup -> login (cancel)");
        press(Action::back);
        expect(Checks::on(game, app::kSongSetupScreen), "online login cancel -> same setup");

        // 4f. Online offline -> Try again and Sit this one out.
        settle_frames(300); // let sign-in toasts from steps 4a-4d finish fading out
        enter_online_setup_failure(7, "Could not resolve host");
        snap("fail-online-offline");
        video.opened = false;
        press(Action::confirm); // Try again
        expect(video.opened, "online offline Try again re-opens video");

        // 4g. Online unavailable -> Sit this one out -> Online screen ("You sit this one out").
        enter_online_setup_failure(8, "Video unavailable");
        snap("fail-online-unavailable");
        tick(0, Direction::right); // focus "Sit this one out"
        press(Action::confirm);
        expect(Checks::on(game, app::kOnlineScreen), "Sit this one out -> online screen");
        expect(ctx.online_sat_out_round == 8, "sat out round recorded");

        // 4h. Online, signed in and still refused: the account wording, Try again and
        // Sit this one out, no sign-in.
        settle_frames(300);
        enter_online_setup_failure(9, "login_required", true);
        settle_frames(300); // the sign-in backup toast fades
        snap("fail-online-account");
        expect(!ctx.youtube_wants_sign_in, "online signed in: no quiet line");
        expect(app::OnlineSnapshots::hint(game).find("sign in") == std::string::npos,
               "online signed in: no Sign in");
        video.opened = false;
        press(Action::confirm); // Try again
        expect(Checks::on(game, app::kSongSetupScreen) && video.opened,
               "online signed in: Try again re-opens the video");
        enter_online_setup_failure(10, "login_required", true);
        tick(0, Direction::right);
        press(Action::confirm);
        expect(Checks::on(game, app::kOnlineScreen) && ctx.online_sat_out_round == 10,
               "online signed in: Sit this one out");

        // 4i. Online: Sign in pressed while the account had loaded meanwhile; the finished
        // sign-in leads back to the same song in the same room, which is tried again.
        enter_online_setup_failure(11, "login_required");
        ctx.service.inject_signed_in(true);
        tick();
        press(Action::confirm);
        expect(Checks::on(game, app::kLoginScreen), "online setup -> login while signed in");
        {
            yt::LoginView done;
            done.state = yt::Load::ready;
            video.opened = false;
            ctx.service.inject_login(done);
            tick();
        }
        expect(Checks::on(game, app::kSongSetupScreen), "online re-sign-in -> same setup");
        expect(video.opened, "online re-sign-in -> video tried again");

        // Clean up injected online/login state before the remaining snapshot checks.
        app::OnlineSnapshots::set_state(*ctx.online, online::ConnectionState::idle);
        ctx.online_server = saved_server;
        ctx.settings.online_enabled = saved_online;
        ctx.service.inject_signed_in(false);
        ctx.service.inject_prepare_error("");
        ctx.youtube_wants_sign_in = false;
        ctx.online_sat_out_round = -1;
    }
    game.show(app::kSongBrowserScreen);
    fs.remove("/fake/songs/signal.txt");
    press(Action::confirm);
    press(Action::confirm);
    snap("missing");
    press(Action::back);
    left();
    game.set_song_video(nullptr);
    game.set_mic(nullptr);
    // The others online (T-070), last: it adds songs of its own.
    ok = others(game, fs, textures, capture) && ok;
    return ok;
}
} // namespace hui::host
