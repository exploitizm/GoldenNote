// ps5-homebrew-ui - Tests: the umbrella header and the kit's independence.
// Copyright (C) 2026 BlackBearReloaded
// SPDX-License-Identifier: GPL-3.0-or-later

#include "ui/components.hpp"

#include <gtest/gtest.h>

#include <string>

namespace
{

// Including everything at once must compile without name clashes, and a
// default-constructed component must start from the first built-in theme.
TEST(ComponentsUmbrella, EveryHeaderTogether)
{
    hui::ui::PillMenu menu;
    hui::ui::ToastStack toasts;
    hui::ui::ProgressBar bar;
    EXPECT_STREQ(menu.style.theme.id, hui::ui::default_theme().id);
    EXPECT_STREQ(toasts.style.theme.id, menu.style.theme.id);
    EXPECT_STREQ(bar.style.theme.id, toasts.style.theme.id);
}

TEST(ComponentsUmbrella, RestylingKeepsState)
{
    hui::ui::Keyboard keys;
    keys.set_focus(1, 2);
    const std::string focused = keys.focused().text;
    for (const hui::ui::Theme &theme : hui::ui::themes())
    {
        keys.style.theme = theme;
        EXPECT_EQ(keys.focused().text, focused) << theme.id;
    }
}

} // namespace
