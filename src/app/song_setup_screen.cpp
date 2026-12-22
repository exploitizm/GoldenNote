// GoldenNote - Song setup.
// Copyright (C) 2026 GoldenNote contributors
// SPDX-License-Identifier: GPL-3.0-or-later

#include "app/screens.hpp"
#include "yt/service.hpp"
#include "app/karaoke_layout.hpp"
#include "app/mic_cards.hpp"
#include "app/modifier_hud.hpp"
#include "app/modifier_schedule.hpp"
#include "app/song_browser_model.hpp"
#include "app/favourite.hpp"
#include "app/song_library.hpp"
#include "app/song_setup_model.hpp"
#include "app/song_video.hpp"
#include "app/theme.hpp"
#include "app/thumbs.hpp"
#include "karaoke/chart.hpp"
#include "online/client.hpp"
#include "ui/components/cover_tile.hpp"
#include <algorithm>
#include <ctime>

namespace hui::app
{
namespace
{
using gfx::Align;
using gfx::Rect;
constexpr int start = SongSetupModel::slots + 1;
constexpr int challenges_btn = SongSetupModel::slots + 2;
constexpr float rightX = 884, width = 940;
// The second row of singers stands where one row leaves room for the notes.
constexpr Rect wideNote{rightX, 650, width, 152}, sideNote{96, 908, 712, 94};

class SongSetupScreen final : public Screen
{
    Context &c;
    SongSetupModel model;
    ui::CoverTile cover;
    bool hover_heart = false;
    int focus = start;
    bool starting = false;
    bool to_challenges = false;
    std::vector<mods::MysteryClue> mystery_clues;
    bool mystery_hidden() const
    {
        return !online_preparing() && c.modifiers.has(mods::ModifierId::mystery) &&
               !c.mystery_revealed;
    }
    void pick_local_mystery(bool is_reroll)
    {
        if (!c.songs)
            return;
        auto lib = c.songs->library();
        if (!lib || lib->songs().empty())
            return;
        if (is_reroll && !c.mystery_song_id.empty())
            c.mystery_excluded.push_back(c.mystery_song_id);
        std::vector<std::string> queue_ids;
        for (const auto &e : c.party.state.queue)
            if (!e.pending)
                queue_ids.push_back(e.song);
        ++c.mystery_roll;
        const std::uint64_t seed = mods::derive_seed(
            c.modifiers, c.song_id, c.mystery_roll ^ std::uint64_t(std::time(nullptr)));
        const auto *picked = mods::pick_mystery_song(
            *lib, c.songs->favourites(), c.modifiers.mystery, seed, c.mystery_excluded, queue_ids);
        if (!picked)
            return;
        c.song_id = picked->id;
        c.mystery_song_id = picked->id;
        c.mystery_revealed = false;
        mystery_clues = mods::build_mystery_clues(*picked);
        if (c.song_video)
            c.preview.stop(*c.song_video);
        c.service.cancel_prepare();
        library.reset();
        refresh();
    }
    bool online_video_opened = false;
    bool online_video_ready = false;
    VideoFailure online_video_failure = VideoFailure::none;
    VideoFailure offline_prepare_failure = VideoFailure::none;
    int failure_choice = 0; // 0: Try again, 1: Sit this one out
    bool online_confirmed = false;
    bool online_sent_ready = false;
    std::vector<online::SingerChoice> online_sent; // what `ready` said
    std::string online_shown;                      // online_proposal() on this screen
    std::uint64_t last_ready_rejected_rev = 0;
    unsigned places = 0;                    // VoiceInput::changes() when last looked at
    std::array<int, kMaxSingers> sources{}; // and who sang with what
    std::string controls;
    std::array<ui::Hint, 8> hint_items{};
    std::size_t hint_count = 0;
    // Four places as soon as somebody sings as Singer 3 or 4, also while their phone is away.
    bool two_rows() const
    {
        for (size_t i = 2; i < model.slots; ++i)
            if (c.voice->source(i) != audio::VoiceInput::none ||
                c.mics.singer[i] != ui::MicState::none)
                return true;
        // Somebody who sings in the room can be turned off, also when their phone is gone.
        if (!online_preparing())
            return false;
        const auto roster = online_roster();
        return std::any_of(roster.begin() + 2, roster.end(), [](bool there) { return there; });
    }
    // Reading order: Challenges (offline), difficulty, the singers that show, Start.
    int step(int from, int by) const
    {
        const int last = two_rows() ? int(model.slots) : 2;
        if (from == challenges_btn)
            return by > 0 ? 0 : challenges_btn;
        if (from == 0 && by < 0 && !online_preparing())
            return challenges_btn;
        if (from == start)
            return by < 0 ? last : start;
        return from == last && by > 0 ? start : std::max(0, from + by);
    }
    // A phone, or a microphone the player chose on a computer: each has a delay of its own.
    bool asks(int source) const
    {
        return (source >= 0 || c.voice->named(source)) && !c.voice->calibrated(source) &&
               !c.voice->offered(source);
    }
    // Before its first song: offers once to calibrate it, and blocks nothing.
    int uncalibrated() const
    {
        for (int i = 0; i < int(SongSetupModel::slots); ++i)
            if (const int source = c.voice->source(i); asks(source))
                return source;
        return audio::VoiceInput::none;
    }
    // With several microphones Cross gives the singer another one.
    bool several() const
    {
        return c.voice->phones().phones[0].used || c.voice->local_count() > 1 ||
               c.voice->chosen(audio::VoiceInput::controller);
    }
    bool online_preparing() const
    {
        if (!c.online || !c.online->in_room() || !c.online->has_room() ||
            c.online->room().phase != online::RoomPhase::preparing ||
            !c.online->room().round.has_value())
            return false;
        const auto *me = c.online->my_console();
        return me != nullptr && me->state != online::ConsoleState::idle;
    }
    // Our singers as the room knows them. They stay the same while a song is prepared.
    SongSetupModel::Roster online_roster() const
    {
        SongSetupModel::Roster roster{};
        if (const auto *me = c.online->my_console())
            for (const auto &s : me->singers)
                if (s.place >= 1 && s.place <= int(roster.size()))
                    roster[size_t(s.place - 1)] = true;
        return roster;
    }
    // Which song is prepared, in which room. Empty: none.
    std::string online_proposal() const
    {
        return online_preparing()
                   ? c.online->room_code() + std::to_string(c.online->room().round->round)
                   : std::string();
    }
    bool host_can_start_early() const
    {
        if (!online_preparing())
            return false;
        return online::host_can_start_early(c.online->room(), c.online->my_seat(),
                                            c.online->has_clock_offset(),
                                            c.online->clock_offset_ms(), online::steady_now_ms());
    }
    // Square turns a singer off where Cross changes the microphone, and starts early elsewhere.
    bool square_toggles() const
    {
        return focus > 0 && focus < start && several() && model.can_toggle(size_t(focus - 1));
    }
    std::vector<online::SingerChoice> online_choices() const
    {
        std::vector<online::SingerChoice> out;
        for (std::size_t i = 0; i < model.slots; ++i)
            if (const auto &part = model.parts()[i]; part.on)
                out.push_back({int(i) + 1, int(part.track) + 1, int(part.difficulty)});
        return out;
    }
    void open_online_video()
    {
        if (online_video_opened || !c.song_video || !c.songs)
            return;
        auto *info = song();
        if (!info || info->video_id.empty())
            return;
        double start_seek = 0.0;
        std::string bytes;
        if (c.songs->read_chart(info->id, bytes))
        {
            auto chart = ::karaoke::parse_chart(bytes);
            if (!chart.has_fatal())
                start_seek = std::max(0.0, chart.start_s.value_or(0.0) + chart.videogap_s);
        }
        online_video_opened = true;
        online_video_ready = false;
        online_video_failure = VideoFailure::none;
        failure_choice = 0;
        c.song_video->open(info->video_id, start_seek);
        c.song_video->pause(true);
    }
    void send_online_ready_if_possible()
    {
        if (!online_preparing() || !online_confirmed || !online_video_ready)
            return;
        c.parts = model.parts();
        online_sent = online_choices();
        c.online->send_ready(c.online->room().round->round, online_sent);
        online_sent_ready = true;
    }
    // Whatever changed it: a button here, or a phone that got another singer.
    void keep_online_ready_current()
    {
        if (online_sent_ready && online_preparing() && online_sent != online_choices())
            send_online_ready_if_possible();
    }
    void add_singer_controls(int i, const std::string &confirm, ui::Button ok_btn)
    {
        const auto &part = model.parts()[size_t(i)];
        if (several())
        {
            controls += confirm + ": change mic      ";
            hint_items[hint_count++] = {ok_btn, "Change mic"};
        }
        if (model.can_toggle(size_t(i)))
        {
            controls += (several() ? ui::button_name(ui::Button::square) : confirm) +
                        (part.on ? ": turn off      " : ": turn on      ");
            hint_items[hint_count++] = {several() ? ui::Button::square : ok_btn,
                                        part.on ? "Turn off" : "Turn on"};
        }
        if (model.duet() && part.on)
        {
            controls += "Left / Right: change part      ";
            hint_items[hint_count++] = {ui::Button::dpad, "Part"};
        }
    }
    void update_hint(bool has_song)
    {
        controls.clear();
        hint_count = 0;
        const std::string confirm = karaoke::confirm_name(c.settings);
        const std::string back = karaoke::back_name(c.settings);
        const ui::Button ok_btn = karaoke::confirm_button(c.settings);
        const ui::Button back_btn = karaoke::back_button(c.settings);
        if (online_preparing())
        {
            controls = "Up / Down: move      ";
            if (focus == start)
            {
                if (online_video_failure == VideoFailure::login_required)
                {
                    controls += confirm + ": sign in      ";
                    hint_items[hint_count++] = {ok_btn, "Sign in"};
                }
                else if (online_video_failure != VideoFailure::none)
                {
                    controls += "Left / Right: choose      " + confirm + ": select      ";
                    hint_items[hint_count++] = {ui::Button::dpad, "Choose"};
                    hint_items[hint_count++] = {ok_btn,
                                                failure_choice == 0 ? "Try again" : "Sit out"};
                }
                else
                {
                    controls +=
                        confirm + (online_sent_ready ? ": ready      " : ": confirm ready      ");
                    hint_items[hint_count++] = {ok_btn,
                                                online_sent_ready ? "Ready" : "Confirm ready"};
                }
            }
            else if (focus == 0)
            {
                controls += "Left / Right: change difficulty      ";
                hint_items[hint_count++] = {ui::Button::dpad, "Difficulty"};
            }
            else
                add_singer_controls(focus - 1, confirm, ok_btn);
            if (host_can_start_early() && !square_toggles())
            {
                controls += std::string(ui::button_name(ui::Button::square)) +
                            ": start without waiting      ";
                hint_items[hint_count++] = {ui::Button::square, "Start now"};
            }
            if (has_song)
                hint_items[hint_count++] = {ui::Button::favourite, "Favourite"};
            controls += back + (c.online->is_host() ? ": cancel song" : ": room");
            hint_items[hint_count++] = {back_btn, c.online->is_host() ? "Cancel song" : "Room"};
            return;
        }
        if (has_song)
        {
            controls = "Up / Down: move      ";
            if (focus == start)
            {
                // The same word as the button.
                const bool sign_in = offline_prepare_failure == VideoFailure::login_required;
                const bool again = !sign_in && offline_prepare_failure != VideoFailure::none;
                controls += confirm + (sign_in ? ": sign in      "
                                       : again ? ": try again      "
                                               : ": start      ");
                hint_items[hint_count++] = {ok_btn, sign_in ? "Sign in"
                                                    : again ? "Try again"
                                                            : "Start"};
            }
            else if (focus == challenges_btn)
            {
                controls += confirm + ": open challenges      ";
                hint_items[hint_count++] = {ok_btn, "Challenges"};
            }
            else if (focus == 0)
            {
                controls += "Left / Right: change difficulty      ";
                hint_items[hint_count++] = {ui::Button::dpad, "Difficulty"};
            }
            else
                add_singer_controls(focus - 1, confirm, ok_btn);
        }
        controls += std::string(ui::button_name(ui::Button::l1)) + ": challenges      ";
        controls += std::string(ui::button_name(ui::Button::triangle)) + ": microphones      ";
        controls += back + ": back to songs";
        if (has_song)
            hint_items[hint_count++] = {ui::Button::favourite, "Favourite"};
        hint_items[hint_count++] = {ui::Button::l1, "Challenges"};
        hint_items[hint_count++] = {ui::Button::triangle, "Microphones"};
        hint_items[hint_count++] = {back_btn, "Back"};
    }
    std::array<tween::Spring, challenges_btn + 1> motion;
    std::shared_ptr<const ::karaoke::Library> library;
    const ::karaoke::SongInfo *song() const
    {
        return c.songs ? c.songs->library()->find(c.song_id) : nullptr;
    }
    void refresh()
    {
        auto previous = library;
        library = c.songs ? c.songs->library() : nullptr;
        if (auto *info = song())
        {
            // A completed scan often just replaces the startup cache.
            const auto *old = previous ? previous->find(c.song_id) : nullptr;
            if (!old || old->duet != info->duet || old->singers != info->singers)
            {
                auto *lead = online_preparing() ? nullptr : c.party.state.player(c.party.local[0]);
                model.begin(*info,
                            lead ? ::karaoke::Difficulty(lead->level) : c.settings.difficulty,
                            c.mics);
            }
        }
    }
    void go(int index)
    {
        c.nav.go_to = true;
        c.nav.screen_index = index;
    }

