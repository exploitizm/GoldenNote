// ps5-homebrew-ui - Tests: Keyboard behaviour.
// Copyright (C) 2026 BlackBearReloaded
// SPDX-License-Identifier: GPL-3.0-or-later

#include "component_fixture.hpp"
#include "ui/components/keyboard.hpp"

#include <gtest/gtest.h>

#include <string>
#include <string_view>
#include <vector>

namespace
{

using hui::Action;
using hui::action_bit;
using hui::Direction;
using hui::audio::Cue;
using hui::ui::Event;
using hui::ui::HighlightKind;
using hui::ui::Keyboard;
using hui::ui::KeyboardLayout;
using hui::ui::KeyboardShift;

// Rows and keys of KeyboardLayout::letters().
constexpr int kQwertyRow = 1;
constexpr int kBottomRow = 4;
constexpr int kSpaceKey = 2;
constexpr int kBackspaceKey = 3;
constexpr int kDoneKey = 4;

class ComponentsEntry : public hui::testing::ComponentFixture
{
  protected:
    ComponentsEntry()
    {
        keys_.set_bounds({100.0f, 100.0f, 800.0f, 360.0f});
        keys_.on_text = [this](std::string_view utf8) { text_.append(utf8); };
        keys_.on_backspace = [this]() { ++erased_; };
        keys_.on_done = [this]() { ++done_; };
    }

    // One input to a component, then half a second of animation.
    template <typename Component> Event send(Component &component, const hui::InputFrame &input)
    {
        feedback_.clear();
        const Event event = component.handle(input, feedback_);
        for (int i = 0; i < 30; ++i)
            component.update(kFrame);
        return event;
    }
    Event send(const hui::InputFrame &input)
    {
        return send(keys_, input);
    }
    static hui::InputFrame repeat(Direction direction)
    {
        hui::InputFrame input = nav(direction);
        input.nav_repeat = true;
        return input;
    }
    static hui::InputFrame hold(Action action)
    {
        hui::InputFrame input = idle();
        input.held = action_bit(action);
        return input;
    }

