// GoldenNote - Online rooms screen: disclosure, lobby, 5-letter code entry, room and status.
// Copyright (C) 2026 GoldenNote contributors
// SPDX-License-Identifier: GPL-3.0-or-later

#include "app/karaoke_layout.hpp"
#include "app/screens.hpp"
#include "app/theme.hpp"
#include "audio/voice_input.hpp"
#include "online/client.hpp"
#include "online/names.hpp"
#include "online/protocol.hpp"
#include "online/storage.hpp"
#include "ui/components/button.hpp"
#include "ui/components/component.hpp"
#include "ui/components/pill_menu.hpp"
#include "yt/service.hpp"

#include <algorithm>
#include <cstdio>
#include <memory>
#include <string>
#include <vector>

namespace hui::app
{
namespace
{

using gfx::Align;
using gfx::Color;
using gfx::DrawList;
using gfx::Rect;

// Build the list of active local singers (at least Singer 1).
std::vector<online::SingerIdentity> active_local_singers(const Context &c)
{
    std::vector<online::SingerIdentity> out;
    const auto &names = c.online ? c.online->online_data().names : online::OnlineData{}.names;
    if (c.voice != nullptr)
    {
        for (std::size_t i = 0; i < kMaxSingers; ++i)
        {
            if (c.voice->source(static_cast<std::size_t>(i)) != audio::VoiceInput::none)
                out.push_back({static_cast<int>(i + 1), names[static_cast<std::size_t>(i)]});
        }
    }
    if (out.empty())
        out.push_back({1, names[0]});
    return out;
}

std::string_view console_state_label(online::ConsoleState st, online::RoomPhase phase)
{
    switch (st)
    {
    case online::ConsoleState::idle:
        return phase == online::RoomPhase::choosing ? "In room" : "Watching";
    case online::ConsoleState::asked:
        return "Checking song";
    case online::ConsoleState::have:
        return "Choosing setup";
    case online::ConsoleState::missing:
        return "Missing song";
    case online::ConsoleState::ready:
        return "Ready";
    case online::ConsoleState::singing:
        return "Singing";
    case online::ConsoleState::done:
        return "Finished";
    case online::ConsoleState::gave_up:
        return "Gave up";
    case online::ConsoleState::out:
        return "Watching";
    }
    return "In room";
}

class OnlineScreen final : public Screen
{
  public:
    explicit OnlineScreen(Context &context) : c_(context)
    {
        const ui::Theme &theme = karaoke_theme();
        menu_.style.theme = theme;
        menu_.style.item_height = 68.0f;
        menu_.style.gap = 14.0f;
        menu_.style.text_size = 30.0f;
    }

    const char *id() const override
    {
        return "online";
    }
    const char *title() const override
    {
        return "Online";
    }
    const char *hint() const override
    {
        return hint_.c_str();
    }
    std::span<const ui::Hint> hints() const override
    {
        return {hints_.data(), hint_count_};
    }

    void enter() override
    {
        joining_code_ = false;
        code_input_.clear();
        code_row_ = 0;
        code_col_ = 0;
        focus_ = 0;
        c_.online_picking_song = false;

        if (c_.online_rng == 0)
            c_.online_rng = online::seed_name_rng();
        if (c_.settings.online_enabled && c_.online != nullptr)
            c_.online->ensure_singer_names(&c_.online_rng);
        rebuild_hint();
    }

    void update(const InputFrame &in, float dt, ui::Feedback &feedback) override
    {
        clock_ += dt;
        if (in.target >= 100)
        {
            code_row_ = (in.target - 100) / 7;
            code_col_ = (in.target - 100) % 7;
        }
        else if (in.target >= 0)
            focus_ = in.target;
        const bool back = in.is_pressed(Action::back);
        const bool confirm = in.is_pressed(Action::confirm);
        const bool has_server = !c_.online_server.empty();

        // 1. Not available yet (no server address configured).
        if (!has_server)
        {
            if (back || confirm)
            {
                go_home(feedback);
            }
            rebuild_hint();
            return;
        }

        // 2. First-time privacy disclosure.
        if (!c_.settings.online_enabled)
        {
            if (in.nav == Direction::left || in.nav == Direction::up)
            {
                if (focus_ != 0)
                {
                    focus_ = 0;
                    feedback.play(audio::Cue::focus);
                }
            }
            else if (in.nav == Direction::right || in.nav == Direction::down)
            {
                if (focus_ != 1)
                {
                    focus_ = 1;
                    feedback.play(audio::Cue::focus);
                }
            }
            if (back || (confirm && focus_ == 1))
            {
                go_home(feedback);
                return;
            }
            if (confirm && focus_ == 0)
            {
                c_.settings.online_enabled = true;
                c_.settings_changed = true;
                if (c_.online != nullptr)
                    c_.online->ensure_singer_names(&c_.online_rng);
                focus_ = 0;
                feedback.play(audio::Cue::select);
            }
            rebuild_hint();
            return;
        }

        const bool connected = c_.online != nullptr && c_.online->in_room();
        const bool connecting =
            c_.online != nullptr && c_.online->state() == online::ConnectionState::connecting;
        const bool failed =
            c_.online != nullptr && c_.online->state() == online::ConnectionState::failed;

        // 3. Error / disconnected screen.
        if (failed)
        {
            if (back || confirm)
            {
                c_.online->leave();
                focus_ = 0;
                feedback.play(audio::Cue::back);
            }
            rebuild_hint();
            return;
        }

        // 4. Connecting spinner (can cancel with Back).
        if (connecting)
        {
            if (back)
            {
                c_.online->leave();
                feedback.play(audio::Cue::back);
            }
            rebuild_hint();
            return;
        }

        // 5. Inside an active room.
        if (connected)
        {
            update_room(in, feedback);
            rebuild_hint();
            return;
        }

        // 6. Join code entry grid (19-letter protocol alphabet).
        if (joining_code_)
        {
            update_code_entry(in, feedback);
            rebuild_hint();
            return;
        }

        // 7. Lobby (Create room / Join room / Return to room / Another name).
        update_lobby(in, feedback);
        rebuild_hint();
    }

