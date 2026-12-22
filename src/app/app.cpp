// youtube-tv - The app implementation.
// Copyright (C) 2026 BlackBearReloaded
// SPDX-License-Identifier: GPL-3.0-or-later

#include "app/app.hpp"
#include "app/song_video.hpp"

#include "app/karaoke_layout.hpp"
#include "app/screens.hpp"
#include "app/song_library.hpp"
#include "app/theme.hpp"
#include "app/thumbs.hpp"
#include "app/tv_layout.hpp"
#include "core/save_file.hpp"
#include "core/version.hpp"
#include "gfx/render_backend.hpp"
#include "karaoke/chart.hpp"
#include "karaoke/file_system.hpp"
#include "online/client.hpp"
#include "online/names.hpp"
#include "online/protocol.hpp"
#include "online/storage.hpp"
#include "ui/components.hpp"
#include "yt/service.hpp"
#include "yt/image.hpp"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <iterator>

namespace hui::app
{
namespace
{

constexpr float kIntroSeconds = 1.4f;
constexpr float kOutroSeconds = 0.4f;
constexpr float kSaveDelay = 0.6f;
constexpr float kUpdateGrace = 2.0f; // staged: how long before the app closes
constexpr const char *kSettingsFile = "/settings.bin";
constexpr const char *kParamJson = "/app0/sce_sys/param.json";

// "12.4" for a byte count, so the download card reads in MB.
std::string megabytes(long long bytes)
{
    char text[32];
    std::snprintf(text, sizeof(text), "%.1f", static_cast<double>(bytes) / (1024.0 * 1024.0));
    return text;
}

// The first `count` non-empty lines of a release body, joined with newlines.
std::string first_lines(const std::string &text, int count)
{
    std::string out;
    std::size_t start = 0;
    int taken = 0;
    while (start < text.size() && taken < count)
    {
        std::size_t end = text.find('\n', start);
        if (end == std::string::npos)
            end = text.size();
        std::size_t stop = end;
        while (stop > start && (text[stop - 1] == '\r' || text[stop - 1] == ' '))
            --stop;
        if (stop > start)
        {
            if (!out.empty())
                out.push_back('\n');
            out.append(text, start, stop - start);
            ++taken;
        }
        start = end + 1;
    }
    return out;
}

// The screens in creation order, each beside the index the rest of the app knows it by.
struct ScreenEntry
{
    std::size_t index;
    std::unique_ptr<Screen> (*make)(Context &context);
};
constexpr ScreenEntry kScreens[] = {
    {kHomeScreen, make_karaoke_home_screen},
    {kSongBrowserScreen, make_song_browser_screen},
    {kSettingsScreen, make_settings_screen},
    {kLoginScreen, make_login_screen},
    {kKaraokeScreen, make_karaoke_screen},
    {kSongSetupScreen, make_song_setup_screen},
    {kResultsScreen, make_results_screen},
    {kCalibrationScreen, make_calibration_screen},
    {kJoinScreen, make_join_screen},
    {kMicrophonesScreen, make_microphones_screen},
    {kOnlineScreen, make_online_screen},
    {kPartyScreen, make_party_screen},
    {kGamesScreen, make_games_screen},
    {kChallengesScreen, make_challenges_screen},
    {kChampionshipScreen, make_championship_screen},
};

constexpr bool screens_in_order()
{
    for (std::size_t i = 0; i < std::size(kScreens); ++i)
    {
        if (kScreens[i].index != i)
            return false;
    }
    return true;
}
static_assert(std::size(kScreens) == kScreenCount, "a screen is missing from kScreens");
static_assert(screens_in_order(), "kScreens and the indices in app/screens.hpp disagree");

std::string download_body(const yt::update::Snapshot &snapshot)
{
    return "Version " + snapshot.latest_version + " - " + megabytes(snapshot.downloaded) + " / " +
           megabytes(snapshot.asset_size) + " MB";
}

} // namespace

App::App(const ui::Fonts &fonts, Settings settings, std::string data_root,
         gfx::TextureHost &textures, yt::Service &service, const std::string &assets)
    : fonts_(fonts), data_root_(std::move(data_root)), settings_(settings), service_(service),
      thumbs_(std::make_unique<ThumbCache>(textures, 72)),
      song_fs_(std::make_unique<::karaoke::PosixFileSystem>()),
      // Only configured here: nothing is read until start().
      songs_(std::make_unique<SongLibrary>(console_song_library_config(*song_fs_, data_root_))),
      online_(std::make_unique<online::OnlineClient>()),
      context_{fonts_, settings_, false, *thumbs_, textures, service_, toasts_, nav_}
{
    // Decode once while the renderer is live. Missing art falls back to text on plum.
    const auto load_art = [&](const char *file) -> std::uint32_t
    {
        std::string bytes, error;
        int w = 0, h = 0;
        std::vector<std::uint8_t> rgba;
        if (!save::read_file(assets + "/branding/" + file, &bytes) ||
            !yt::decode_image(bytes, &w, &h, &rgba, &error))
            return 0;
        return textures.create_texture(w, h, rgba.data());
    };
    context_.logo = load_art("logo.png");
    stage_ = load_art("stage.png");
    toasts_.style.theme = karaoke_theme();
    // Bottom centre, above the hint row: the song browser's bar fills the top.
    toasts_.style.anchor = ui::ToastAnchor::bottom_center;
    toasts_.style.margin = 76.0f;
    toasts_.style.max_visible = 3;

    // The auto-update card: one at a time, anchored away from the toasts, and
    // answerable with the controller (the stack takes the focus while it shows).
    updates_.style.theme = karaoke_theme();
    updates_.style.anchor = ui::ToastAnchor::bottom_right;
    updates_.style.width = 620.0f;
    updates_.style.max_visible = 1;
    updates_.style.body_lines = 4;
    updates_.set_bounds({0.0f, 0.0f, gfx::kVirtualWidth, gfx::kVirtualHeight});
    updates_.on_action = [this](int id, int action) { on_update_action(id, action); };

    context_.data_root = data_root_;
    context_.phone_config.companion = context_.party.channel;
    context_.songs = songs_.get();
    context_.bleed = &bleed_;
    context_.voice = &voice_;
    context_.online = online_.get();
    online_->set_data_root(data_root_);
    context_.online_server = online::default_server_url();
    context_.online_rng = online::seed_name_rng();
    online_->ensure_singer_names(&context_.online_rng);
    was_online_enabled_ = settings_.online_enabled;
    video_ = make_song_video(context_);
    context_.song_video = video_.get();
    for (const ScreenEntry &entry : kScreens)
        screens_.push_back(entry.make(context_));
    // GoldenNote always opens on Home; signing in is only needed when YouTube
    // asks for it (a playback refusal) or from Settings.
    current_ = kHomeScreen;
    screens_[current_]->enter();
}

App::~App()
{
    flush_settings();
    if (context_.logo)
        context_.textures.release_texture(context_.logo);
    if (stage_)
        context_.textures.release_texture(stage_);
    stop_online();
    if (current_ == kKaraokeScreen || current_ == kCalibrationScreen ||
        current_ == kSongBrowserScreen || current_ == kSettingsScreen)
        screens_[current_]->leave();
}

Settings App::load_settings(const std::string &data_root)
{
    Settings settings;
    std::string data;
    if (save::read_file(data_root + kSettingsFile, &data, 4096))
        decode_settings(data, &settings);
    return settings;
}

void App::start(const std::string &party_fallback)
{
    if (started_)
        return;
    started_ = true;
    service_.set_content(settings_.region_code(), settings_.restricted);
    service_.start();
    // A token the user carried over in the install folder wins over nothing:
    // the sandbox copy in /download0 is tried first by the auth object itself.
    service_.import_token_file();
    service_.refresh_token();
    // The version this build carries is what a release tag is compared
    // against; the check runs on its own thread and never blocks the frame.
    yt::update::set_current_version(read_content_version(kParamJson));
    yt::update::check();
    // The cached songs show within a frame or two; the rescan runs behind them.
    context_.high_scores.load(*song_fs_, data_root_);
    if (!data_root_.empty())
    {
        context_.challenge_presets.load(*song_fs_, data_root_ + "/challenges.dat");
        context_.party.championships.presets.load(*song_fs_, data_root_ + "/championships.dat");
    }
    context_.party.open(*song_fs_, data_root_, party_fallback);
    if (context_.party.recover)
    {
        context_.party.page = party::Page::recovery;
        show(kPartyScreen);
    }
    if (context_.party.locked)
        toasts_.push(ui::StatusKind::warning, "Party file unreadable. Changes will be temporary.");
    songs_->start(settings_.community_songs, settings_.automatic_song_updates);
}

void App::set_song_library(std::unique_ptr<SongLibrary> songs)
{
    if (songs == nullptr)
        return;
    songs_ = std::move(songs);
    context_.songs = songs_.get();
}

void App::set_version(std::string version)
{
    version_ = std::move(version);
    if (online_)
        online_->set_game_version(version_);
}

void App::set_online_server(std::string url)
{
    context_.online_server = std::move(url);
}

void App::stop_online()
{
    if (online_)
        online_->stop_keep_seat();
}

std::size_t App::screen_count() const
{
    return screens_.size();
}

void App::show(std::size_t index)
{
    if (index >= screens_.size() || index == current_)
        return;
    screens_[current_]->leave();
    if (is_menu(index))
        last_menu_ = index;
    current_ = index;
    screens_[current_]->targets = {};
    if (index == kSongBrowserScreen)
        thumbs_->retry_failed();
    if (index == kJoinScreen && !touring_ && context_.phone_config.page_root &&
        voice_.phones().state == net::ServerState::stopped)
        voice_.start_phones(context_.phone_config);
    screens_[current_]->enter();
}

gfx::Color App::accent() const
{
    return karaoke_theme().accent;
}

audio::SoundSet App::sound_set() const
{
    return audio::SoundSet::glass;
}

bool App::take_settings_changed()
{
    const bool changed = settings_changed_;
    if (changed)
    {
        settings_changed_ = false;
        save_delay_ = kSaveDelay;
    }
    return changed;
}

void App::flush_settings()
{
    if (save_delay_ <= 0.0f)
        return;
    save_delay_ = save::write_atomic(data_root_ + kSettingsFile, encode_settings(settings_)).empty()
                      ? 0.0f
                      : kSaveDelay;
}

void App::poll_mic()
{
    if (levels_)
        bleed_.output.poll(*levels_);
    voice_.poll();
    for (std::size_t i = 0; i < audio::VoiceInput::kSingers; ++i)
    {
        switch (voice_.state(i))
        {
        case audio::VoiceState::connected:
            context_.mics.singer[i] = ui::MicState::connected;
            break;
        case audio::VoiceState::muted:
            context_.mics.singer[i] = ui::MicState::muted;
            break;
        case audio::VoiceState::none:
            context_.mics.singer[i] = ui::MicState::none;
            break;
        }
        context_.mics.level[i] = voice_.level(i);
    }
}

void App::pump_online()
{
    if (!online_)
        return;
    online_->poll();
    if (std::string notice = online_->take_notice(); !notice.empty())
        toasts_.push(ui::StatusKind::warning, notice);

    // The room's own screen says all the time what is going on; the others hear of every change.
    const bool away = online_->state() == online::ConnectionState::reconnecting;
    if (const std::string why = away ? online_->status_message() : std::string();
        why != online_away_why_)
    {
        if (online_had_room_ && current_ != kOnlineScreen)
        {
            if (away)
                toasts_.push(ui::StatusKind::warning, why + " Returning to the room...");
            else if (online_->in_room())
                toasts_.push(ui::StatusKind::success, "Back in the room");
        }
        online_away_why_ = why;
    }

    if (!online_->in_room() || !online_->has_room())
    {
        if (online_had_room_)
        {
            if (online_->state() == online::ConnectionState::failed && current_ != kOnlineScreen)
                toasts_.push(ui::StatusKind::warning, online_->status_message());
            online_had_room_ = false;
            online_last_round_ = 0;
            online_last_phase_ = static_cast<int>(online::RoomPhase::choosing);
            online_last_results_round_ = 0;
            context_.online_picking_song = false;
        }
        return;
    }

    const online::RoomSnapshot &room = online_->room();
    const auto prev_phase = static_cast<online::RoomPhase>(online_last_phase_);

    // Helper to fill context_.results.online from room.last (up to 8 singers).
    const auto sync_online_results = [&]()
    {
        if (!room.last)
            return;
        context_.results.online.clear();
        for (const online::LastSingerResult &entry : room.last->singers)
        {
            OnlineResultEntry row;
            row.seat = entry.seat;
            row.place = entry.place;
            row.name = online::format_name(entry.name, entry.place);
            row.score = entry.score;
            row.done = entry.done;
            row.local_index = (entry.seat == online_->my_seat() && entry.place >= 1 &&
                               entry.place <= static_cast<int>(kMaxSingers))
                                  ? (entry.place - 1)
                                  : -1;
            context_.results.online.push_back(std::move(row));
        }
        std::stable_sort(context_.results.online.begin(), context_.results.online.end(),
                         [](const OnlineResultEntry &a, const OnlineResultEntry &b)
                         {
                             if (a.score != b.score)
                                 return a.score > b.score;
                             return a.name < b.name;
                         });
        if (context_.results.online.size() > 8)
            context_.results.online.resize(8);
        for (std::size_t i = 0; i < context_.results.online.size(); ++i)
        {
            if (i > 0 && context_.results.online[i].score == context_.results.online[i - 1].score)
                context_.results.online[i].rank = context_.results.online[i - 1].rank;
            else
                context_.results.online[i].rank = static_cast<int>(i) + 1;
        }
        switch (room.last->reason)
        {
        case online::LastReason::stopped:
            context_.results.online_note = "Stopped by host";
            break;
        case online::LastReason::time:
            context_.results.online_note = "Ended by time limit";
            break;
        default:
            context_.results.online_note.clear();
            break;
        }
    };

    // Fault #1: while the room is choosing, sync local phone/mic changes to the room by
    // returning with `back` so everyone sees added/removed singers before the next song.
    if (room.phase == online::RoomPhase::choosing &&
        online_->state() == online::ConnectionState::connected)
    {
        std::vector<online::SingerIdentity> desired;
        const auto &names = online_->online_data().names;
        for (std::size_t i = 0; i < kMaxSingers; ++i)
        {
            if (voice_.source(i) != audio::VoiceInput::none)
                desired.push_back({static_cast<int>(i) + 1, names[i]});
        }
        if (desired.empty())
            desired.push_back({1, names[0]});
        if (const online::RoomConsole *me = online_->my_console();
            me != nullptr && me->singers != desired)
        {
            (void)online_->update_singers(desired);
        }
    }

    if (room.phase == online::RoomPhase::preparing && room.round &&
        room.round->round != online_last_round_)
    {
        online_last_round_ = room.round->round;
        online_->reset_round_live();
        context_.online_picking_song = false;
        const online::RoomConsole *me = online_->my_console();
        // Fault #4: consoles that joined after the song was proposed have state == idle;
        // they sit out this round and wait in the room ("You're in from the next song").
        if (me != nullptr && me->state == online::ConsoleState::idle)
        {
            if (current_ != kOnlineScreen && current_ != kLoginScreen)
                show(kOnlineScreen);
        }
        else
        {
            const ::karaoke::SongInfo *found = nullptr;
            if (songs_ != nullptr)
            {
                if (const ::karaoke::SongInfo *cand =
                        songs_->library()->find_fingerprint(room.round->song))
                {
                    std::string bytes;
                    if (songs_->read_chart(cand->id, bytes))
                    {
                        const ::karaoke::Chart parsed = ::karaoke::parse_chart(bytes);
                        if (!parsed.has_fatal() && !parsed.tracks.empty())
                            found = cand;
                    }
                }
            }
            if (found != nullptr)
            {
                context_.song_id = found->id;
                online_->send_have(room.round->round, true);
                if (current_ != kLoginScreen)
                    show(kSongSetupScreen);
            }
            else
            {
                online_->send_have(room.round->round, false);
                if (current_ != kOnlineScreen && current_ != kLoginScreen)
                    show(kOnlineScreen);
            }
        }
    }
    else if (room.phase == online::RoomPhase::singing && prev_phase != online::RoomPhase::singing &&
             room.round)
    {
        const online::RoomConsole *me = online_->my_console();
        if (me && me->state == online::ConsoleState::singing)
        {
            // Apply our confirmed choices from the room snapshot to context_.parts.
            Parts confirmed{};
            for (std::size_t i = 0; i < kMaxSingers; ++i)
                confirmed[i].on = false;
            bool any = false;
            for (const online::RoundSinger &rs : room.round->singers)
            {
                if (rs.seat != online_->my_seat() || rs.place < 1 ||
                    rs.place > static_cast<int>(kMaxSingers))
                    continue;
                const std::size_t idx = static_cast<std::size_t>(rs.place - 1);
                confirmed[idx].on = true;
                confirmed[idx].track = static_cast<std::size_t>(std::max(0, rs.part - 1));
                confirmed[idx].difficulty =
                    static_cast<::karaoke::Difficulty>(std::clamp(rs.difficulty, 0, 2));
                any = true;
            }
            if (any)
                context_.parts = confirmed;
            show(kKaraokeScreen);
        }
        else if (current_ != kOnlineScreen && current_ != kLoginScreen)
        {
            show(kOnlineScreen);
        }
    }
    else if (room.phase == online::RoomPhase::choosing && prev_phase != online::RoomPhase::choosing)
    {
        if (current_ == kSongSetupScreen)
        {
            show(kOnlineScreen);
        }
        else if (room.last)
        {
            sync_online_results();
            online_last_results_round_ = room.last->round;
            if (current_ == kKaraokeScreen)
            {
                if (const ::karaoke::SongInfo *info =
                        songs_ ? songs_->library()->find(context_.song_id) : nullptr)
                {
                    context_.results.id = info->id;
                    context_.results.title = info->title;
                    context_.results.artist = info->artist;
                    context_.results.video = info->video_id;
                }
                show(kResultsScreen);
            }
        }
    }
    else if (room.phase == online::RoomPhase::choosing && room.last && current_ == kResultsScreen &&
             room.last->round != online_last_results_round_)
    {
        sync_online_results();
        online_last_results_round_ = room.last->round;
    }

    online_had_room_ = true;
    online_last_phase_ = static_cast<int>(room.phase);
}

void App::return_from_login()
{
    if (current_ != kLoginScreen)
        return;
    login_pending_ = false;
    const std::string room_code = std::move(login_online_room_);
    const int round = login_online_round_;
    login_online_room_.clear();
    login_online_round_ = 0;
    if (round > 0)
    {
        if (online_ && online_->in_room() && online_->has_room() &&
            online_->room_code() == room_code)
        {
            const auto &room = online_->room();
            const auto *me = online_->my_console();
            const bool same_round = room.phase == online::RoomPhase::preparing &&
                                    room.round.has_value() && room.round->round == round &&
                                    me != nullptr && me->state != online::ConsoleState::idle &&
                                    me->state != online::ConsoleState::missing;
            show(same_round ? kSongSetupScreen : kOnlineScreen);
            return;
        }
        show(kOnlineScreen);
        return;
    }
    if (login_return_ < screens_.size())
        show(login_return_);
}

// ---- auto-update -----------------------------------------------------------

ui::Notification App::update_note(const yt::update::Snapshot &snapshot) const
{
    ui::Notification note;
    note.seconds = -1.0f; // it stays until the player answers it
    note.source = "Update";
    switch (snapshot.state)
    {
    case yt::update::State::downloading:
        note.kind = ui::StatusKind::info;
        note.title = "Downloading update";
        note.body = download_body(snapshot);
        note.progress = tween::clamp01(snapshot.progress);
        note.actions = {"Cancel"};
        note.closable = false;
        break;
    case yt::update::State::staged:
        note.kind = ui::StatusKind::success;
        note.title = "Update ready";
        note.body = "The app closes now";
        note.progress = -1.0f;
        note.actions = {};
        note.closable = false;
        break;
    case yt::update::State::failed:
    {
        note.kind = ui::StatusKind::danger;
        note.title = "Update failed";
        std::string body = snapshot.error;
        if (snapshot.error.find("no payload loader on port 9021") != std::string::npos)
            body += "\nStart the ELF loader on the console first";
        note.body = std::move(body);
        note.actions = {"Try again", "Later"};
        note.closable = true;
        break;
    }
    case yt::update::State::available:
    default:
    {
        const std::string running =
            snapshot.current_version.empty() ? version_ : snapshot.current_version;
        note.kind = ui::StatusKind::info;
        note.title = "Update available";
        std::string body = "Version " + snapshot.latest_version + " (running " + running + ")";
        const std::string notes = first_lines(snapshot.notes, 2);
        if (!notes.empty())
            body += "\n" + notes;
        note.body = std::move(body);
        note.actions = {"Update now", "Later"};
        note.closable = true;
        break;
    }
    }
    return note;
}

void App::show_update_card(const yt::update::Snapshot &snapshot)
{
    const ui::Notification note = update_note(snapshot);
    if (update_card_ != 0 && updates_.update_notification(update_card_, note, false))
        return;
    update_card_ = updates_.push(note);
}

void App::refresh_update_progress(const yt::update::Snapshot &snapshot)
{
    if (update_card_ == 0)
        return;
    updates_.set_progress(update_card_, tween::clamp01(snapshot.progress));
    updates_.set_body(update_card_, download_body(snapshot));
}

void App::dismiss_update_card()
{
    if (update_card_ == 0)
        return;
    updates_.dismiss(update_card_);
    update_card_ = 0;
}

void App::pump_update_card()
{
    // The unattended tour drives its own scripted input; an update card would
    // take the frame from it, so the update UI stays out of a tour entirely.
    if (touring_)
        return;
    const yt::update::Snapshot snapshot = yt::update::snapshot();
    const bool revised = snapshot.revision != update_revision_;
    update_revision_ = snapshot.revision;

    // The version line mentions a newer release only while one is pending.
    const bool pending = snapshot.state == yt::update::State::available ||
                         snapshot.state == yt::update::State::downloading ||
                         snapshot.state == yt::update::State::staged;
    update_latest_ = pending ? snapshot.latest_version : std::string();

    const bool forced = update_forced_;
    update_forced_ = false;
    // The frame only reacts to a revision change - or, while the asset
    // streams, to the progress it carries.
    if (!revised && !forced && snapshot.state != yt::update::State::downloading)
        return;

    const bool moved = snapshot.state != update_state_;
    update_state_ = snapshot.state;
    if (snapshot.state == yt::update::State::checking)
        update_installing_ = false; // a check is the step in flight now

    switch (snapshot.state)
    {
    case yt::update::State::available:
    case yt::update::State::failed:
        if (update_dismissed_)
        {
            dismiss_update_card();
            return;
        }
        if (revised || forced || moved || update_card_ == 0)
            show_update_card(snapshot);
        break;
    case yt::update::State::downloading:
        if (update_dismissed_)
        {
            dismiss_update_card();
            return;
        }
        if (moved || forced || update_card_ == 0)
            show_update_card(snapshot);
        else
            refresh_update_progress(snapshot);
        break;
    case yt::update::State::staged:
        if (moved || forced || update_card_ == 0)
            show_update_card(snapshot);
        if (update_close_in_ < 0.0f)
            update_close_in_ = kUpdateGrace;
        break;
    default: // idle, checking, up_to_date
        if (moved || forced)
            dismiss_update_card();
        break;
    }
}

bool App::handle_update_card(const InputFrame &input)
{
    if (update_card_ == 0)
        return false;
    // The card is answerable: while it shows it takes the focus.
    updates_.set_active(updates_.focusable());
    const bool held = updates_.active();
    InputFrame answer = input;
    if (held && (input.pointer.click || input.pointer.moved))
    {
        Targets controls;
        for (int i = 0; i < updates_.controls(update_card_); ++i)
            controls.add(updates_.control_rect(fonts_, update_card_, i), i);
        controls.route(answer);
        if (answer.target >= 0)
            updates_.set_focus(update_card_, answer.target);
    }
    const ui::Event event = updates_.handle(answer, feedback_);
    if (event == ui::Event::changed) // the close control answered "Later"
    {
        update_dismissed_ = true;
        update_card_ = 0;
    }
    // An action may have started or stopped the download: reflect it at once.
    if (event == ui::Event::activated || event == ui::Event::changed)
        pump_update_card();
    return held;
}

void App::on_update_action(int id, int action)
{
    (void)id;
    switch (update_state_)
    {
    case yt::update::State::available:
        if (action == 0)
        {
            update_installing_ = true;
            // Nothing to install: refresh the card instead of leaving it gone.
            if (!yt::update::install())
                update_forced_ = true;
        }
        else
        {
            update_dismissed_ = true; // "Later": gone for this session
        }
        break;
    case yt::update::State::downloading:
        if (action == 0)
            yt::update::cancel();
        break;
    case yt::update::State::failed:
        if (action == 0)
        {
            // Retry the step that failed: the download, or the check itself.
            if (update_installing_)
                yt::update::install();
            else
                yt::update::check();
        }
        else
        {
            update_dismissed_ = true;
        }
        break;
    default:
        break;
    }
}

void App::handle_global(const InputFrame &input, float dt)
{
    (void)dt;
    // Options leaves the app (the karaoke screen will take it for its pause
    // menu once there is one).
    if (current_ != kKaraokeScreen && input.is_pressed(Action::menu))
        nav_.quit = true;
}

void App::update(const InputFrame &input, float dt)
{
    clock_ += dt;
    feedback_.clear();
    context_.settings_changed = false;
    context_.nav = Nav{};

    // The auto-update card is answered first: while it shows it holds the
    // frame, so the screen below never sees the input it answers with.
    pump_update_card();
    const bool update_held = handle_update_card(input);
    if (!update_held)
        handle_global(input, dt);
    context_.preview.advance(dt);
    context_.preview_blocked = update_held || nav_.quit;

    InputFrame screen_input = input;
    if (update_held)
    {
        screen_input = InputFrame{};
        screen_input.connected = input.connected;
    }
    // A Library the worker finished replaces the shown one before the screen looks at it.
    songs_->update();
    context_.party.pump(songs_->library());
    const auto song_notice = songs_->take_notice();
    if (!song_notice.text.empty())
        toasts_.push(song_notice.failed ? ui::StatusKind::warning : ui::StatusKind::success,
                     song_notice.text);
    poll_mic();
    auto before = current_;
    pump_online();
    if (before != current_)
        screen_input = InputFrame{};
    else
        screens_[current_]->targets.route(screen_input);
    if (screen_input.pointer.moved || screen_input.pointer.click ||
        screen_input.nav != Direction::none || screen_input.pressed)
    {
        hover_hint_ = Action::count;
        if (screen_input.target == -2)
            for (auto &h : screens_[current_]->targets.items)
                if (h.id == -2 && screen_input.pointer.x >= h.r.x &&
                    screen_input.pointer.x < h.r.x + h.r.w)
                    hover_hint_ = h.action;
    }
    screens_[current_]->update(screen_input, dt, feedback_);
    context_.party.save(context_, dt);
    thumbs_->pump();
    context_.timing_reports.update();
    // A video request that neither arrives nor fails would leave the song on
    // "loading" forever; the watchdog ends it and logs why.
    service_.video_watchdog(dt);

    // Apply what the screen asked for.
    const Nav &ask = context_.nav;
    if (ask.quit)
        quit_ = true;
    if (ask.go_to && ask.screen_index >= 0 &&
        (is_menu(static_cast<std::size_t>(ask.screen_index)) ||
         ask.screen_index == int(kSongSetupScreen) || ask.screen_index == int(kKaraokeScreen) ||
         ask.screen_index == int(kResultsScreen) || ask.screen_index == int(kCalibrationScreen) ||
         ask.screen_index == int(kJoinScreen) || ask.screen_index == int(kMicrophonesScreen) ||
         ask.screen_index == int(kOnlineScreen) || ask.screen_index == int(kPartyScreen) ||
         ask.screen_index == int(kGamesScreen) || ask.screen_index == int(kChallengesScreen) ||
         ask.screen_index == int(kChampionshipScreen)))
        show(static_cast<std::size_t>(ask.screen_index));
    if (ask.start_login)
    {
        login_asked_revision_ = service_.login_revision();
        login_pending_ = true;
        login_was_signed_in_ = service_.signed_in();
        service_.request_sign_in();
        login_return_ = current_ == kLoginScreen ? previous_menu() : current_;
        login_online_room_.clear();
        login_online_round_ = 0;
        if (login_return_ == kSongSetupScreen && online_ && online_->in_room() &&
            online_->has_room() && online_->room().phase == online::RoomPhase::preparing &&
            online_->room().round.has_value())
        {
            login_online_room_ = online_->room_code();
            login_online_round_ = online_->room().round->round;
        }
        show(kLoginScreen);
    }
    if (ask.cancel_login)
    {
        service_.cancel_sign_in();
        // "Not now" / Circle: back to where the sign-in was asked for (or the room
        // if the online song already started, changed, or the room closed).
        return_from_login();
    }
    if (ask.sign_out)
    {
        // The game needs no account: signing out stays on Settings, which
        // offers "Sign in" again.
        service_.sign_out();
    }
    if (context_.settings_changed)
    {
        settings_changed_ = true;
        // The region and restricted mode go with every request from now on.
        service_.set_content(settings_.region_code(), settings_.restricted);
        if (was_online_enabled_ && !settings_.online_enabled)
        {
            // Turning Online off in Settings forgets names and saved rooms immediately.
            if (online_)
                online_->clear_all_data(&context_.online_rng);
            context_.online_picking_song = false;
        }
        was_online_enabled_ = settings_.online_enabled;
    }

    // Signing in lets the app keep a second copy of the token where the user
    // can reach it.
    const bool signed_in = service_.signed_in();
    if (signed_in)
        context_.youtube_wants_sign_in = false;
    // Somebody already signed in can sign in again (YouTube refused a video for
    // that account): signed_in() then never changes, so the finished flow says so.
    bool finished_again = false;
    if (login_pending_ && service_.login_revision() != login_asked_revision_)
    {
        login_asked_revision_ = service_.login_revision();
        finished_again =
            login_was_signed_in_ && signed_in && service_.login().state == yt::Load::ready;
    }
    if ((signed_in && !was_signed_in_) || finished_again)
    {
        return_from_login();
        // The restore message only appears when the install-folder token was
        // really restored and loaded, never on a plain boot or a sign-in
        // where nothing was restored.
        const bool restored = !finished_again && service_.take_token_restored();
        std::string where;
        if (service_.export_token(&where))
        {
            if (restored)
                toasts_.push(ui::StatusKind::success, "Sign-in restored", where);
        }
        else
            toasts_.push(ui::StatusKind::warning, "Could not back up your sign-in",
                         "Try Back up sign-in in Settings");
    }
    was_signed_in_ = signed_in;

    toasts_.update(dt, feedback_);
    updates_.update(dt, feedback_);

    // The helper has the new version beside the app: after a short grace the
    // app closes itself through the clean exit path so the swap can run.
    if (update_close_in_ >= 0.0f)
    {
        update_close_in_ -= dt;
        if (update_close_in_ <= 0.0f)
            quit_ = true;
    }

    if (save_delay_ > 0.0f)
    {
        if (save_delay_ <= dt)
            flush_settings();
        else
            save_delay_ -= dt;
    }

    // The console ends the process without destroying the app: a running scan is stopped
    // (and its thread joined) as soon as the app decides to quit.
    if (quit_)
    {
        context_.party.save(context_, 5.f);
        stop_online();
        stop_phones();
        if (current_ == kCalibrationScreen || current_ == kSettingsScreen)
            screens_[current_]->leave();
        songs_->shutdown();
    }
}

void App::draw_chrome(Frame &frame)
{
    ui::Canvas overlay{frame.overlay, fonts_, frame.glass_texture, clock_};
    const KaraokePalette &palette = karaoke_palette();
    // The button hints, bottom right, shared across every screen.
    const std::span<const ui::Hint> hint_items = screens_[current_]->hints();
    if (!hint_items.empty())
    {
        ui::GlyphStyle style = ui::GlyphStyle::dark();
        style.body = palette.panel_solid;
        style.edge = karaoke_theme().outline;
        style.ink = palette.text;
        style.label = palette.text_quiet;
        ui::HintLayout layout;
        layout.size = karaoke::kHintIconSize;
        layout.text_size = karaoke::kHintTextSize;
        layout.cy = karaoke::kHintCy;
        layout.item_gap = karaoke::kHintGap;
        layout.font = &fonts_.regular;
        auto &targets = screens_[current_]->targets;
        float x = karaoke::kPageRight;
        for (auto it = hint_items.rbegin(); it != hint_items.rend(); ++it)
        {
            float width = ui::measure_hints(fonts_, &*it, 1, layout);
            using B = ui::Button;
            auto b = it->button;
            Action a = b == karaoke::confirm_button(settings_) ? Action::confirm
                       : b == karaoke::back_button(settings_)  ? Action::back
                       : b == B::triangle || b == B::search    ? Action::north
                       : b == B::square || b == B::surprise    ? Action::west
                       : b == B::favourite                     ? Action::r3
                       : b == B::options                       ? Action::menu
                                                               : Action::count;
            gfx::Rect r{x - width - 8, layout.cy - 25, width + 16, 50};
            if (a != Action::count)
            {
                targets.add(r, -2, a);
                if (hover_hint_ == a)
                    overlay.list.rounded_rect(r, 20, palette.accent.with_alpha(.28f));
            }
            x -= width + layout.item_gap;
        }
        ui::draw_hints(overlay.list, fonts_, style, hint_items.data(),
                       static_cast<int>(hint_items.size()), karaoke::kPageRight, true, layout);
    }
    else if (const char *fallback = screens_[current_]->hint();
             fallback != nullptr && fallback[0] != '\0')
    {
        ui::text(overlay.list, fonts_.regular, fallback, karaoke::kPageRight,
                 karaoke::kHintBaseline, karaoke::kHintTextSize, palette.text_quiet,
                 gfx::Align::right);
    }
    if (current_ == kSettingsScreen && !version_.empty())
    {
        // The running version, and the newer release once one is known.
        std::string line = version_;
        if (!update_latest_.empty())
            line += "   latest " + update_latest_;
        ui::text(overlay.list, fonts_.mono, line, karaoke::kMarginX, karaoke::kHintBaseline,
                 tv::kHintSize, palette.text_quiet);
    }
    toasts_.set_bounds({0.0f, 0.0f, gfx::kVirtualWidth, gfx::kVirtualHeight});
    updates_.draw(overlay);
    toasts_.draw(overlay);
}

void App::compose(gfx::RenderBackend &renderer)
{
    frame_.reset();
    if (current_ == kKaraokeScreen)
    {
        // The video fills the screen; nothing moves behind it.
        frame_.backdrop.mode = gfx::BackdropMode::none;
        frame_.backdrop.colors[0] = karaoke_palette().background_top;
    }
    else
    {
        draw_stage(frame_.scene, stage_, current_ == kHomeScreen);
    }
    screens_[current_]->targets.items.clear();
    screens_[current_]->draw(context_, frame_);
    draw_chrome(frame_);

    renderer.begin();
    renderer.backdrop(frame_.backdrop, 1.0f);
    renderer.draw(frame_.scene);
    if (frame_.glass)
        renderer.glass();
    screens_[current_]->draw_labels(renderer);
    renderer.draw(frame_.overlay);
}

void App::rehearse()
{
    frame_.reset();
    screens_[current_]->targets.items.clear();
    screens_[current_]->draw(context_, frame_);
    draw_chrome(frame_);
}

void App::begin_tour(const std::string &only)
{
    tour_ = TourState{};
    tour_.only = only;
    tour_.index = 0;
    // A tour owns the frame: keep the update UI out of it.
    touring_ = true;
    updates_.clear(true);
    update_card_ = 0;
    if (!only.empty())
    {
        bool found = false;
        for (std::size_t i = 0; i < screens_.size(); ++i)
        {
            if (only == screens_[i]->id())
            {
                tour_.index = i;
                found = true;
                break;
            }
        }
        tour_.finished = !found;
    }
    else
    {
        tour_.finished = screens_.empty();
    }
}

std::string tour_picture_name(const Screen &screen, std::size_t index, const char *suffix,
                              const std::string &label)
{
    char name[128];
    const std::string id = label.empty() ? std::string(screen.id()) : screen.id() + ("-" + label);
    if (suffix == nullptr || suffix[0] == '\0')
        std::snprintf(name, sizeof(name), "%02zu-%s", index + 1, id.c_str());
    else
        std::snprintf(name, sizeof(name), "%02zu-%s-%s", index + 1, id.c_str(), suffix);
    return name;
}

InputFrame App::tour_step(float dt)
{
    InputFrame input;
    input.connected = true;
    if (tour_.finished)
        return input;
    if (!tour_.started)
    {
        tour_.started = true;
        show(tour_.index);
        tour_.step = 0;
        tour_.clock = 0.0f;
        tour_.intro_done = false;
        tour_.stats = TourState::Stats{};
        return input;
    }
    if (!tour_capture_.empty())
        return input; // the caller has not saved the picture yet

    tour_.clock += dt;
    const std::span<const TourStep> script = screens_[tour_.index]->tour();
    if (!tour_.intro_done)
    {
        if (tour_.clock < kIntroSeconds)
            return input;
        tour_.intro_done = true;
        tour_.clock = 0.0f;
        tour_capture_ =
            tour_picture_name(*screens_[tour_.index], tour_.index, nullptr, tour_label_);
        return input;
    }
    if (tour_.step < script.size())
    {
        const TourStep &now = script[tour_.step];
        input.stick_x = now.stick_x;
        input.stick_y = now.stick_y;
        input.held = now.hold;
        input.trigger_l = now.trigger_l;
        input.trigger_r = now.trigger_r;
        if (tour_.clock < now.wait)
            return input;
        if (now.capture != nullptr && !tour_.pictured)
        {
            tour_.pictured = true;
            tour_capture_ =
                tour_picture_name(*screens_[tour_.index], tour_.index, now.capture, tour_label_);
            return input;
        }
        tour_.pictured = false;
        input.pressed = now.press;
        input.held = now.press | now.hold;
        input.nav = now.nav;
        ++tour_.step;
        tour_.clock = 0.0f;
        return input;
    }
    if (!screens_[tour_.index]->tour().empty() && tour_.clock < kOutroSeconds)
        return input;

    char line[200];
    const TourState::Stats &stats = tour_.stats;
    std::snprintf(line, sizeof(line),
                  "tour %02zu %-12s frames=%d avg_ms=%.2f worst_ms=%.2f draws=%zu shapes=%zu",
                  tour_.index + 1, screens_[tour_.index]->id(), stats.frames,
                  stats.frames > 0 ? stats.total_ms / stats.frames : 0.0,
                  static_cast<double>(stats.worst_ms), stats.draw_calls, stats.instances);
    tour_report_.push_back(line);

    ++tour_.index;
    if (tour_.index >= screens_.size() || !tour_.only.empty())
    {
        // A single-screen run stops there: its pictures are the evidence.
        tour_.finished = true;
        return input;
    }
    show(tour_.index);
    tour_.step = 0;
    tour_.clock = 0.0f;
    tour_.intro_done = false;
    tour_.pictured = false;
    tour_.stats = TourState::Stats{};
    return input;
}

void App::tour_record(float frame_ms, std::size_t draw_calls, std::size_t instances)
{
    if (tour_.finished || !tour_.started)
        return;
    TourState::Stats &stats = tour_.stats;
    ++stats.frames;
    stats.total_ms += static_cast<double>(frame_ms);
    if (frame_ms > stats.worst_ms)
        stats.worst_ms = frame_ms;
    if (draw_calls > stats.draw_calls)
        stats.draw_calls = draw_calls;
    if (instances > stats.instances)
        stats.instances = instances;
}

} // namespace hui::app
