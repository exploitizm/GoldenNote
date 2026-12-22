// GoldenNote - Home.
// Copyright (C) 2026 GoldenNote contributors
// SPDX-License-Identifier: GPL-3.0-or-later

#include "app/karaoke_home_screen.hpp"

#include "app/karaoke_layout.hpp"
#include "app/mic_cards.hpp"
#include "app/screens.hpp"
#include "app/song_library.hpp"
#include "app/theme.hpp"
#include "ui/components/component.hpp"

#include <memory>

namespace hui::app
{
namespace
{

enum : int
{
    kSing = 0,
    kOnline = 1,
    kMics = 2,
    kSettings = 3,
    kParty = 4,
    kProfiles = 5,
    kQuit = 6,
};

const TourStep kTour[] = {
    {0.2f, 0, Direction::down, nullptr}, {0.6f, 0, Direction::none, "online-focused"},
    {0.2f, 0, Direction::down, nullptr}, {0.6f, 0, Direction::none, "microphones-focused"},
    {0.2f, 0, Direction::down, nullptr}, {0.6f, 0, Direction::none, "settings-focused"},
    {0.2f, 0, Direction::down, nullptr}, {0.6f, 0, Direction::none, "party-focused"},
    {0.2f, 0, Direction::down, nullptr}, {0.6f, 0, Direction::none, "profiles-focused"},
    {0.2f, 0, Direction::down, nullptr}, {0.7f, 0, Direction::none, "quit-focused"},
};

} // namespace

KaraokeHomeScreen::KaraokeHomeScreen(Context &context) : context_(context)
{
    const ui::Theme &theme = karaoke_theme();
    menu_.style.theme = theme;
    menu_.style.item_height = karaoke::kHomeItemH;
    menu_.style.gap = karaoke::kHomeItemGap;
    menu_.style.text_size = karaoke::kHomeItemText;
    // Circle on Home does nothing, so it makes no sound either.
    menu_.style.sounds.cancel = audio::Cue::count;
    menu_.set_items({"Sing", "Online", "Microphones", "Settings", "Party", "Profiles", "Quit"});
    gfx::Rect bounds = karaoke::kHomeMenu;
    bounds.h = menu_.preferred_height();
    menu_.set_bounds(bounds);

    mics_.style.theme = theme;
    mics_.set_bounds(karaoke::kMicStrip);
    entrance_.snap(1.0f);
}

void KaraokeHomeScreen::enter()
{
    menu_.set_focus(kSing, true);
    entrance_.snap(0.0f);
    entrance_.target = 1.0f;
    sync_mics();
    hints_[0] = {karaoke::confirm_button(context_.settings), "Choose"};
    hints_[1] = {ui::Button::options, "Quit"};
    hint_count_ = 2;
}

void KaraokeHomeScreen::sync_mics()
{
    const auto &voice = *context_.voice;
    const auto sings = [&](std::size_t i) { return voice.source(i) != audio::VoiceInput::none; };
    // Singer 1 and 2 always show. Further ones only when somebody sings as them, and then the
    // strip has no room for places nobody has.
    const bool more = sings(2) || sings(3);
    std::vector<std::size_t> singers;
    for (std::size_t i = 0; i < kMaxSingers; ++i)
        if (more ? sings(i) : i < 2)
            singers.push_back(i);
    const auto name = [&](std::size_t i)
    {
        const int source = voice.source(i);
        auto label = "Singer " + std::to_string(i + 1);
        if (source != audio::VoiceInput::none)
            label += "  /  " + mics::label(context_.fonts.semibold, voice, source, 28.0f,
                                           more ? 170.0f : 380.0f);
        return label;
    };
    const auto away = [&](std::size_t i) -> const char *
    {
        return context_.mics.singer[i] != ui::MicState::none ? ""
               : voice.source(i) >= 0                        ? "Phone away"
               : voice.unplugged(voice.source(i))            ? "Unplugged"
                                                             : "";
    };
    bool same = singers == singers_;
    for (std::size_t n = 0; same && n < singers.size(); ++n)
        same = mics_.entries()[n].name == name(singers[n]) &&
               mics_.entries()[n].note == away(singers[n]);
    if (!same)
    {
        std::vector<ui::LevelStripEntry> entries;
        for (const std::size_t i : singers)
            entries.push_back(
                {name(i), singer_color(int(i) + 1), ui::MicState::none, 0.0f, away(i)});
        singers_ = std::move(singers);
        mics_.set_entries(std::move(entries));
        mics_.style.stacked = singers_.size() > 2;
        mics_.style.height = mics_.style.stacked ? 84.0f : ui::LevelStripStyle{}.height;
        mics_.style.gap = mics_.style.stacked ? 24.0f : ui::LevelStripStyle{}.gap;
    }
    for (std::size_t n = 0; n < singers_.size(); ++n)
        mics_.set_state(n, context_.mics.singer[singers_[n]], context_.mics.level[singers_[n]]);
}

void KaraokeHomeScreen::update(const InputFrame &input, float dt, ui::Feedback &feedback)
{
    clock_ += dt;
    const bool reduced = context_.settings.reduced_motion;
    menu_.style.reduced_motion = reduced;
    hint_ = std::string(karaoke::confirm_name(context_.settings)) + ": choose      " +
            ui::button_name(ui::Button::options) + ": quit";
    hints_[0] = {karaoke::confirm_button(context_.settings), "Choose"};
    hints_[1] = {ui::Button::options, "Quit"};
    hint_count_ = 2;

    if (input.target >= 0)
        menu_.set_focus(input.target, false);
    if (menu_.handle(input, feedback) == ui::Event::activated)
    {
        switch (menu_.activated())
        {
        case kParty:
        case kProfiles:
            context_.party.page = menu_.activated() == kProfiles ? party::Page::profiles
                                  : context_.party.recover       ? party::Page::recovery
                                  : context_.party.state.live    ? party::Page::dashboard
                                                                 : party::Page::create;
            context_.party.browsing = context_.party.games.picking = false;
            context_.nav.go_to = true;
            context_.nav.screen_index = kPartyScreen;
            break;
        case kSing:
            context_.party.browsing = context_.party.games.picking = false;
            context_.online_picking_song = false;
            context_.nav.go_to = true;
            context_.nav.screen_index = static_cast<int>(kSongBrowserScreen);
            break;
        case kOnline:
            context_.nav.go_to = true;
            context_.nav.screen_index = static_cast<int>(kOnlineScreen);
            break;
        case kMics:
            context_.mics_return = static_cast<int>(kHomeScreen);
            context_.nav.go_to = true;
            context_.nav.screen_index = static_cast<int>(kMicrophonesScreen);
            break;
        case kSettings:
            context_.nav.go_to = true;
            context_.nav.screen_index = static_cast<int>(kSettingsScreen);
            break;
        case kQuit:
            context_.nav.quit = true;
            break;
        default:
            break;
        }
    }
    menu_.update(dt);
    sync_mics();
    mics_.update(dt);
    entrance_.update(dt, reduced ? 60.0f : 7.0f);
}

void KaraokeHomeScreen::draw(const Context &context, Frame &frame) const
{
    ui::Canvas canvas{frame.scene, context.fonts, frame.glass_texture, clock_};
    gfx::DrawList &list = canvas.list;
    const KaraokePalette &palette = karaoke_palette();
    const float in = entrance_.value;
    list.push_opacity(in);
    list.push_transform(1.0f, 0.0f, 0.0f, 0.0f, (1.0f - in) * 40.0f);

    if (context.logo)
        list.image(context.logo, karaoke::kLogo, gfx::kFullUv, gfx::Color::rgb(0xffffff));
    else
        ui::text(list, context.fonts.display, "GoldenNote", karaoke::kLogo.cx(), 235.0f, 144.0f,
                 palette.gold, gfx::Align::center);
    const auto sync = context.songs ? context.songs->progress() : SongLibrary::Progress{};
    if (sync.syncing)
    {
        ui::text(list, context.fonts.regular, sync.label(), gfx::kVirtualWidth * 0.5f,
                 karaoke::kTaglineY, karaoke::kTaglineSize, palette.text, gfx::Align::center);
        if (sync.total)
        {
            const auto x = karaoke::kHomeMenu.x;
            const auto width = karaoke::kHomeMenu.w;
            const float filled = width * static_cast<float>(sync.verified) / sync.total;
            list.rounded_rect({x, 366.0f, width, 9.0f}, 4.5f, palette.panel_solid);
            if (filled > 0.0f)
                list.rounded_rect({x, 366.0f, filled, 9.0f}, 4.5f, palette.gold);
        }
    }
    else
    {
#if defined(__PS4__)
        ui::text(list, context.fonts.regular, "Pick a song and sing, with your phone or a headset.",
                 gfx::kVirtualWidth * 0.5f, karaoke::kTaglineY, karaoke::kTaglineSize,
                 palette.text_muted, gfx::Align::center);
#else
        ui::text(list, context.fonts.regular,
                 context_.voice->mics() != nullptr
                     ? "Pick a song and sing, with a microphone or your phone."
                     : "Pick a song and sing, with the controller or your phone.",
                 gfx::kVirtualWidth * 0.5f, karaoke::kTaglineY, karaoke::kTaglineSize,
                 palette.text_muted, gfx::Align::center);
#endif
    }

    for (int i = 0; i < int(menu_.items().size()); ++i)
    {
        auto r = menu_.item_rect(i);
        r.y += (1 - in) * 40;
        targets.add(r, i);
    }
    menu_.draw(canvas);
    mics_.draw(canvas);

    list.pop_transform();
    list.pop_opacity();
}

std::span<const TourStep> KaraokeHomeScreen::tour() const
{
    return kTour;
}

std::unique_ptr<Screen> make_karaoke_home_screen(Context &context)
{
    return std::make_unique<KaraokeHomeScreen>(context);
}

} // namespace hui::app