    void draw(const Context &context, Frame &frame) const override
    {
        ui::Canvas canvas{frame.scene, context.fonts, frame.glass_texture, clock_};
        DrawList &list = canvas.list;
        const KaraokePalette &pal = karaoke_palette();

        // Title header, aligned to the shared 96 px safe margin.
        ui::text(list, context.fonts.display, "Online", karaoke::kMarginX, 130.0f, 62.0f, pal.text);

        if (context.online_server.empty())
        {
            draw_unavailable(list, context.fonts, pal);
            return;
        }
        if (!context.settings.online_enabled)
        {
            draw_disclosure(list, context.fonts, pal);
            return;
        }
        if (context.online != nullptr && context.online->state() == online::ConnectionState::failed)
        {
            draw_error(list, context.fonts, pal, context.online->status_message());
            return;
        }
        if (context.online != nullptr &&
            context.online->state() == online::ConnectionState::connecting)
        {
            draw_connecting(list, context.fonts, pal, context.online->status_message());
            return;
        }
        if (context.online != nullptr && context.online->in_room())
        {
            draw_room(list, context, pal);
            draw_sign_in_note(list, context, pal);
            return;
        }
        if (joining_code_)
        {
            draw_code_entry(list, context.fonts, pal);
            return;
        }
        draw_lobby(list, context, pal);
        draw_sign_in_note(list, context, pal);
    }

  private:
    void draw_sign_in_note(DrawList &list, const Context &context, const KaraokePalette &pal) const
    {
        if (!context.youtube_wants_sign_in || context.service.signed_in())
            return;
        ui::HintLayout layout;
        layout.size = karaoke::kHintIconSize;
        layout.text_size = karaoke::kHintTextSize;
        layout.cy = karaoke::kHintCy;
        layout.item_gap = karaoke::kHintGap;
        layout.font = &context.fonts.regular;
        const float hints_w =
            ui::measure_hints(context.fonts, hints_.data(), static_cast<int>(hint_count_), layout);
        const float room =
            std::max(120.0f, karaoke::kPageRight - hints_w - 40.0f - karaoke::kMarginX);
        const std::string text = "YouTube wants you to sign in \u2014 Settings > Sign in";
        const std::string fitted =
            context.fonts.regular.font != nullptr
                ? context.fonts.regular.font->fit(text, karaoke::kStatusSize, room)
                : text;
        ui::text(list, context.fonts.regular, fitted, karaoke::kMarginX, karaoke::kStatusY,
                 karaoke::kStatusSize, pal.text_quiet);
    }
    void go_home(ui::Feedback &feedback)
    {
        c_.nav.go_to = true;
        c_.nav.screen_index = static_cast<int>(kHomeScreen);
        feedback.play(audio::Cue::back);
    }

    void rebuild_hint()
    {
        const std::string ok = karaoke::confirm_name(c_.settings);
        const std::string back = karaoke::back_name(c_.settings);
        const ui::Button ok_btn = karaoke::confirm_button(c_.settings);
        const ui::Button back_btn = karaoke::back_button(c_.settings);
        hint_count_ = 0;
        if (c_.online_server.empty())
        {
            hint_ = back + ": back to Home";
            hints_[hint_count_++] = {back_btn, "Back"};
        }
        else if (!c_.settings.online_enabled)
        {
            hint_ = ok + ": choose      " + back + ": not now";
            hints_[hint_count_++] = {ok_btn, "Choose"};
            hints_[hint_count_++] = {back_btn, "Not now"};
        }
        else if (c_.online != nullptr && c_.online->state() == online::ConnectionState::connecting)
        {
            hint_ = back + ": cancel";
            hints_[hint_count_++] = {back_btn, "Cancel"};
        }
        else if (c_.online != nullptr && c_.online->state() == online::ConnectionState::failed)
        {
            hint_ = ok + ": continue      " + back + ": back";
            hints_[hint_count_++] = {ok_btn, "Back", back_btn};
        }
        else if (joining_code_)
        {
            hint_ = ok + ": pick letter      " + ui::button_name(ui::Button::square) +
                    ": delete      " + back + ": cancel";
            hints_[hint_count_++] = {ok_btn, "Pick letter"};
            hints_[hint_count_++] = {ui::Button::square, "Delete"};
            hints_[hint_count_++] = {back_btn, "Cancel"};
        }
        else if (c_.online != nullptr && c_.online->in_room())
        {
            hint_ = ok + ": choose      " + back + ": leave room";
            hints_[hint_count_++] = {ok_btn, "Choose"};
            hints_[hint_count_++] = {back_btn, "Leave room"};
        }
        else
        {
            hint_ = ok + ": choose      " + back + ": back to Home";
            hints_[hint_count_++] = {ok_btn, "Choose"};
            hints_[hint_count_++] = {back_btn, "Home"};
        }
    }

