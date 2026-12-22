// ps5-homebrew-ui - Tests: ProgressBar.
// Copyright (C) 2026 BlackBearReloaded
// SPDX-License-Identifier: GPL-3.0-or-later

#include "component_fixture.hpp"
#include "ui/components/progress.hpp"

#include <gtest/gtest.h>

#include <algorithm>

namespace
{

using hui::Action;
using hui::Direction;
using hui::audio::Cue;
using hui::ui::Event;
namespace ui = hui::ui;

class ComponentsIndicators : public hui::testing::ComponentFixture
{
  protected:
    // Lets a component animate for `seconds`.
    template <typename Component> static void run(Component &component, float seconds)
    {
        const int frames = static_cast<int>(seconds / kFrame);
        for (int i = 0; i < frames; ++i)
            component.update(kFrame);
    }
};

TEST_F(ComponentsIndicators, ProgressEasesToItsValueAndStaysInRange)
{
    ui::ProgressBar bar;
    bar.set_value(0.8f);
    EXPECT_FLOAT_EQ(bar.value(), 0.8f);
    EXPECT_FLOAT_EQ(bar.shown(), 0.0f); // it travels, it does not jump
    float highest = 0.0f;
    for (int i = 0; i < 240; ++i)
    {
        bar.update(kFrame);
        highest = std::max(highest, bar.shown());
    }
    EXPECT_NEAR(bar.shown(), 0.8f, 0.001f);
    EXPECT_LE(highest, 0.81f);

    bar.set_value(7.0f);
    EXPECT_FLOAT_EQ(bar.value(), 1.0f);
    bar.set_value(-1.0f, true);
    EXPECT_FLOAT_EQ(bar.shown(), 0.0f);
}

TEST_F(ComponentsIndicators, StateSurvivesRestyling)
{
    ui::ProgressBar bar;
    bar.set_value(0.4f, true);

    const hui::ui::Theme &other = hui::ui::themes()[5];
    bar.style.theme = other;
    bar.update(kFrame);

    EXPECT_FLOAT_EQ(bar.shown(), 0.4f);
}

TEST_F(ComponentsIndicators, DrawsInEveryThemeAndVariant)
{
    for (const hui::ui::Theme &theme : hui::ui::themes())
    {
        for (int variant = 0; variant < 4; ++variant)
        {
            const bool reduced = variant == 3;
            const auto base = [&](ui::ComponentStyle &style)
            {
                style.theme = theme;
                style.reduced_motion = reduced;
            };
            ui::Canvas target = canvas();

            ui::ProgressBar bar;
            base(bar.style);
            bar.label = "Downloading";
            bar.style.mode = static_cast<ui::ProgressMode>(variant);
            bar.style.placement = static_cast<ui::LabelPlacement>(variant);
            bar.style.track = static_cast<ui::TrackStyle>(variant % 3);
            bar.style.radius_source = static_cast<ui::RadiusSource>(variant);
            bar.style.height = variant == 2 ? 28.0f : 14.0f;
            bar.style.sheen = true;
            bar.set_value(0.6f, true);
            bar.set_buffer(0.8f, true);
            bar.update(0.4f);
            bar.draw(target);

            expect_drawn(theme.id);
        }
    }
}

} // namespace
