// GoldenNote - Join on the home network.
// Copyright (C) 2026 GoldenNote contributors
// SPDX-License-Identifier: GPL-3.0-or-later

#include "app/screens.hpp"
#include "app/karaoke_layout.hpp"
#include "app/theme.hpp"
#include "ui/components.hpp"
#include "yt/qr.hpp"
#include <algorithm>

namespace hui::app
{
namespace
{
using State = net::ServerState;
const char *message(State s)
{
    switch (s)
    {
    case State::stopped:
        return "Phone microphones are off";
    case State::starting:
        return "Starting phone microphones…";
    case State::no_network:
        return "No home network. Check Wi-Fi or Ethernet.";
    case State::no_port:
        return "Could not open a network port. Trying again…";
    case State::unsafe:
        return "Could not start a secure connection. Joining is off.";
    case State::failed:
        return "Could not start the secure phone page.";
    case State::running:
        return "Ready to join";
    }
    return "";
}
class JoinScreen final : public Screen
{
    Context &c;
    yt::QrImage qr;
    std::string link;
    std::array<ui::Hint, 2> hint_items{};
    std::size_t hint_count = 0;
    void update_hints()
    {
        const bool off = c.voice->phones().state == State::stopped;
        hint_items[0] = {ui::Button::square, off ? "Turn on" : "Turn off"};
        hint_items[1] = {karaoke::back_button(c.settings), "Done"};
        hint_count = 2;
    }
    void start()
    {
        if (c.phone_config.page_root)
            c.voice->start_phones(c.phone_config);
    }

  public:
    explicit JoinScreen(Context &ctx) : c(ctx)
    {
    }
    const char *id() const override
    {
        return "phones";
    }
    const char *title() const override
    {
        return "Add a phone";
    }
    const char *hint() const override
    {
        return "";
    }
    std::span<const ui::Hint> hints() const override
    {
        return {hint_items.data(), hint_count};
    }
    void enter() override
    {
        update_hints();
    }
    void leave() override
    {
        link.clear();
        qr = {};
    }
    void update(const InputFrame &in, float, ui::Feedback &feedback) override
    {
        if (in.is_pressed(Action::back))
        {
            c.nav.go_to = true;
            c.nav.screen_index = int(kMicrophonesScreen);
            feedback.play(audio::Cue::back);
            return;
        }
        if (in.is_pressed(Action::west))
        {
            if (c.voice->phones().state == State::stopped)
                start();
            else
                c.voice->stop_phones();
            feedback.play(audio::Cue::select);
        }
        auto &status = c.voice->phones();
        if (status.state != State::running)
            leave();
        else if (link != status.link)
        {
            link = status.link;
            yt::make_qr(link, 1, &qr);
        }
        update_hints();
    }
    void draw(const Context &ctx, Frame &frame) const override
    {
        auto &p = karaoke_palette();
        auto &f = ctx.fonts;
        auto &list = frame.scene;
        auto &status = ctx.voice->phones();
        bool off = status.state == State::stopped;
        ui::text(list, f.display, title(), 96, 130, 62, p.text);
        gfx::Rect card{96, 194, 790, 790};
        list.rounded_rect(card, 42, p.panel);
        ui::neon_outline(list, card, 42, p.accent2, .65f);
        if (status.state == State::running && qr.valid())
        {
            // Multiples of three are whole pixels from 720p to 4K: no seams between the squares.
            int size = std::max(1, 680 / qr.width / 3) * 3;
            int left = (491 - size * qr.width / 2) / 3 * 3;
            int top = (550 - size * qr.width / 2) / 3 * 3;
            float side = float(size * qr.width);
            list.rounded_rect({float(left), float(top), side, side}, 0, gfx::Color::rgb(0xffffff));
            for (int y = 0; y < qr.height; ++y)
                for (int x = 0; x < qr.width; ++x)
                    if (!qr.rgba[(y * qr.width + x) * 4])
                        list.rounded_rect({float(left + x * size), float(top + y * size),
                                           float(size), float(size)},
                                          0, gfx::Color::rgb(0));
            ui::text(list, f.semibold, link, 491, 931, 29, p.text, gfx::Align::center);
        }
        else
        {
            ui::text(list, f.display, off ? "Off" : "Phone mics", 491, 540, 64, p.accent2,
                     gfx::Align::center);
            ui::text(list, f.semibold, message(status.state), 491, 622, 30, p.text,
                     gfx::Align::center);
        }
        auto line = [&](const std::string &s, float y, float size, gfx::Color ink)
        { ui::text(list, f.semibold, s, 972, y, size, ink); };
        line("1    Scan on your home Wi-Fi", 257, 41, p.accent2);
        line("2    Check the address on the warning", 356, 39, p.text);
        line("       Tap Show Details, then visit this website", 415, 34, p.text_muted);
        line("3    Tap Start singing and allow the mic", 511, 39, p.text);
        line("Phone microphones", 642, 42, p.accent);
        int row = 0;
        for (int i = 0; i < int(kMaxSingers); ++i)
        {
            if (!status.phones[i].used)
                continue;
            const int singer = ctx.voice->singer(i);
            auto ink = singer < 0 ? p.text_muted : singer_color(singer + 1);
            float y = 715 + row++ * 70;
            line("Phone " + std::to_string(i + 1), y, 34, ink);
            bool live = ctx.voice->status(i) == audio::VoiceState::connected;
            ui::text(list, f.semibold,
                     !live        ? "Away"
                     : singer < 0 ? "Not singing"
                                  : "Singer " + std::to_string(singer + 1),
                     1200, y, 32, live ? p.text : p.warning);
            gfx::Rect bar{1450, y - 23, 320, 18};
            list.rounded_rect(bar, 9, p.panel_solid);
            bar.w *= ctx.voice->meter(i);
            if (bar.w > 0)
                list.rounded_rect(bar, std::min(9.f, bar.w / 2), ink);
        }
        if (!row)
            line(status.state == State::running ? "Waiting for the first phone…"
                                                : "No phones connected",
                 720, 34, p.text_muted);
    }
};
} // namespace
std::unique_ptr<Screen> make_join_screen(Context &ctx)
{
    return std::make_unique<JoinScreen>(ctx);
}
} // namespace hui::app