    int lobby_item_count() const
    {
        const bool has_saved = c_.online && c_.online->saved_room().has_value();
        return has_saved ? 4 : 3;
    }

    void update_lobby(const InputFrame &in, ui::Feedback &feedback)
    {
        const int count = lobby_item_count();
        focus_ = std::clamp(focus_, 0, count - 1);
        if (in.nav == Direction::up && focus_ > 0)
        {
            --focus_;
            feedback.play(audio::Cue::focus);
        }
        else if (in.nav == Direction::down && focus_ + 1 < count)
        {
            ++focus_;
            feedback.play(audio::Cue::focus);
        }
        if (in.is_pressed(Action::back))
        {
            go_home(feedback);
            return;
        }
        if (!in.is_pressed(Action::confirm))
            return;

        const auto saved = c_.online ? c_.online->saved_room() : std::nullopt;
        const bool has_saved = saved.has_value();
        const int idx_create = 0;
        const int idx_join = 1;
        const int idx_return = has_saved ? 2 : -1;
        const int idx_rename = has_saved ? 3 : 2;

        if (focus_ == idx_create && c_.online != nullptr)
        {
            feedback.play(audio::Cue::select);
            (void)c_.online->create_room(c_.online_server, active_local_singers(c_));
        }
        else if (focus_ == idx_join)
        {
            joining_code_ = true;
            code_input_.clear();
            code_row_ = 0;
            code_col_ = 0;
            feedback.play(audio::Cue::select);
        }
        else if (focus_ == idx_return && has_saved && c_.online != nullptr)
        {
            feedback.play(audio::Cue::select);
            (void)c_.online->join_room(c_.online_server, saved->code, active_local_singers(c_),
                                       online::BackSeat{saved->seat, saved->secret});
        }
        else if (focus_ == idx_rename && c_.online != nullptr)
        {
            c_.online->reroll_names(&c_.online_rng);
            feedback.play(audio::Cue::select);
        }
    }

    void update_code_entry(const InputFrame &in, ui::Feedback &feedback)
    {
        // Grid layout: 3 rows.
        // Row 0: B C D F G H J (7)
        // Row 1: K M N P Q R S (7)
        // Row 2: T V W X Z [Del] [Join] (7)
        constexpr int kRows = 3;
        constexpr int kCols = 7;

        if (in.nav == Direction::left && code_col_ > 0)
        {
            --code_col_;
            feedback.play(audio::Cue::focus);
        }
        else if (in.nav == Direction::right && code_col_ + 1 < kCols)
        {
            ++code_col_;
            feedback.play(audio::Cue::focus);
        }
        else if (in.nav == Direction::up && code_row_ > 0)
        {
            --code_row_;
            feedback.play(audio::Cue::focus);
        }
        else if (in.nav == Direction::down && code_row_ + 1 < kRows)
        {
            ++code_row_;
            feedback.play(audio::Cue::focus);
        }

        if (in.is_pressed(Action::back))
        {
            joining_code_ = false;
            feedback.play(audio::Cue::back);
            return;
        }
        if (in.is_pressed(Action::west) && !code_input_.empty())
        {
            code_input_.pop_back();
            feedback.play(audio::Cue::back);
            return;
        }
        if (!in.is_pressed(Action::confirm))
            return;

        const int cell = code_row_ * kCols + code_col_;
        if (cell < static_cast<int>(online::kRoomCodeAlphabet.size()))
        {
            if (code_input_.size() < online::kRoomCodeLength)
            {
                code_input_.push_back(online::kRoomCodeAlphabet[static_cast<std::size_t>(cell)]);
                feedback.play(audio::Cue::select);
                if (code_input_.size() == online::kRoomCodeLength)
                {
                    code_row_ = 2;
                    code_col_ = 6; // Jump focus to Join
                }
            }
        }
        else if (cell == 19) // Del
        {
            if (!code_input_.empty())
            {
                code_input_.pop_back();
                feedback.play(audio::Cue::back);
            }
        }
        else if (cell == 20) // Join
        {
            if (online::is_valid_room_code(code_input_) && c_.online != nullptr)
            {
                joining_code_ = false;
                feedback.play(audio::Cue::select);
                (void)c_.online->join_room(c_.online_server, code_input_, active_local_singers(c_));
            }
            else
            {
                feedback.play(audio::Cue::error);
            }
        }
    }

