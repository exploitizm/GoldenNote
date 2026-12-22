// GoldenNote - The song browser.
// Copyright (C) 2026 GoldenNote contributors
// SPDX-License-Identifier: GPL-3.0-or-later

#include "app/song_browser_screen.hpp"
#include "app/song_video.hpp"
#include "app/favourite.hpp"
#include <set>
#include <cstdlib>
#include <ctime>

#include "app/karaoke_layout.hpp"
#include "app/screens.hpp"
#include "app/song_library.hpp"
#include "core/folders.hpp"
#include "app/theme.hpp"
#include "app/thumbs.hpp"
#include "yt/service.hpp"
#include "online/client.hpp"
#include "ui/components/neon_glow.hpp"
#include "ui/components/toast.hpp"

#include <algorithm>
#include <cmath>
#include <memory>
#include <string_view>

namespace hui::app
{
namespace
{

using karaoke::kGridColumns;
using karaoke::kGridPageRows;

// YouTube's hqdefault picture is 4:3 with the 16:9 frame letterboxed inside;
// the bars are cut off.
constexpr gfx::Rect kHqDefaultUv{0.0f, 0.125f, 1.0f, 0.75f};

constexpr std::uint32_t bit(Action action)
{
    return action_bit(action);
}

// Exercise the controller keyboard, filter panel, heart and shuffle.
const TourStep kTour[] = {
    {0.4f, 0, Direction::right, nullptr},
    {0.9f, 0, Direction::none, "tile-focused"},
    {0.3f, bit(Action::page_next), Direction::none, nullptr},
    {0.9f, 0, Direction::none, "paged"},
    {2.5f, bit(Action::north), Direction::none, nullptr},
    {0.3f, 0, Direction::down, nullptr}, // q -> a
    {0.15f, 0, Direction::right, nullptr},
    {0.15f, 0, Direction::right, nullptr},
    {0.15f, 0, Direction::right, nullptr},
    {0.15f, 0, Direction::right, nullptr},
    {0.15f, 0, Direction::right, nullptr},
    {0.15f, 0, Direction::right, nullptr},
    {0.15f, 0, Direction::right, nullptr}, // k
    {0.3f, bit(Action::confirm), Direction::none, nullptr},
    {0.9f, 0, Direction::none, "search-open"},
    {0.3f, bit(Action::back), Direction::none, nullptr},
    {0.9f, 0, Direction::none, "search-results"},
    {0.3f, bit(Action::north), Direction::none, nullptr},
    {0.3f, bit(Action::west), Direction::none, nullptr}, // Square deletes the "k"
    {0.3f, bit(Action::back), Direction::none, nullptr},
    {0.3f, 0, Direction::up, nullptr}, // up the grid (the focus followed the "k" result) ...
    {0.3f, 0, Direction::up, nullptr},
    {0.3f, 0, Direction::up, nullptr},
    {0.3f, 0, Direction::up, nullptr}, // ... and into the bar: search
    {0.3f, 0, Direction::right, nullptr},
    {0.3f, bit(Action::confirm), Direction::none, nullptr},
    {0.3f, 0, Direction::down, nullptr},
    {0.5f, 0, Direction::none, "filters"},
    {0.3f, bit(Action::back), Direction::none, nullptr},
    {0.3f, 0, Direction::down, nullptr},
    {0.3f, bit(Action::r3), Direction::none, nullptr},
    {0.8f, 0, Direction::none, "favourite"},
    {0.3f, bit(Action::west), Direction::none, nullptr},
    {0.25f, 0, Direction::none, "surprise"},
};

// Without songs there is nothing to move through: the opening picture says it all.
const TourStep kStillTour[] = {
    {0.6f, 0, Direction::none, nullptr},
};

// A magnifier drawn from shapes.
void magnifier(gfx::DrawList &list, float cx, float cy, float s, gfx::Color ink)
{
    list.ring(cx - s * 0.15f, cy - s * 0.15f, s * 0.55f, s * 0.16f, ink);
    list.line(cx + s * 0.25f, cy + s * 0.25f, cx + s * 0.8f, cy + s * 0.8f, s * 0.18f, ink);
}

} // namespace

SongBrowserScreen::SongBrowserScreen(Context &context)
    : context_(context), model_(kGridColumns, kGridPageRows)
{
    const ui::Theme &theme = karaoke_theme();
    const KaraokePalette &palette = karaoke_palette();
    for (ui::CoverTile &tile : tiles_)
    {
        tile.style.theme = theme;
        tile.style.tag_size = 24.0f;
        tile.style.glow_color = palette.accent;
        tile.style.glow.intensity = 0.85f;
        tile.style.glow.spread = 30.0f;
        tile.style.glow.outline = 4.0f;
        tile.style.placeholder_colors = {palette.coral,   palette.accent2,
                                         palette.gold,    palette.singer1,
                                         palette.singer2, gfx::Color::rgb(0x7b3dff)};
    }
    slot_position_.fill(-1);

    keyboard_.style.theme = theme;
    keyboard_.style.bindings = ui::KeyboardBindings::standard();
    keyboard_.style.max_length = 256;
    keyboard_.on_text = [this](std::string_view utf8)
    { model_.set_text(editor_.apply(model_.text(), utf8)); };
    keyboard_.on_backspace = [this] { model_.set_text(editor_.apply(model_.text(), "\b")); };
    const float h = keyboard_.preferred_height();
    keyboard_.set_bounds({(gfx::kVirtualWidth - karaoke::kKeyboardW) * 0.5f,
                          karaoke::kKeyboardBottom - h, karaoke::kKeyboardW, h});
    sync_library();
    scroll_.snap(0.0f);
}

void SongBrowserScreen::sync_library()
{
    SongLibrary *songs = context_.songs;
    if (songs == nullptr)
        return;
    if (songs->library() != model_.library_ptr())
    {
        model_.set_library(songs->library(), &songs->played(), &songs->favourites());
        rebuild_filters();
        played_revision_ = songs->played_revision();
    }
    else if (songs->played_revision() != played_revision_)
    {
        played_revision_ = songs->played_revision();
        model_.played_changed();
    }
}

void SongBrowserScreen::enter()
{
    sync_library();
    model_.favourites_changed();
    filtering_ = false;
    editor_.selected = false;
    zone_ = Zone::grid;
    bar_focus_ = kBarSearch;
    // Back on the song that was focused, its tile already lit.
    slot_position_.fill(-1);
    scroll_.snap(scroll_.target);
    update_hint();
}

void SongBrowserScreen::leave()
{
    context_.preview.stop(*context_.song_video);
}

BrowserState SongBrowserScreen::state() const
{
    const SongLibrary *songs = context_.songs;
    if (songs == nullptr)
        return model_.state(true, false);
    return model_.state(songs->loaded(), songs->progress().scanning);
}

void SongBrowserScreen::rebuild_filters()
{
    auto old = std::move(filters_);
    filters_.clear();
    auto add = [&](Filter key, const char *label, std::vector<std::string> values)
    {
        if (values.size() == 1)
            return;
        int index = 0;
        for (const auto &r : old)
            if (r.key == key && r.index)
            {
                auto it = std::find(values.begin(), values.end(), r.values[r.index]);
                if (it != values.end())
                    index = int(it - values.begin());
            }
        filters_.push_back({key, label, std::move(values), index});
    };
    std::vector<std::string> languages{"All"};
    for (auto &l : model_.library().languages())
        languages.push_back(l.name);
    add(Language, "Language", std::move(languages));
    add(Hearts, "Favourites", {"All", "Hearts only"});
    std::set<std::string> genres, years, decades;
    bool duet = false, solo = false, personal = false, community = false, dated = false,
         duration = false;
    for (const auto &s : model_.library().songs())
    {
        if (s.year)
        {
            years.insert(std::to_string(*s.year));
            decades.insert(std::to_string(*s.year / 10 * 10) + "s");
        }
        if (!s.genre.empty())
            genres.insert(s.genre);
        (s.duet ? duet : solo) = true;
        (s.root == int(context_.songs->roots().size()) ? community : personal) = true;
        dated |= s.file_mtime_ns > 0;
        duration |= s.duration_s > 0;
    }
    if (duet && solo)
        add(Voices, "Vocals", {"All", "Solo", "Duets"});
    auto choices = [](const auto &set)
    {
        std::vector<std::string> v{"All"};
        v.insert(v.end(), set.begin(), set.end());
        return v;
    };
    add(Decade, "Decade", choices(decades));
    add(Year, "Release year", choices(years));
    add(Genre, "Genre", choices(genres));
    if (duration)
        add(Duration, "Duration", {"All", "Under 3 min", "3–4 min", "4–5 min", "Over 5 min"});
    if (dated)
        add(Added, "Recently added", {"All", "Last 30 days"});
    add(Played, "Play history", {"All", "Never played"});
    if (community && personal)
        add(Source, "Collection", {"All", "Personal", "Community"});
    add(Clear, "Clear all filters", {});
    add(Done, "Show results", {});
    row_ = std::min(row_, int(filters_.size()) - 1);
    apply_filters();
}
void SongBrowserScreen::apply_filters()
{
    ::karaoke::SongQuery q;
    q.text = model_.text();
    q.sort = model_.sort();
    q.favourites = &context_.songs->favourites();
    q.community_root = int(context_.songs->roots().size());
    summary_.clear();
    for (auto &r : filters_)
    {
        if (!r.index)
            continue;
        const auto &v = r.values[r.index];
        if (!summary_.empty())
            summary_ += "   /   ";
        summary_ += v;
        switch (r.key)
        {
        case Language:
            q.language = v;
            break;
        case Hearts:
            q.favourites_only = true;
            break;
        case Voices:
            q.duets_only = r.index == 2;
            q.solo = r.index == 1;
            break;
        case Decade:
            q.decade = std::atoi(v.c_str());
            break;
        case Year:
            q.year = std::atoi(v.c_str());
            break;
        case Genre:
            q.genre = v;
            break;
        case Duration:
            q.duration = r.index;
            break;
        case Added:
            q.added_since_ns = (std::int64_t(std::time(nullptr)) - 30 * 86400) * 1000000000;
            break;
        case Played:
            q.never = true;
            break;
        case Source:
            q.source = r.index;
            break;
        default:
            break;
        }
    }
    model_.apply(std::move(q));
}
void SongBrowserScreen::update_filters(const InputFrame &in)
{
    if (filters_.empty() || in.is_pressed(Action::back))
    {
        filtering_ = false;
        return;
    }
    int count = int(filters_.size());
    if (in.target >= 200 && in.target < 200 + 2 * count)
        row_ = (in.target - 200) / 2;
    if (in.nav == Direction::up || in.nav == Direction::down)
        row_ = (row_ + count + (in.nav == Direction::down ? 1 : -1)) % count;
    auto &r = filters_[row_];
    if (in.is_pressed(Action::confirm) || in.nav == Direction::left || in.nav == Direction::right)
    {
        if ((r.key == Done || r.key == Clear) && !in.is_pressed(Action::confirm))
            return;
        if (r.key == Done)
        {
            filtering_ = false;
            close_keyboard();
            return;
        }
        if (r.key == Clear)
        {
            for (auto &item : filters_)
                item.index = 0;
        }
        else
        {
            int n = int(r.values.size());
            r.index = (r.index + n +
                       ((in.nav == Direction::left ||
                         (in.pointer.click && in.target >= 200 && in.target % 2 == 0))
                            ? -1
                            : 1)) %
                      n;
        }
        apply_filters();
    }
}
void SongBrowserScreen::draw_filters(ui::Canvas &canvas) const
{
    auto &list = canvas.list;
    auto &p = karaoke_palette();
    auto &f = context_.fonts;
    targets.items.clear();
    list.rounded_rect({0, 0, 1920, 1080}, 0, p.background_top.with_alpha(.82f));
    gfx::Rect box{446, 65, 1028, 910};
    list.bordered_rect(box, 38, p.panel_solid, 2, p.accent);
    ui::text(list, f.display, "Filters", 500, 147, 50, p.text);
    ui::text(list, f.semibold,
             std::to_string(model_.shown()) + (model_.shown() == 1 ? " song" : " songs"), 1416, 143,
             30, p.accent2, gfx::Align::right);
    for (int i = 0; i < int(filters_.size()); ++i)
    {
        const auto &row = filters_[i];
        gfx::Rect r{490, 178 + float(i) * 65, 940, 58};
        targets.add({r.x, r.y, r.w / 2, r.h}, 200 + i * 2);
        targets.add({r.cx(), r.y, r.w / 2, r.h}, 201 + i * 2);
        bool focus = row_ == i;
        if (focus)
            list.rounded_rect(r, 26, p.accent);
        auto ink = focus ? p.on_accent : p.text;
        ui::text(list, f.semibold, row.label, r.x + 28, r.cy() + 10, 29, ink);
        if (!row.values.empty())
        {
            auto value = row.values[row.index];
            if (f.semibold.font)
                value = f.semibold.font->fit(value, 29, 460);
            ui::text(list, f.semibold, "<    " + value + "    >", r.x + r.w - 30, r.cy() + 10, 29,
                     focus       ? ink
                     : row.index ? p.accent2
                                 : p.text_muted,
                     gfx::Align::right);
        }
    }
}
void SongBrowserScreen::surprise()
{
    if (!model_.surprise())
        return;
    zone_ = Zone::grid;
    flash_ = context_.settings.reduced_motion ? 0 : .55f;
    scroll_.snap(float(std::max(0, model_.grid().row() - 1)) * karaoke::kGridRowPitch);
}
void SongBrowserScreen::update_hint()
{
    const std::string confirm = karaoke::confirm_name(context_.settings);
    const std::string back = karaoke::back_name(context_.settings);
    const ui::Button ok_btn = karaoke::confirm_button(context_.settings);
    const ui::Button back_btn = karaoke::back_button(context_.settings);
    if (filtering_)
    {
        hints_[0] = {ui::Button::dpad, "Adjust"};
        hints_[1] = {ok_btn, "Choose"};
        hints_[2] = {back_btn, "Close"};
        hint_count_ = 3;
        return;
    }
    switch (zone_)
    {
    case Zone::keyboard:
        if (desktop_)
        {
            hints_[0] = {ok_btn, "Results"};
            hints_[1] = {back_btn, "Close"};
            hint_count_ = 2;
            return;
        }
        hint_ = std::string(ui::button_name(ui::Button::square)) + ": delete      " +
                ui::button_name(ui::Button::triangle) + ": space      " + back + ": done";
        hints_[0] = {ui::Button::square, "Delete"};
        hints_[1] = {ui::Button::triangle, "Space"};
        hints_[2] = {back_btn, "Done"};
        hint_count_ = 3;
        break;
    case Zone::bar:
        hint_ = confirm + ": choose      " + back + ": back";
        hints_[0] = {ok_btn, "Choose"};
        hints_[1] = {back_btn, "Back"};
        hint_count_ = 2;
        break;
    case Zone::grid:
    default:
        if (context_.online_picking_song)
        {
            hint_ = confirm + ": choose for room      " + ui::button_name(ui::Button::search) +
                    ": search      " + ui::button_name(ui::Button::l1) + " / " +
                    ui::button_name(ui::Button::r1) + ": page      " + back + ": back to room";
            hints_[0] = {ok_btn, "Pick for room"};
            hints_[1] = {ui::Button::search, "Search"};
            hints_[2] = {ui::Button::l1, "Page", ui::Button::r1};
            hints_[3] = {back_btn, "Room"};
            hints_[4] = {ui::Button::favourite, "Favourite"};
            hints_[5] = {ui::Button::surprise, "Surprise me"};
            hint_count_ = 6;
        }
        else
        {
            hint_ = confirm + ": song setup      " + ui::button_name(ui::Button::search) +
                    ": search      " + ui::button_name(ui::Button::l1) + " / " +
                    ui::button_name(ui::Button::r1) + ": page      " + back + ": back";
            hints_[0] = {ok_btn, "Song setup"};
            hints_[1] = {ui::Button::search, "Search"};
            hints_[2] = {ui::Button::l1, "Page", ui::Button::r1};
            hints_[3] = {back_btn, "Back"};
            hints_[4] = {ui::Button::favourite, "Favourite"};
            hints_[5] = {ui::Button::surprise, "Surprise me"};
            hint_count_ = 6;
        }
        break;
    }
}

void SongBrowserScreen::open_keyboard(ui::Feedback &feedback)
{
    zone_ = Zone::keyboard;
    keyboard_.set_active(true);
    keyboard_.set_length(int(std::count_if(model_.text().begin(), model_.text().end(),
                                           [](unsigned char c) { return (c & 192) != 128; })));
    keyboard_.set_layout(0);
    keyboard_.set_focus(1, 0); // "q": the letters, not the digits
    keyboard_.enter();
    feedback.play(audio::Cue::modal_open);
}

void SongBrowserScreen::close_keyboard()
{
    // Back to the grid when there is something to browse, else to the bar.
    zone_ = model_.shown() == 0 ? Zone::bar : Zone::grid;
    bar_focus_ = kBarSearch;
}

void SongBrowserScreen::update_keyboard(const InputFrame &input, ui::Feedback &feedback)
{
    if (!keyboard_.active())
    {
        editor_.selected = false;
        open_keyboard(feedback);
    }
    keyboard_.set_active(true);
    const ui::Event event = keyboard_.handle(input, feedback);
    if (event == ui::Event::activated || event == ui::Event::cancelled)
    {
        close_keyboard();
        feedback.play(audio::Cue::modal_close);
    }
}

void SongBrowserScreen::update_bar(const InputFrame &input, ui::Feedback &feedback)
{
    if (input.is_pressed(Action::back))
    {
        context_.nav.go_to = true;
        if (context_.online_picking_song)
        {
            context_.online_picking_song = false;
            context_.nav.screen_index = static_cast<int>(kOnlineScreen);
        }
        else
        {
            context_.nav.screen_index = context_.party.games.picking ? kGamesScreen
                                        : context_.party.browsing    ? kPartyScreen
                                                                     : kHomeScreen;
            context_.party.games.picking = false;
        }
        feedback.play(audio::Cue::back);
        return;
    }
    if (input.is_pressed(Action::north))
    {
        open_keyboard(feedback);
        return;
    }
    if (input.is_pressed(Action::confirm))
    {
        switch (bar_focus_)
        {
        case kBarSearch:
            open_keyboard(feedback);
            return;
        case kBarFilters:
            filtering_ = true;
            return;
        case kBarSort:
            model_.set_sort(next_sort(model_.sort()));
            break;
        case kBarRandom:
            surprise();
            return;
        }
        feedback.play(audio::Cue::toggle);
        return;
    }
    switch (input.nav)
    {
    case Direction::left:
    case Direction::right:
    {
        const int next = bar_focus_ + (input.nav == Direction::right ? 1 : -1);
        if (next < 0 || next >= kBarCount)
        {
            if (!input.nav_repeat)
                feedback.play(audio::Cue::error, 1.0f, 0.0f, 0.6f);
            refusal_.trigger();
            return;
        }
        bar_focus_ = next;
        feedback.play(audio::Cue::focus);
        return;
    }
    case Direction::down:
        if (model_.shown() == 0)
            return;
        zone_ = Zone::grid;
        feedback.play(audio::Cue::focus);
        return;
    default:
        return;
    }
}

void SongBrowserScreen::update_grid(const InputFrame &input, ui::Feedback &feedback)
{
    if (input.is_pressed(Action::back))
    {
        context_.nav.go_to = true;
        if (context_.online_picking_song)
        {
            context_.online_picking_song = false;
            context_.nav.screen_index = static_cast<int>(kOnlineScreen);
        }
        else
        {
            context_.nav.screen_index = context_.party.games.picking ? kGamesScreen
                                        : context_.party.browsing    ? kPartyScreen
                                                                     : kHomeScreen;
            context_.party.games.picking = false;
        }
        feedback.play(audio::Cue::back);
        return;
    }
    if (input.is_pressed(Action::north))
    {
        open_keyboard(feedback);
        return;
    }
    if (input.is_pressed(Action::confirm))
    {
        if (const ::karaoke::SongInfo *song = model_.focused())
        {
            if (context_.online_picking_song && context_.online && context_.online->in_room() &&
                context_.online->is_host())
            {
                context_.online_picking_song = false;
                context_.online->send_song(song->fingerprint);
                feedback.play(audio::Cue::select);
                return;
            }
            if (auto &games = context_.party.games; games.picking)
            {
                // Says at once why a song doesn't fit the round, and stays here.
                const auto problem =
                    games.choose(context_.party.state, model_.library(), song->id,
                                 [this](const std::string &id, std::string &bytes)
                                 { return context_.songs->read_chart(id, bytes); });
                if (!problem.empty())
                {
                    context_.toasts.push(ui::StatusKind::warning, problem);
                    feedback.play(audio::Cue::error);
                    return;
                }
                chosen_song_ = song->id;
                games.picking = false;
                games.page = game::page_for(context_.party.state.game);
                context_.party.dirty = true;
                context_.nav.go_to = true;
                context_.nav.screen_index = kGamesScreen;
                feedback.play(audio::Cue::select);
                return;
            }
            context_.song_id = chosen_song_ = song->id;
            context_.nav.go_to = true;
            if (context_.party.browsing)
                context_.party.page = party::Page::choose;
            context_.nav.screen_index = context_.party.browsing ? kPartyScreen : kSongSetupScreen;
            feedback.play(audio::Cue::select);
        }
        return;
    }
    ui::GridFocus &grid = model_.grid();
    ui::GridStep step = ui::GridStep::none;
    if (input.is_pressed(Action::page_prev))
        step = grid.page(-1);
    else if (input.is_pressed(Action::page_next))
        step = grid.page(1);
    else if (input.nav != Direction::none)
        step = grid.move(input.nav);
    switch (step)
    {
    case ui::GridStep::moved:
        feedback.play(audio::Cue::focus, 1.0f, 0.0f, 1.0f);
        break;
    case ui::GridStep::edge:
        if (!input.nav_repeat)
            feedback.play(audio::Cue::error, 1.0f, 0.0f, 0.6f);
        refusal_.trigger();
        break;
    case ui::GridStep::exit_up:
        zone_ = Zone::bar;
        feedback.play(audio::Cue::focus);
        break;
    default:
        break;
    }
}

gfx::Rect SongBrowserScreen::tile_rect(int position) const
{
    const int row = position / kGridColumns;
    const int column = position % kGridColumns;
    const float w = karaoke::kGridTileW;
    return {karaoke::kMarginX + static_cast<float>(column) * (w + karaoke::kGridGapX),
            karaoke::kGridTop + static_cast<float>(row) * karaoke::kGridRowPitch, w,
            ui::CoverTile::height_for(w, tiles_[0].style)};
}

void SongBrowserScreen::update_tiles(float dt)
{
    if (tiles_revision_ != model_.revision())
    {
        // Another order: what each slot showed belongs to other songs now.
        tiles_revision_ = model_.revision();
        slot_position_.fill(-1);
    }
    const int shown = static_cast<int>(model_.shown());
    const float h = ui::CoverTile::height_for(karaoke::kGridTileW, tiles_[0].style);
    const float pitch = karaoke::kGridRowPitch;
    // Rows whose tile reaches into the clip area (with the margin draw_grid uses).
    const float top = karaoke::kGridClipTop - 40.0f + scroll_.value - karaoke::kGridTop;
    const float bottom = karaoke::kGridClipBottom + 40.0f + scroll_.value - karaoke::kGridTop;
    const int first_row = std::max(0, static_cast<int>(std::ceil((top - h) / pitch)));
    const int last_row = static_cast<int>(std::floor(bottom / pitch));
    first_visible_ = std::min(shown, first_row * kGridColumns);
    end_visible_ = std::clamp((last_row + 1) * kGridColumns, first_visible_, shown);
    end_visible_ = std::min(end_visible_, first_visible_ + kTilePool);

    const bool reduced = context_.settings.reduced_motion;
    const int focused = zone_ == Zone::grid && shown > 0 ? model_.grid().focus() : -1;
    for (int position = first_visible_; position < end_visible_; ++position)
    {
        const std::size_t slot = static_cast<std::size_t>(position % kTilePool);
        ui::CoverTile &tile = tiles_[slot];
        tile.style.reduced_motion = reduced;
        if (slot_position_[slot] != position)
        {
            // A tile scrolling into view takes its state at once, without animating.
            slot_position_[slot] = position;
            tile.set_focused(position == focused, true);
        }
        tile.set_focused(position == focused);
        tile.update(dt);
        gfx::Rect r = tile_rect(position);
        r.y -= scroll_.value;
        tile.set_bounds(r);
    }
}

void SongBrowserScreen::update(const InputFrame &source, float dt, ui::Feedback &feedback)
{
    clock_ += dt;
    flash_ = std::max(0.f, flash_ - dt);
    saved_flash_ = std::max(0.f, saved_flash_ - dt);
    auto rev = model_.revision();
    sync_library();
    auto input = source;
    if (rev != model_.revision() && (input.pointer.click || input.pointer.moved))
        input = InputFrame{};
    const bool reduced = context_.settings.reduced_motion;
    desktop_ = source.desktop;
    if (source.pointer.moved || source.pointer.click || source.nav != Direction::none ||
        source.pressed || !source.edits.empty())
        hover_ = input.target;
    if (filtering_)
        update_filters(input);
    else if (input.pointer.wheel && model_.shown() && zone_ != Zone::keyboard)
    {
        zone_ = Zone::grid;
        int top = int(std::round(scroll_.target / karaoke::kGridRowPitch));
        int last = int(model_.shown() - 1);
        int next = std::clamp(top - input.pointer.wheel, 0, std::max(0, last / kGridColumns - 1));
        int pos = model_.grid().focus() + (next - top) * kGridColumns;
        model_.grid().set_focus(std::clamp(pos, 0, last));
        scroll_.target = next * karaoke::kGridRowPitch;
    }
    else
    {
        if (input.target >= 1000 && (zone_ != Zone::keyboard || input.pointer.click))
        {
            int pos = (input.target - 1000) / 2;
            if (pos < int(model_.shown()))
            {
                zone_ = Zone::grid;
                model_.grid().set_focus(pos);
            }
        }
        else if (input.target == 10 && input.pointer.click)
        {
            model_.set_text("");
            editor_.selected = false;
            zone_ = Zone::keyboard;
        }
        else if (input.target == 11 && (input.pointer.click || input.pointer.drag))
        {
            zone_ = Zone::grid;
            model_.grid().set_focus(int(input.fraction * std::max(0, int(model_.shown()) - 1)));
        }
        else if (input.target >= 0 && input.target < kBarCount &&
                 (zone_ != Zone::keyboard || input.pointer.click))
        {
            zone_ = Zone::bar;
            bar_focus_ = input.target;
        }
        if (zone_ != Zone::keyboard)
            editor_.selected = false;
        if (!input.edits.empty())
        {
            zone_ = Zone::keyboard;
            model_.set_text(editor_.apply(model_.text(), input.edits));
            if (input.is_pressed(Action::confirm) || input.is_pressed(Action::back))
                close_keyboard();
        }
        else if (zone_ == Zone::keyboard && desktop_)
        {
            if (input.is_pressed(Action::confirm) || input.is_pressed(Action::back))
                close_keyboard();
        }
        else if (zone_ != Zone::keyboard && input.is_pressed(Action::r3) && model_.focused())
        {
            if (toggle_heart(context_, model_.focused()->id))
            {
                saved_flash_ = 1.2f;
                feedback.play(audio::Cue::toggle);
            }
            model_.favourites_changed();
        }
        else if (zone_ != Zone::keyboard && input.is_pressed(Action::west))
            surprise();
        else
            switch (zone_)
            {
            case Zone::keyboard:
                update_keyboard(input, feedback);
                break;
            case Zone::bar:
                update_bar(input, feedback);
                break;
            case Zone::grid:
            default:
                if (model_.shown() == 0)
                    zone_ = Zone::bar; // nothing to browse: the bar holds the focus
                else
                    update_grid(input, feedback);
                break;
            }
    }

    if (zone_ != Zone::keyboard || desktop_)
        keyboard_.set_active(false);
    keyboard_.update(dt);
    update_hint();
    const bool browse = zone_ == Zone::grid && !context_.nav.go_to && !context_.preview_blocked;
    context_.preview.update(*context_.song_video, browse ? model_.focused() : nullptr,
                            context_.settings.song_previews);
    // Both are reported once: a refusal raises the line when it happens, and any
    // video that plays afterwards (here or in a song) takes it down for good.
    if (context_.preview.take_played())
        context_.youtube_wants_sign_in = false;
    else if (auto failure = context_.preview.take_failure(); failure != VideoFailure::none)
        context_.youtube_wants_sign_in =
            failure == VideoFailure::login_required && !context_.service.signed_in();

    // Hovering either visible row must not move it out from under the pointer.
    const int row = model_.grid().row();
    const int top = int(std::round(scroll_.target / karaoke::kGridRowPitch));
    const int max_top = std::max(0, (int(model_.shown()) - 1) / kGridColumns - 1);
    scroll_.target =
        float(std::clamp(std::clamp(top, row - 1, row), 0, max_top)) * karaoke::kGridRowPitch;
    if (reduced || std::abs(scroll_.value - scroll_.target) > 2 * karaoke::kGridRowPitch)
        scroll_.snap(scroll_.target);
    scroll_.update(dt, reduced ? 60.0f : 14.0f);
    update_tiles(dt);

    for (int i = 0; i < kBarCount; ++i)
    {
        bar_glow_[i].target = zone_ == Zone::bar && bar_focus_ == i ? 1.0f : 0.0f;
        if (i == kBarSearch && zone_ == Zone::keyboard)
            bar_glow_[i].target = 1.0f; // the field being typed into
        bar_glow_[i].update(dt, reduced ? 60.0f : 16.0f);
    }
    refusal_.update(dt, 7.0f);
}

void SongBrowserScreen::draw_bar(ui::Canvas &canvas, const Context &context) const
{
    gfx::DrawList &list = canvas.list;
    const KaraokePalette &palette = karaoke_palette();
    const ui::Theme &theme = karaoke_theme();

    ui::text(list, context.fonts.display, "Songs", karaoke::kMarginX, karaoke::kBrowserTitleY,
             karaoke::kBrowserTitleSize, palette.text);
    const std::size_t total = model_.total();
    const std::size_t shown = model_.shown();
    std::string count = std::to_string(total) + (total == 1 ? " song" : " songs");
    if (shown != total)
        count = std::to_string(shown) + " of " + count;
    if (total > 0 || state() != BrowserState::looking)
        ui::text(list, context.fonts.regular, count, karaoke::kMarginX, karaoke::kBrowserCountY,
                 karaoke::kBrowserCountSize, palette.text_muted);

    if (context.songs)
        ui::text(list, context.fonts.semibold,
                 std::to_string(context.songs->favourites().size()) +
                     (context.songs->favourites().size() == 1 ? " favourite" : " favourites"),
                 karaoke::kMarginX, 66, 24, saved_flash_ > 0 ? palette.gold : palette.accent2);
    if (!summary_.empty() && context.fonts.semibold.font)
        ui::text(list, context.fonts.semibold, context.fonts.semibold.font->fit(summary_, 25, 1400),
                 karaoke::kSearchPill.x + 26, 184, 25, palette.accent2);
    const gfx::Rect pills[kBarCount] = {karaoke::kSearchPill, karaoke::kFilterPill,
                                        karaoke::kSortPill, karaoke::kRandomPill};
    const float wobble = zone_ == Zone::bar ? ui::shake(refusal_.value, clock_, 8.0f) : 0.0f;
    for (int i = 0; i < kBarCount; ++i)
    {
        gfx::Rect r = pills[i];
        targets.add(r, i);
        const float glow = std::clamp(bar_glow_[i].value, 0.0f, 1.0f);
        if (zone_ == Zone::bar && bar_focus_ == i)
            r.x += wobble;
        const float radius = r.h * 0.5f;
        ui::hard_shadow(list, r, radius, theme, glow);
        list.rounded_rect(r, radius, palette.panel_solid);
        ui::neon_outline(list, r, radius, gfx::mix(theme.outline, palette.accent, glow), .9f);
        const float baseline = r.cy() + karaoke::kBarText * 0.36f;
        float x = r.x + 34.0f;
        if (i == kBarSearch)
        {
            magnifier(list, x + 12.0f, r.cy(), 18.0f,
                      glow > 0.5f ? palette.accent : palette.text_muted);
            x += 44.0f;
            const float room = r.x + r.w - 62.0f - x;
            if (!model_.text().empty())
            {
                float mid = r.x + r.w - 36;
                targets.add({mid - 24, r.cy() - 24, 48, 48}, 10, Action::count);
                auto ink = hover_ == 10 ? palette.accent : palette.text;
                for (float d : {-9.f, 9.f})
                    list.line(mid - 9, r.cy() - d, mid + 9, r.cy() + d, 3, ink);
            }
            if (model_.text().empty())
            {
                ui::text(list, context.fonts.regular, "Search songs or artists", x, baseline,
                         karaoke::kBarText, palette.text_quiet);
            }
            else if (context.fonts.semibold.font != nullptr)
            {
                // The end of a long query stays visible: it is where the caret is.
                std::string_view shown_text = model_.text();
                // Measure from the insertion point. Work is bounded by the field width.
                size_t begin = shown_text.size();
                while (begin)
                {
                    size_t prev = begin - 1;
                    while (prev && (shown_text[prev] & 192) == 128)
                        --prev;
                    if (context.fonts.semibold.measure(shown_text.substr(prev), karaoke::kBarText) >
                        room - 12)
                        break;
                    begin = prev;
                }
                shown_text.remove_prefix(begin);
                if (editor_.selected && zone_ == Zone::keyboard)
                    list.rounded_rect(
                        {x, r.cy() - 21,
                         context.fonts.semibold.measure(shown_text, karaoke::kBarText), 42},
                        5, palette.accent.with_alpha(.65f));
                x += ui::text(list, context.fonts.semibold, shown_text, x, baseline,
                              karaoke::kBarText, palette.text);
            }
            if (zone_ == Zone::keyboard &&
                (context.settings.reduced_motion || std::fmod(clock_, 1.0f) < 0.6f))
                list.rounded_rect({x + 4.0f, r.cy() - 18.0f, 3.0f, 36.0f}, 1.5f, palette.accent2);
            continue;
        }
        std::string value;
        bool lit = false;
        if (i == kBarFilters)
        {
            lit = !summary_.empty();
            value =
                lit ? "Filters  ·  " +
                          std::to_string(std::count_if(filters_.begin(), filters_.end(),
                                                       [](auto &row) { return row.index != 0; }))
                    : "Filters";
        }
        else if (i == kBarSort)
        {
            value = sort_label(model_.sort());
            if (value == "Year")
                value = "Oldest year";
            if (value == "Artist" || value == "Title")
                value += " A–Z";
            value = "Sort   " + value;
        }
        else
        {
            gfx::Rect die{x - 9, r.cy() - 15, 30, 30};
            list.rounded_rect(die, 7, palette.gold);
            for (int n = -1; n <= 1; ++n)
                list.circle(die.cx() + 8 * n, die.cy() + 8 * n, 3, palette.background_top);
            x += 34;
            value = "Surprise me";
        }
        const float room = r.x + r.w - 34.0f - x;
        ui::text(list, context.fonts.semibold,
                 context.fonts.semibold.font != nullptr
                     ? context.fonts.semibold.font->fit(value, karaoke::kBarText, room)
                     : value,
                 x, baseline, karaoke::kBarText, lit ? palette.accent2 : palette.text);
    }
}

void SongBrowserScreen::draw_grid(ui::Canvas &canvas, const Context &context) const
{
    gfx::DrawList &list = canvas.list;
    const KaraokePalette &palette = karaoke_palette();
    const float cx = gfx::kVirtualWidth * 0.5f;
    switch (state())
    {
    case BrowserState::looking:
    {
        const SongLibrary *songs = context.songs;
        const SongLibrary::Progress progress =
            songs != nullptr ? songs->progress() : SongLibrary::Progress{};
        if (progress.syncing)
        {
            ui::text(list, context.fonts.display, "Community catalogue", cx, 494.0f, 44.0f,
                     palette.text, gfx::Align::center);
            ui::text(list, context.fonts.regular, progress.label(), cx, 575.0f, 30.0f,
                     palette.text_muted, gfx::Align::center);
            if (progress.total)
            {
                const float filled =
                    640.0f * static_cast<float>(progress.verified) / progress.total;
                list.rounded_rect({cx - 320.0f, 530.0f, 640.0f, 12.0f}, 6.0f, palette.panel_solid);
                if (filled > 0.0f)
                    list.rounded_rect({cx - 320.0f, 530.0f, filled, 12.0f}, 6.0f, palette.gold);
            }
            return;
        }
        ui::text(list, context.fonts.display, "Looking for songs\u2026", cx, 520.0f, 44.0f,
                 palette.text, gfx::Align::center);
        std::string found = std::to_string(progress.files_found) + " found";
        if (progress.walk_done)
            found += ", " + std::to_string(progress.files_done) + " read";
        ui::text(list, context.fonts.regular, found, cx, 576.0f, 28.0f, palette.text_muted,
                 gfx::Align::center);
        return;
    }
    case BrowserState::empty:
    {
        if (context.songs && !context.songs->summary().unreadable_folder.empty())
        {
            const auto &path = context.songs->summary().unreadable_folder;
            ui::text(list, context.fonts.display, "Song folder could not be read", cx, 500.0f,
                     44.0f, palette.text, gfx::Align::center);
            ui::text(list, context.fonts.regular,
                     context.fonts.regular.font ? context.fonts.regular.font->fit(
                                                      path, 28.0f, 2 * (cx - karaoke::kMarginX))
                                                : path,
                     cx, 560.0f, 28.0f, palette.text_muted, gfx::Align::center);
            return;
        }
        const std::string folder = (context.songs && !context.songs->song_folder().empty())
                                       ? folders::format_display_path(context.songs->song_folder())
                                       : std::string("/data/GoldenNote/songs");
        const std::string hint = "Put UltraStar song folders in " + folder;
        ui::text(list, context.fonts.display, "No songs yet", cx, 500.0f, 44.0f, palette.text,
                 gfx::Align::center);
        ui::text(list, context.fonts.regular,
                 context.fonts.regular.font
                     ? context.fonts.regular.font->fit(hint, 28.0f, 2 * (cx - karaoke::kMarginX))
                     : hint,
                 cx, 560.0f, 28.0f, palette.text_muted, gfx::Align::center);
        ui::text(list, context.fonts.regular, "then choose Rescan songs in Settings", cx, 602.0f,
                 28.0f, palette.text_muted, gfx::Align::center);
        return;
    }
    case BrowserState::no_matches:
        ui::text(list, context.fonts.display,
                 model_.query().favourites_only ? "No favourites match" : "No songs match", cx,
                 520.0f, 44.0f, palette.text, gfx::Align::center);
        ui::text(list, context.fonts.regular,
                 model_.query().favourites_only ? "Select a heart on a song, or clear your filters"
                                                : "Try another search or clear your filters",
                 cx, 576.0f, 28.0f, palette.text_muted, gfx::Align::center);
        return;
    case BrowserState::songs:
    default:
        break;
    }
    list.push_clip({0.0f, karaoke::kGridClipTop, gfx::kVirtualWidth,
                    karaoke::kGridClipBottom - karaoke::kGridClipTop});
    // The most focused tile is drawn last, so its glow and growth lie over the neighbours.
    int focused_position = -1;
    float focused_value = 0.01f;
    for (int position = first_visible_; position < end_visible_; ++position)
    {
        const ui::CoverTile &tile = tiles_[static_cast<std::size_t>(position % kTilePool)];
        if (tile.focus() > focused_value)
        {
            focused_value = tile.focus();
            focused_position = position;
        }
    }
    const auto draw_tile = [&](int position)
    {
        const std::size_t slot = static_cast<std::size_t>(position % kTilePool);
        if (slot_position_[slot] != position)
            return; // not laid out yet (the first frame after a change)
        const ui::CoverTile &tile = tiles_[slot];
        const gfx::Rect &r = tile.bounds();
        if (r.y + r.h < karaoke::kGridClipTop - 40.0f || r.y > karaoke::kGridClipBottom + 40.0f)
            return; // off screen: no texture request either
        const ::karaoke::SongInfo &song = model_.song_at(static_cast<std::size_t>(position));
        // Asked for every frame it is drawn: the cache may have dropped it.
        const std::uint32_t texture =
            context.load_covers ? context.thumbs.texture(cover_url(song.video_id)) : 0;
        std::string tag = song.languages.empty() ? std::string() : language_tag(song.languages[0]);
        if (song.duet)
            tag += tag.empty() ? "DUET" : " \u00b7 DUET";
        tile.draw(canvas, {song.title, song.artist, tag, texture, kHqDefaultUv});
        int id = 1000 + 2 * position;
        auto clipped = [&](gfx::Rect box, int key, Action a)
        {
            float bottom = std::min(box.y + box.h, karaoke::kGridClipBottom);
            box.y = std::max(box.y, karaoke::kGridClipTop);
            box.h = bottom - box.y;
            if (box.h > 0)
                targets.add(box, key, a);
        };
        clipped(r, id, Action::confirm);
        clipped(heart(list, r, context.songs && context.songs->favourites().count(song.id),
                      hover_ == id + 1),
                id + 1, Action::r3);
        if (flash_ > 0 && position == model_.grid().focus())
        {
            gfx::Rect cover{r.x, r.y, r.w, r.w * 9 / 16};
            list.bordered_rect(cover.inset(-12 * (1 - flash_ / .55f)), 24,
                               palette.gold.with_alpha(0), 5,
                               palette.gold.with_alpha(flash_ * 1.8f));
        }
    };
    for (int position = first_visible_; position < end_visible_; ++position)
    {
        if (position != focused_position)
            draw_tile(position);
    }
    if (focused_position >= 0)
        draw_tile(focused_position);
    // Soften the bottom cut when scrolling so no tile edge appears sliced abruptly.
    if (std::abs(scroll_.value - scroll_.target) > 0.5f)
    {
        const gfx::Color bottom = palette.background_bottom;
        list.gradient_rect({0.0f, karaoke::kGridClipBottom - 36.0f, gfx::kVirtualWidth, 36.0f},
                           0.0f, bottom.with_alpha(0.0f), bottom.with_alpha(0.92f));
    }
    list.pop_clip();
    if (model_.shown() > 8)
    {
        gfx::Rect track{1852, karaoke::kGridTop, 16, 672};
        targets.add({track.x - 12, track.y, 40, track.h}, 11, Action::count, true);
        list.rounded_rect(track, 8, palette.panel_solid);
        float h = std::max(48.f, track.h * 8 / model_.shown());
        list.rounded_rect({track.x,
                           track.y + (track.h - h) * model_.grid().focus() / (model_.shown() - 1),
                           track.w, h},
                          8, hover_ == 11 ? palette.gold : palette.accent2);
    }
}

void SongBrowserScreen::draw_status(ui::Canvas &canvas, const Context &context) const
{
    // A quiet line in the hints' row: a rescan in progress, files the scan skipped.
    const SongLibrary *songs = context.songs;
    if (songs == nullptr)
        return;
    std::string line;
    if (context.youtube_wants_sign_in && !context.service.signed_in())
        line = "YouTube wants you to sign in \u2014 Settings > Sign in";
    const SongLibrary::Progress progress = songs->progress();
    if (progress.scanning && model_.total() > 0)
    {
        if (!line.empty())
            line += "      ";
        if (progress.syncing)
            line += progress.label();
        else
            line += progress.walk_done
                        ? "Updating songs\u2026 " + std::to_string(progress.files_done) + " of " +
                              std::to_string(progress.files_found)
                        : "Updating songs\u2026 " + std::to_string(progress.files_found) + " found";
    }
    if (!songs->summary().browser.empty())
    {
        if (!line.empty())
            line += "      ";
        line += songs->summary().browser;
    }
    if (line.empty())
        return;
    ui::HintLayout layout;
    layout.size = karaoke::kHintIconSize;
    layout.text_size = karaoke::kHintTextSize;
    layout.cy = karaoke::kHintCy;
    layout.item_gap = karaoke::kHintGap;
    layout.font = &context.fonts.regular;
    const float hints_w =
        ui::measure_hints(context.fonts, hints_.data(), static_cast<int>(hint_count_), layout);
    const float room = karaoke::kPageRight - hints_w - 40.0f - karaoke::kMarginX;
    if (room < 120)
        return;
    const std::string fitted =
        context.fonts.regular.font != nullptr
            ? context.fonts.regular.font->fit(line, karaoke::kStatusSize, room)
            : line;
    ui::text(canvas.list, context.fonts.regular, fitted, karaoke::kMarginX, karaoke::kStatusY,
             karaoke::kStatusSize, karaoke_palette().text_quiet);
}

void SongBrowserScreen::draw(const Context &context, Frame &frame) const
{
    ui::Canvas canvas{frame.scene, context.fonts, frame.glass_texture, clock_};
    const float opacity = context.preview.opacity();
    const auto &v = *context.song_video;
    if (opacity > 0 && v.texture && v.width > 0 && v.height > 0)
    {
        const float scale = std::max(1920.f / v.width, 1080.f / v.height);
        const float w = v.width * scale, h = v.height * scale;
        frame.scene.image(v.texture, {960 - w / 2, 540 - h / 2, w, h}, gfx::kFullUv,
                          gfx::Color::rgb(0xffffff));
        // AGC draws NV12 without tint or alpha. Fade through the stage colour.
        frame.scene.rounded_rect({0, 0, 1920, 1080}, 0,
                                 karaoke_palette().background_top.with_alpha(1.f - .33f * opacity));
        // Keep the small artist and navigation text legible over moving highlights.
        auto shade = karaoke_palette().background_top.with_alpha(.65f * opacity);
        auto clear = shade.with_alpha(0);
        frame.scene.gradient_rect({0, 0, 1920, 220}, 0, shade, clear);
        frame.scene.gradient_rect({0, 970, 1920, 110}, 0, clear, shade);
        for (int pos = first_visible_; pos < end_visible_; pos += kGridColumns)
        {
            float y = tile_rect(pos).y - scroll_.value + karaoke::kGridTileW * 9 / 16;
            frame.scene.gradient_rect({0, y - 34, 1920, 84}, 0, clear, shade);
            frame.scene.gradient_rect({0, y + 50, 1920, 96}, 0, shade, clear);
        }
    }
    // The grid is clipped below the bar, so scrolled-away rows never reach it.
    draw_grid(canvas, context);
    draw_bar(canvas, context);
    draw_status(canvas, context);
    const KaraokePalette &palette = karaoke_palette();

    if (filtering_)
        draw_filters(canvas);
    else if (zone_ == Zone::keyboard && !desktop_)
    {
        // The keyboard rises over a darkened lower half; the grid above it
        // keeps filtering as the player types.
        gfx::DrawList &list = canvas.list;
        const gfx::Rect board = keyboard_.bounds();
        list.gradient_rect(
            {0.0f, board.y - 160.0f, gfx::kVirtualWidth, gfx::kVirtualHeight - board.y + 160.0f},
            0.0f, palette.background_top.with_alpha(0.0f),
            palette.background_top.with_alpha(0.92f));
        ui::neon_glow(list, board, karaoke_theme().radius_card, palette.accent2, 0.6f);
        keyboard_.draw(canvas);
        // A mouse movement switches to physical editing. A click on the disappearing
        // board must not open the song behind it.
        targets.add(board, -5, Action::count);
    }
}

std::span<const TourStep> SongBrowserScreen::tour() const
{
    if (model_.total() == 0)
        return kStillTour;
    return kTour;
}

std::unique_ptr<Screen> make_song_browser_screen(Context &context)
{
    return std::make_unique<SongBrowserScreen>(context);
}

} // namespace hui::app
