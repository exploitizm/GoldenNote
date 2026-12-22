// GoldenNote - A computer with several microphones: the cards, the list, setup, calibration, Home.
// Copyright (C) 2026 GoldenNote contributors
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once
#include "fake_mics.hpp"
#include "song_setup_snapshots.hpp"
#include "app/mic_cards.hpp"
#include "app/screens.hpp"
#include "ui/glyphs.hpp"
#include <cstdio>

namespace hui::host
{
// The same room for all: what the mixer plays, each device hears after a delay of its own.
class Desk
{
  public:
    static constexpr std::size_t kRoom = 1 << 17;
    FakeMics mics;
    audio::Mixer mixer;
    bool tv = true;

    explicit Desk(app::App &game) : game_(game), room_(kRoom)
    {
        game.set_mixer(mixer);
        game.set_mic(&mics);
    }
    ~Desk()
    {
        game_.stop_phones();
        game_.set_mic(nullptr);
    }
    FakeMics::Device &add(const char *name, int channels, int delay_ms, double gain = .1)
    {
        const int number = int(mics.devices.size());
        return mics.add(name, channels,
                        [this, delay_ms, gain, number](int channel, double t)
                        {
                            const auto at = std::llround(t * 48000) - delay_ms * 48 - channel * 960;
                            const double heard =
                                tv && at >= 0 ? room_[std::size_t(at) % kRoom] * .2 : 0;
                            const double hum = std::sin(2 * 3.14159265 * (180 + 40 * number) * t);
                            return heard + (voices ? gain * (1 - .5 * channel) * hum : 0);
                        });
    }
    void tick(Direction nav = Direction::none, std::uint32_t buttons = 0)
    {
        InputFrame in;
        in.connected = true;
        in.nav = nav;
        in.pressed = buttons;
        mics.update(game_.settings().mics);
        for (; played_ < std::llround(mics.seconds() * 48000) + 768; played_ += 256)
        {
            std::int16_t out[512];
            mixer.render(out, 256);
            mixer.submitted(std::llround((FakeMics::kStart + double(played_) / 48000) * 1e6));
            for (int i = 0; i < 256; ++i)
                room_[std::size_t(played_ + i) % kRoom] = out[2 * i] / 32768.;
        }
        mics.advance(.016);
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
    void go(Direction direction, int times = 1)
    {
        while (times-- > 0)
            tick(direction);
    }
    bool voices = true;

  private:
    app::App &game_;
    std::vector<double> room_;
    std::int64_t played_ = 0;
};

inline bool microphones(app::App &game, app::App &other, auto capture)
{
    bool ok = true;
    const auto expect = [&](bool right, const char *what)
    {
        if (!right)
            std::fprintf(stderr, "Several microphones: %s: failed\n", what);
        ok &= right;
    };
    {
        Desk desk(game);
        auto &c = app::SetupSnapshots::context(game);
        auto &voice = *c.voice;
        const auto snap = [&](const std::string &name)
        {
            desk.wait(30);
            capture(game, name);
        };
        const auto confirm = [&] { desk.press(Action::confirm); };
        desk.add("Microphone (Realtek(R) Audio)", 1, 287);
        game.show(app::kMicrophonesScreen);
        snap("pc-mics-one");
        ui::set_prompts(ui::Prompts::xbox);
        capture(game, "pc-mics-xbox");
        ui::set_prompts(ui::Prompts::nintendo);
        capture(game, "pc-mics-nintendo");
        ui::set_prompts(ui::Prompts::keyboard);
        expect(voice.label(-1) == "Microphone", "the standard one");

        // ---- the list ----
        auto &dongle = desk.add("Microphone (USBMIC Serial# 012345678)", 2, 190);
        desk.add("Headset Microphone (Wireless Gaming Headset of the Living Room)", 1, 330);
        auto &twin = desk.add("Microphone (USB Audio Device)", 1, 352);
        desk.add("Microphone (USB Audio Device)", 1, 354);
        desk.go(Direction::down, 2);
        snap("pc-mics-add-focused");
        confirm();
        snap("pc-list");
        desk.go(Direction::down);
        confirm();
        snap("pc-list-dongle");
        expect(audio::mics_used(c.settings) == 3 && dongle.opened, "left and right");
        desk.go(Direction::down, 3);
        confirm();
        desk.wait(2);
        expect(audio::mics_used(c.settings) == 4 && twin.opened, "a fourth");
        desk.go(Direction::down);
        confirm();
        expect(audio::mics_used(c.settings) == 4, "not a fifth");
        snap("pc-list-full");
        for (int i = 0; i < 6; ++i)
            desk.add(("Line " + std::to_string(i + 1) + " (Studio Interface)").c_str(), 2, 100);
        desk.go(Direction::down, 8);
        snap("pc-list-long");
        for (std::size_t i = 5; i < desk.mics.devices.size(); ++i)
            desk.mics.plug(*desk.mics.devices[i], false);
        desk.press(Action::back);

        // ---- four, and all at once ----
        snap("pc-mics-four");
        expect(voice.source(0) == -1 && voice.source(1) == -3 && voice.source(2) == -4 &&
                   voice.source(3) == -5,
               "a place each");
        desk.go(Direction::up, 1); // Calibrate all
        confirm();
        desk.voices = false;
        snap("pc-calibrate-ready");
        confirm();
        for (int i = 0; i < 1200 && voice.has_listener(); ++i)
        {
            if (i == 400)
                capture(game, "pc-calibrate-during");
            desk.tick();
        }
        for (auto [source, ms] : {std::pair{-1, 287}, {-3, 190}, {-4, 210}, {-5, 352}})
            expect(std::abs(app::mics::delay(c, source) - ms) <= 3 &&
                       app::mics::calibrated(c, source),
                   "measured");
        expect(c.settings.mics.size() == 4 && !c.settings.measured, "each keeps its own");
        snap("pc-calibrate-result");
        confirm();
        desk.voices = true;
        desk.mics.plug(dongle, false);
        desk.wait(40);
        snap("pc-mics-unplugged");
        expect(voice.source(1) == -3 && voice.status(-5) == audio::VoiceState::connected,
               "the others go on");
        game.show(app::kHomeScreen);
        desk.wait(60);
        snap("pc-home-four");
        desk.mics.plug(dongle, true);
        desk.wait(40);
        expect(voice.status(-3) == audio::VoiceState::connected, "back again");

        // ---- and phones ----
        net::ServerStatus status;
        status.state = net::ServerState::running;
        for (int i = 0; i < 4; ++i)
        {
            auto &p = status.phones[i];
            p.used = true;
            p.connected = i != 1;
            p.generation = 1;
            p.frames = i == 2 ? 0 : 1;
            p.last_seen_ns = INT64_MAX / 2;
            p.db = -20.f - 4 * float(i);
            p.saved_ms = i ? -1 : 353;
            voice.sync(status);
            if (i != 1 && i != 3)
                continue;
            game.show(app::kMicrophonesScreen);
            snap(i == 1 ? "pc-mics-four-two-phones" : "pc-mics-four-four-phones");
        }
        expect(app::mics::inputs(voice).count == 8, "eight inputs");
        desk.go(Direction::up, 12);
        desk.go(Direction::right, 4); // Singer 1 gives the place away
        expect(voice.singer(-1) < 0, "not singing");
        desk.go(Direction::down, 8);
        confirm();
        snap("pc-calibrate-eight");
        desk.go(Direction::up, 3);
        snap("pc-calibrate-eight-by-hand");
        desk.press(Action::back);
        desk.mics.table.set_refused(true);
        snap("pc-mics-refused");
        desk.mics.table.set_refused(false);
    }
    // ---- two, as most will have it ----
    {
        Desk desk(other);
        auto &c = app::SetupSnapshots::context(other);
        const auto snap = [&](const std::string &name)
        {
            desk.wait(50);
            capture(other, name);
        };
        auto &first =
            desk.add("Headset Microphone (Wireless Gaming Headset of the Living Room)", 1, 287);
        auto &second = desk.add("Microphone (USB Audio Device)", 1, 190);
        other.show(app::kMicrophonesScreen);
        desk.go(Direction::down, 2);
        desk.press(Action::confirm);
        desk.go(Direction::down);
        desk.press(Action::confirm);
        desk.press(Action::back);
        snap("pc-mics-two");
        expect(first.opened && second.opened, "two");
        c.song_id = other.song_library().library()->songs()[0].id;
        other.show(app::kSongSetupScreen);
        snap("pc-setup-two");
        expect(c.parts[0].on, "Singer 1 sings");
        desk.mics.plug(second, false);
        desk.wait(40);
        snap("pc-setup-two-unplugged");
        other.show(app::kHomeScreen);
        desk.wait(60);
        snap("pc-home-two");
        desk.mics.plug(second, true);
        net::ServerStatus status;
        status.state = net::ServerState::running;
        for (int i = 0; i < 2; ++i)
        {
            auto &p = status.phones[i];
            p.used = p.connected = true;
            p.generation = p.frames = 1;
            p.last_seen_ns = INT64_MAX / 2;
            p.db = -22;
            p.saved_ms = -1;
        }
        desk.wait(40);
        c.voice->sync(status);
        other.show(app::kSongSetupScreen);
        snap("pc-setup-two-and-phones");
        desk.press(Action::north);
        desk.go(Direction::down, 5);
        for (auto &device : desk.mics.devices)
            desk.mics.plug(*device, false);
        desk.press(Action::confirm);
        snap("pc-list-empty");
    }
    return ok;
}
} // namespace hui::host
