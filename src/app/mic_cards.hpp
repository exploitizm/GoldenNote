// GoldenNote - What the Microphones and the calibration screen share: one card per input.
// Copyright (C) 2026 GoldenNote contributors
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

#include "app/context.hpp"
#include "app/theme.hpp"
#include "audio/voice_input.hpp"
#include "ui/components.hpp"

#include <algorithm>
#include <array>
#include <string>

namespace hui::app::mics
{
using audio::VoiceInput;
constexpr float kLeft = 96, kWidth = 1728, kRight = kLeft + kWidth;
constexpr float kTitleY = 130, kSubtitleY = 184, kControlsY = 1046;

// The controller, or a computer's microphones, and every phone that has joined, in that order.
struct Inputs
{
    std::array<int, VoiceInput::kInputs> sources{};
    std::size_t count = 0;
    const int *begin() const
    {
        return sources.data();
    }
    const int *end() const
    {
        return sources.data() + count;
    }
};
inline Inputs inputs(const VoiceInput &voice)
{
    Inputs list;
    for (std::size_t i = 0; i < VoiceInput::kLocals; ++i)
        if (voice.present(VoiceInput::local(i)))
            list.sources[list.count++] = VoiceInput::local(i);
    for (int phone = 0; phone < int(net::kMaxPhones); ++phone)
        if (voice.present(phone))
            list.sources[list.count++] = phone;
    return list;
}
inline int delay(const Context &c, int source)
{
    return c.voice->delay(source, c.settings.round_trip_ms);
}
inline bool calibrated(const Context &c, int source)
{
    return source >= 0 || c.voice->named(source) ? c.voice->calibrated(source)
                                                 : c.settings.measured;
}
// A microphone the player chose has its delay in the settings, also while it is unplugged.
inline void keep_delay(Context &c, int source, int ms)
{
    for (auto &mic : c.settings.mics)
        if (mic.slot == int(VoiceInput::slot(source)))
            mic.delay_ms = ms;
    c.settings_changed = true;
}
inline void set_delay(Context &c, int source, int ms)
{
    ms = std::clamp(ms, Settings::kMinDelay, Settings::kMaxDelay);
    if (c.voice->named(source))
        keep_delay(c, source, ms);
    if (source >= 0 || c.voice->named(source))
    {
        c.voice->save(source, ms);
        return;
    }
    c.settings.round_trip_ms = ms;
    c.settings.measured = true;
    c.settings_changed = true;
}
inline void reset_delay(Context &c, int source)
{
    if (c.voice->named(source))
        keep_delay(c, source, -1);
    if (source >= 0 || c.voice->named(source))
    {
        c.voice->forget(source);
        return;
    }
    c.settings.round_trip_ms = Settings::kDefaultDelay;
    c.settings.measured = false;
    c.settings_changed = true;
}
// What to do about a microphone, or that it is fine.
inline std::string state_words(const VoiceInput &voice, int source)
{
    const auto *mics = source < 0 ? voice.mics() : nullptr;
    if (mics != nullptr && voice.status(source) == audio::VoiceState::none)
        return voice.unplugged(source) ? "Unplugged: plug it in"
               : mics->refused()       ? "Windows blocks it"
               : voice.named(source)   ? "No sound comes from it"
                                       : "No mic";
    // The standard one is called "Microphone"; this says which it is.
    if (mics != nullptr && !voice.named(source) &&
        !mics->slot(VoiceInput::slot(source)).mic.name.empty())
        return "Standard: " + audio::short_mic_name(mics->slot(VoiceInput::slot(source)).mic.name);
    switch (voice.status(source))
    {
    case audio::VoiceState::connected:
        return voice.not_started(source) ? "Tap Start singing on it" : "Connected";
    case audio::VoiceState::muted:
#if defined(__PS4__)
        return "Muted";
#else
        return "Muted: press its mic button";
#endif
    case audio::VoiceState::none:
        break;
    }
#if defined(__PS4__)
    return source >= 0 ? "Away: unlock the phone" : "No headset (use a phone)";
#else
    return source >= 0 ? "Away: unlock the phone" : "No mic";
#endif
}
inline bool fine(const VoiceInput &voice, int source)
{
    return voice.status(source) == audio::VoiceState::connected && !voice.not_started(source);
}
inline gfx::Color ink(const VoiceInput &voice, int source)
{
    const int singer = voice.singer(source);
    return singer < 0 ? karaoke_palette().text_muted : singer_color(singer + 1);
}
// What an input is called, shortened so that "left", "right" or a number stays.
inline std::string label(const ui::FontRef &font, const VoiceInput &voice, int source, float size,
                         float room)
{
    const auto parts = voice.label_parts(source);
    if (font.font == nullptr)
        return parts.name + parts.suffix;
    const float suffix = parts.suffix.empty() ? 0 : font.font->measure(parts.suffix, size);
    return font.font->fit(parts.name, size, room - suffix) + parts.suffix;
}
// Lighten singer colours for text on plum.
inline gfx::Color text_ink(const VoiceInput &voice, int source)
{
    return gfx::mix(ink(voice, source), karaoke_palette().text, .35f);
}

// The card's plate, the singer's number, the name, the state and the live level. The plate
// glows in the singer's colour with the voice, so that one finds one's own by making a sound.
inline void draw_card(gfx::DrawList &list, const Context &c, int source, const gfx::Rect &r,
                      float focus)
{
    const auto &p = karaoke_palette();
    const auto &f = c.fonts;
    const VoiceInput &voice = *c.voice;
    const auto color = ink(voice, source);
    const float level = voice.meter(source);
    constexpr float radius = 28;
    ui::neon_glow(list, r, radius, color, level * .9f);
    ui::hard_shadow(list, r, radius, karaoke_theme(), focus);
    list.rounded_rect(r, radius, gfx::mix(p.panel, p.panel_solid, focus));
    ui::neon_outline(list, r, radius, gfx::mix(color, p.accent, focus), .35f + .65f * focus);

    const int singer = voice.singer(source);
    // More than six inputs, which only a computer has: one line each.
    const bool tight = r.h < 90;
    const float side = tight ? 44 : 72;
    gfx::Rect badge{r.x + 26, r.cy() - side / 2, side, side};
    list.rounded_rect(badge, side / 2, singer < 0 ? p.background_top : color);
    ui::text(list, f.display, singer < 0 ? "–" : std::to_string(singer + 1), badge.cx(),
             badge.cy() + (tight ? 11 : 16), tight ? 30 : 44,
             singer < 0 ? p.text_muted : p.background_top, gfx::Align::center);

    const float x = r.x + 126, room = 396;
    const auto fit = [&](const ui::FontRef &font, const std::string &s, float size)
    { return font.font ? font.font->fit(s, size, room) : s; };
    if (tight)
    {
        ui::text(list, f.display, label(f.display, voice, source, 32, room), x, r.cy() + 11, 32,
                 p.text);
        if (!fine(voice, source))
        {
            const auto words = state_words(voice, source);
            ui::text(list, f.semibold,
                     f.semibold.font ? f.semibold.font->fit(words, 24, 276) : words, r.x + 548,
                     r.cy() + 9, 24, p.warning);
            return;
        }
        const gfx::Rect groove{r.x + 548, r.cy() - 9, 250, 18};
        list.rounded_rect(groove, 9, p.background_top);
        if (const float w = groove.w * level; w > 1)
            list.rounded_rect({groove.x, groove.y, w, groove.h}, std::min(9.f, w / 2), color);
        return;
    }
    ui::text(list, f.display, label(f.display, voice, source, 40, room), x, r.cy() - 6, 40, p.text);
    ui::text(list, f.semibold, fit(f.semibold, state_words(voice, source), 29), x, r.cy() + 34, 29,
             fine(voice, source) ? p.text_muted : p.warning);

    gfx::Rect bar{r.x + 548, r.cy() - 11, 250, 22};
    list.rounded_rect(bar, 11, p.background_top);
    bar.w *= level;
    if (bar.w > 1)
        list.rounded_rect(bar, std::min(11.f, bar.w / 2), color);
}

inline void draw_button(gfx::DrawList &list, const Context &c, const gfx::Rect &r,
                        const std::string &label, float focus)
{
    draw_menu_button(list, c.fonts, r, label, focus, 40.0f, !c.settings.reduced_motion);
}

// A value between two arrows, which show only while the card has the focus. The arrows are
// drawn: the fonts have none.
inline void draw_choice(gfx::DrawList &list, const Context &c, const std::string &value, float left,
                        float right, float baseline, float size, gfx::Color color, float focus)
{
    const auto &p = karaoke_palette();
    const float middle = (left + right) / 2;
    ui::text(list, c.fonts.display, value, middle, baseline, size, color, gfx::Align::center);
    const auto arrow = [&](float tip, float back)
    {
        const float y = baseline - size * .35f;
        list.line(tip, y, back, y - 16, 6, p.text.with_alpha(focus));
        list.line(tip, y, back, y + 16, 6, p.text.with_alpha(focus));
    };
    if (focus > 0)
    {
        arrow(left + 4, left + 18);
        arrow(right - 4, right - 18);
    }
}
} // namespace hui::app::mics
