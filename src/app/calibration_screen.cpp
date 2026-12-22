// GoldenNote - Measure, review and adjust how late the microphones hear the TV: one or all.
// Copyright (C) 2026 GoldenNote contributors
// SPDX-License-Identifier: GPL-3.0-or-later

#include "app/karaoke_layout.hpp"
#include "app/mic_cards.hpp"
#include "app/screens.hpp"
#include "audio/round_trip.hpp"
#include "yt/log.hpp"

namespace hui::app
{
namespace
{
using State = audio::RoundTrip::State;
using gfx::Align;
static_assert(audio::RoundTrip::kMinMs == Settings::kMinDelay &&
              audio::RoundTrip::kMaxMs == Settings::kMaxDelay);

class CalibrationScreen final : public Screen
{
    static constexpr int kButton = audio::VoiceInput::none;
    static constexpr float kTop = 394, kPitch = 104, kHeight = 92;

    Context &c;
    audio::RoundTrip test;
    // The newest measurement of each input, by VoiceInput::index(). Measuring one again leaves the
    // others.
    struct Outcome
    {
        unsigned generation = 0;
        audio::RoundTrip::Result result;
        bool far = false;
    };
    std::array<Outcome, audio::VoiceInput::kInputs> outcomes{};
    std::size_t compared = 0; // how many delays compare() looked at
    bool measured = false;    // at least once since the screen opened
    int focus = kButton;
    std::array<tween::Spring, audio::VoiceInput::kInputs + 1> motion; // by place()
    std::string keys;
    std::array<ui::Hint, 4> hint_items{};
    std::size_t hint_count = 0;

    static std::size_t place(int source)
    {
        return source == kButton ? 0 : audio::VoiceInput::index(source) + 1;
    }
    bool computer() const
    {
        return c.voice->mics() != nullptr;
    }
    bool all() const
    {
        return c.calibrate == kCalibrateAll;
    }
    mics::Inputs rows() const
    {
        auto list = mics::inputs(*c.voice);
        if (!all())
            list = {{c.calibrate}, 1};
        return list;
    }
    void back()
    {
        c.nav.go_to = true;
        c.nav.screen_index = int(kMicrophonesScreen);
    }
    void start(std::span<const int> sources)
    {
        test.start(*c.voice, c.mixer, sources);
        if (!test.running())
            finish();
    }
    void finish()
    {
        measured = true;
        focus = kButton;
        for (const auto &r : test.results())
        {
            if (r.state == State::idle)
                continue;
            outcomes[audio::VoiceInput::index(r.source)] = {c.voice->generation(r.source), r,
                                                            false};
            yt::log::line("calibration source=%s state=%d value_ms=%d good=%d spread_ms=%d",
                          audio::VoiceInput::kind(r.source), int(r.state), r.delay_ms, r.good,
                          r.spread_ms);
            // A bad one keeps what it had.
            if (r.state == State::success)
                mics::set_delay(c, r.source, r.delay_ms);
            else if (focus == kButton)
                focus = r.source;
        }
        compare();
    }
    // Looks at everything known about this room, also when only one was measured now.
    void compare()
    {
        std::array<int, audio::VoiceInput::kInputs> sources{}, delays{};
        std::size_t n = 0;
        for (int source : mics::inputs(*c.voice))
        {
            outcomes[audio::VoiceInput::index(source)].far = false;
            if (!mics::calibrated(c, source) || !mics::fine(*c.voice, source))
                continue;
            sources[n] = source;
            delays[n++] = mics::delay(c, source);
        }
        compared = n;
        const auto far = audio::far_off({delays.data(), n});
        for (std::size_t i = 0; i < n; ++i)
            outcomes[audio::VoiceInput::index(sources[i])].far = far[i];
    }
    void animate(float dt)
    {
        for (int i = 0; i < int(motion.size()); ++i)
        {
            auto &m = motion[i];
            m.target = i == int(place(focus)) && !test.running() ? 1.f : 0.f;
            if (c.settings.reduced_motion || dt == 0)
                m.snap(m.target);
            else
                m.update(dt, 12);
        }
    }
    const char *words(const audio::RoundTrip::Result &r) const
    {
        switch (r.state)
        {
        case State::muted:
            return "Muted: press its mic button";
        case State::missing:
            return r.source >= 0                  ? "Phone away"
                   : c.voice->unplugged(r.source) ? "Unplugged"
                                                  : "No mic";
        case State::unheard:
            return "Tap Start singing on the phone";
        case State::output:
            return computer() ? "No sound from the game" : "No sound from the console";
        case State::silent:
            return "Too quiet: turn up the TV";
        case State::inconsistent:
            return "Not steady: hold it still";
        case State::noisy:
            return "Too noisy";
        default:
            return "";
        }
    }
    const char *advice() const
    {
        if (computer() && all())
            return "Put all microphones and phones near where you'll hold them, and be quiet.";
        if (computer() && c.calibrate < 0)
            return "Hold the microphone as you will when singing, and be quiet.";
        if (all())
            return "Put all phones and the controller near where you'll hold them, microphones "
                   "free, and be quiet.";
        return c.calibrate >= 0
                   ? "Hold the phone as you will when singing, its microphone free, and be quiet."
                   : "Hold the controller as you will when singing, its microphone free, and be "
                     "quiet.";
    }
    bool focused_row(const mics::Inputs &list) const
    {
        return std::find(list.begin(), list.end(), focus) != list.end();
    }
    void set_keys()
    {
        const std::string cross = karaoke::confirm_name(c.settings),
                          circle = karaoke::back_name(c.settings);
        const ui::Button ok_btn = karaoke::confirm_button(c.settings);
        const ui::Button back_btn = karaoke::back_button(c.settings);
        hint_count = 0;
        if (test.running())
        {
            keys = circle + ": stop";
            hint_items[hint_count++] = {back_btn, "Stop"};
        }
        else if (focus == kButton)
        {
            keys = cross + (measured ? ": done      " : ": start      ") +
                   "Up: change a delay by hand      " + circle + ": back";
            hint_items[hint_count++] = {ok_btn, measured ? "Done" : "Start"};
            hint_items[hint_count++] = {ui::Button::dpad, "Adjust delay"};
            hint_items[hint_count++] = {back_btn, "Back"};
        }
        else
        {
            keys = cross + ": measure it" + (measured ? " again" : "") +
                   std::string("      Left / Right: 5 ms less or more      ") +
                   ui::button_name(ui::Button::square) + ": reset      " + circle + ": back";
            hint_items[hint_count++] = {ok_btn, measured ? "Measure again" : "Measure"};
            hint_items[hint_count++] = {ui::Button::dpad, "5 ms"};
            hint_items[hint_count++] = {ui::Button::square, "Reset"};
            hint_items[hint_count++] = {back_btn, "Back"};
        }
    }

