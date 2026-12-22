// GoldenNote - Home menu, Disco logo and microphone status.
// Copyright (C) 2026 GoldenNote contributors
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

#include "app/context.hpp"
#include "app/screen.hpp"
#include "ui/components/level_strip.hpp"
#include "ui/components/pill_menu.hpp"

#include <array>
#include <string>

namespace hui::app
{

class KaraokeHomeScreen final : public Screen
{
  public:
    explicit KaraokeHomeScreen(Context &context);

    const char *id() const override
    {
        return "home";
    }
    const char *title() const override
    {
        return "Home";
    }
    const char *hint() const override
    {
        return hint_.c_str();
    }
    std::span<const ui::Hint> hints() const override
    {
        return {hints_.data(), hint_count_};
    }
    void enter() override;
    void update(const InputFrame &input, float dt, ui::Feedback &feedback) override;
    void draw(const Context &context, Frame &frame) const override;
    std::span<const TourStep> tour() const override;

  private:
    void sync_mics();
    std::vector<std::size_t> singers_; // in the strip

    Context &context_;
    ui::PillMenu menu_;
    ui::LevelStrip mics_;
    tween::Spring entrance_;
    float clock_ = 0.0f;
    std::string hint_;
    std::array<ui::Hint, 4> hints_{};
    std::size_t hint_count_ = 0;
};

} // namespace hui::app
