// GoldenNote - "Add a microphone": what this computer has, and which of it is used (T-032).
// Copyright (C) 2026 GoldenNote contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// Part of the Microphones screen. The list comes from the system without opening a device; only
// what is chosen here is opened, by the shell, once the settings say so.

#pragma once
#include "app/pointer.hpp"

#include "app/karaoke_layout.hpp"
#include "app/mic_cards.hpp"
#include "audio/mic_set.hpp"

#include <algorithm>
#include <span>
#include <string>
#include <vector>

namespace hui::app
{
class MicPicker
{
  public:
    static constexpr const char *kRefused =
        "Windows keeps microphones from programs: allow them in Settings, Privacy & security, "
        "Microphone.";

    bool open() const
    {
        return open_;
    }
    void show()
    {
        open_ = true;
        full_ = false;
        device_ = 0;
        top_ = 0;
    }
    void close()
    {
        open_ = false;
    }

    void update(Context &c, const InputFrame &in, ui::Feedback &feedback)
    {
        if (in.is_pressed(Action::back))
        {
            close();
            feedback.play(audio::Cue::back);
            return;
        }
        const auto rows = list(*c.voice);
        int at = focused(rows);
        if (in.target >= 0 && in.target < int(rows.size()))
            at = in.target;
        if (at < 0)
            return;
        if (in.nav == Direction::up || in.nav == Direction::down)
        {
            const int next =
                std::clamp(at + (in.nav == Direction::up ? -1 : 1), 0, int(rows.size()) - 1);
            if (next != at)
                feedback.play(audio::Cue::focus);
            else if (!in.nav_repeat)
                feedback.play(audio::Cue::error, 1.f, 0.f, .6f);
            at = next;
            full_ = false;
        }
        // From here on the row keeps the focus, whatever is plugged in or out around it.
        device_ = rows[std::size_t(at)].device.id;
        use_ = rows[std::size_t(at)].use;
        top_ = std::clamp(top_, std::max(0, at - kRows + 1), at);
        top_ = std::min(top_, std::max(0, int(rows.size()) - kRows));
        if (!in.is_pressed(Action::confirm))
            return;
        full_ = !audio::choose_mic(c.settings, c.voice->mics()->devices(),
                                   rows[std::size_t(at)].device, use_);
        c.settings_changed |= !full_;
        feedback.play(full_ ? audio::Cue::error : audio::Cue::toggle);
    }

    std::size_t hints(const Context &c, std::span<ui::Hint> out) const
    {
        std::size_t count = 0;
        const auto rows = list(*c.voice);
        if (const int at = focused(rows); at >= 0)
            out[count++] = {karaoke::confirm_button(c.settings),
                            used(c.settings, rows[std::size_t(at)]) ? "Take away" : "Use it"};
        out[count++] = {karaoke::back_button(c.settings), "Done"};
        return count;
    }
    std::string keys(const Context &c) const
    {
        const auto rows = list(*c.voice);
        const int at = focused(rows);
        std::string text;
        if (at >= 0)
            text = std::string(karaoke::confirm_name(c.settings)) +
                   (used(c.settings, rows[std::size_t(at)]) ? ": take it away      "
                                                            : ": use it      ");
        return text + std::string(karaoke::back_name(c.settings)) + ": done";
    }

    void draw(gfx::DrawList &list_, const Context &c, Targets *targets = nullptr) const
    {
        const auto &p = karaoke_palette();
        const auto &f = c.fonts;
        const auto rows = list(*c.voice);
        const bool refused = c.voice->mics()->refused();
        ui::text(list_, f.display, "Add a microphone", mics::kLeft, mics::kTitleY, 62, p.text);
        ui::text(list_, f.semibold, refused ? kRefused : "Choose up to four, one for each singer.",
                 mics::kLeft, mics::kSubtitleY, 31, refused ? p.warning : p.text_muted);
        if (rows.empty())
        {
            const gfx::Rect r{mics::kLeft, kTop + 60, mics::kWidth, 260};
            list_.rounded_rect(r, 40, p.panel);
            ui::neon_outline(list_, r, 40, p.accent2, .65f);
            ui::text(list_, f.display, "No microphone found", r.cx(), r.y + 118, 52, p.accent2,
                     gfx::Align::center);
            ui::text(list_, f.semibold, "Plug one in: it appears here by itself.", r.cx(),
                     r.y + 184, 35, p.text, gfx::Align::center);
            return;
        }
        const int at = focused(rows);
        const int end = std::min(int(rows.size()), top_ + kRows);
        for (int i = top_; i < end; ++i)
        {
            gfx::Rect r{mics::kLeft, kTop + kPitch * float(i - top_), mics::kWidth, kHeight};
            if (targets)
                targets->add(r, i);
            draw_row(list_, c, rows[std::size_t(i)], r, i == at);
        }
        std::string words = full_ ? "Four microphones at most: take one away first."
                            : audio::mics_chosen(c.settings)
                                ? "With none chosen, the game uses the system's standard one."
                                : "None is chosen, so the game uses the system's standard one.";
        if (int(rows.size()) > kRows)
            words += "      " + std::to_string(at + 1) + " of " + std::to_string(rows.size());
        ui::text(list_, f.semibold, words, mics::kLeft, 958, 31, full_ ? p.warning : p.text);
    }