    void update_room(const InputFrame &in, ui::Feedback &feedback)
    {
        const bool is_host = c_.online->is_host();
        const bool choosing =
            c_.online->has_room() && c_.online->room().phase == online::RoomPhase::choosing;
        const auto *me = c_.online->my_console();
        const bool guest_can_return_setup =
            c_.online->has_room() && c_.online->room().phase == online::RoomPhase::preparing &&
            c_.online->room().round.has_value() && me != nullptr &&
            (me->state == online::ConsoleState::have || me->state == online::ConsoleState::ready ||
             me->state == online::ConsoleState::asked) &&
            !c_.song_id.empty();
        const int count = guest_can_return_setup ? 3 : ((is_host && choosing) ? 2 : 1);
        focus_ = std::clamp(focus_, 0, count - 1);

        if (in.nav == Direction::up && focus_ > 0)
        {
            --focus_;
            feedback.play(audio::Cue::focus);
        }
        else if (in.nav == Direction::down && focus_ + 1 < count)
        {
            ++focus_;
            feedback.play(audio::Cue::focus);
        }
        if (in.is_pressed(Action::back))
        {
            c_.online->leave();
            focus_ = 0;
            feedback.play(audio::Cue::back);
            return;
        }
        if (!in.is_pressed(Action::confirm))
            return;

        if (guest_can_return_setup)
        {
            if (focus_ == 0)
            {
                c_.nav.go_to = true;
                c_.nav.screen_index = static_cast<int>(kSongSetupScreen);
                feedback.play(audio::Cue::select);
            }
            else if (focus_ == 1)
            {
                c_.online_sat_out_round = c_.online->room().round->round;
                c_.online->send_have(c_.online_sat_out_round, false);
                focus_ = 0;
                feedback.play(audio::Cue::select);
            }
            else
            {
                c_.online->leave();
                focus_ = 0;
                feedback.play(audio::Cue::back);
            }
            return;
        }

        if (is_host && choosing && focus_ == 0)
        {
            c_.online_picking_song = true;
            c_.nav.go_to = true;
            c_.nav.screen_index = static_cast<int>(kSongBrowserScreen);
            feedback.play(audio::Cue::select);
        }
        else
        {
            c_.online->leave();
            focus_ = 0;
            feedback.play(audio::Cue::back);
        }
    }

    void draw_button(DrawList &list, const ui::Fonts &fonts, const KaraokePalette &, const Rect &r,
                     std::string_view label, bool focused, bool = true) const
    {
        targets.add(r, int(targets.items.size()));
        draw_menu_button(list, fonts, r, label, focused ? 1.0f : 0.0f, 34.0f,
                         !c_.settings.reduced_motion);
    }

    void draw_key(DrawList &list, const ui::Fonts &fonts, const KaraokePalette &pal, const Rect &r,
                  std::string_view label, bool focused) const
    {
        const ui::Theme &theme = karaoke_theme();
        const float radius = 22.0f;
        if (focused)
            ui::hard_shadow(list, r, radius, theme, 1.0f);
        list.rounded_rect(r, radius, focused ? pal.accent : pal.panel_solid.with_alpha(0.90f));
        if (!focused)
            list.bordered_rect(r, radius, Color{0.0f, 0.0f, 0.0f, 0.0f}, 2.0f,
                               theme.outline.with_alpha(0.85f));
        ui::text(list, fonts.display, label, r.cx(), r.cy() + 12.0f, 32.0f,
                 focused ? pal.on_accent : pal.text, Align::center);
    }

    void draw_unavailable(DrawList &list, const ui::Fonts &fonts, const KaraokePalette &pal) const
    {
        const Rect card{360.0f, 320.0f, 1200.0f, 320.0f};
        list.bordered_rect(card, 24.0f, pal.panel, 2.0f, pal.text_muted.with_alpha(0.35f));
        ui::text(list, fonts.display, "Not available yet", card.cx(), card.y + 108.0f, 44.0f,
                 pal.text, Align::center);
        ui::text(list, fonts.regular, "Online rooms are not available in this version.", card.cx(),
                 card.y + 170.0f, 28.0f, pal.text_muted, Align::center);
        draw_button(list, fonts, pal, {card.cx() - 160.0f, card.y + 216.0f, 320.0f, 68.0f}, "Back",
                    true);
    }

