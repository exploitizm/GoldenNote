// GoldenNote - Song results and replay controls.
// Copyright (C) 2026 GoldenNote contributors
// SPDX-License-Identifier: GPL-3.0-or-later

#include "app/screens.hpp"
#include "app/karaoke_layout.hpp"
#include "app/modifier_hud.hpp"
#include "app/song_browser_model.hpp"
#include "app/thumbs.hpp"
#include "ui/components/cover_tile.hpp"
#include <algorithm>

namespace hui::app
{
namespace
{
using gfx::Align;
using gfx::Rect;
class ResultsScreen final : public Screen
{
    Context &c;
    ui::CoverTile cover;
    std::array<tween::Spring, 3> motion;
    int focus = 0;
    float elapsed = 0;
    struct Summary
    {
        std::vector<Accuracy> bars;
        std::string best;
    };
    std::vector<Summary> summaries;
    std::string verdict;
    bool record_cue = false;
    std::array<ui::Hint, 3> hint_items{};
    std::size_t hint_count = 0;
    void update_hints()
    {
        const ui::Button ok_btn = karaoke::confirm_button(c.settings);
        const ui::Button back_btn = karaoke::back_button(c.settings);
        if (!c.results.online.empty())
        {
            hint_items[0] = {ok_btn, "Back to room", back_btn};
            hint_count = 1;
        }
        else
        {
            hint_items[0] = {ok_btn, revealed() ? "Choose" : "Skip"};
            hint_items[1] = {back_btn, "Songs"};
            hint_count = 2;
        }
    }
    void play_record(ui::Feedback &feedback)
    {
        if (record_cue && revealed())
        {
            feedback.play(audio::Cue::new_record);
            record_cue = false;
        }
    }
    bool revealed() const
    {
        return elapsed >= reveal_time;
    }

  public:
    explicit ResultsScreen(Context &context) : c(context)
    {
        cover.style.theme = karaoke_theme();
        cover.style.title_size = 48;
        cover.style.artist_size = 34;
        cover.style.initials_size = 132;
        cover.style.text_gap = 26;
        cover.set_bounds({96, 240, 524, ui::CoverTile::height_for(524, cover.style)});
    }
    const char *id() const override
    {
        return "results";
    }
    const char *title() const override
    {
        return "Results";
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
        focus = 0;
        for (int i = 0; i < 3; ++i)
            motion[i].snap(i == 0 ? 1.f : 0.f);
        summaries.clear();
        record_cue = false;
        verdict = outcome(c.results.singers);
        elapsed = reveal_time + 1;
        for (auto &s : c.results.singers)
        {
            record_cue |=
                s.record == Record::improved || (c.results.challenge_mode && s.challenge_pb);
            summaries.push_back({accuracy_bars(s.lines), best_line(s.lines)});
            if (result_hint(s).empty() && !c.settings.reduced_motion)
                elapsed = 0;
        }
        update_hints();
    }
    void update(const InputFrame &in, float dt, ui::Feedback &feedback) override
    {
        play_record(feedback);
        if (in.target >= 0 && in.target < 3)
            focus = in.target;
        bool back = in.is_pressed(Action::back);
        if (back || in.is_pressed(Action::confirm))
        {
            if (!c.results.online.empty())
            {
                c.nav.go_to = true;
                c.nav.screen_index = kOnlineScreen;
                feedback.play(back ? audio::Cue::back : audio::Cue::select);
                return;
            }
            if (!back && !revealed())
            {
                elapsed = reveal_time + 1;
                if (record_cue)
                    play_record(feedback);
                else
                    feedback.play(audio::Cue::select);
                return;
            }
            constexpr int destinations[] = {kKaraokeScreen, kSongSetupScreen, kSongBrowserScreen};
            c.song_id = c.results.id;
            c.nav.go_to = true;
            c.nav.screen_index = destinations[back ? 2 : focus];
            feedback.play(back ? audio::Cue::back : audio::Cue::select);
            return;
        }
        int prev = focus;
        if (in.nav == Direction::left || in.nav == Direction::up)
            focus = std::max(0, focus - 1);
        if (in.nav == Direction::right || in.nav == Direction::down)
            focus = std::min(2, focus + 1);
        if (prev != focus)
            feedback.play(audio::Cue::focus);
        for (int i = 0; i < 3; ++i)
        {
            motion[i].target = i == focus ? 1.f : 0.f;
            if (c.settings.reduced_motion)
                motion[i].snap(motion[i].target);
            else
                motion[i].update(dt, 12);
        }
        elapsed = std::min(reveal_time + 1, elapsed + dt);
        play_record(feedback);
        update_hints();
    }

