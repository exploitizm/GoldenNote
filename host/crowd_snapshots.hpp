// GoldenNote - Three and four singers from setup to results, each with a made-up phone that sings
// the notes in its own way. Also times a frame for one, two and four singers.
// Copyright (C) 2026 GoldenNote contributors
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once
#include "song_setup_snapshots.hpp"
#include <chrono>
#include <cmath>
#include <functional>

namespace hui::host
{
// Feeds the phones' notes between the poll that clears them and the session that reads them.
struct CrowdVideo final : app::SongVideo
{
    bool paused = false;
    std::function<void()> feed;
    void open(const std::string &, double start, int) override
    {
        paused = false;
        clock_s = start;
        state = app::Playback::ready;
    }
    void update() override
    {
        if (feed)
            feed();
    }
    void pause(bool on) override
    {
        paused = on;
    }
    void seek(double t) override
    {
        clock_s = t;
    }
    void close() override
    {
    }
};

// Dense short notes, a line wider than the screen, rap and golden notes; the second part moves
// against the first. `index` keeps the two songs apart.
inline std::string crowd_chart(bool duet)
{
    std::string chart = std::string("#TITLE:") + (duet ? "Two Lanterns" : "One Lantern") +
                        "\n#ARTIST:Paper Harbor\n#BPM:120\n#GAP:6000\n#VIDEO:v=PKfake9200" +
                        (duet ? "1" : "0") + "\n#P1:Luna\n#P2:Sol\n";
    constexpr int lengths[] = {2, 1, 1, 2, 3, 1, 1, 2, 4, 2, 1, 4};
    constexpr int steps[2][12] = {{9, 11, 12, 14, 16, 14, 12, 11, 9, 7, 9, 12},
                                  {4, 4, 5, 7, 9, 11, 9, 7, 5, 4, 2, 4}};
    constexpr const char *words[] = {"Hold", " the", " light", " for", " me",     " un",
                                     "til",  " the", " har",   "bour", " sleeps", " tonight"};
    for (int part = 0; part < (duet ? 2 : 1); ++part)
    {
        if (duet)
            chart += "P" + std::to_string(part + 1) + "\n";
        for (int line = 0; line < 6; ++line)
        {
            int at = line * 26;
            for (int n = 0; n < 12; ++n)
            {
                const char type = n == 4 ? '*' : n == 8 && line % 2 ? 'R' : n == 9 ? 'F' : ':';
                std::string word = words[n];
                if (line == 2)
                    word += n % 3 == 1 ? " glowing" : n % 3 ? " over" : " water";
                chart += std::string(1, type) + " " + std::to_string(at) + " " +
                         std::to_string(lengths[n]) + " " + std::to_string(steps[part][n]) + " " +
                         word + "\n";
                at += lengths[n];
            }
            chart += "- " + std::to_string(at) + "\n";
        }
    }
    return chart + "E\n";
}

class Crowd
{
  public:
    // What a singer makes of a note: semitones above it, or nothing.
    using Style = std::function<std::optional<double>(int singer, double song_s)>;