    void draw_disclosure(DrawList &list, const ui::Fonts &fonts, const KaraokePalette &pal) const
    {
        const Rect card{160.0f, 160.0f, 1600.0f, 740.0f};
        list.bordered_rect(card, 26.0f, pal.panel, 2.0f, pal.text_muted.with_alpha(0.35f));
        ui::text(list, fonts.display, "Play online with friends?", card.x + 64.0f, card.y + 88.0f,
                 48.0f, pal.text);

        ui::text(list, fonts.semibold, "What is sent to the room server:", card.x + 64.0f,
                 card.y + 168.0f, 32.0f, pal.accent2);
        ui::text(list, fonts.regular,
                 "- A made-up name from word lists (like Neon Fox 27), never your real name.",
                 card.x + 84.0f, card.y + 220.0f, 29.0f, pal.text);
        ui::text(list, fonts.regular,
                 "- Your scores, the notes you sing, and a code that identifies the song (not its "
                 "file name).",
                 card.x + 84.0f, card.y + 268.0f, 29.0f, pal.text);
        ui::text(list, fonts.regular,
                 "- The server provider sees your internet address, as with every website.",
                 card.x + 84.0f, card.y + 316.0f, 29.0f, pal.text);

        ui::text(list, fonts.semibold, "What is NEVER sent:", card.x + 64.0f, card.y + 394.0f,
                 32.0f, pal.gold);
        ui::text(list, fonts.regular,
                 "- Never your voice or microphone audio. Never your PSN name or account.",
                 card.x + 84.0f, card.y + 446.0f, 29.0f, pal.text);
        ui::text(list, fonts.regular,
                 "You can turn Online off again in Settings at any time (forgets names and rooms).",
                 card.x + 64.0f, card.y + 522.0f, 27.0f, pal.text_muted);

        draw_button(list, fonts, pal, {card.x + 64.0f, card.y + 596.0f, 360.0f, 80.0f}, "Turn on",
                    focus_ == 0, true);
        draw_button(list, fonts, pal, {card.x + 460.0f, card.y + 596.0f, 320.0f, 80.0f}, "Not now",
                    focus_ == 1, false);
    }

    void draw_connecting(DrawList &list, const ui::Fonts &fonts, const KaraokePalette &pal,
                         std::string_view msg) const
    {
        const Rect card{460.0f, 340.0f, 1000.0f, 280.0f};
        list.bordered_rect(card, 24.0f, pal.panel, 2.0f, pal.text_muted.with_alpha(0.35f));
        ui::text(list, fonts.display, msg.empty() ? "Connecting..." : msg, card.cx(),
                 card.y + 120.0f, 40.0f, pal.text, Align::center);
        ui::text(list, fonts.regular,
                 std::string("Press ") + karaoke::back_name(c_.settings) + " to cancel.", card.cx(),
                 card.y + 188.0f, 26.0f, pal.text_muted, Align::center);
    }

    void draw_error(DrawList &list, const ui::Fonts &fonts, const KaraokePalette &pal,
                    std::string_view msg) const
    {
        const Rect card{320.0f, 300.0f, 1280.0f, 360.0f};
        list.bordered_rect(card, 24.0f, pal.panel, 2.0f, pal.error);
        ui::text(list, fonts.display, "Could not stay in the room", card.cx(), card.y + 96.0f,
                 42.0f, pal.error, Align::center);
        ui::text(list, fonts.regular, msg.empty() ? "Connection closed." : msg, card.cx(),
                 card.y + 168.0f, 28.0f, pal.text, Align::center);
        draw_button(list, fonts, pal, {card.cx() - 180.0f, card.y + 240.0f, 360.0f, 72.0f},
                    "Back to Online", true);
    }

    void draw_lobby(DrawList &list, const Context &context, const KaraokePalette &pal) const
    {
        // Left: action buttons.
        const auto saved = context.online ? context.online->saved_room() : std::nullopt;
        const bool has_saved = saved.has_value();
        std::vector<std::string> items = {"Create room", "Join room"};
        if (has_saved)
            items.push_back("Return to room " + saved->code);
        items.push_back("Another name");

        float y = 210.0f;
        for (int i = 0; i < static_cast<int>(items.size()); ++i)
        {
            draw_button(list, context.fonts, pal, {karaoke::kMarginX, y, 560.0f, 78.0f}, items[i],
                        focus_ == i);
            y += 98.0f;
        }

        // Right: this console's singer names card.
        const Rect card{716.0f, 210.0f, karaoke::kPageRight - 716.0f, 440.0f};
        list.bordered_rect(card, 24.0f, pal.panel, 2.0f, pal.text_muted.with_alpha(0.35f));
        ui::text(list, context.fonts.semibold, "Your singers on this console", card.x + 44.0f,
                 card.y + 64.0f, 30.0f, pal.text_muted);

        const auto locals = active_local_singers(context);
        float sy = card.y + 132.0f;
        for (const auto &s : locals)
        {
            const Color col = singer_color(s.place);
            list.circle(card.x + 68.0f, sy - 10.0f, 18.0f, col);
            ui::text(list, context.fonts.display, std::to_string(s.place), card.x + 68.0f,
                     sy + 1.0f, 24.0f, pal.background_top, Align::center);
            ui::text(list, context.fonts.display, online::format_name(s.name, s.place),
                     card.x + 112.0f, sy, 34.0f, pal.text);
            sy += 68.0f;
        }
        const std::string names_note = "Names are chosen automatically so no typing is needed.";
        ui::text(list, context.fonts.regular,
                 context.fonts.regular.font != nullptr
                     ? context.fonts.regular.font->fit(names_note, 25.0f, card.w - 88.0f)
                     : names_note,
                 card.x + 44.0f, card.y + card.h - 38.0f, 25.0f, pal.text_muted);
    }