    void draw_place(gfx::DrawList &list, int place, float right, float baseline) const
    {
        if (!place)
            return;
        auto &p = karaoke_palette();
        constexpr const char *words[] = {"1st", "2nd", "3rd", "4th"};
        static_assert(std::size(words) == kMaxSingers);
        const float w = ui::text(list, c.fonts.display, words[place - 1], right, baseline, 40,
                                 place == 1 ? p.gold : p.text, Align::right);
        if (place == 1)
            list.star(right - w - 30, baseline - 14, 22, p.gold);
    }
    void card(gfx::DrawList &list, size_t index, Rect r, bool solo, bool compact) const
    {
        auto &s = c.results.singers[index];
        auto &summary = summaries[index];
        auto &p = karaoke_palette();
        auto &f = c.fonts;
        auto color = s.color;
        const bool winner = compact && revealed() && place(c.results.singers, index) == 1;
        ui::neon_glow(list, r, 32, p.gold, winner ? 1.f : 0.f);
        list.rounded_rect(r, 32, winner ? p.panel_solid : p.panel);
        ui::neon_outline(list, r, 32, color, .8f);
        if (winner)
            list.bordered_rect(r, 32, p.gold.with_alpha(0), 4, p.gold);
        float x = r.x + 36, y = r.y, width = r.w - 72;
        list.rounded_rect({x, y + 34, 20, 20}, 10, color);
        ui::text(list, f.semibold, "Singer " + std::to_string(s.number), x + 34, y + 56, 34,
                 p.text);
        if (compact && revealed())
            draw_place(list, place(c.results.singers, index), x + width, y + 58);
        if (auto help = result_hint(s); !help.empty())
        {
            if (s.points.scorable)
                ui::text(list, f.display, "We didn't hear you", x, r.cy(), compact ? 38 : 52,
                         p.text);
            ui::text(list, f.semibold, help, x, r.cy() + 54, compact ? 28 : 34, p.accent2);
            return;
        }
        const float base = y + (solo ? 218 : 134);
        const int shown_score = c.results.challenge_mode ? s.challenge_score : s.points.score;
        ui::text(list, f.display, score_text(count_up(shown_score, elapsed)), x, base,
                 solo      ? 144
                 : compact ? 72
                           : 84,
                 color);
        if (revealed())
        {
            bool improved =
                c.results.challenge_mode ? s.challenge_pb : (s.record == Record::improved);
            bool high = improved || s.points.score >= 9000;
            std::string message;
            if (c.results.challenge_mode)
            {
                if (s.challenge_pb && s.challenge_best > 0)
                    message = "New challenge best! Before: " + score_text(s.challenge_best);
                else if (s.challenge_pb)
                    message = "First challenge record · Standard PBs protected";
                else if (s.challenge_best > 0)
                    message = "Challenge best: " + score_text(s.challenge_best);
                else
                    message = "Standard accuracy: " + score_text(s.points.score);
                if (c.results.modifiers.has(mods::ModifierId::sudden_death))
                    message += s.survived ? "  ·  Survived" : "  ·  Eliminated";
                else if (c.results.modifiers.has(mods::ModifierId::combo_rush))
                    message += "  ·  Best combo " + std::to_string(s.best_combo);
                else if (c.results.modifiers.has(mods::ModifierId::perfect))
                    message += "  ·  Perfect " + std::to_string(s.perfect_notes) + "/" +
                               std::to_string(s.total_eligible_notes);
            }
            else if (improved)
                message = "New best! Before: " + score_text(s.best);
            else if (s.record == Record::first)
                message = "First score on this song";
            else if (s.record == Record::held)
                message = "Best: " + score_text(s.best);
            if (!message.empty())
                ui::text(list, f.semibold,
                         f.semibold.font ? f.semibold.font->fit(message, solo ? 32 : 24, width)
                                         : message,
                         x, base + (solo ? 64 : 40), solo ? 32 : 24, improved ? p.gold : p.text);
            auto ink = high ? p.gold : color;
            float size = solo ? 62 : compact ? 32 : 46;
            float w = f.display.measure(s.rating, size) + 44;
            // Clear of the line below, which is longer than half a small card.
            const float line = base - (compact ? 10 : 0);
            Rect pill{x + width - w, line - size - 6, w, size + 26};
            float flash = high ? std::max(0.f, 1 - (elapsed - reveal_time) * 2) : 0;
            list.glow(pill, pill.h / 2, 24 + 56 * flash, ink.with_alpha(.4f + .45f * flash));
            list.rounded_rect(pill, pill.h / 2, ink);
            ui::text(list, f.display, s.rating, pill.cx(), line, size, p.background_top,
                     Align::center);
        }
        const auto count = summary.bars.size();
        float bottom = y + r.h - (solo ? 80 : 62);
        float height = solo ? 192 : 48;
        if (solo)
            ui::text(list, f.semibold, "Line accuracy", x, bottom - height - 28, 30, p.text_muted);
        for (size_t i = 0; i < count; ++i)
        {
            float step = width / count;
            float w = std::min(68.f, step * .76f);
            Rect bar{x + (i + .5f) * step - w / 2, bottom - height, w, height};
            list.rounded_rect(bar, std::min(9.f, w / 2), p.text_muted.with_alpha(.14f));
            bar.h = height * float(summary.bars[i].accuracy) * bar_growth(i, count, elapsed);
            bar.y = bottom - bar.h;
            if (bar.h > 0)
                list.rounded_rect(bar, std::min({9.f, bar.h / 2, w / 2}), color);
        }
        if (revealed() && !summary.best.empty() && f.semibold.font)
        {
            float size = solo ? 38 : 28;
            ui::text(list, f.semibold,
                     f.semibold.font->fit("Best line: " + summary.best, size, width), x,
                     bottom + (solo ? 54 : 40), size, p.text);
        }
    }