    Crowd(app::App &game, gfx::TextureHost &textures) : game_(game), textures_(textures)
    {
        game.set_mic(&mic);
        game.set_song_video(&video);
        video.feed = [this] { feed(); };
        status.state = net::ServerState::running;
    }
    ~Crowd()
    {
        game_.stop_phones();
        game_.set_song_video(nullptr);
        game_.set_mic(nullptr);
        if (video.texture)
            textures_.release_texture(video.texture);
    }
    app::Context &context()
    {
        return app::SetupSnapshots::context(game_);
    }
    audio::VoiceInput &voice()
    {
        return *context().voice;
    }
    void join(int phone, bool calibrated = true)
    {
        auto &p = status.phones[phone];
        p.used = p.connected = true;
        ++p.generation;
        p.frames = 1;
        p.last_seen_ns = INT64_MAX / 2;
        p.db = -20.f - 5 * float(phone);
        p.saved_ms = calibrated ? delays[phone] : -1;
        voice().sync(status);
    }
    void connect(int phone, bool on)
    {
        status.phones[phone].connected = on;
        voice().sync(status);
    }
    void tick(Direction nav = Direction::none, std::uint32_t buttons = 0)
    {
        InputFrame in;
        in.connected = true;
        in.nav = nav;
        in.pressed = buttons;
        if (!video.paused)
            video.clock_s += .016;
        game_.update(in, .016f);
    }
    void wait(int frames)
    {
        while (frames-- > 0)
            tick();
    }
    void press(Action action)
    {
        tick(Direction::none, action_bit(action));
    }
    void go(Direction nav, int times = 1)
    {
        while (times-- > 0)
            tick(nav);
    }
    void sing(bool duet, const std::string &id, const app::Parts &parts, Style how)
    {
        sing_chart(crowd_chart(duet), id, parts, std::move(how));
    }
    void sing_chart(const std::string &text, const std::string &id, const app::Parts &parts,
                    Style how)
    {
        song = ::karaoke::parse_chart(text);
        parts_ = parts;
        style = std::move(how);
        context().song_id = id;
        game_.set_parts(parts);
        last_.fill(0);
        game_.show(app::kSongBrowserScreen); // showing a screen again doesn't enter it
        context().song_id = id;
        game_.show(app::kKaraokeScreen);
    }
    // Somebody else starts the song; the phones only need to know what is sung.
    void follow(const std::string &text, const app::Parts &parts, Style how)
    {
        song = ::karaoke::parse_chart(text);
        parts_ = parts;
        style = std::move(how);
        last_.fill(0);
    }
    void until(double song_s)
    {
        while (video.clock_s < song_s)
            tick();
    }
    // bright: white with pale clouds. dark: a night sky. busy: checks in strong colours.
    void picture(const std::string &scene)
    {
        if (video.texture)
            textures_.release_texture(video.texture);
        video.width = 640;
        video.height = 360;
        std::vector<std::uint8_t> pixels;
        for (int y = 0; y < video.height; ++y)
            for (int x = 0; x < video.width; ++x)
            {
                unsigned rgb = (x / 40 + y / 30) % 5 ? 0xffffff : 0xe8f2ff;
                if (scene == "dark")
                    rgb = (x * 31 + y * 17) % 997 < 3 ? 0xffe7b0 : 0x06060f + y / 24;
                if (scene == "busy")
                    rgb = (x / 15 + y / 19) % 2 ? ((x + y) % 23 < 10 ? 0xffffff : 0x060414)
                                                : ((x - y + 640) % 33 < 16 ? 0xffbb21 : 0x0063ac);
                pixels.insert(pixels.end(), {std::uint8_t(rgb >> 16), std::uint8_t(rgb >> 8),
                                             std::uint8_t(rgb), 255});
            }
        video.texture = textures_.create_texture(video.width, video.height, pixels.data());
    }

    FakeMic mic{0};
    CrowdVideo video;
    net::ServerStatus status;
    std::array<int, 4> delays{190, 260, 320, 225};
    ::karaoke::Chart song;