    void draw_code_entry(DrawList &list, const ui::Fonts &fonts, const KaraokePalette &pal) const
    {
        const Rect card{260.0f, 170.0f, 1400.0f, 730.0f};
        list.bordered_rect(card, 26.0f, pal.panel, 2.0f, pal.text_muted.with_alpha(0.35f));
        ui::text(list, fonts.display, "Enter 5-letter room code", card.cx(), card.y + 74.0f, 40.0f,
                 pal.text, Align::center);

        // 5 code boxes.
        const float box_w = 104.0f;
        const float box_gap = 22.0f;
        const float total_w = 5 * box_w + 4 * box_gap;
        const float bx0 = card.cx() - total_w * 0.5f;
        for (std::size_t i = 0; i < online::kRoomCodeLength; ++i)
        {
            const Rect br{bx0 + static_cast<float>(i) * (box_w + box_gap), card.y + 112.0f, box_w,
                          112.0f};
            const bool active = i == code_input_.size();
            list.bordered_rect(br, 18.0f, pal.background_bottom, active ? 3.0f : 2.0f,
                               active ? pal.accent2 : pal.text_muted.with_alpha(0.35f));
            if (i < code_input_.size())
            {
                const std::string ch(1, code_input_[i]);
                ui::text(list, fonts.display, ch, br.cx(), br.cy() + 20.0f, 58.0f, pal.text,
                         Align::center);
            }
        }

        // 3x7 letter grid (19 protocol letters + Del + Join).
        constexpr int kCols = 7;
        const float cell_w = 152.0f;
        const float cell_h = 92.0f;
        const float gx = 20.0f;
        const float gy = 20.0f;
        const float grid_w = kCols * cell_w + (kCols - 1) * gx;
        const float gx0 = card.cx() - grid_w * 0.5f;
        const float gy0 = card.y + 276.0f;

        for (int r = 0; r < 3; ++r)
        {
            for (int c = 0; c < kCols; ++c)
            {
                const int idx = r * kCols + c;
                const Rect cr{gx0 + static_cast<float>(c) * (cell_w + gx),
                              gy0 + static_cast<float>(r) * (cell_h + gy), cell_w, cell_h};
                const bool focused = (r == code_row_ && c == code_col_);
                std::string label;
                if (idx < static_cast<int>(online::kRoomCodeAlphabet.size()))
                {
                    label =
                        std::string(1, online::kRoomCodeAlphabet[static_cast<std::size_t>(idx)]);
                }
                else if (idx == 19)
                {
                    label = "Del";
                }
                else
                {
                    label = "Join";
                }
                targets.add(cr, 100 + idx);
                draw_key(list, fonts, pal, cr, label, focused);
            }
        }
    }