    void draw_online(gfx::DrawList &list, Frame &frame) const
    {
        auto &p = karaoke_palette();
        auto &f = c.fonts;
        auto &results = c.results;
        ui::text(list, f.display, "Room results", 96, 130, 62, p.text);

        ui::Canvas canvas{list, f, frame.glass_texture, 0};
        auto texture = c.load_covers ? c.thumbs.texture(cover_url(results.video)) : 0;
        cover.draw(canvas, {results.title, results.artist, "", texture, {0, .125f, 1, .75f}});
        if (!results.online_note.empty() && f.regular.font)
            ui::text(list, f.regular, f.regular.font->fit(results.online_note, 25, 524), 96, 770,
                     25, p.warning);

        const size_t n = std::min<size_t>(results.online.size(), 8);
        const Rect board{680, 184, 1144, 668};
        list.rounded_rect(board, 32, p.panel);
        ui::neon_outline(list, board, 32, p.accent2, .55f);

        const float row_h = 76.0f;
        const float start_y = board.y + 30.0f;
        for (size_t i = 0; i < n; ++i)
        {
            const auto &e = results.online[i];
            const Rect r{board.x + 24.0f, start_y + float(i) * row_h, board.w - 48.0f,
                         row_h - 10.0f};
            const bool first = (e.rank == 1 && e.score > 0);
            const bool is_local = e.local_index >= 0 && e.local_index < int(kMaxSingers);
            const gfx::Color accent = is_local ? singer_color(e.local_index + 1) : p.text_muted;
            if (is_local)
            {
                list.rounded_rect(r, 18.0f, p.panel_solid);
                ui::neon_outline(list, r, 18.0f, first ? p.gold : accent, .75f);
            }
            else if (first)
            {
                list.rounded_rect(r, 18.0f, p.panel_solid.with_alpha(0.75f));
                ui::neon_outline(list, r, 18.0f, p.gold, .65f);
            }
            else
            {
                list.rounded_rect(r, 18.0f, p.background_top.with_alpha(0.35f));
            }
            const float cy = r.y + r.h * 0.5f + 12.0f;
            // Rank number (gold for all tied 1st-place singers, otherwise neutral).
            const int rank = e.rank > 0 ? e.rank : (static_cast<int>(i) + 1);
            ui::text(list, f.display, std::to_string(rank), r.x + 36.0f, cy, 34.0f,
                     first ? p.gold : p.text_muted, Align::center);
            if (is_local)
                list.circle(r.x + 76.0f, r.y + r.h * 0.5f, 9.0f, accent);
            const float name_x = is_local ? r.x + 102.0f : r.x + 74.0f;
            const std::string display_name =
                f.semibold.font ? f.semibold.font->fit(e.name, 30.0f, 560.0f) : e.name;
            ui::text(list, f.semibold, display_name, name_x, cy, 30.0f,
                     e.done ? p.text : p.text_muted);
            if (!e.done)
                ui::text(list, f.regular, "Did not finish", r.x + r.w - 220.0f, cy, 24.0f,
                         p.warning, Align::right);
            ui::text(list, f.display, score_text(e.score), r.x + r.w - 28.0f, cy, 36.0f,
                     is_local ? gfx::mix(accent, p.text, .55f) : (first ? p.gold : p.text),
                     Align::right);
        }

        // Single primary button: Back to room.
        const Rect btn{680.0f, 884.0f, 1144.0f, 108.0f};
        draw_menu_button(list, f, targets.add(btn, 0), "Back to room", 1.0f, 40.0f,
                         !c.settings.reduced_motion);
    }