    Keyboard keys_;
    std::string text_;
    int erased_ = 0;
    int done_ = 0;
};

TEST_F(ComponentsEntry, KeyboardSendsWhatItTypes)
{
    keys_.set_focus(kQwertyRow, 0);
    EXPECT_EQ(send(press(Action::confirm)), Event::changed);
    EXPECT_EQ(text_, "q");
    EXPECT_EQ(keys_.typed(), "q");
    EXPECT_TRUE(asked(Cue::type));

    keys_.set_focus(kBottomRow, kSpaceKey);
    EXPECT_EQ(send(press(Action::confirm)), Event::changed);
    EXPECT_EQ(text_, "q ");

    keys_.set_focus(kBottomRow, kBackspaceKey);
    EXPECT_EQ(send(press(Action::confirm)), Event::changed);
    EXPECT_EQ(erased_, 1);
    EXPECT_EQ(keys_.erased(), 1);
    EXPECT_TRUE(asked(Cue::erase));

    keys_.set_focus(kBottomRow, kDoneKey);
    EXPECT_EQ(send(press(Action::confirm)), Event::activated);
    EXPECT_EQ(done_, 1);
    EXPECT_TRUE(asked(Cue::select));
    EXPECT_EQ(send(press(Action::back)), Event::cancelled);
    EXPECT_TRUE(asked(Cue::back));
}

TEST_F(ComponentsEntry, KeyboardShiftIsSpentByALetterAndLocksOnASecondPress)
{
    keys_.toggle_shift(feedback_);
    EXPECT_EQ(keys_.shift(), KeyboardShift::once);
    EXPECT_TRUE(asked(Cue::toggle));
    // A digit does not spend it; a letter does.
    keys_.set_focus(0, 0);
    send(press(Action::confirm));
    EXPECT_EQ(keys_.shift(), KeyboardShift::once);
    keys_.set_focus(kQwertyRow, 0);
    send(press(Action::confirm));
    EXPECT_EQ(text_, "1Q");
    EXPECT_EQ(keys_.shift(), KeyboardShift::off);

    keys_.toggle_shift(feedback_);
    keys_.toggle_shift(feedback_);
    EXPECT_EQ(keys_.shift(), KeyboardShift::lock);
    send(press(Action::confirm));
    send(press(Action::confirm));
    EXPECT_EQ(text_, "1QQQ");
    EXPECT_EQ(keys_.shift(), KeyboardShift::lock);
    keys_.toggle_shift(feedback_);
    EXPECT_EQ(keys_.shift(), KeyboardShift::off);

    // Without the lock a second press turns it off again.
    keys_.style.shift_lock = false;
    keys_.toggle_shift(feedback_);
    keys_.toggle_shift(feedback_);
    EXPECT_EQ(keys_.shift(), KeyboardShift::off);

    // An empty text arms it once, by itself.
    keys_.style.auto_capital = true;
    keys_.set_length(0);
    send(idle());
    EXPECT_EQ(keys_.shift(), KeyboardShift::once);
}

TEST_F(ComponentsEntry, KeyboardWrapsSidewaysAndRemembersTheColumn)
{
    keys_.set_focus(kQwertyRow, 9);
    EXPECT_EQ(send(nav(Direction::right)), Event::moved);
    EXPECT_EQ(keys_.focus_key(), 0);
    EXPECT_TRUE(asked(Cue::focus));
    EXPECT_EQ(send(nav(Direction::left)), Event::moved);
    EXPECT_EQ(keys_.focus_key(), 9);
    // A held direction stops at the edge, silently.
    EXPECT_EQ(send(repeat(Direction::right)), Event::refused);
    EXPECT_TRUE(feedback_.cues.empty());
    keys_.style.wrap = false;
    EXPECT_EQ(send(nav(Direction::right)), Event::refused);
    EXPECT_TRUE(asked(Cue::error));

    // "n" is the sixth key; the space bar under it is three columns wide.
    keys_.set_focus(3, 5);
    EXPECT_EQ(send(nav(Direction::down)), Event::moved);
    EXPECT_EQ(keys_.focus_row(), kBottomRow);
    EXPECT_EQ(keys_.focus_key(), kSpaceKey);
    EXPECT_EQ(send(nav(Direction::up)), Event::moved);
    EXPECT_EQ(keys_.focus_key(), 5);
    // Without the memory, up from a wide key goes to what is over its middle.
    keys_.style.column_memory = false;
    send(nav(Direction::down));
    send(nav(Direction::up));
    EXPECT_EQ(keys_.focus_key(), 4);

    // The top and the bottom are edges, unless the screen takes the focus.
    keys_.set_focus(0, 3);
    EXPECT_EQ(send(nav(Direction::up)), Event::refused);
    keys_.style.exits.up = true;
    EXPECT_EQ(send(nav(Direction::up)), Event::none);
    EXPECT_EQ(keys_.exit(), Direction::up);
}

TEST_F(ComponentsEntry, KeyboardShortcutsAndHeldBackspace)
{
    // Nothing is bound until the screen says so: Square is not the keyboard's.
    keys_.set_length(12);
    EXPECT_EQ(send(press(Action::west)), Event::none);
    keys_.style.bindings = hui::ui::KeyboardBindings::standard();
    EXPECT_EQ(send(press(Action::north)), Event::changed);
    EXPECT_EQ(text_, " ");
    send(press(Action::jump_prev));
    EXPECT_EQ(keys_.shift(), KeyboardShift::once);
    send(press(Action::jump_next));
    EXPECT_EQ(keys_.layout(), 1);

    EXPECT_EQ(send(press(Action::west)), Event::changed);
    EXPECT_EQ(erased_, 1);
    // Held, it waits and then repeats.
    for (int i = 0; i < 60; ++i)
    {
        keys_.handle(hold(Action::west), feedback_);
        keys_.update(kFrame);
    }
    EXPECT_GE(erased_, 5);
    EXPECT_LE(erased_, 9);

    // An empty text refuses a press and stays silent on the repeats.
    keys_.set_length(0);
    EXPECT_EQ(send(press(Action::west)), Event::refused);
    EXPECT_TRUE(asked(Cue::error));
    feedback_.clear();
    const int before = erased_;
    for (int i = 0; i < 60; ++i)
    {
        keys_.handle(hold(Action::west), feedback_);
        keys_.update(kFrame);
    }
    EXPECT_EQ(erased_, before);
    EXPECT_TRUE(feedback_.cues.empty());
}

TEST_F(ComponentsEntry, KeyboardRefusesAtTheLimit)
{
    keys_.style.max_length = 3;
    keys_.set_length(2);
    keys_.set_focus(kQwertyRow, 2);
    EXPECT_EQ(send(press(Action::confirm)), Event::changed);
    EXPECT_EQ(keys_.length(), 3);
    EXPECT_EQ(send(press(Action::confirm)), Event::refused);
    EXPECT_TRUE(asked(Cue::error));
    EXPECT_EQ(text_, "e");
    EXPECT_TRUE(keys_.typed().empty());
}

TEST_F(ComponentsEntry, KeyboardLayoutsAreDataAndTapFindsTheKey)
{
    keys_.cycle_layout(feedback_);
    EXPECT_EQ(keys_.layout(), 1);
    EXPECT_TRUE(asked(Cue::tab));

    // A capital is on the letters: tap goes back there and arms shift.
    EXPECT_EQ(keys_.tap("A", feedback_), Event::changed);
    EXPECT_EQ(keys_.layout(), 0);
    EXPECT_EQ(keys_.typed(), "A");
    EXPECT_EQ(keys_.focused().text, "a");
    EXPECT_EQ(keys_.tap("#", feedback_), Event::changed);
    EXPECT_EQ(keys_.layout(), 1);
    EXPECT_EQ(keys_.tap("\b", feedback_), Event::changed);
    EXPECT_EQ(keys_.erased(), 1);
    EXPECT_EQ(text_, "A#");

    keys_.set_layouts({KeyboardLayout::numeric()});
    EXPECT_EQ(keys_.layouts()[0].columns, 3);
    EXPECT_EQ(keys_.tap("7", feedback_), Event::changed);
    EXPECT_EQ(keys_.tap("\n", feedback_), Event::activated);
    // One layout has nothing to switch to.
    feedback_.clear();
    keys_.cycle_layout(feedback_);
    EXPECT_TRUE(asked(Cue::error));

    keys_.set_layouts({KeyboardLayout::email(), KeyboardLayout::symbols()});
    EXPECT_EQ(keys_.tap(".com", feedback_), Event::changed);
    EXPECT_EQ(keys_.tap("@", feedback_), Event::changed);
    EXPECT_EQ(text_, "A#7.com@");

    // A layout of your own.
    KeyboardLayout vowels;
    vowels.columns = 5;
    vowels.add_row("aeiou");
    keys_.set_layouts({vowels});
    keys_.set_focus(0, 4);
    EXPECT_EQ(send(press(Action::confirm)), Event::changed);
    EXPECT_EQ(keys_.typed(), "u");
}

TEST_F(ComponentsEntry, DrawsInEveryThemeAndVariant)
{
    int index = 0;
    for (const hui::ui::Theme &theme : hui::ui::themes())
    {
        for (HighlightKind kind :
             {HighlightKind::ring, HighlightKind::fill, HighlightKind::tint, HighlightKind::bar,
              HighlightKind::underline, HighlightKind::glow, HighlightKind::none})
        {
            const bool odd = (index++ % 2) != 0;
            keys_.style.theme = theme;
            keys_.style.highlight.kind = kind;
            keys_.style.surfaces = !odd;
            keys_.style.panel = kind != HighlightKind::underline;
            keys_.style.reduced_motion = odd;
            keys_.style.bindings = hui::ui::KeyboardBindings::standard();
            keys_.set_layouts(kind == HighlightKind::bar
                                  ? std::vector<KeyboardLayout>{KeyboardLayout::numeric()}
                                  : std::vector<KeyboardLayout>{KeyboardLayout::email(),
                                                                KeyboardLayout::symbols()});
            // One frame after a wrap: the highlight is entering, its ghost leaving.
            keys_.set_focus(kQwertyRow, 9);
            keys_.handle(nav(Direction::right), feedback_);
            keys_.update(kFrame);

            hui::ui::Canvas target = canvas();
            keys_.draw(target);
            expect_drawn(theme.id);
        }
    }
}

} // namespace
