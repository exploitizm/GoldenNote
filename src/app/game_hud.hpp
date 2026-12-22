// GoldenNote - Party games: what a game shows over the song.
// Copyright (C) 2026 GoldenNote contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// Between the note tracks, where neither notes nor lyrics are: the meter of a duel, the next
// singer before a change, and the ranking at the right edge. It only smooths what the referee
// says; nothing here decides anything.

#pragma once

#include "app/game_art.hpp"
#include "app/game_host.hpp"
#include "ui/feedback.hpp"

namespace hui::app::game
{
class Hud
{
  public:
    void restart();
    void update(const party::State &state, const Host &host, double picture, float dt, bool reduced,
                ui::Feedback &feedback);
    // `top` is the first free line below the upper track and its lyrics.
    void draw(gfx::DrawList &list, const ui::Fonts &fonts, const party::State &state,
              const Host &host, double picture, float top, bool reduced) const;
    // A change is being announced: the break's own countdown would say the same again.
    bool announcing() const
    {
        return next_ >= 0;
    }
    gfx::Color ink(const party::State &state, const Host &host, int cast) const;

  private:
    void ranking(gfx::DrawList &list, const ui::Fonts &fonts, const party::State &state,
                 const Host &host) const;

    float meter_ = 0, golden_ = 0, lead_ = 0, quiet_ = 0, card_ = 0;
    int leader_ = -1;
    int next_ = -1, shown_ = -1;
    float in_ = 0;
    bool same_mic_ = true;
};
} // namespace hui::app::game