    void draw(const Context &, Frame &frame) const override
    {
        auto &list = frame.scene;
        auto &p = karaoke_palette();
        auto &f = c.fonts;
        auto &results = c.results;
        if (!results.online.empty())
        {
            draw_online(list, frame);
            return;
        }
        ui::text(list, f.display, results.challenge_mode ? "Challenge results" : title(), 96, 130,
                 62, p.text);
        if (results.challenge_mode && results.modifiers.any())
            mods::hud::draw_badge_strip(list, f, results.modifiers, 1252.0f, 88.0f, 1140.0f,
                                        c.settings.reduced_motion);
        if (results.singers.empty())
            return;
        ui::Canvas canvas{list, f, frame.glass_texture, 0};
        auto texture = c.load_covers ? c.thumbs.texture(cover_url(results.video)) : 0;
        cover.draw(canvas, {results.title, results.artist, "", texture, {0, .125f, 1, .75f}});
        if (revealed())
        {
            // "Draw: Singers 1, 2 and 4" is the longest and has to end before the cards.
            const float w = f.display.font ? f.display.measure(verdict, 52) : 0;
            ui::text(list, f.display, verdict, 96, 770, w > 552 ? 52 * 552 / w : 52, p.gold);
        }
        bool solo = summaries.size() == 1, compact = summaries.size() > 2;
        for (size_t i = 0; i < summaries.size(); ++i)
        {
            Rect r{680, 190, 1144, 632};
            if (!solo)
            {
                r.h = 302;
                r.y += 330 * float(compact ? i / 2 : i);
            }
            if (compact)
            {
                r.w = 558;
                r.x += 586 * float(i % 2);
            }
            card(list, i, r, solo, compact);
        }
        constexpr const char *labels[] = {"Sing again", "Change setup", "Back to songs"};
        for (int i = 0; i < 3; ++i)
        {
            Rect r{96.f + 586 * i, 884, 556, 108};
            draw_menu_button(list, f, targets.add(r, i), labels[i], motion[i].value, 40.0f,
                             !c.settings.reduced_motion);
        }
    }
};
} // namespace
std::unique_ptr<Screen> make_results_screen(Context &context)
{
    return std::make_unique<ResultsScreen>(context);
}
} // namespace hui::app
