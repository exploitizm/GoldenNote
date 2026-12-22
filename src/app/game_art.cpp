// GoldenNote - Party games: the pictures they share, drawn from shapes.
// Copyright (C) 2026 GoldenNote contributors
// SPDX-License-Identifier: GPL-3.0-or-later
#include "app/game_art.hpp"
#include "ui/widgets.hpp"
#include <algorithm>
#include <cmath>
namespace hui::app::game::art
{
namespace
{
constexpr float kTurn = 6.2831853f;
constexpr std::uint32_t kTeams[] = {0x3d8bff, 0xff5fc8, 0xff8512, 0x18d1c9, 0x3ddc84, 0xb07bff};
constexpr const char *kTeamNames[] = {"Blue", "Pink", "Orange", "Turquoise", "Green", "Purple"};
constexpr std::uint32_t kSpare[] = {0xff8512, 0x18d1c9, 0xff8ad8, 0xc8f03c};
void person(DrawList &list, float cx, float bottom, float size, Color ink)
{
    list.circle(cx, bottom - size * .78f, size * .2f, ink);
    list.rounded_rect({cx - size * .25f, bottom - size * .52f, size * .5f, size * .52f}, size * .2f,
                      ink);
}
} // namespace

Color team_color(int color)
{
    return Color::rgb(kTeams[std::size_t(std::clamp(color, 0, kTeamColors - 1))]);
}
const char *team_color_name(int color)
{
    return kTeamNames[std::size_t(std::clamp(color, 0, kTeamColors - 1))];
}

template <class Stage, class Singer>
static Color stage_tint(const party::State &state, const Stage &stage, Id id, Singer singer)
{
    const auto color = [&](Id who)
    {
        for (auto &p : state.people)
            if (p.id == who)
                return p.color;
        return 0;
    };
    const int own = color(id);
    int same = 0, spare = 0;
    for (const auto &item : stage)
    {
        const Id other = singer(item);
        if (other == id)
            break;
        same += color(other) == own;
    }
    if (!same)
        return singer_color(own + 1);
    // Everybody before who also had to take a spare one.
    for (std::size_t i = 0; i < stage.size() && singer(stage[i]) != id; ++i)
        for (std::size_t j = 0; j < i; ++j)
            if (color(singer(stage[j])) == color(singer(stage[i])))
            {
                ++spare;
                break;
            }
    return Color::rgb(kSpare[std::size_t(spare) % std::size(kSpare)]);
}
Color tint(const party::State &state, const vector<Id> &stage, Id id)
{
    return stage_tint(state, stage, id, [](Id who) { return who; });
}

Color cast_tint(const party::State &state, const vector<Cast> &cast, Id id)
{
    return stage_tint(state, cast, id, [](const Cast &c) { return c.id; });
}

Color side_tint(const party::State &state, const vector<Cast> &cast, int side)
{
    if (state.game.def().teams)
        return team_color(state.game.teams[std::size_t(side & 1)].color);
    for (auto &c : cast)
        if (c.side == side)
            return cast_tint(state, cast, c.id);
    return singer_color(side + 1);
}

void icon(DrawList &list, int kind, float cx, float cy, float size, Color ink, Color back)
{
    const float s = size / 36;
    switch (kind)
    {
    case 1: // moon
        list.circle(cx, cy, 18 * s, ink);
        list.circle(cx + 8 * s, cy - 6 * s, 15 * s, back);
        break;
    case 3: // vinyl
        list.ring(cx, cy, 17 * s, 6 * s, ink);
        list.circle(cx, cy, 5 * s, ink);
        break;
    case 4:
        heart(list, cx, cy, 36 * s, ink, true);
        break;
    case 5: // bolt
        list.line(cx + 6 * s, cy - 15 * s, cx - 8 * s, cy, 6 * s, ink);
        list.line(cx - 8 * s, cy, cx + 8 * s, cy, 6 * s, ink);
        list.line(cx + 8 * s, cy, cx - 6 * s, cy + 15 * s, 6 * s, ink);
        break;
    case 2: // sun
        list.circle(cx, cy, 9 * s, ink);
        for (int k = 0; k < 8; ++k)
        {
            const float a = kTurn * float(k) / 8;
            list.line(cx + 13 * s * std::sin(a), cy - 13 * s * std::cos(a),
                      cx + 18 * s * std::sin(a), cy - 18 * s * std::cos(a), 3.4f * s, ink);
        }
        break;
    default:
        list.star(cx, cy, 20 * s, ink);
        break;
    }
}
void avatar(DrawList &list, const party::Player *player, float cx, float cy, float radius,
            Color ink, bool dim)
{
    const auto &p = karaoke_palette();
    if (dim)
        ink = gfx::mix(ink, p.background_bottom, .6f);
    list.circle(cx, cy, radius + 5, p.background_bottom);
    list.circle(cx, cy, radius, gfx::mix(p.background_bottom, ink, .22f));
    list.ring(cx, cy, radius, std::max(3.f, radius * .11f), ink);
    icon(list, player ? player->icon : 0, cx, cy, radius * 1.05f, ink,
         gfx::mix(p.background_bottom, ink, .22f));
}
void crown(DrawList &list, float cx, float cy, float width, Color ink)
{
    const float w = width / 2, h = width * .34f;
    const float shape[] = {cx - w,        cy - h * .7f,  cx - w * .48f, cy + h * .05f, cx,
                           cy - h * 1.2f, cx + w * .48f, cy + h * .05f, cx + w,        cy - h * .7f,
                           cx + w * .78f, cy + h,        cx - w * .78f, cy + h};
    list.polygon(shape, 7, ink);
    for (float x : {-1.f, 0.f, 1.f})
        list.circle(cx + x * w, cy - h * (x == 0 ? 1.25f : .78f), width * .075f, ink);
    list.rounded_rect({cx - w * .78f, cy + h * 1.12f, w * 1.56f, width * .07f}, width * .03f, ink);
}
void microphone(DrawList &list, float cx, float cy, float height, Color ink, float angle)
{
    const float dx = std::sin(angle), dy = -std::cos(angle);
    const float head = height * .23f;
    const auto &p = karaoke_palette();
    const float hx = cx + dx * height * .28f, hy = cy + dy * height * .28f;
    list.line(cx - dx * height * .42f, cy - dy * height * .42f, hx, hy, height * .16f, p.text);
    list.circle(hx, hy, head, ink);
    list.line(hx - dx * head * .9f - dy * head * .95f, hy - dy * head * .9f + dx * head * .95f,
              hx - dx * head * .9f + dy * head * .95f, hy - dy * head * .9f - dx * head * .95f,
              height * .06f, p.text);
    list.circle(hx - head * .3f, hy - head * .3f, head * .28f, p.text.with_alpha(.65f));
}
void heart(DrawList &list, float cx, float cy, float size, Color ink, bool full)
{
    const float s = size / 36;
    if (!full)
        ink = ink.with_alpha(.25f);
    list.circle(cx - 7.5f * s, cy - 5 * s, 9.5f * s, ink);
    if (full)
        list.circle(cx + 7.5f * s, cy - 5 * s, 9.5f * s, ink);
    const float point[] = {cx - 16 * s, cy - s, cx + 16 * s, cy - s, cx, cy + 17 * s};
    if (full)
        list.polygon(point, 3, ink);
    else
        list.ring(cx - 7.5f * s, cy - 5 * s, 9.5f * s, 3 * s, ink);
}
void lives(DrawList &list, float x, float cy, int left, int all, Color ink)
{
    const auto &p = karaoke_palette();
    for (int i = 0; i < all; ++i)
    {
        const float cx = x + float(i) * 38;
        if (i < left)
            heart(list, cx, cy, 34, ink, true);
        else
            list.ring(cx, cy, 8, 3, p.text_muted.with_alpha(.5f));
    }
}

void mode(DrawList &list, Mode m, const Rect &r, float t)
{
    const auto &p = karaoke_palette();
    const auto &d = definition(m);
    const auto a = Color::rgb(d.accent), b = Color::rgb(d.accent2);
    const float cx = r.cx(), cy = r.cy(), h = r.h;
    switch (m)
    {
    case Mode::pass:
    {
        // A microphone in flight from one hand to the next.
        const float swing = std::sin(t * 1.3f) * .12f;
        for (int i = 0; i < 4; ++i)
        {
            const float y = cy - h * .24f + float(i) * h * .16f;
            const float x = cx - r.w * (.36f - .05f * float(i % 2));
            list.gradient_rect_h({x, y, r.w * .3f, h * .055f}, h * .027f, a.with_alpha(0),
                                 a.with_alpha(.85f - .13f * float(i)));
        }
        list.circle(cx - r.w * .37f, cy + h * .24f, h * .09f, b.with_alpha(.7f));
        list.circle(cx + r.w * .37f, cy - h * .22f, h * .09f, p.gold);
        microphone(list, cx + r.w * .07f, cy, h * .86f, a, .95f + swing);
        break;
    }
    case Mode::duel:
        // Two waves that meet.
        for (int i = 0; i < 13; ++i)
            for (float side : {-1.f, 1.f})
            {
                const float x = cx + side * (h * .2f + float(i) * r.w * .031f);
                const float wave =
                    .2f +
                    .75f * std::abs(std::sin(float(i) * .75f + t * 1.6f + (side > 0 ? 1.9f : 0)));
                const float height = h * .84f * wave * (1 - float(i) * .045f);
                list.rounded_rect({x - 5, cy - height / 2, 10, height}, 5,
                                  (side < 0 ? a : b).with_alpha(1 - float(i) * .05f));
            }
        list.rotated_rect({cx - h * .13f, cy - h * .13f, h * .26f, h * .26f}, 7, kTurn / 8, p.gold);
        break;
    case Mode::battle:
        for (int side : {-1, 1})
        {
            const auto ink = side < 0 ? a : b;
            for (int i : {2, 1, 0})
            {
                const float hop = std::sin(t * 3 + float(i) + (side > 0 ? 1.5f : 0)) * h * .025f;
                person(list, cx + float(side) * (h * .48f + float(i) * h * .4f),
                       cy + h * .45f + hop, h * (i == 1 ? .9f : .72f),
                       gfx::mix(ink, p.background_bottom, float(i) * .16f));
            }
        }
        icon(list, 5, cx, cy + h * .02f, h * .5f, p.gold, p.panel_solid);
        break;
    case Mode::king:
        rays(list, cx, cy + h * .1f, h * .62f, t, a.with_alpha(.16f));
        microphone(list, cx, cy + h * .2f, h * .62f, b, 0);
        crown(list, cx, cy - h * .24f + std::sin(t * 1.5f) * h * .015f, h * .52f, a);
        break;
    case Mode::last:
    {
        const float light[] = {cx - h * .1f,  r.y,           cx + h * .1f,  r.y,
                               cx + h * .42f, cy + h * .34f, cx - h * .42f, cy + h * .34f};
        list.polygon(light, 4, p.text.with_alpha(.1f + .03f * std::sin(t)));
        for (int side : {-1, 1})
            for (int i : {1, 0})
            {
                const float x = cx + float(side) * h * (.62f + float(i) * .5f);
                const float step = h * (.2f - .08f * float(i));
                list.rounded_rect({x - h * .22f, cy + h * .48f - step, h * .44f, step}, 6,
                                  gfx::mix(a, p.background_bottom, .55f + .15f * float(i)));
                person(list, x, cy + h * .46f - step, h * .46f,
                       p.text_muted.with_alpha(.38f - .12f * float(i)));
            }
        list.rounded_rect({cx - h * .27f, cy + h * .14f, h * .54f, h * .34f}, 8, a);
        person(list, cx, cy + h * .13f, h * .6f, p.gold);
        list.star(cx, cy + h * .31f, h * .09f, p.text);
        break;
    }
    case Mode::save_show:
    {
        // Concert crowd silhouettes + glowing magenta-to-gold energy bar.
        const float bar_w = r.w * .72f, bar_h = h * .16f;
        const Rect bar{cx - bar_w / 2, cy - h * .34f, bar_w, bar_h};
        list.bordered_rect(bar, bar_h / 2, p.background_bottom.with_alpha(.8f), 2.5f, b);
        const float fill = bar_w * (.72f + .1f * std::sin(t * 2.f));
        list.gradient_rect({bar.x + 3, bar.y + 3, fill - 6, bar_h - 6}, bar_h / 2, a, b);
        for (int i = -2; i <= 2; ++i)
        {
            const float px = cx + float(i) * h * .36f;
            const float bob = std::fabs(std::sin(t * 2.4f + float(i))) * h * .06f;
            person(list, px, cy + h * .48f - bob, h * (.42f - .03f * std::fabs(float(i))),
                   i == 0 ? b : (i % 2 == 0 ? a : p.text_muted.with_alpha(.75f)));
        }
        list.star(cx, cy - h * .44f, h * .09f, b);
        break;
    }
    case Mode::harmony:
    {
        // Two intertwined cyan & violet musical waves converging into a gold harmony node.
        const float span = r.w * .74f;
        const int segs = 14;
        for (int i = 0; i < segs; ++i)
        {
            const float f0 = float(i) / float(segs);
            const float f1 = float(i + 1) / float(segs);
            const float x0 = cx - span / 2 + span * f0;
            const float x1 = cx - span / 2 + span * f1;
            const float y0a = cy + std::sin(f0 * kTurn + t * 2.f) * h * .24f;
            const float y1a = cy + std::sin(f1 * kTurn + t * 2.f) * h * .24f;
            const float y0b = cy - std::sin(f0 * kTurn + t * 2.f) * h * .24f;
            const float y1b = cy - std::sin(f1 * kTurn + t * 2.f) * h * .24f;
            list.line(x0, y0a, x1, y1a, 5.f, a);
            list.line(x0, y0b, x1, y1b, 5.f, b);
        }
        list.circle(cx - span / 2, cy, h * .11f, a);
        list.circle(cx + span / 2, cy, h * .11f, b);
        list.circle(cx, cy, h * .14f, p.gold.with_alpha(.28f));
        list.circle(cx, cy, h * .08f, p.gold);
        break;
    }
    case Mode::relay:
    {
        // Connected microphones with a passing green-to-gold energy beam.
        const float dx = r.w * .28f;
        list.line(cx - dx, cy, cx + dx, cy, 6.f, gfx::mix(a, b, .5f));
        const float beam = cx - dx + dx * 2.f * (.5f + .5f * std::sin(t * 2.f));
        list.circle(beam, cy, h * .11f, b);
        microphone(list, cx - dx, cy + h * .05f, h * .65f, a, -.25f);
        microphone(list, cx + dx, cy + h * .05f, h * .65f, b, .25f);
        break;
    }
    }
}

float label(DrawList &list, const ui::FontRef &font, const string &text, float x, float y,
            float size, float width, Color ink, gfx::Align align)
{
    if (!font.font || text.empty())
        return 0;
    return ui::text(list, font, font.font->fit(text, size, width), x, y, size, ink, align);
}
void meter(DrawList &list, const Rect &r, float value, Color left, Color right, float glow)
{
    const auto &p = karaoke_palette();
    const float x = r.cx() + std::clamp(value, -1.f, 1.f) * (r.w / 2 - r.h);
    list.rounded_rect(r.inset(-6), r.h / 2 + 6, p.background_bottom.with_alpha(.88f));
    if (glow > 0)
        list.glow(r, r.h / 2, 26, p.gold.with_alpha(.5f * glow));
    list.rounded_rect({r.x, r.y, x - r.x, r.h}, r.h / 2, left);
    list.rounded_rect({x, r.y, r.x + r.w - x, r.h}, r.h / 2, right);
    // Marks, so that the sides can be told apart without colour: the left one is striped.
    const int stripes = int((x - r.x - r.h * 1.8f) / (r.h * 1.1f)) + 1;
    for (int i = 0; i < stripes; ++i)
    {
        const float s = r.x + r.h + float(i) * r.h * 1.1f;
        list.line(s, r.y + r.h * .72f, s + r.h * .44f, r.y + r.h * .28f, 3,
                  p.background_bottom.with_alpha(.35f));
    }
    list.rounded_rect({r.cx() - 1.5f, r.y - 9, 3, r.h + 18}, 1, p.text.with_alpha(.75f));
    const float k = r.h * .9f;
    list.rotated_rect({x - k / 2 - 4, r.cy() - k / 2 - 4, k + 8, k + 8}, 8, kTurn / 8,
                      p.background_bottom);
    list.rotated_rect({x - k / 2, r.cy() - k / 2, k, k}, 6, kTurn / 8, p.gold);
}
void curve(DrawList &list, const Rect &r, const vector<int> &samples, Color left, Color right,
           float shown)
{
    const auto &p = karaoke_palette();
    list.rounded_rect(r, 18, p.background_bottom.with_alpha(.7f));
    list.rounded_rect({r.x + 14, r.cy() - 1, r.w - 28, 2}, 1, p.text_muted.with_alpha(.5f));
    if (samples.size() < 2)
        return;
    int most = 500;
    for (int v : samples)
        most = std::max(most, std::abs(v));
    const auto point = [&](std::size_t i)
    {
        return std::pair{r.x + 18 + (r.w - 36) * float(i) / float(samples.size() - 1),
                         r.cy() - float(samples[i]) / float(most) * (r.h / 2 - 14)};
    };
    const auto last = std::size_t(float(samples.size() - 1) * std::clamp(shown, 0.f, 1.f));
    for (std::size_t i = 1; i <= last; ++i)
    {
        const auto [x0, y0] = point(i - 1);
        const auto [x1, y1] = point(i);
        list.line(x0, y0, x1, y1, 6, samples[i] >= 0 ? left : right);
    }
    if (last)
    {
        const auto [x, y] = point(last);
        list.circle(x, y, 9, p.gold);
    }
}
void confetti(DrawList &list, float seconds, Color accent, bool reduced)
{
    if (reduced || seconds > 7)
        return;
    const auto &p = karaoke_palette();
    const Color inks[] = {p.gold, accent, p.accent2, p.coral, p.text};
    for (int i = 0; i < 70; ++i)
    {
        const auto mixed = std::uint32_t(i + 1) * 2654435761u;
        const float a = float((mixed ^ mixed >> 15) % 1000) / 1000, b = float(mixed >> 21) / 2048;
        const float y = -40 - 260 * b + (210 + 130 * a) * seconds;
        if (y < -20 || y > 1090)
            continue;
        const float x = 1920 * a + 46 * std::sin(seconds * 1.4f + float(i));
        list.rotated_rect({x - 8, y - 5, 16, 10}, 2, seconds * (1 + a) + float(i),
                          inks[std::size_t(i) % std::size(inks)].with_alpha(
                              std::clamp(7 - seconds, 0.f, 1.f) * .9f));
    }
}
void rays(DrawList &list, float cx, float cy, float radius, float t, Color ink)
{
    for (int i = 0; i < 10; ++i)
    {
        const float a = kTurn * float(i) / 10 + t * .12f, w = .12f;
        const float shape[] = {cx,
                               cy,
                               cx + radius * std::sin(a - w),
                               cy - radius * std::cos(a - w),
                               cx + radius * std::sin(a + w),
                               cy - radius * std::cos(a + w)};
        list.polygon(shape, 3, ink);
    }
}
} // namespace hui::app::game::art
