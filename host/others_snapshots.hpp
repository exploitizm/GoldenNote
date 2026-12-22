// GoldenNote - Pictures of the others' singing online (T-070): their pitch as lines on the notes.
// Copyright (C) 2026 GoldenNote contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// Called at the end of performances(), so that both the PC's and the PS4's renderer draw them
// ("sing-others-..."). The room is made up; the others' pitch is put into the client as `live`
// would bring it, ending a little before the moment of the picture.

#pragma once

#include "crowd_snapshots.hpp"
#include "karaoke/timing.hpp"
#include "online_snapshots.hpp"

#include <cmath>
#include <optional>
#include <string>
#include <vector>

namespace hui::host
{
struct OtherSinger
{
    int part = 1;
    int score = 0;
    double off = 0;    // semitones above the notes
    bool pitch = true; // an older version sends none
    int difficulty = 1;
};

// What somebody singing `part` of `chart` with `off` sent, every 50 ms from `from_s` to `to_s`.
inline std::vector<std::optional<int>> other_pitch(const ::karaoke::Chart &chart, int part,
                                                   double off, double from_s, double to_s)
{
    std::vector<std::optional<int>> out;
    const auto &track = chart.tracks[std::size_t(part - 1)];
    for (int ms = int(std::lround(from_s * 1000)); ms <= int(std::lround(to_s * 1000)); ms += 50)
    {
        const double t = ms * .001;
        std::optional<int> value;
        for (const auto &line : track.lines)
            for (const auto &note : line.notes)
                if (note.type != ::karaoke::NoteType::Freestyle &&
                    t >= ::karaoke::note_start_s(chart, note) &&
                    t < ::karaoke::note_end_s(chart, note) - .03)
                    value = int(std::lround((note.pitch + off + .15 * std::sin(t * 31)) * 10));
        out.push_back(value);
    }
    return out;
}

template <class Capture>
bool others(app::App &game, ::karaoke::MemoryFileSystem &fs, gfx::TextureHost &textures,
            Capture capture)
{
    using namespace online;
    bool ok = true;
    fs.add_file("/fake/songs/others-solo.txt", crowd_chart(false));
    fs.add_file("/fake/songs/others-duet.txt", crowd_chart(true));
    auto &songs = game.song_library();
    songs.rescan();
    const ::karaoke::SongInfo *solo = nullptr, *duet = nullptr;
    for (int i = 0; i < 5000 && (solo == nullptr || duet == nullptr); ++i)
    {
        songs.update();
        if (songs.library() != nullptr)
            for (const auto &info : songs.library()->songs())
            {
                if (info.title == "One Lantern")
                    solo = &info;
                if (info.title == "Two Lanterns")
                    duet = &info;
            }
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }
    if (solo == nullptr || duet == nullptr)
    {
        std::fprintf(stderr, "Others: songs: failed\n");
        return false;
    }
    const std::string solo_id = solo->id, solo_print = solo->fingerprint;
    const std::string duet_id = duet->id, duet_print = duet->fingerprint;

    struct Case
    {
        const char *name;
        int locals;
        bool duet;
        std::vector<OtherSinger> others;
        bool on = true;
        int lyrics_ms = 0;
        const char *scene = "";
        double at = 10.2;
    };
    const std::vector<OtherSinger> two = {{1, 8800}, {1, 300, 1.7}, {1, 9400, 0}};
    std::vector<OtherSinger> seven;
    for (int n = 0; n < 7; ++n)
        seven.push_back({1, 9600 - n * 1300, n % 2 ? 1.8 : 0});
    const std::vector<Case> cases = {
        {"one-on", 1, false, {{1, 2400}}},
        {"one-off", 1, false, {{1, 2400, 1.8}}},
        {"two", 1, false, two},
        {"seven", 1, false, seven},
        {"duet-same", 1, true, {{1, 2400}}},
        {"duet-other", 1, true, {{2, 2400}}},
        {"two-here", 2, false, {{1, 9000}, {1, 200, 1.7}}},
        {"two-here-duet", 2, true, {{2, 9000}, {1, 200, 1.7}}},
        {"four-here", 4, true, {{1, 9000}, {2, 200, 1.7}}},
        {"bright", 1, false, two, true, 0, "bright"},
        {"busy", 1, false, two, true, 0, "busy"},
        {"off", 1, false, two, false},
        {"timing-80", 1, false, two, true, -80},
        {"older", 1, false, {{1, 8800, 0, false}, {1, 300, 0, false}}},
    };
    auto &ctx = app::OnlineSnapshots::context(game);
    const bool was_on = ctx.settings.show_others;
    const int was_lyrics = ctx.settings.lyrics_ms;
    // One for all: its microphone's clock goes on, and the voice input takes no note older
    // than one it already has.
    Crowd crowd(game, textures);
    for (const Case &sc : cases)
    {
        for (int p = 0; p < 4; ++p)
            crowd.connect(p, false);
        for (int p = 0; p < sc.locals; ++p)
        {
            crowd.join(p);
            crowd.voice().assign(p, p);
        }
        ctx.settings.online_enabled = true;
        ctx.settings.show_others = sc.on;
        ctx.settings.lyrics_ms = sc.lyrics_ms;
        app::Parts parts;
        for (int i = 0; i < sc.locals; ++i)
            parts[std::size_t(i)] = app::Part{true, std::size_t(sc.duet ? i % 2 : 0)};
        std::array<SingerName, kMaxLocalSingers> names{};
        for (std::size_t i = 0; i < names.size(); ++i)
            names[i] = {int(i * 7), int(i * 11), 10 + int(i)};
        auto &oc = *game.online_client();
        app::OnlineSnapshots::set_names(oc, names);

        RoomSnapshot room;
        room.phase = RoomPhase::singing;
        room.host = 1;
        room.round = RoundInfo{
            1, sc.duet ? duet_print : solo_print, std::nullopt, std::nullopt, std::nullopt, {}};
        RoomConsole mine{1, true, "0.1.0", ConsoleState::singing, {}};
        for (int i = 0; i < sc.locals; ++i)
        {
            mine.singers.push_back({i + 1, names[std::size_t(i)]});
            room.round->singers.push_back({1, i + 1, sc.duet ? i % 2 + 1 : 1, 1});
        }
        room.consoles.push_back(std::move(mine));
        const auto chart = ::karaoke::parse_chart(crowd_chart(sc.duet));
        // Pieces come about 0.75 s after they were sung; the picture is taken at `at`.
        const double until = sc.at - .75;
        const int newest = int(std::lround(until * 1000 / 50)) * 50;
        std::vector<RemoteSingerState> remotes;
        int seat = 2;
        for (std::size_t n = 0; n < sc.others.size(); ++n)
        {
            if (n == 3)
                seat = 3;
            if (n == 6)
                seat = 4;
            if (room.consoles.back().seat != seat)
                room.consoles.push_back({seat, true, "0.1.0", ConsoleState::singing, {}});
            const int place = int(room.consoles.back().singers.size()) + 1;
            const auto &o = sc.others[n];
            room.consoles.back().singers.push_back(
                make_id(place, int(n * 17 + 3) % 40, int(n * 23 + 5) % 40, 10 + int(n) * 11));
            room.round->singers.push_back({seat, place, o.part, o.difficulty});
            RemoteSingerState st;
            st.seat = seat;
            st.place = place;
            st.score = o.score;
            st.pos_ms = newest;
            st.last_heard_ms = steady_now_ms() + 60'000; // heard all the time
            st.has_live = true;
            if (o.pitch)
            {
                const auto values =
                    other_pitch(chart, o.part, o.off, newest * .001 - 3.0, newest * .001);
                st.pitch.add(newest, values);
            }
            remotes.push_back(std::move(st));
        }
        app::OnlineSnapshots::set_room(oc, std::move(room), "KPMZQ", 1, std::move(remotes));
        crowd.sing(sc.duet, sc.duet ? duet_id : solo_id, parts,
                   [](int, double) -> std::optional<double> { return 0.; });
        crowd.until(sc.at);
        if (*sc.scene)
            crowd.picture(sc.scene);
        else if (crowd.video.texture)
        {
            textures.release_texture(crowd.video.texture);
            crowd.video.texture = 0;
        }
        crowd.wait(1);
        capture(game, std::string("sing-others-") + sc.name);
        // Update and draw lists over a second, with what came still on the screen.
        if (std::string_view(sc.name) == "one-on" || std::string_view(sc.name) == "seven" ||
            std::string_view(sc.name) == "off" || std::string_view(sc.name) == "older")
        {
            double ms = 0;
            for (int i = 0; i < 60; ++i)
            {
                const auto before = std::chrono::steady_clock::now();
                crowd.tick();
                game.rehearse();
                ms += std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() -
                                                                before)
                          .count();
            }
            std::fprintf(stderr, "others benchmark %s: %.4f ms/update + draw lists (60 frames)\n",
                         sc.name, ms / 60);
        }
        game.show(app::kSongBrowserScreen);
        app::OnlineSnapshots::set_state(oc, ConnectionState::idle);
    }
    ctx.settings.show_others = was_on;
    ctx.settings.lyrics_ms = was_lyrics;
    ctx.settings.online_enabled = false;
    return ok;
}
} // namespace hui::host