  private:
    static constexpr int kRows = 7;
    static constexpr float kTop = 226, kPitch = 98, kHeight = 84;

    struct Row
    {
        audio::MicDevice device;
        audio::MicUse use = audio::MicUse::one;
        bool choice = false;    // there is another row for this device
        bool suggested = false; // of the two, the likely one
        std::string name;       // with a number if there are two of that name
    };
    static std::vector<Row> list(const audio::VoiceInput &voice)
    {
        using audio::MicUse;
        std::vector<Row> rows;
        for (const auto &device : voice.mics()->devices())
        {
            const std::string name =
                device.twin > 0 ? device.name + " " + std::to_string(device.twin + 1) : device.name;
            if (device.channels != 2)
            {
                rows.push_back({device, MicUse::one, false, false, name});
                continue;
            }
            const bool two = audio::two_mics_likely(device);
            rows.push_back({device, two ? MicUse::two : MicUse::one, true, two, name});
            rows.push_back({device, two ? MicUse::one : MicUse::two, true, false, name});
        }
        return rows;
    }
    int focused(const std::vector<Row> &rows) const
    {
        for (std::size_t i = 0; i < rows.size(); ++i)
            if (rows[i].device.id == device_ && rows[i].use == use_)
                return int(i);
        return rows.empty() ? -1 : 0;
    }
    static bool used(const Settings &settings, const Row &row)
    {
        return audio::mic_use(settings, row.device) == row.use;
    }
    static void draw_row(gfx::DrawList &list, const Context &c, const Row &row, const gfx::Rect &r,
                         bool focus)
    {
        const auto &p = karaoke_palette();
        const auto &f = c.fonts;
        const bool on = used(c.settings, row);
        const bool standard =
            row.device.standard && row.use == audio::MicUse::one && !audio::mics_chosen(c.settings);
        if (focus)
            ui::neon_glow(list, r, 24, p.accent, 1);
        list.rounded_rect(r, 24, focus ? p.panel_solid : p.panel);
        ui::neon_outline(list, r, 24, focus ? p.accent : p.accent2, focus ? 1.f : .35f);
        const gfx::Rect dot{r.x + 28, r.cy() - 17, 34, 34};
        list.rounded_rect(dot, 17, on || standard ? p.accent2 : p.background_top);
        ui::neon_outline(list, dot, 17, p.accent2, .8f);
        const auto fit = [](const ui::FontRef &font, const std::string &s, float size, float room)
        { return font.font ? font.font->fit(s, size, room) : s; };
        const float room = row.choice ? 800 : 1250;
        ui::text(list, f.display, fit(f.display, row.name, 34, room), r.x + 88, r.cy() + 12, 34,
                 p.text);
        if (row.choice)
            ui::text(list, f.semibold,
                     row.use == audio::MicUse::two ? "Two microphones (left and right)"
                                                   : "As one microphone",
                     r.x + 920, r.cy() + 10, 29, p.text);
        const char *words = on              ? "In use"
                            : standard      ? "Standard, in use"
                            : row.suggested ? "Suggested"
                                            : "";
        ui::text(list, f.semibold, words, r.x + r.w - 32, r.cy() + 10, 29,
                 on || standard ? p.accent2 : p.gold, gfx::Align::right);
    }

    bool open_ = false;
    bool full_ = false; // the last choice would have been a fifth one
    std::uint32_t device_ = 0;
    audio::MicUse use_ = audio::MicUse::one;
    int top_ = 0;
};
} // namespace hui::app
