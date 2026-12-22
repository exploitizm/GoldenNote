// GoldenNote - Party games: what a game shows over the song.
// Copyright (C) 2026 GoldenNote contributors
// SPDX-License-Identifier: GPL-3.0-or-later
#include "app/game_hud.hpp"
#include "ui/widgets.hpp"
#include <algorithm>
#include <cmath>
namespace hui::app::game
{
namespace
{
const party::Player *player(const party::State &s, Id id)
{
    for (auto &p : s.people)
        if (p.id == id)
            return &p;
    return nullptr;
}
} // namespace

void Hud::restart()
{
    *this = {};
}
gfx::Color Hud::ink(const party::State &s, const Host &host, int cast) const
{
    auto &list = host.referee->cast();
    if (s.game.def().teams)
        return art::side_tint(s, list, list[std::size_t(cast)].side);
    return art::cast_tint(s, list, list[std::size_t(cast)].id);
}

void Hud::update(const party::State &, const Host &host, double picture, float dt, bool reduced,
                 ui::Feedback &feedback)
{
    if (!host.referee)
        return;
    auto &ref = *host.referee;
    const float target = ref.meter();
    meter_ = reduced ? target : meter_ + (target - meter_) * std::min(1.f, dt * 4);
    golden_ = std::max(0.f, golden_ - dt);
    lead_ = std::max(0.f, lead_ - dt);
    quiet_ = std::max(0.f, quiet_ - dt);
    for (auto &n : ref.news())
    {
        if (n.event == Referee::Event::golden)
            golden_ = .9f;
        if (n.event == Referee::Event::lead)
        {
            leader_ = n.cast;
            lead_ = 2.2f;
            // One soft sound at most every few seconds: the microphones hear it too.
            if (quiet_ <= 0)
                feedback.play(audio::Cue::slider, 1.2f, n.cast ? .5f : -.5f, .45f);
            quiet_ = 6;
        }
    }
    const auto change = ref.handover(picture);
    next_ = change ? change->cast : -1;
    if (change)
    {
        if (shown_ != next_ && change->in < 60)
            feedback.play(audio::Cue::tab, 1, 0, .5f);
        shown_ = next_;
        in_ = float(change->in);
        same_mic_ = change->same_mic;
    }
    else if (ref.relay())
        shown_ = -1;
    card_ = std::clamp(card_ + (next_ >= 0 ? dt : -dt) * (reduced ? 100.f : 5.f), 0.f, 1.f);
}

void Hud::ranking(gfx::DrawList &list, const ui::Fonts &f, const party::State &s,
                  const Host &host) const
{
    const auto &p = karaoke_palette();
    auto &ref = *host.referee;
    auto &r = *s.game.round();
    struct Row
    {
        Id id;
        int points;
        bool on, sung;
        gfx::Color ink;
    };
    vector<Row> rows;
    rows.reserve(r.cast.size());
    for (auto &c : r.cast)
        if (c.done)
            rows.push_back({c.id, c.points, false, true, art::cast_tint(s, r.cast, c.id)});
    for (std::size_t i = 0; i < ref.cast().size(); ++i)
        rows.push_back({ref.cast()[i].id, ref.points(int(i)), true, ref.has_sung(int(i)),
                        ink(s, host, int(i))});
    if (rows.size() < 2)
        return;
    std::stable_sort(rows.begin(), rows.end(),
                     [](auto &a, auto &b) { return a.points > b.points; });
    // Seven fit between the tracks; whoever sings now is always among them.
    const std::size_t most = 7;
    if (rows.size() > most)
    {
        const int active = ref.relay() && ref.section_at(host.position) >= 0
                               ? ref.sections()[std::size_t(ref.section_at(host.position))].cast
                               : 0;
        const Id now = ref.cast()[std::size_t(active)].id;
        auto it = std::find_if(rows.begin(), rows.end(), [now](auto &x) { return x.id == now; });
        if (it - rows.begin() >= long(most))
            std::iter_swap(it, rows.begin() + long(most) - 1);
        rows.resize(most);
    }
    const float h = 28 + 44 * float(rows.size());
    const gfx::Rect box{1512, 540 - h / 2, 372, h};
    list.bordered_rect(box, 20, p.background_top.with_alpha(.8f), 1.5f,
                       p.text_muted.with_alpha(.3f));
    for (std::size_t i = 0; i < rows.size(); ++i)
    {
        const float y = box.y + 14 + 44 * float(i);
        art::avatar(list, player(s, rows[i].id), box.x + 36, y + 22, 15, rows[i].ink);
        art::label(list, f.semibold, s.name(rows[i].id), box.x + 64, y + 32, 28, 200,
                   rows[i].on ? p.text : p.text_muted);
        ui::text(list, f.display, rows[i].sung ? std::to_string(rows[i].points / 100) + "%" : "–",
                 box.x + box.w - 18, y + 32, 28, p.text, gfx::Align::right);
    }
}

void Hud::draw(gfx::DrawList &list, const ui::Fonts &f, const party::State &s, const Host &host,
               double, float top, bool reduced) const
{
    if (!host.referee || !s.game.round())
        return;
    const auto &p = karaoke_palette();
    auto &ref = *host.referee;
    auto &g = s.game;
    if (ref.sided())
    {
        const gfx::Rect bar{560, top + 22, 800, 40};
        const auto left = art::side_tint(s, ref.cast(), 0),
                   right = art::side_tint(s, ref.cast(), 1);
        const float glow = reduced ? (golden_ > 0 ? .6f : 0) : std::min(1.f, golden_ * 1.4f);
        const int points[2] = {ref.side(0), ref.side(1)};
        for (int side : {0, 1})
        {
            const float x = side ? 1404.f : 516.f;
            const auto align = side ? gfx::Align::left : gfx::Align::right;
            const auto ink = side ? right : left;
            const gfx::Rect plate =
                side ? gfx::Rect{1386, top, 470, 92} : gfx::Rect{64, top, 470, 92};
            list.rounded_rect(plate, 30, p.background_top.with_alpha(.78f));
            string name;
            bool sung = false;
            Id lead = 0;
            for (std::size_t i = 0; i < ref.cast().size(); ++i)
                sung |= ref.cast()[i].side == side && ref.has_sung(int(i));
            for (auto &c : ref.cast())
                if (c.side == side)
                {
                    if (!lead)
                        lead = c.id;
                    name += (name.empty() ? "" : " + ") + s.name(c.id);
                }
            if (g.def().teams)
                name = g.teams[std::size_t(side)].name;
            const float edge = side ? plate.x + plate.w - 50 : plate.x + 50;
            if (g.def().teams)
            {
                list.circle(edge, plate.cy(), 32, ink);
                ui::text(list, f.display, side ? "B" : "A", edge, plate.cy() + 14, 38,
                         p.background_bottom, gfx::Align::center);
            }
            else
                art::avatar(list, player(s, lead), edge, plate.cy(), 32, ink);
            if (g.champion && g.champion == lead)
                art::crown(list, edge, plate.y - 8, 46, p.gold);
            art::label(list, f.semibold, ui::upper(name), x, top + 36, 30, 340, ink, align);
            ui::text(list, f.display, sung ? std::to_string(points[side]) : "–", x, top + 80, 42,
                     p.text, align);
        }
        art::meter(list, bar, meter_, left, right, glow);
        const int lead = ref.advantage();
        if (std::abs(lead) > kTieMargin)
        {
            // An arrow as well as the place: who is ahead can be read without the colours.
            const float x = 960, y = top + 104;
            const string number = "+" + std::to_string(std::abs(lead));
            const float w = f.display.measure(number, 34);
            list.rounded_rect({x - w / 2 - 46, y - 24, w + 92, 46}, 23,
                              p.background_top.with_alpha(.8f));
            ui::text(list, f.display, number, x, y + 11, 34, p.gold, gfx::Align::center);
            const float side = lead > 0 ? -1.f : 1.f;
            list.triangle({x + side * (w / 2 + 22) - 10, y - 10, 20, 20}, p.gold, 0,
                          side * 1.5708f);
        }
        if (lead_ > 0 && leader_ >= 0)
        {
            string who = g.def().teams ? g.teams[std::size_t(leader_)].name : "";
            if (who.empty())
                for (auto &c : ref.cast())
                    if (c.side == leader_)
                        who = s.name(c.id);
            const string text = ui::upper(who) + " TAKES THE LEAD";
            const float fade = reduced ? 1 : std::min({1.f, lead_ * 2.5f, (2.2f - lead_) * 6});
            art::label(list, f.display, text, 960, top - 4, 30, 780,
                       (leader_ ? right : left).with_alpha(fade), gfx::Align::center);
        }
    }
    else
        ranking(list, f, s, host);
    if (card_ > .01f && shown_ >= 0 && shown_ < int(ref.cast().size()))
    {
        const auto &c = ref.cast()[std::size_t(shown_)];
        const auto color = ink(s, host, shown_);
        const float y = ref.sided() ? top + 146 : top + 60;
        const gfx::Rect box{610, y, 700, 190};
        list.push_opacity(card_);
        list.push_transform(reduced ? 1 : .94f + .06f * card_, box.cx(), box.cy(), 0, 0);
        list.bordered_rect(box, 44, p.background_top.with_alpha(.92f), 4, color);
        art::avatar(list, player(s, c.id), box.x + 98, box.cy(), 56, color);
        ui::text(list, f.semibold, "NEXT UP", box.x + 182, box.y + 56, 30, p.accent2);
        art::label(list, f.display, ui::upper(s.name(c.id)), box.x + 182, box.y + 112, 56, 350,
                   p.text);
        art::label(list, f.semibold,
                   same_mic_ ? "Take the microphone" : "Microphone " + std::to_string(c.slot + 1),
                   box.x + 182, box.y + 154, 29, 350, p.text_muted);
        const int count = std::max(1, int(std::ceil(in_)));
        const float beat = reduced || count > 3 ? 0 : in_ - std::floor(in_);
        list.circle(box.x + box.w - 92, box.cy(), 62, color);
        ui::text(list, f.display, std::to_string(count), box.x + box.w - 92, box.cy() + 30,
                 80 + 10 * beat, p.background_bottom, gfx::Align::center);
        list.pop_transform();
        list.pop_opacity();
    }
}
} // namespace hui::app::game
