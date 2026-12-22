// GoldenNote - Every microphone on one screen: who sings with it, how late it hears the TV (D-039).
// Copyright (C) 2026 GoldenNote contributors
// SPDX-License-Identifier: GPL-3.0-or-later

#include "app/karaoke_layout.hpp"
#include "app/mic_cards.hpp"
#include "app/mic_picker.hpp"
#include "app/screens.hpp"

namespace hui::app
{
namespace
{
class MicrophonesScreen final : public Screen
{
    static constexpr int kAll = audio::VoiceInput::none; // the focus is on the button
    static constexpr int kAdd = -100;                    // or on the one for another microphone
    static constexpr float kTop = 222, kPitch = 134, kHeight = 118;

    Context &c;
    int focus = audio::VoiceInput::controller; // a source, so that it stays when a phone joins
    std::array<tween::Spring, audio::VoiceInput::kInputs + 2> motion; // by place()
    MicPicker picker;
    std::string keys;
    std::array<ui::Hint, 4> hint_items{};
    std::size_t hint_count = 0;

    static std::size_t place(int source)
    {
        return source == kAll ? 0 : source == kAdd ? 1 : audio::VoiceInput::index(source) + 2;
    }
    bool computer() const
    {
        return c.voice->mics() != nullptr;
    }
    void update_hints()
    {
        if (picker.open())
        {
            hint_count = picker.hints(c, hint_items);
            return;
        }
        const ui::Button ok_btn = karaoke::confirm_button(c.settings);
        const ui::Button back_btn = karaoke::back_button(c.settings);
        hint_count = 0;
        if (focus == kAdd)
        {
            hint_items[hint_count++] = {ok_btn, "Add a microphone"};
        }
        else if (focus == kAll)
        {
            hint_items[hint_count++] = {ok_btn, "Calibrate all"};
        }
        else
        {
            hint_items[hint_count++] = {ui::Button::dpad, "Singer"};
            hint_items[hint_count++] = {ok_btn, "Calibrate"};
        }
        hint_items[hint_count++] = {ui::Button::triangle, "Add a phone"};
        hint_items[hint_count++] = {back_btn, "Back"};
    }

    void animate(float dt)
    {
        for (int i = 0; i < int(motion.size()); ++i)
        {
            auto &m = motion[i];
            m.target = i == int(place(focus)) ? 1.f : 0.f;
            if (c.settings.reduced_motion || dt == 0)
                m.snap(m.target);
            else
                m.update(dt, 12);
        }
    }
    void go(std::size_t screen)
    {
        c.nav.go_to = true;
        c.nav.screen_index = int(screen);
    }
    bool move(int step)
    {
        const auto list = mics::inputs(*c.voice);
        const int all = int(list.count), last = computer() ? all + 1 : all;
        int at = focus == kAdd ? last : all;
        for (int i = 0; i < all; ++i)
            if (list.sources[i] == focus)
                at = i;
        const int next = std::clamp(at + step, 0, last);
        if (next == at)
            return false;
        focus = next < all ? list.sources[next] : next == all ? kAll : kAdd;
        c.voice->settle();
        return true;
    }
    // Singer 1 to 4, then nobody.
    bool change(int step)
    {
        if (focus == kAll || focus == kAdd)
            return step == (focus == kAll ? 1 : -1) && move(step); // the two stand side by side
        constexpr int nobody = int(kMaxSingers);
        const int now = c.voice->singer(focus);
        const int next = (now < 0 ? nobody : now) + step;
        if (next < 0 || next > nobody)
            return false;
        return c.voice->assign(focus, next == nobody ? audio::VoiceInput::not_singing : next);
    }