  private:
    void feed()
    {
        const auto now = voice().now_us();
        for (int phone = 0; phone < 4; ++phone)
        {
            const int singer = voice().singer(phone);
            auto &last = last_[phone];
            last = std::max(last, now - 60000);
            for (; last + 10000 <= now - 30000; last += 10000)
                if (status.phones[phone].connected && singer >= 0 && !video.paused)
                    voice().take_note({phone, last * 1000,
                                       hz(singer, video.clock_s - double(now - last) * 1e-6 -
                                                      delays[phone] * 1e-3),
                                       -20, status.phones[phone].generation});
        }
    }
    float hz(int singer, double t) const
    {
        const auto offset = style ? style(singer, t) : std::nullopt;
        if (!offset || !parts_[singer].on)
            return 0;
        for (const auto &line : song.tracks[parts_[singer].track].lines)
            for (const auto &note : line.notes)
                if (t >= ::karaoke::note_start_s(song, note) &&
                    t < ::karaoke::note_end_s(song, note))
                    return float(::karaoke::pitch_to_hz(note.pitch) * std::pow(2., *offset / 12));
        return 0;
    }
    app::App &game_;
    gfx::TextureHost &textures_;
    app::Parts parts_{};
    Style style;
    std::array<std::int64_t, 4> last_{};
};

inline std::string perfect_dsharp_chart()
{
    return "#TITLE:D Sharp TenK\n#ARTIST:Paper Harbor\n#BPM:120\n#GAP:500\n"
           "#VIDEO:v=PKfake92002\n: 0 16 3 Hold\n- 16\nE\n";
}

inline void add_crowd_songs(::karaoke::MemoryFileSystem &fs)
{
    fs.add_directory("/fake/songs");
    fs.add_file("/fake/songs/solo.txt", crowd_chart(false));
    fs.add_file("/fake/songs/duet.txt", crowd_chart(true));
    fs.add_file("/fake/songs/dsharp.txt", perfect_dsharp_chart());
}

inline bool crowds(app::App &game, gfx::TextureHost &textures, auto capture)
{
    using app::Part;
    using app::Parts;
    using Results = app::ResultsSnapshots;
    bool ok = true;
    const auto expect = [&](bool right, const char *what)
    {
        if (!right)
            std::fprintf(stderr, "Crowd: %s: failed\n", what);
        ok &= right;
    };
    Crowd crowd(game, textures);
    auto &c = crowd.context();
    auto &voice = crowd.voice();
    std::string solo, duet, dsharp;
    for (const auto &info : game.song_library().library()->songs())
    {
        if (info.title == "One Lantern")
            solo = info.id;
        else if (info.title == "Two Lanterns")
            duet = info.id;
        else if (info.title == "D Sharp TenK")
            dsharp = info.id;
    }
    expect(!solo.empty() && !duet.empty() && !dsharp.empty(), "songs");
    const auto snap = [&](const std::string &name)
    {
        crowd.wait(50);
        capture(game, "crowd-" + name);
    };
    const auto still = [&](const std::string &name) { capture(game, "crowd-" + name); };

    // ---- setup and Home ----
    const auto setup = [&](const std::string &id)
    {
        game.show(app::kSongBrowserScreen);
        c.song_id = id;
        game.show(app::kSongSetupScreen);
    };
    crowd.join(0, false);
    crowd.join(1);
    setup(solo);
    crowd.join(2);
    snap("setup-solo-three");
    game.show(app::kHomeScreen);
    snap("home-three");
    voice.assign(audio::VoiceInput::controller, 3);
    voice.settle();
    snap("home-three-controller");
    crowd.join(3, false);
    voice.assign(3, 3);
    voice.settle();
    snap("home-four");
    crowd.connect(2, false);
    snap("home-four-away");
    crowd.connect(2, true);
    setup(solo);
    snap("setup-solo-four");
    crowd.go(Direction::up);
    snap("setup-solo-singer4");
    crowd.press(Action::west);
    crowd.connect(1, false);
    snap("setup-solo-off-away");
    crowd.press(Action::west);
    crowd.connect(1, true);
    crowd.go(Direction::down);
    setup(duet);
    snap("setup-duet-four");
    crowd.go(Direction::up, 2);
    crowd.go(Direction::right);
    snap("setup-duet-singer3");
    crowd.go(Direction::down, 2);
    crowd.press(Action::confirm);
    expect(Results::on(game, app::kKaraokeScreen), "start");
    const std::size_t wanted[] = {0, 1, 1, 1};
    for (std::size_t i = 0; i < 4; ++i)
        expect(c.parts[i].on && c.parts[i].track == wanted[i], "parts from setup");
    for (int i = 0; i < 4; ++i)
        crowd.connect(i, false);
    setup(solo);
    snap("setup-all-away");
    for (int i = 0; i < 4; ++i)
    {
        crowd.connect(i, true);
        voice.save(i, crowd.delays[i]);
    }

    // ---- singing ----
    const auto parts = [](std::initializer_list<int> tracks)
    {
        Parts result{};
        std::size_t i = 0;
        for (int track : tracks)
            result[i++] = {track >= 0, std::size_t(std::max(0, track))};
        return result;
    };
    const auto vibrato = [](double t, double depth) { return depth * std::sin(t * 34); };
    // One at home in the song, one a little flat, one an octave up, one all over the place.
    const Crowd::Style mixed = [&](int singer, double t) -> std::optional<double>
    {
        switch (singer)
        {
        case 0:
            return vibrato(t, .15);
        case 1:
            return -1.3 + vibrato(t, .3);
        case 2:
            return 12 + 1.2 + .5 * std::sin(t * 3);
        default:
            return 4.5 * std::sin(t * 4.1);
        }
    };
    const Crowd::Style together = [&](int singer, double t) -> std::optional<double>
    { return .12 * singer + vibrato(t, .1); };
    const Crowd::Style crossing = [](int singer, double t) -> std::optional<double>
    { return 4.5 * std::sin(t * 4 + singer * 1.5); };
    const Crowd::Style octaves = [&](int singer, double t) -> std::optional<double>
    { return 12 * (singer - 1) + vibrato(t, .15); };

    crowd.sing(false, solo, parts({0, 0, 0, 0}), mixed);
    crowd.until(3.2);
    still("solo-cue");
    for (const auto *scene : {"busy", "bright", "dark"})
    {
        crowd.picture(scene);
        crowd.until(scene[1] == 'u' ? 8.1 : scene[0] == 'b' ? 8.9 : 14.6);
        still(std::string("solo-") + (scene[0] == 'd' ? "long-" : "") + scene);
    }
    crowd.press(Action::menu);
    still("solo-pause");
    crowd.press(Action::menu);
    crowd.connect(1, false);
    voice.hold_places(false);
    crowd.mic.set_silent(4);
    voice.assign(audio::VoiceInput::controller, 2);
    voice.hold_places(true);
    crowd.wait(30);
    still("solo-away-muted");
    crowd.mic.set_silent(0);
    voice.hold_places(false);
    voice.assign(2, 2);
    voice.settle();
    crowd.connect(1, true);
    crowd.until(24);
    for (int i = 0; i < 600 && Results::on(game, app::kKaraokeScreen); ++i)
        crowd.tick();
    expect(Results::on(game, app::kResultsScreen) && Results::results(game).singers.size() == 4,
           "four results");
    crowd.wait(250);
    still("results-sung");
    Results::crowd(game, capture, [&] { crowd.tick(); });

    struct Song
    {
        const char *name;
        std::initializer_list<int> tracks;
        const Crowd::Style &style;
        const char *scene;
    };
    for (const auto &s : {Song{"solo-together", {0, 0, 0, 0}, together, "bright"},
                          {"solo-together-dark", {0, 0, 0, 0}, together, "dark"},
                          {"solo-crossing", {0, 0, 0, 0}, crossing, "dark"},
                          {"solo-crossing-bright", {0, 0, 0, 0}, crossing, "bright"},
                          {"solo-octaves", {0, 0, -1, -1}, octaves, "dark"},
                          {"solo-octaves-three", {0, 0, 0, -1}, octaves, "dark"},
                          {"solo-three", {0, 0, 0, -1}, mixed, "busy"},
                          {"duet-four", {0, 1, 0, 1}, mixed, "busy"},
                          {"duet-four-bright", {0, 1, 0, 1}, mixed, "bright"},
                          {"duet-together", {0, 1, 0, 1}, together, "dark"},
                          {"duet-three-one", {0, 0, 0, 1}, mixed, "dark"},
                          {"duet-three", {0, 1, 0, -1}, mixed, "dark"}})
    {
        const bool two_parts = s.name[0] == 'd';
        crowd.picture(s.scene);
        crowd.sing(two_parts, two_parts ? duet : solo, parts(s.tracks), s.style);
        if (two_parts && s.scene[1] == 'u')
        {
            crowd.until(3.2);
            still(std::string(s.name) + "-cue");
        }
        crowd.until(8.9);
        still(s.name);
        if (&s.style == &together) // everybody's word for the line they have just sung
        {
            crowd.until(9.7);
            still(std::string(s.name) + "-words");
        }
        if (two_parts)
        {
            crowd.until(14.6);
            still(std::string(s.name) + "-long");
        }
    }

    // ---- Note names: all three settings, right/high/low/silent, and exact score parity ----
    {
        const Crowd::Style states = [&](int singer, double) -> std::optional<double>
        {
            switch (singer)
            {
            case 0:
                return 0.0; // right (on pitch)
            case 1:
                return -2.2; // too low -> sing higher (up arrow)
            case 2:
                return 2.2; // too high -> sing lower (down arrow)
            default:
                return std::nullopt; // silent
            }
        };
        std::array<std::array<int, 4>, 3> setting_scores{};
        const std::array<std::pair<NoteNames, const char *>, 3> modes = {{
            {NoteNames::off, "notes-off"},
            {NoteNames::song, "notes-song"},
            {NoteNames::song_and_sung, "notes-both"},
        }};
        crowd.picture("busy");
        for (std::size_t m = 0; m < modes.size(); ++m)
        {
            c.settings.note_names = modes[m].first;
            crowd.sing(false, solo, parts({0, 0, 0, 0}), states);
            crowd.until(8.9);
            still(modes[m].second);
            crowd.until(24);
            for (int i = 0; i < 600 && Results::on(game, app::kKaraokeScreen); ++i)
                crowd.tick();
            expect(Results::on(game, app::kResultsScreen) &&
                       Results::results(game).singers.size() == 4,
                   "note names results");
            for (std::size_t i = 0; i < 4; ++i)
                setting_scores[m][i] = Results::results(game).singers[i].points.score;
        }
        expect(setting_scores[0] == setting_scores[1] && setting_scores[1] == setting_scores[2],
               "scores identical across all Note names settings");
        c.settings.note_names = NoteNames::song_and_sung;

        // One singer: right, too low (up arrow), too high (down arrow), silent on bright video.
        crowd.picture("bright");
        for (const auto &[label, offset] :
             {std::pair<const char *, std::optional<double>>{"notes-solo-right", 0.0},
              {"notes-solo-low", -2.2},
              {"notes-solo-high", 2.2},
              {"notes-solo-silent", std::nullopt}})
        {
            const auto off = offset;
            crowd.sing(false, solo, parts({0}), [off](int, double) { return off; });
            crowd.until(8.9);
            still(label);
        }

        // Five-digit score (10000) with a sung D# beside it, one and two singers: no overlap.
        const Crowd::Style exact = [](int, double) -> std::optional<double> { return 0.0; };
        crowd.sing_chart(perfect_dsharp_chart(), dsharp, parts({0}), exact);
        crowd.until(2.80);
        still("notes-solo-10000");
        crowd.sing_chart(perfect_dsharp_chart(), dsharp, parts({0, 0}), exact);
        crowd.until(2.86);
        still("notes-two-10000");
    }

    // ---- the same notes for one, two and four singers ----
    struct Load
    {
        const char *name;
        std::initializer_list<int> tracks;
        bool duet;
    };
    for (const auto &load : {Load{"one", {0}, false},
                             {"two", {0, 0}, false},
                             {"four", {0, 0, 0, 0}, false},
                             {"duet-two", {0, 1}, true},
                             {"duet-four", {0, 1, 0, 1}, true}})
    {
        double total = 0, worst = 0;
        int frames = 0;
        crowd.sing(load.duet, load.duet ? duet : solo, parts(load.tracks), mixed);
        crowd.until(8);
        while (crowd.video.clock_s < 20)
        {
            const auto start = std::chrono::steady_clock::now();
            crowd.tick();
            game.rehearse();
            const double ms =
                std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start)
                    .count();
            total += ms;
            worst = std::max(worst, ms);
            ++frames;
            if (frames == 440)
                still(std::string("load-") + load.name);
        }
        std::fprintf(stderr, "crowd benchmark %s: %.4f ms/update + draw lists, worst %.3f (%d)\n",
                     load.name, total / frames, worst, frames);
    }
    game.show(app::kSongBrowserScreen);
    return ok;
}
} // namespace hui::host

// Needs Crowd, and is called from performances() (karaoke_snapshots.hpp).
#include "others_snapshots.hpp"