    void draw_room(DrawList &list, const Context &context, const KaraokePalette &pal) const
    {
        const online::OnlineClient &oc = *context.online;
        const online::RoomSnapshot &room = oc.room();

        // Large room code banner on the top right.
        const Rect code_box{karaoke::kPageRight - 488.0f, 54.0f, 488.0f, 118.0f};
        list.bordered_rect(code_box, 20.0f, pal.panel, 2.0f, pal.accent2);
        ui::text(list, context.fonts.semibold, "ROOM CODE", code_box.x + 28.0f, code_box.y + 40.0f,
                 24.0f, pal.accent2);
        ui::text(list, context.fonts.display, oc.room_code(), code_box.x + 28.0f,
                 code_box.y + 98.0f, 52.0f, pal.text);

        if (oc.state() == online::ConnectionState::reconnecting)
        {
            ui::text(list, context.fonts.semibold, oc.reconnect_text(online::steady_now_ms()),
                     320.0f, 114.0f, 28.0f, pal.warning);
        }

        // Left: consoles & singers cards (up to 4 consoles).
        float cy = 200.0f;
        for (const online::RoomConsole &con : room.consoles)
        {
            const Rect card{karaoke::kMarginX, cy, 1096.0f, 152.0f};
            const bool is_me = (con.seat == oc.my_seat());
            const bool is_host = (con.seat == room.host);
            const Color border = !con.online
                                     ? pal.warning
                                     : (is_me ? pal.accent2 : pal.text_muted.with_alpha(0.35f));
            list.bordered_rect(card, 20.0f, pal.panel.with_alpha(con.online ? 0.9f : 0.55f),
                               is_me ? 3.0f : 2.0f, border);

            std::string heading = "Console " + std::to_string(con.seat);
            if (is_me)
                heading += " (You)";
            if (is_host)
                heading += "   •   Host";
            if (!con.online)
                heading += "   •   Away";

            ui::text(list, context.fonts.semibold, heading, card.x + 32.0f, card.y + 48.0f, 29.0f,
                     con.online ? pal.text : pal.text_muted);

            std::string st(console_state_label(con.state, room.phase));
            const auto singing = std::count_if(con.singers.begin(), con.singers.end(),
                                               [&](const online::SingerIdentity &s)
                                               { return !online::sits_out(room, con, s.place); });
            if (singing < std::ssize(con.singers))
                st += "   •   " + std::to_string(singing) + " of " +
                      std::to_string(con.singers.size()) + " singers";
            const Color st_col =
                con.state == online::ConsoleState::missing
                    ? pal.error
                    : (con.state == online::ConsoleState::ready ? pal.accent2 : pal.text_muted);
            ui::text(list, context.fonts.semibold, st, card.x + card.w - 32.0f, card.y + 48.0f,
                     27.0f, st_col, Align::right);

            // Singers on this console.
            std::string names;
            for (std::size_t i = 0; i < con.singers.size(); ++i)
            {
                if (i > 0)
                    names += "   •   ";
                names += online::format_name(con.singers[i].name, con.singers[i].place);
                if (online::sits_out(room, con, con.singers[i].place))
                    names += " (sits out)";
            }
            const float wide =
                context.fonts.display.font ? context.fonts.display.measure(names, 33.0f) : 0.0f;
            const float room_for = card.w - 64.0f;
            const float size = wide > room_for ? std::max(26.0f, 33.0f * room_for / wide) : 33.0f;
            const std::string fitted_names =
                context.fonts.display.font ? context.fonts.display.font->fit(names, size, room_for)
                                           : names;
            ui::text(list, context.fonts.display, fitted_names, card.x + 32.0f, card.y + 108.0f,
                     size, con.online ? pal.text : pal.text_muted);

            cy += 172.0f;
        }

        // Right: contextual status & actions.
        const Rect side{1228.0f, 200.0f, karaoke::kPageRight - 1228.0f, 668.0f};
        list.bordered_rect(side, 24.0f, pal.panel, 2.0f, pal.text_muted.with_alpha(0.35f));

        const auto *me = oc.my_console();
        const bool guest_can_return_setup =
            room.phase == online::RoomPhase::preparing && room.round.has_value() && me != nullptr &&
            (me->state == online::ConsoleState::have || me->state == online::ConsoleState::ready ||
             me->state == online::ConsoleState::asked) &&
            !context.song_id.empty();
        if (room.phase == online::RoomPhase::preparing && me &&
            me->state == online::ConsoleState::idle)
        {
            ui::text(list, context.fonts.display, "Song being prepared", side.x + 36.0f,
                     side.y + 78.0f, 36.0f, pal.accent2);
            ui::text(list, context.fonts.regular, "You're in from the next song.", side.x + 36.0f,
                     side.y + 140.0f, 29.0f, pal.text);
            ui::text(list, context.fonts.regular, "Wait here while the room starts", side.x + 36.0f,
                     side.y + 188.0f, 27.0f, pal.text_muted);
            ui::text(list, context.fonts.regular, "this song.", side.x + 36.0f, side.y + 226.0f,
                     27.0f, pal.text_muted);
            draw_button(list, context.fonts, pal,
                        {side.x + 36.0f, side.y + side.h - 108.0f, side.w - 72.0f, 72.0f},
                        "Leave room", true, false);
        }
        else if (guest_can_return_setup)
        {
            ui::text(list, context.fonts.display, "Song being prepared", side.x + 36.0f,
                     side.y + 78.0f, 36.0f, pal.text);
            ui::text(list, context.fonts.regular, "Go back to song setup or sit", side.x + 36.0f,
                     side.y + 138.0f, 28.0f, pal.text_muted);
            ui::text(list, context.fonts.regular, "this song out.", side.x + 36.0f, side.y + 178.0f,
                     28.0f, pal.text_muted);
            draw_button(list, context.fonts, pal,
                        {side.x + 36.0f, side.y + 250.0f, side.w - 72.0f, 76.0f},
                        "Return to song setup", focus_ == 0, true);
            draw_button(list, context.fonts, pal,
                        {side.x + 36.0f, side.y + 348.0f, side.w - 72.0f, 76.0f},
                        "Sit this one out", focus_ == 1, false);
            draw_button(list, context.fonts, pal,
                        {side.x + 36.0f, side.y + 446.0f, side.w - 72.0f, 76.0f}, "Leave room",
                        focus_ == 2, false);
        }
        else if (room.phase == online::RoomPhase::preparing && me &&
                 me->state == online::ConsoleState::missing)
        {
            const bool sat_out = room.round && room.round->round == context.online_sat_out_round;
            if (sat_out)
            {
                ui::text(list, context.fonts.display, "You sit this one out", side.x + 36.0f,
                         side.y + 78.0f, 36.0f, pal.text);
                ui::text(list, context.fonts.regular, "Waiting for the room to sing",
                         side.x + 36.0f, side.y + 140.0f, 28.0f, pal.text_muted);
                ui::text(list, context.fonts.regular, "this song, or for the host to pick",
                         side.x + 36.0f, side.y + 180.0f, 28.0f, pal.text_muted);
                ui::text(list, context.fonts.regular, "another one.", side.x + 36.0f,
                         side.y + 220.0f, 28.0f, pal.text_muted);
            }
            else
            {
                ui::text(list, context.fonts.display, "Song not found", side.x + 36.0f,
                         side.y + 78.0f, 38.0f, pal.error);
                ui::text(list, context.fonts.regular, "This console doesn't have the song",
                         side.x + 36.0f, side.y + 140.0f, 28.0f, pal.text);
                ui::text(list, context.fonts.regular, "the host picked. Waiting for the host",
                         side.x + 36.0f, side.y + 180.0f, 28.0f, pal.text);
                ui::text(list, context.fonts.regular, "to pick another song or start anyway.",
                         side.x + 36.0f, side.y + 220.0f, 28.0f, pal.text);
            }
            draw_button(list, context.fonts, pal,
                        {side.x + 36.0f, side.y + side.h - 108.0f, side.w - 72.0f, 72.0f},
                        "Leave room", true, false);
        }
        else if (room.phase == online::RoomPhase::singing)
        {
            ui::text(list, context.fonts.display, "Song in progress", side.x + 36.0f,
                     side.y + 76.0f, 36.0f, pal.accent2);
            ui::text(list, context.fonts.regular, "Watching live scores:", side.x + 36.0f,
                     side.y + 128.0f, 28.0f, pal.text_muted);
            float ry = side.y + 186.0f;
            const std::int64_t now_ms = online::steady_now_ms();
            const std::array<int, kMaxSingers> zeros{};
            const std::array<bool, kMaxSingers> none{};
            const std::array<std::string, kMaxSingers> empty_names{};
            const auto ranked = oc.build_ranking(now_ms, 0, zeros, none, empty_names);
            for (const auto &e : ranked)
            {
                const Color col = e.grey ? pal.text_muted : pal.text;
                const std::string row_label = std::to_string(e.rank) + ". " + e.name;
                const std::string fitted =
                    context.fonts.semibold.font != nullptr
                        ? context.fonts.semibold.font->fit(row_label, 28.0f, side.w - 196.0f)
                        : row_label;
                ui::text(list, context.fonts.semibold, fitted, side.x + 36.0f, ry, 28.0f, col);
                ui::text(list, context.fonts.display, std::to_string(e.score),
                         side.x + side.w - 36.0f, ry, 29.0f, col, Align::right);
                ry += 50.0f;
            }
            draw_button(list, context.fonts, pal,
                        {side.x + 36.0f, side.y + side.h - 108.0f, side.w - 72.0f, 72.0f},
                        "Leave room", true, false);
        }
        else if (oc.is_host())
        {
            ui::text(list, context.fonts.display, "You are the host", side.x + 36.0f,
                     side.y + 78.0f, 38.0f, pal.text);
            ui::text(list, context.fonts.regular, "Share the 5-letter room code with",
                     side.x + 36.0f, side.y + 140.0f, 28.0f, pal.text_muted);
            ui::text(list, context.fonts.regular, "friends, then pick a song for all.",
                     side.x + 36.0f, side.y + 180.0f, 28.0f, pal.text_muted);
            draw_button(list, context.fonts, pal,
                        {side.x + 36.0f, side.y + 266.0f, side.w - 72.0f, 76.0f}, "Pick a song",
                        focus_ == 0, true);
            draw_button(list, context.fonts, pal,
                        {side.x + 36.0f, side.y + 366.0f, side.w - 72.0f, 76.0f}, "Leave room",
                        focus_ == 1, false);
        }
        else
        {
            ui::text(list, context.fonts.display, "Waiting for host", side.x + 36.0f,
                     side.y + 78.0f, 38.0f, pal.text);
            ui::text(list, context.fonts.regular, "The host is choosing the next song.",
                     side.x + 36.0f, side.y + 140.0f, 28.0f, pal.text_muted);
            draw_button(list, context.fonts, pal,
                        {side.x + 36.0f, side.y + side.h - 108.0f, side.w - 72.0f, 72.0f},
                        "Leave room", true, false);
        }
    }

    Context &c_;
    ui::PillMenu menu_;
    float clock_ = 0.0f;
    int focus_ = 0;
    bool joining_code_ = false;
    std::string code_input_;
    int code_row_ = 0;
    int code_col_ = 0;
    std::string hint_;
    std::array<ui::Hint, 4> hints_{};
    std::size_t hint_count_ = 0;
};

} // namespace

std::unique_ptr<Screen> make_online_screen(Context &context)
{
    return std::make_unique<OnlineScreen>(context);
}

} // namespace hui::app