  public:
    explicit SongSetupScreen(Context &context) : c(context)
    {
        cover.style.theme = karaoke_theme();
        cover.style.title_size = 52;
        cover.style.artist_size = 36;
        cover.style.initials_size = 160;
        cover.style.tag_size = 28;
        cover.style.text_gap = 30;
        cover.set_bounds({96, 212, 712, ui::CoverTile::height_for(712, cover.style)});
    }
    const char *id() const override
    {
        return "setup";
    }
    const char *title() const override
    {
        return "Song setup";
    }
    const char *hint() const override
    {
        return controls.c_str();
    }
    std::span<const ui::Hint> hints() const override
    {
        return {hint_items.data(), hint_count};
    }
    void enter() override
    {
        const bool from_challenges = to_challenges;
        to_challenges = false;
        starting = false;
        online_video_opened = false;
        online_video_ready = false;
        online_video_failure = VideoFailure::none;
        offline_prepare_failure = VideoFailure::none;
        failure_choice = 0;
        online_confirmed = false;
        online_sent_ready = false;
        online_sent.clear();
        const std::string proposal = online_proposal();
        if (proposal.empty())
        {
            model.set_roster(std::nullopt);
        }
        else
        {
            const auto roster = online_roster();
            model.set_roster(roster);
            // Sitting out is for one song. Coming back to the same one keeps it.
            for (std::size_t i = 0; i < model.slots && proposal != online_shown; ++i)
                if (roster[i])
                    model.enable(i);
        }
        online_shown = proposal;
        if (!from_challenges && proposal.empty() && c.party.local[0])
            library.reset();
        last_ready_rejected_rev = c.online ? c.online->ready_rejected_revision() : 0;
        c.online_video_preloaded = false;
        if (!from_challenges)
            focus = start;
        for (int i = 0; i <= challenges_btn; ++i)
            motion[i].snap(i == focus ? 1.f : 0.f);
        refresh();
        if (!online_preparing() && c.modifiers.has(mods::ModifierId::mystery))
        {
            if (c.song_video)
                c.preview.stop(*c.song_video);
            c.service.cancel_prepare();
            if (c.mystery_revealed || c.mystery_song_id.empty() || c.mystery_song_id != c.song_id)
            {
                c.mystery_excluded.clear();
                c.mystery_rerolls_left = c.modifiers.mystery.rerolls;
                pick_local_mystery(false);
            }
            else if (auto *info = song())
            {
                mystery_clues = mods::build_mystery_clues(*info);
            }
        }
        else if (!online_preparing())
        {
            c.mystery_revealed = true;
            c.mystery_song_id.clear();
            mystery_clues.clear();
        }
        if (online_preparing())
        {
            open_online_video();
        }
        else if (!from_challenges && !c.modifiers.has(mods::ModifierId::mystery))
        {
            if (auto *info = song(); info && !info->video_id.empty())
                c.service.prepare_video(info->video_id);
        }
        update_hint(song() != nullptr);
    }
    void leave() override
    {
        if (to_challenges)
            return;
        // They were on the screen together, and one calibration measures them all.
        for (int source;
             !model.sing_along() && (source = uncalibrated()) != audio::VoiceInput::none;)
            c.voice->set_offered(source);
        const bool entering_online_sing = c.online && c.online->in_room() && c.online->has_room() &&
                                          c.online->room().phase == online::RoomPhase::singing &&
                                          online_video_ready;
        if (entering_online_sing)
        {
            c.online_video_preloaded = true;
        }
        else
        {
            c.online_video_preloaded = false;
            if (online_video_opened && c.song_video)
                c.song_video->close();
        }
        online_video_opened = false;
        if (!starting && !entering_online_sing)
            c.service.cancel_prepare();
        library.reset();
    }
    void update(const InputFrame &in, float dt, ui::Feedback &feedback) override
    {
        const bool is_online = online_preparing();
        if (is_online && online_proposal() != online_shown)
        {
            // Another song took the place of this one between two frames, or the room prepares one
            // while somebody was here for a song of their own.
            leave();
            enter();
        }
        if (is_online && c.online->ready_rejected_revision() != last_ready_rejected_rev)
        {
            // Fault #1: server refused `ready` (`singers`/`not_ready`/`phase`): revert Ready state.
            last_ready_rejected_rev = c.online->ready_rejected_revision();
            online_sent_ready = false;
            online_confirmed = false;
        }
        if (is_online && c.song_video)
        {
            if (!online_video_opened)
                open_online_video();
            if (online_video_opened)
            {
                c.song_video->update();
                if (c.song_video->state == Playback::ready && !online_video_ready)
                {
                    online_video_ready = true;
                    online_video_failure = VideoFailure::none;
                    c.youtube_wants_sign_in = false;
                    c.song_video->pause(true);
                    send_online_ready_if_possible();
                }
                else if (c.song_video->state == Playback::failed &&
                         online_video_failure == VideoFailure::none)
                {
                    online_video_failure =
                        classify_video_failure(c.song_video->detail, c.service.signed_in());
                    failure_choice = 0;
                    c.youtube_wants_sign_in = online_video_failure == VideoFailure::login_required;
                }
            }
        }
        else if (!is_online)
        {
            offline_prepare_failure =
                classify_video_failure(c.service.prepare_error(), c.service.signed_in());
            if (offline_prepare_failure != VideoFailure::none)
                c.youtube_wants_sign_in = offline_prepare_failure == VideoFailure::login_required;
        }
        if (in.pointer.moved || in.pointer.click || in.nav != Direction::none)
            hover_heart = in.target == 30;
        if (!is_online && in.is_pressed(Action::page_prev) && song())
        {
            to_challenges = true;
            c.challenges_return = int(kSongSetupScreen);
            feedback.play(audio::Cue::select);
            go(kChallengesScreen);
            return;
        }
        if (!is_online && in.is_pressed(Action::page_next) && song())
        {
            c.party.page = party::Page::setup;
            go(kPartyScreen);
            return;
        }
        if (mystery_hidden() && c.modifiers.mystery.reveal == int(mods::MysteryReveal::gamble) &&
            c.mystery_rerolls_left > 0 &&
            ((in.pointer.click && in.target == 42) ||
             (in.is_pressed(Action::west) && !square_toggles())))
        {
            --c.mystery_rerolls_left;
            pick_local_mystery(true);
            feedback.play(audio::Cue::select);
            return;
        }
        if (in.is_pressed(Action::r3) && song() && !mystery_hidden())
        {
            if (toggle_heart(c, song()->id))
                feedback.play(audio::Cue::toggle);
            return;
        }
        if (in.target >= 0 && in.target <= challenges_btn)
            focus = in.target;
        if (in.target == 20 || in.target == 21)
        {
            focus = start;
            failure_choice = in.target - 20;
        }
        if (in.target >= 10 && in.target < 13)
        {
            focus = 0;
            if (in.pointer.click && model.adjust(in.target - 10 - int(model.difficulty())))
            {
                c.settings.difficulty = model.difficulty();
                c.settings_changed = true;
                feedback.play(audio::Cue::slider);
            }
        }
        if (in.is_pressed(Action::north))
        {
            c.mics_return = kSongSetupScreen;
            go(kMicrophonesScreen);
            return;
        }
        if (in.is_pressed(Action::back))
        {
            if (is_online)
            {
                if (c.online->is_host())
                    c.online->send_cancel(c.online->room().round->round);
                go(kOnlineScreen);
            }
            else
            {
                go(kSongBrowserScreen);
            }
            feedback.play(audio::Cue::back);
            return;
        }
        if (is_online && host_can_start_early() && !square_toggles() && in.is_pressed(Action::west))
        {
            c.online->send_start(c.online->room().round->round);
            feedback.play(audio::Cue::select);
            return;
        }
        if (c.songs && library != c.songs->library())
            refresh();
        if (!song())
        {
            update_hint(false);
            return;
        }
        if (places != c.voice->changes())
        {
            // Somebody gave this singer a microphone, so the singer sings.
            places = c.voice->changes();
            for (size_t i = 0; i < model.slots; ++i)
                if (const int source = c.voice->source(i); source != sources[i])
                {
                    sources[i] = source;
                    if (source != audio::VoiceInput::none)
                        model.enable(i);
                }
        }
        model.sync(c.mics);
        keep_online_ready_current();
        if (focus != start && focus != challenges_btn && focus > 2 && !two_rows())
            focus = 2;
        bool changed = false;
        auto cue = audio::Cue::focus;
        if (in.nav == Direction::up || in.nav == Direction::down)
        {
            const int next = step(focus, in.nav == Direction::up ? -1 : 1);
            changed = next != focus;
            focus = next;
        }
        else if (in.nav == Direction::left || in.nav == Direction::right)
        {
            if (focus == 0)
            {
                changed = model.adjust(in.nav == Direction::left ? -1 : 1);
                if (changed)
                {
                    c.settings.difficulty = model.difficulty();
                    c.settings_changed = true;
                }
            }
            else if (focus == start && is_online && online_video_failure != VideoFailure::none &&
                     online_video_failure != VideoFailure::login_required)
            {
                const int next = in.nav == Direction::left ? 0 : 1;
                changed = next != failure_choice;
                failure_choice = next;
            }
            else if (focus != start)
                changed = model.change_part(focus - 1);
        }
        else if (in.is_pressed(Action::confirm))
        {
            cue = audio::Cue::select;
            if (focus == start)
            {
                if (is_online)
                {
                    if (online_video_failure == VideoFailure::login_required)
                    {
                        c.nav.start_login = true;
                        changed = true;
                    }
                    else if (online_video_failure != VideoFailure::none)
                    {
                        if (failure_choice == 0)
                        {
                            if (c.song_video)
                                c.song_video->close();
                            online_video_opened = false;
                            online_video_failure = VideoFailure::none;
                            open_online_video();
                        }
                        else
                        {
                            c.online_sat_out_round = c.online->room().round->round;
                            c.online->send_have(c.online_sat_out_round, false);
                            go(kOnlineScreen);
                        }
                        changed = true;
                    }
                    else
                    {
                        online_confirmed = true;
                        send_online_ready_if_possible();
                        changed = true;
                    }
                }
                else if (offline_prepare_failure == VideoFailure::login_required)
                {
                    c.nav.start_login = true;
                    changed = true;
                }
                else
                {
                    starting = true;
                    c.parts = model.parts();
                    go(kKaraokeScreen);
                    changed = true;
                }
            }
            else if (focus == challenges_btn && !is_online)
            {
                to_challenges = true;
                c.challenges_return = int(kSongSetupScreen);
                go(kChallengesScreen);
                changed = true;
            }
            else if (focus != 0)
            {
                if (several())
                {
                    c.voice->cycle(focus - 1);
                    changed = true;
                }
                else
                    changed = model.toggle(focus - 1);
            }
        }
        else if (in.is_pressed(Action::west) && focus > 0 && focus < start && several())
        {
            cue = audio::Cue::select;
            changed = model.toggle(focus - 1);
        }
        else
        {
            animate(dt);
            return;
        }
        keep_online_ready_current();
        if (changed)
            feedback.play(cue);
        else if (!in.nav_repeat)
        {
            feedback.play(audio::Cue::error);
            feedback.rumble(.28f, .07f);
        }
        animate(dt);
    }
    void animate(float dt)
    {
        update_hint(true);
        for (int i = 0; i <= challenges_btn; ++i)
        {
            auto &m = motion[i];
            m.target = i == focus ? 1.f : 0.f;
            if (c.settings.reduced_motion)
                m.snap(m.target);
            else
                m.update(dt, 12);
        }
    }
    static void draw_note_plate(gfx::DrawList &list, const Rect &r)
    {
        const auto &p = karaoke_palette();
        list.rounded_rect(r, 28, p.panel);
        ui::neon_outline(list, r, 28, p.gold, .65f);
    }
    // Under the cover, because four singers fill the other side.
    void draw_side_note(gfx::DrawList &list) const
    {
        const auto &p = karaoke_palette();
        const auto line = [&](const std::string &s, float y, gfx::Color ink) {
            ui::text(list, c.fonts.semibold, s, sideNote.cx(), sideNote.y + y, 29, ink,
                     Align::center);
        };
        if (model.sing_along())
        {
            line("Sing along without scoring", 57, p.gold);
            return;
        }
        int count = 0;
        bool phones_only = true;
        for (size_t i = 0; i < model.slots; ++i)
            if (const int source = c.voice->source(i); asks(source))
            {
                ++count;
                phones_only &= source >= 0;
            }
        if (!count)
            return;
        draw_note_plate(list, sideNote);
        line(count == 1 ? mics::label(c.fonts.semibold, *c.voice, uncalibrated(), 29, 350) +
                              " isn't calibrated yet."
                        : std::to_string(count) + (phones_only ? " phones" : " microphones") +
                              " aren't calibrated yet.",
             40, p.text);
        line(std::string("For fair points: ") + ui::button_name(ui::Button::triangle) +
                 ", then Calibrate all.",
             76, p.gold);
    }
    void draw(const Context &context, Frame &frame) const override
    {
        auto &list = frame.scene;
        auto &f = context.fonts;
        auto &p = karaoke_palette();
        auto *info = song();
        ui::text(list, f.display, title(), 96, 130, 62, p.text);
        if (!info)
        {
            ui::text(list, f.display, "This song is no longer in the library.", 960, 540, 46,
                     p.text, Align::center);
            return;
        }
        if (!online_preparing())
        {
            const int active_n = c.modifiers.active_count();
            const std::string ch_label =
                std::string(ui::button_name(ui::Button::l1)) + "   Challenges" +
                (active_n > 0 ? " (" + std::to_string(active_n) + ")" : "");
            draw_menu_button(list, f, targets.add({884, 68, 436, 76}, challenges_btn), ch_label,
                             focus == challenges_btn ? motion[challenges_btn].value : 0.0f, 30);
            if (active_n > 0)
                mods::hud::draw_badge_strip(list, f, c.modifiers, rightX + width * 0.5f, 158.0f,
                                            width, c.settings.reduced_motion);
            auto label = std::string(ui::button_name(ui::Button::r1)) + "   Profiles" +
                         (c.party.state.live ? "  /  Queue" : "");
            draw_menu_button(list, f, targets.add({1340, 68, 484, 76}, 40, Action::page_next),
                             label, 0, 30);
        }
        ui::Canvas canvas{list, f, frame.glass_texture, 0};
        const bool hide_mystery = mystery_hidden();
        if (hide_mystery)
        {
            cover.draw(canvas,
                       {"Mystery Song", "???", "Hidden until reveal", 0, {0, .125f, 1, .75f}});
            const float clue_x = 96.0f;
            float clue_y = 836.0f;
            const int show_clues = std::min<int>(int(mystery_clues.size()), 3);
            for (int ci = 0; ci < show_clues; ++ci)
            {
                const std::string line = mystery_clues[std::size_t(ci)].label + ": " +
                                         mystery_clues[std::size_t(ci)].value;
                ui::text(list, f.semibold,
                         f.semibold.font ? f.semibold.font->fit(line, 26, 712) : line, clue_x,
                         clue_y, 26, p.accent2);
                clue_y += 34.0f;
            }
            if (c.modifiers.mystery.reveal == int(mods::MysteryReveal::gamble) &&
                c.mystery_rerolls_left > 0)
            {
                const Rect reroll_r{96, 946, 360, 56};
                draw_menu_button(list, f, targets.add(reroll_r, 42, Action::west),
                                 "Reroll (" + std::to_string(c.mystery_rerolls_left) + " left)",
                                 0.0f, 26);
            }
        }
        else
        {
            auto texture =
                context.load_covers ? context.thumbs.texture(cover_url(info->video_id)) : 0;
            cover.draw(canvas, {info->title,
                                info->artist,
                                info->duet ? "Duet" : "",
                                texture,
                                {0, .125f, 1, .75f}});
            targets.add(heart(list, cover.bounds(),
                              context.songs && context.songs->favourites().count(info->id),
                              hover_heart),
                        30, Action::r3);
            int seconds = int(std::clamp(info->duration_s, 0., 9999999.));
            std::string details = std::to_string(seconds / 60) + (seconds % 60 < 10 ? ":0" : ":") +
                                  std::to_string(seconds % 60);
            if (info->year)
                details += "    /    " + std::to_string(*info->year);
            for (auto &language : info->languages)
                details += "    /    " + language;
            if (f.semibold.font)
                ui::text(list, f.semibold, f.semibold.font->fit(details, 30, 712), 96, 850, 30,
                         p.accent2);

            // Online, the card with the other consoles takes this place (it would show through).
            for (size_t i = 0; i < model.slots && f.semibold.font && !online_preparing(); ++i)
            {
                const auto &part = model.parts()[i];
                if (!part.on)
                    continue;
                if (auto best = c.high_scores.find(info->id, part))
                {
                    constexpr const char *levels[] = {"Easy", "Normal", "Hard"};
                    std::string line = std::string("Best on ") + levels[int(part.difficulty)] +
                                       ": " + score_text(best->score) + ", " +
                                       std::string(::karaoke::rating_word(best->score, {}));
                    if (model.duet())
                        line += "  /  " + std::string(model.name(i));
                    ui::text(list, f.semibold, f.semibold.font->fit(line, 30, 712), 96, 910, 30,
                             p.gold);
                }
                break;
            }
        }

        auto panel = [&](Rect r, int index, gfx::Color color, float radius)
        {
            if (index > 0)
                targets.add(r, index);
            float amount = motion[index].value;
            list.push_transform(1 + .018f * amount, r.cx(), r.cy(), 0, 0);
            ui::hard_shadow(list, r, radius, karaoke_theme(), amount);
            list.rounded_rect(r, radius,
                              index == start ? gfx::mix(p.panel_solid, p.accent, amount) : p.panel);
            ui::neon_outline(list, r, radius, color, .65f);
        };
        panel({rightX, 212, width, 172}, 0, p.accent2, 30);
        ui::text(list, f.display, "Difficulty", 920, 285, 40, p.text);
        constexpr const char *labels[] = {"Easy", "Normal", "Hard"};
        constexpr const char *help[] = {"Get close to the note for full points.",
                                        "Follow the melody. Small slips are fine.",
                                        "Aim for each note. Even small slips can cost points."};
        int selected = int(model.difficulty());
        for (int i = 0; i < 3; ++i)
        {
            Rect r{1200.f + i * 198, 234, 184, 72};
            targets.add(r, 10 + i, Action::count);
            if (i == selected)
                list.rounded_rect(r, 36, p.accent2);
            ui::text(list, f.semibold, labels[i], r.cx(), 282, 33,
                     i == selected ? p.background_top : p.text_muted, Align::center);
        }
        ui::text(list, f.regular, help[selected], 920, 352, 28, p.text);
        list.pop_transform();

        const bool full = two_rows();
        const bool is_online = online_preparing();
        const auto roster = is_online ? online_roster() : SongSetupModel::Roster{};
        for (size_t i = 0; i < (full ? model.slots : 2); ++i)
        {
            Rect r{rightX + float(i % 2) * 482, 426 + float(i / 2) * 206, 458, 188};
            auto color = singer_color(int(i) + 1);
            panel(r, int(i) + 1, color, 28);
            auto state = context.mics.singer[i];
            bool on = model.parts()[i].on;
            float x = r.x + 30;
            list.rounded_rect({x, r.y + 32, 20, 20}, 10, color);
            ui::text(list, f.display, "Singer " + std::to_string(i + 1), x + 36, r.y + 55, 36,
                     p.text);
            // Came while the song was already being prepared.
            const bool later = is_online && !roster[i] && state != ui::MicState::none;
            ui::text(list, f.semibold,
                     on      ? "On"
                     : later ? "Next song"
                             : "Off",
                     r.x + 426, r.y + 54, 32, on ? p.accent2 : p.text_muted, Align::right);
            // A real name is longer than "Controller": then the level goes below it.
            const int source = context.voice->source(i);
            const bool named = context.voice->named(source);
            ui::text(list, f.regular,
                     state == ui::MicState::connected
                         ? mics::label(f.regular, *context.voice, source, 28, named ? 396 : 160)
                     : source >= 0                      ? "Phone away"
                     : context.voice->unplugged(source) ? "Unplugged"
                     : state == ui::MicState::muted     ? "Muted  /  Unmute your mic"
                                                        : ui::mic_state_label(state),
                     x, r.y + 106, 28, state == ui::MicState::muted ? p.warning : p.text);
            if (state == ui::MicState::connected)
            {
                Rect bar = named ? Rect{x, r.y + 116, 396, 10} : Rect{x + 168, r.y + 89, 228, 14};
                const float radius = bar.h / 2;
                list.rounded_rect(bar, radius, p.background_top);
                bar.w *= std::clamp(context.mics.level[i], 0.f, 1.f);
                if (bar.w > 0)
                    list.rounded_rect(bar, std::min(radius, bar.w / 2), color);
            }
            if (several())
                targets.add({r.x + 310, r.y, 148, 70}, int(i) + 1, Action::west);
            if (model.duet())
                targets.add({r.x, r.y + 128, r.w, 60}, int(i) + 1, Action::right);
            if (model.duet() && f.semibold.font)
                ui::text(list, f.semibold, f.semibold.font->fit(model.name(i), 30, 396), x,
                         r.y + 158, 30, on ? p.text : p.text_muted);
            list.pop_transform();
        }
        const float center = rightX + width / 2;
        if (is_online)
        {
            // Room status card on the left below the cover details, showing other consoles.
            const auto &room = c.online->room();
            const Rect card{96, 852, 712, 152};
            list.rounded_rect(card, 22, p.panel);
            ui::neon_outline(list, card, 22, p.accent2, .55f);
            float ry = card.y + 36;
            int shown = 0;
            for (const auto &seat : room.consoles)
            {
                if (seat.seat == c.online->my_seat())
                    continue;
                if (shown >= 3)
                    break;
                std::string label;
                std::size_t singing = 0;
                for (const auto &singer : seat.singers)
                {
                    if (online::sits_out(room, seat, singer.place))
                        continue;
                    if (singing++ > 0)
                        label += ", ";
                    label += online::format_name(singer.name, singer.place);
                }
                if (label.empty())
                    label = "Console " + std::to_string(seat.seat);
                std::string st = "Loading";
                gfx::Color st_col = p.text_muted;
                if (!seat.online)
                {
                    st = "Away";
                    st_col = p.warning;
                }
                else if (seat.state == online::ConsoleState::ready)
                {
                    st = "Ready";
                    if (singing < seat.singers.size())
                        st += ", " + std::to_string(singing) + " of " +
                              std::to_string(seat.singers.size());
                    st_col = p.accent2;
                }
                else if (seat.state == online::ConsoleState::missing)
                {
                    st = "No song";
                    st_col = p.warning;
                }
                else if (seat.state == online::ConsoleState::have)
                {
                    st = "Choosing";
                    st_col = p.text;
                }
                if (f.semibold.font)
                    ui::text(list, f.semibold, f.semibold.font->fit(label, 25, 490), card.x + 24,
                             ry, 25, !seat.online ? p.text_muted : p.text);
                ui::text(list, f.semibold, st, card.x + card.w - 24, ry, 25, st_col, Align::right);
                ry += 44;
                ++shown;
            }
            if (shown == 0)
                ui::text(list, f.regular, "Waiting for others in room " + c.online->room_code(),
                         card.x + 24, card.y + 92, 26, p.text_muted);
        }
        else if (full)
            draw_side_note(list);
        else if (model.sing_along())
            ui::text(list, f.semibold, "Sing along without scoring", center, 796, 32, p.gold,
                     Align::center);
        else if (const int source = uncalibrated(); source != audio::VoiceInput::none)
        {
            draw_note_plate(list, wideNote);
            ui::text(list, f.semibold,
                     mics::label(f.semibold, *context.voice, source, 34, 320) +
                         " isn't calibrated yet. For fair points,",
                     center, wideNote.y + 62, 34, p.text, Align::center);
            ui::text(list, f.semibold,
                     std::string("press ") + ui::button_name(ui::Button::triangle) +
                         " and calibrate it. It takes 15 seconds.",
                     center, wideNote.y + 110, 34, p.gold, Align::center);
        }
        const VideoFailure shown_failure =
            is_online ? online_video_failure : offline_prepare_failure;
        if (shown_failure != VideoFailure::none)
        {
            ui::text(list, f.semibold, video_failure_text(shown_failure), center, 838, 28,
                     p.warning, Align::center);
        }
        else if (is_online && host_can_start_early())
        {
            ui::text(list, f.semibold,
                     std::string("Not everyone is ready — ") +
                         (square_toggles() ? "go to Ready, then " : "") +
                         ui::button_name(ui::Button::square) + ": start without them   " +
                         std::string(karaoke::back_name(c.settings)) + ": choose another",
                     center, 830, 26, p.gold, Align::center);
        }
        const bool two_failure_buttons = is_online && online_video_failure != VideoFailure::none &&
                                         online_video_failure != VideoFailure::login_required;
        if (two_failure_buttons)
        {
            const float half_w = (width - 24.0f) * 0.5f;
            draw_menu_button(list, f, targets.add({rightX, 860, half_w, 100}, 20), "Try again",
                             focus == start && failure_choice == 0 ? motion[start].value : 0.0f,
                             38.0f, !c.settings.reduced_motion);
            draw_menu_button(list, f, targets.add({rightX + half_w + 24.0f, 860, half_w, 100}, 21),
                             "Sit this one out",
                             focus == start && failure_choice == 1 ? motion[start].value : 0.0f,
                             38.0f, !c.settings.reduced_motion);
        }
        else
        {
            const char *btn_label = "Start";
            if (is_online)
            {
                if (online_video_failure == VideoFailure::login_required)
                    btn_label = "Sign in";
                else if (online_sent_ready)
                    btn_label = "Ready — waiting for room";
                else if (online_confirmed && !online_video_ready)
                    btn_label = "Loading video…";
                else
                    btn_label = "Ready";
            }
            else if (offline_prepare_failure == VideoFailure::login_required)
            {
                btn_label = "Sign in";
            }
            else if (offline_prepare_failure != VideoFailure::none)
            {
                btn_label = "Try again";
            }
            const float btn_y = shown_failure != VideoFailure::none ? 860.0f : 850.0f;
            const float btn_h = shown_failure != VideoFailure::none ? 100.0f : 110.0f;
            draw_menu_button(list, f, targets.add({rightX, btn_y, width, btn_h}, start), btn_label,
                             motion[start].value, is_online && online_sent_ready ? 38.0f : 48.0f,
                             !c.settings.reduced_motion);
        }
    }
};
} // namespace
std::unique_ptr<Screen> make_song_setup_screen(Context &context)
{
    return std::make_unique<SongSetupScreen>(context);
}
} // namespace hui::app
