// ps5-homebrew-ui - Tests: ToastStack behaviour.
// Copyright (C) 2026 BlackBearReloaded
// SPDX-License-Identifier: GPL-3.0-or-later

#include "component_fixture.hpp"
#include "ui/components/toast.hpp"

#include <gtest/gtest.h>

namespace
{

using hui::Action;
using hui::Direction;
using hui::audio::Cue;
using hui::gfx::Rect;
using hui::ui::Event;
using hui::ui::StatusKind;
using hui::ui::ToastAnchor;
using hui::ui::ToastStack;

class ComponentsOverlays : public hui::testing::ComponentFixture
{
  protected:
    int count(Cue cue) const
    {
        int total = 0;
        for (const hui::audio::CueEvent &event : feedback_.cues)
            total += event.cue == cue ? 1 : 0;
        return total;
    }

    // Runs the toast stack for a while, keeping every cue it asks for.
    void run(ToastStack &toasts, float seconds)
    {
        for (int i = 0, frames = static_cast<int>(seconds / kFrame); i < frames; ++i)
            toasts.update(kFrame, feedback_);
    }
};

TEST_F(ComponentsOverlays, ToastsQueuePastTheLimitAndChimeOnceEach)
{
    ToastStack toasts;
    toasts.style.max_visible = 2;
    toasts.style.duration = 1.0f;
    for (int i = 0; i < 5; ++i)
        toasts.push(StatusKind::info, "Saved", "Slot 2");
    EXPECT_EQ(toasts.visible_count(), 0);
    EXPECT_EQ(toasts.queued_count(), 5);

    feedback_.clear();
    run(toasts, 0.5f);
    EXPECT_EQ(toasts.visible_count(), 2);
    EXPECT_EQ(toasts.queued_count(), 3);
    EXPECT_EQ(count(Cue::notify), 2);

    // Each one sounds when it appears, however long it waited.
    run(toasts, 8.0f);
    EXPECT_EQ(count(Cue::notify), 5);
    EXPECT_TRUE(toasts.empty());

    toasts.style.sounds.notify = Cue::count;
    feedback_.clear();
    toasts.push(StatusKind::success, "Quiet");
    run(toasts, 0.2f);
    EXPECT_TRUE(feedback_.cues.empty());
}

TEST_F(ComponentsOverlays, ToastsCountDownStayOrAreDismissed)
{
    ToastStack toasts;
    const int timed = toasts.push(StatusKind::warning, "Battery low", "", 2.0f);
    const int sticky = toasts.push(StatusKind::danger, "Connection lost", "", -1.0f);
    EXPECT_FLOAT_EQ(toasts.remaining(timed), -1.0f); // not on screen yet
    run(toasts, 1.0f);
    EXPECT_NEAR(toasts.remaining(timed), 0.5f, 0.05f);
    EXPECT_FLOAT_EQ(toasts.remaining(sticky), 1.0f);
    run(toasts, 6.0f);
    EXPECT_FLOAT_EQ(toasts.remaining(timed), -1.0f);
    EXPECT_EQ(toasts.visible_count(), 1);

    toasts.dismiss(sticky);
    EXPECT_EQ(toasts.visible_count(), 0);
    run(toasts, 3.0f);
    EXPECT_TRUE(toasts.empty());

    toasts.push(StatusKind::info, "One");
    toasts.push(StatusKind::info, "Two");
    run(toasts, 0.1f);
    toasts.clear(true);
    EXPECT_TRUE(toasts.empty());
}

TEST_F(ComponentsOverlays, DrawInEveryThemeAndVariant)
{
    const StatusKind kinds[] = {StatusKind::info,   StatusKind::success,  StatusKind::warning,
                                StatusKind::danger, StatusKind::question, StatusKind::none};
    const ToastAnchor anchors[] = {ToastAnchor::top_left,      ToastAnchor::top_center,
                                   ToastAnchor::top_right,     ToastAnchor::bottom_left,
                                   ToastAnchor::bottom_center, ToastAnchor::bottom_right};
    int round = 0;
    for (const hui::ui::Theme &theme : hui::ui::themes())
    {
        for (int variant = 0; variant < 4; ++variant, ++round)
        {
            const bool odd = (variant & 1) != 0;
            const bool high = (variant & 2) != 0;

            hui::ui::Canvas target = canvas();
            ToastStack toasts;
            toasts.style.theme = theme;
            toasts.style.anchor = anchors[round % 6];
            toasts.style.progress = odd;
            toasts.style.frosted = high;
            toasts.style.reduced_motion = odd;
            for (const StatusKind kind : kinds)
                toasts.push(kind, "Controller battery low", "About twenty minutes are left");
            run(toasts, 0.3f);
            toasts.draw(target);

            expect_drawn(theme.id);
        }
    }
}

} // namespace