  public:
    explicit CalibrationScreen(Context &context) : c(context)
    {
    }
    const char *id() const override
    {
        return "calibration";
    }
    const char *title() const override
    {
        return "Calibrate";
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
        test.cancel();
        if (c.calibrate != kCalibrateAll && !c.voice->present(c.calibrate))
            c.calibrate = kCalibrateAll;
        outcomes = {};
        measured = false;
        focus = kButton;
        set_keys();
        animate(0);
    }
    void leave() override
    {
        test.cancel();
    }
    void update(const InputFrame &in, float dt, ui::Feedback &feedback) override
    {
        if (test.running())
        {
            if (in.is_pressed(Action::back))
                test.cancel();
            else
            {
                test.update();
                if (!test.running())
                    finish();
            }
            set_keys();
            animate(dt);
            return;
        }
        if (in.is_pressed(Action::back))
        {
            back();
            feedback.play(audio::Cue::back);
            return;
        }
        if (!all() && !c.voice->present(c.calibrate))
        {
            back();
            return;
        }
        for (int source : mics::inputs(*c.voice))
            if (auto &o = outcomes[audio::VoiceInput::index(source)];
                o.generation != c.voice->generation(source))
                o = {c.voice->generation(source), {}, false}; // somebody else's phone
        const auto list = rows();
        if (in.target == 100)
            focus = kButton;
        else if (in.target >= 0 && in.target % 20 < int(list.count))
        {
            focus = list.sources[in.target % 20];
            if (in.target >= 20 && (in.pointer.click || in.pointer.drag))
            {
                mics::set_delay(c, focus, int(in.fraction * 160 + .5f) * 5);
                outcomes[audio::VoiceInput::index(focus)].result = {};
            }
        }
        if (!focused_row(list))
            focus = kButton;
        if (in.nav == Direction::up || in.nav == Direction::down)
        {
            int at = int(list.count);
            for (int i = 0; i < int(list.count); ++i)
                if (list.sources[i] == focus)
                    at = i;
            const int next =
                std::clamp(at + (in.nav == Direction::up ? -1 : 1), 0, int(list.count));
            if (next != at)
                feedback.play(audio::Cue::focus);
            focus = next == int(list.count) ? kButton : list.sources[next];
        }
        else if (focus != kButton && (in.nav == Direction::left || in.nav == Direction::right))
        {
            mics::set_delay(c, focus, mics::delay(c, focus) + (in.nav == Direction::left ? -5 : 5));
            outcomes[audio::VoiceInput::index(focus)].result = {};
            compare();
            feedback.play(audio::Cue::slider);
        }
        else if (focus != kButton && in.is_pressed(Action::west))
        {
            mics::reset_delay(c, focus);
            outcomes[audio::VoiceInput::index(focus)].result = {};
            compare();
            feedback.play(audio::Cue::select);
        }
        else if (in.is_pressed(Action::confirm))
        {
            if (focus != kButton)
                start({&focus, 1});
            else if (measured)
            {
                back();
                feedback.play(audio::Cue::select);
            }
            else
                start({list.begin(), list.count});
        }
        set_keys();
        animate(dt);
    }
    void draw_head(gfx::DrawList &list, const Context &ctx, const mics::Inputs &sources) const
    {
        auto &p = karaoke_palette();
        auto &f = ctx.fonts;
        const gfx::Rect panel{mics::kLeft, 216, mics::kWidth, 152};
        list.rounded_rect(panel, 34, p.panel);
        ui::neon_outline(list, panel, 34, p.accent2, .55f);
        const float x = panel.x + 40;
        if (test.running())
        {
            const int click = std::min(test.completed() + 1, audio::RoundTrip::clicks);
            ui::text(list, f.display,
                     "Click " + std::to_string(click) + " of " +
                         std::to_string(audio::RoundTrip::clicks) + ". Please be quiet.",
                     x, panel.y + 64, 44, p.text);
            gfx::Rect bar{x, panel.y + 98, panel.w - 80, 24};
            list.rounded_rect(bar, 12, p.background_top);
            bar.w *= float(test.completed()) / audio::RoundTrip::clicks;
            if (bar.w > 0)
                list.rounded_rect(bar, 12, p.accent);
            return;
        }
        if (!measured)
        {
            ui::text(list, f.semibold, advice(), x, panel.y + 64, 37, p.text);
            ui::text(list, f.semibold,
                     "Set the TV to singing volume. With headphones, hold the mic to one earpiece.",
                     x, panel.y + 118, 32, p.text_muted);
            return;
        }
        int tried = 0, good = 0, far = 0;
        for (int source : sources)
        {
            const auto &o = outcomes[audio::VoiceInput::index(source)];
            tried += o.result.state != State::idle;
            good += o.result.state == State::success;
            far += o.far;
        }
        ui::text(list, f.display,
                 tried == good ? (tried > 1 ? "All measured and saved" : "Saved")
                 : good
                     ? std::to_string(good) + " of " + std::to_string(tried) + " measured and saved"
                     : "That didn't work",
                 x, panel.y + 64, 44, p.text);
        ui::text(list, f.semibold,
                 tried > good && tried > 1
                     ? "The others keep their old delay. Go to a card to measure it again."
                 : tried > good ? "The old delay stays. Measure it again."
                 : far ? "All mics hear the same TV: a delay far from the others may be wrong."
                       : "Ready to sing.",
                 x, panel.y + 118, 32, tried == good && !far ? p.accent2 : p.warning);
    }
    void draw(const Context &ctx, Frame &frame) const override
    {
        auto &list = frame.scene;
        auto &p = karaoke_palette();
        auto &f = ctx.fonts;
        const auto sources = rows();
        ui::text(list, f.display,
                 all() ? std::string(sources.count > 1 ? "Calibrate all" : "Calibrate")
                 : ctx.calibrate < 0 && !computer()
                     ? "Calibrate the controller"
                     : "Calibrate " + mics::label(f.display, *ctx.voice, ctx.calibrate, 62, 1400),
                 mics::kLeft, mics::kTitleY, 62, p.text);
        ui::text(list, f.semibold, "So the game knows how late each mic hears the TV.", mics::kLeft,
                 mics::kSubtitleY, 31, p.text_muted);
        draw_head(list, ctx, sources);
        float y = kTop;
        // Up to five as always; a computer can have eight, and all are measured at once.
        const float pitch = sources.count > 5 ? 514.f / float(sources.count) : kPitch;
        const float height = sources.count > 5 ? pitch - 10 : kHeight;
        const bool tight = height < 90;
        const float size = tight ? 28 : 35;
        int row = 0;
        for (int source : sources)
        {
            const float a = motion[place(source)].value;
            const gfx::Rect r{mics::kLeft, y, mics::kWidth, height};
            y += pitch;
            const float left = mics::kRight - 350, right = mics::kRight - 36;
            if (!test.running())
            {
                targets.add(r, row);
                targets.add({left, r.y, right - left, r.h}, row + 20, Action::count, true);
                targets.add({left - 22, r.y, 66, r.h}, row, Action::left);
                targets.add({right - 44, r.y, 66, r.h}, row, Action::right);
                ++row;
            }
            mics::draw_card(list, ctx, source, r, a);
            const auto *now = test.running() ? test.result(source) : nullptr;
            const auto &o = outcomes[audio::VoiceInput::index(source)];
            const auto &result = now ? *now : o.result;
            const float middle = r.x + 834;
            if (now && now->state == State::running)
            {
                for (int i = 0; i < audio::RoundTrip::clicks; ++i)
                {
                    const bool done = i < test.completed();
                    const gfx::Rect dot{middle + float(i) * 38, r.cy() - 13, 26, 26};
                    list.rounded_rect(dot, 13,
                                      !done                ? p.background_top
                                      : result.heard_ms[i] ? p.accent2
                                                           : p.warning);
                    ui::neon_outline(list, dot, 13, p.accent2, .5f);
                }
            }
            else if (result.state == State::success || o.far)
                ui::text(list, f.semibold,
                         o.far ? (compared > 1 ? "Far from the others: try again"
                                               : "Far from the usual: try again")
                               : "Measured " + std::to_string(result.delay_ms) + " ms",
                         middle, r.cy() + 12, size, o.far ? p.warning : p.accent2);
            else
                ui::text(list, f.semibold, words(result), middle, r.cy() + 12, size, p.warning);
            const bool known = mics::calibrated(ctx, source);
            if (ctx.voice->mics() && !test.running() && source == focus)
            {
                float length = right - left;
                list.rounded_rect({left, r.y + r.h - 8, length, 4}, 2, p.background_top);
                list.circle(left + length * std::clamp(mics::delay(ctx, source) / 800.f, 0.f, 1.f),
                            r.y + r.h - 6, 6, p.accent2);
            }
            if (tight)
            {
                const bool idle = !now && result.state == State::idle && !o.far;
                if (!known && idle && mics::fine(*ctx.voice, source))
                    ui::text(list, f.semibold, "Not calibrated", middle, r.cy() + 10, size,
                             p.warning);
                mics::draw_choice(list, ctx, std::to_string(mics::delay(ctx, source)) + " ms", left,
                                  right, r.cy() + 11, 32, known ? p.text : p.text_muted, a);
                continue;
            }

            mics::draw_choice(list, ctx, std::to_string(mics::delay(ctx, source)) + " ms", left,
                              right, r.cy() + (known ? 14 : -2), 42, known ? p.text : p.text_muted,
                              a);
            if (!known)
                ui::text(list, f.semibold, "Not calibrated", (left + right) / 2, r.cy() + 34, 29,
                         p.warning, Align::center);
        }
        if (!test.running())
            mics::draw_button(
                list, ctx, targets.add({mics::kLeft + mics::kWidth / 2 - 300, 914, 600, 84}, 100),
                measured ? "Done" : "Start", motion[place(kButton)].value);
    }
};
} // namespace
std::unique_ptr<Screen> make_calibration_screen(Context &context)
{
    return std::make_unique<CalibrationScreen>(context);
}
} // namespace hui::app