  public:
    explicit MicrophonesScreen(Context &context) : c(context)
    {
    }
    const char *id() const override
    {
        return "microphones";
    }
    const char *title() const override
    {
        return "Microphones";
    }
    const char *hint() const override
    {
        return keys.c_str();
    }
    std::span<const ui::Hint> hints() const override
    {
        return {hint_items.data(), hint_count};
    }
    void enter() override
    {
        picker.close();
        update_hints();
        animate(0);
    }
    void leave() override
    {
        c.voice->settle();
    }
    void update(const InputFrame &in, float dt, ui::Feedback &feedback) override
    {
        if (picker.open())
        {
            picker.update(c, in, feedback);
            update_hints();
            keys = picker.keys(c);
            animate(dt);
            return;
        }
        if (in.target == 100)
            focus = kAll;
        else if (in.target == 101)
            focus = kAdd;
        else if (in.target >= 0)
        {
            auto rows = mics::inputs(*c.voice);
            if (in.target < int(rows.count))
                focus = rows.sources[in.target];
        }
        if (in.is_pressed(Action::back))
        {
            go(std::size_t(c.mics_return));
            feedback.play(audio::Cue::back);
            return;
        }
        if (in.is_pressed(Action::north))
        {
            go(kJoinScreen);
            feedback.play(audio::Cue::select);
            return;
        }
        if (focus != kAll && focus != kAdd && !c.voice->present(focus))
        {
            const auto available = mics::inputs(*c.voice);
            focus = available.count ? available.sources[0] : kAll;
        }
        if (in.is_pressed(Action::confirm) && focus == kAdd)
        {
            c.voice->settle();
            picker.show();
            feedback.play(audio::Cue::open);
        }
        else if (in.is_pressed(Action::confirm))
        {
            c.calibrate = focus == kAll ? kCalibrateAll : focus;
            go(kCalibrationScreen);
            feedback.play(audio::Cue::select);
        }
        else if (in.nav != Direction::none)
        {
            const bool across = in.nav == Direction::left || in.nav == Direction::right;
            const int step = in.nav == Direction::right || in.nav == Direction::down ? 1 : -1;
            if (across ? change(step) : move(step))
                feedback.play(across ? audio::Cue::slider : audio::Cue::focus);
            else if (!in.nav_repeat)
                feedback.play(audio::Cue::error, 1.f, 0.f, .6f);
        }
        const std::string cross = karaoke::confirm_name(c.settings);
        keys = focus == kAdd   ? cross + ": add a microphone"
               : focus == kAll ? cross + ": calibrate all"
                               : "Left / Right: who sings with it      " + cross + ": calibrate it";
        keys +=
            std::string("      ") + ui::button_name(ui::Button::triangle) + ": add a phone      ";
        keys += std::string(karaoke::back_name(c.settings)) + ": back";
        update_hints();
        animate(dt);
    }
    void draw(const Context &ctx, Frame &frame) const override
    {
        auto &list = frame.scene;
        auto &p = karaoke_palette();
        auto &f = ctx.fonts;
        auto &voice = *ctx.voice;
        if (picker.open())
        {
            picker.draw(list, ctx, &targets);
            return;
        }
        ui::text(list, f.display, title(), mics::kLeft, mics::kTitleY, 62, p.text);
        const bool refused = voice.mics() != nullptr && voice.mics()->refused();
        const auto sources = mics::inputs(voice);
        const bool needs_delay =
            focus != kAll && focus != kAdd && voice.present(focus) && !mics::calibrated(ctx, focus);
        const std::string tip =
            refused          ? MicPicker::kRefused
            : !sources.count ? "Connect a microphone or add a phone to start."
            : needs_delay    ? std::string("Make a sound to find your mic. Press ") +
                                karaoke::confirm_name(ctx.settings) + " to measure its delay."
                          : "Make a sound to see which microphone is yours.";
        ui::text(list, f.semibold, tip, mics::kLeft, mics::kSubtitleY, 31,
                 refused ? p.warning : p.text_muted);
        float y = kTop;
        const float pitch = sources.count > 5 ? 5 * kPitch / float(sources.count) : kPitch;
        const float height = sources.count > 5 ? pitch - 14 : kHeight;
        const bool tight = height < 90;
        int row = 0;
        for (int source : sources)
        {
            const float a = motion[place(source)].value;
            const gfx::Rect r{mics::kLeft, y, mics::kWidth, height};
            targets.add(r, row);
            const float left = r.x + 850, right = r.x + 1320;
            targets.add({left - 20, r.y, (right - left) / 2 + 20, r.h}, row, Action::left);
            targets.add({(right + left) / 2, r.y, (right - left) / 2 + 20, r.h}, row++,
                        Action::right);
            mics::draw_card(list, ctx, source, r, a);
            const int singer = voice.singer(source);
            mics::draw_choice(list, ctx,
                              singer < 0 ? "Not singing" : "Singer " + std::to_string(singer + 1),
                              left, right, r.cy() + (tight ? 11 : 14), tight ? 32 : 42,
                              mics::text_ink(voice, source), a);
            const bool known = mics::calibrated(ctx, source);
            ui::text(list, f.semibold,
                     known ? "Delay " + std::to_string(mics::delay(ctx, source)) + " ms"
                           : "Not calibrated",
                     mics::kRight - 36, r.cy() + (tight ? 10 : 12), tight ? 28 : 35,
                     known ? p.text : p.warning, gfx::Align::right);
            y += pitch;
        }
        if (sources.count == 1)
        {
            const gfx::Rect r{mics::kLeft, y + 26, mics::kWidth, 330};
            targets.add(r, -3, Action::north);
            list.rounded_rect(r, 40, p.panel);
            ui::neon_outline(list, r, 40, p.accent2, .65f);
            ui::text(list, f.display, "Sing with your phone", r.cx(), r.y + 118, 58, p.accent2,
                     gfx::Align::center);
            ui::text(list, f.semibold,
                     std::string("Press ") + ui::button_name(ui::Button::triangle) +
                         ", then scan the code with the phone's camera.",
                     r.cx(), r.y + 192, 37, p.text, gfx::Align::center);
            ui::text(list, f.semibold,
                     "Up to " + std::to_string(net::kMaxPhones) + " phones. No app needed.", r.cx(),
                     r.y + 252, 33, p.text_muted, gfx::Align::center);
        }
        mics::draw_button(list, ctx, targets.add({mics::kLeft, 900, 480, 88}, 100),
                          sources.count > 1 ? "Calibrate all" : "Calibrate",
                          motion[place(kAll)].value);
        if (computer())
        {
            mics::draw_button(list, ctx, targets.add({mics::kLeft + 504, 900, 560, 88}, 101),
                              "Add a microphone", motion[place(kAdd)].value);
            return;
        }
        ui::text(list, f.semibold, "So the game knows how late each mic hears the TV.",
                 mics::kLeft + 516, 955, 34, p.text);
    }
    std::span<const TourStep> tour() const override
    {
        static constexpr TourStep steps[] = {
            {.3f, 0, Direction::down, nullptr},
            {.6f, 0, Direction::none, "calibrate-focused"},
        };
        return steps;
    }
};
} // namespace
std::unique_ptr<Screen> make_microphones_screen(Context &context)
{
    return std::make_unique<MicrophonesScreen>(context);
}
} // namespace hui::app
