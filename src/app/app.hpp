// youtube-tv - The app: owns the screens, toasts, haptics and the scripted
// tour used by the PC snapshots and the console validation run.
// Copyright (C) 2026 BlackBearReloaded
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

#include "app/frame.hpp"
#include "app/screen.hpp"
#include "audio/voice_input.hpp"
#include "core/settings.hpp"
#include "core/tween.hpp"
#include "ui/components.hpp"
#include "yt/update.hpp"

#include <cstddef>
#include <cstdint>
#include <memory>
#include <string>
#include <vector>

namespace hui::gfx
{
class RenderBackend;
class TextureHost;
} // namespace hui::gfx

namespace yt
{
class Service;
}

namespace karaoke
{
class FileSystem;
}

namespace hui::online
{
class OnlineClient;
}

namespace hui::app
{

class ThumbCache;
class SongLibrary;

class App
{
    friend struct SetupSnapshots; // Host menu checks, including a simulated second mic.
    friend struct PartySnapshots;
    friend struct ResultsSnapshots;
    friend struct OnlineSnapshots;
    friend struct SelfPlayObserver;

  public:
    App(const ui::Fonts &fonts, Settings settings, std::string data_root,
        gfx::TextureHost &textures, yt::Service &service, const std::string &assets);
    ~App();
    App(const App &) = delete;
    App &operator=(const App &) = delete;

    static Settings load_settings(const std::string &data_root);

    std::size_t current_screen() const
    {
        return current_;
    }
    void update(const InputFrame &input, float dt);
    // Queues this frame's layers; the caller presents them.
    void compose(gfx::RenderBackend &renderer);
    // Records the active screen's frame without rendering it (tour frames).
    void rehearse();

    const ui::Feedback &feedback() const
    {
        return feedback_;
    }
    float video_gain() const
    {
        return Settings::gain(settings_.video_volume) * context_.preview.gain();
    }
    bool take_settings_changed();
    void flush_settings();
    bool wants_quit() const
    {
        return quit_;
    }
    gfx::Color accent() const;
    audio::SoundSet sound_set() const;
    const Settings &settings() const
    {
        return settings_;
    }
    yt::Service &service()
    {
        return service_;
    }
    // Starts the worker service (sign-in token, update check) once the app is
    // on screen.
    void start(const std::string &party_fallback = {});
    void set_version(std::string version);
    // Song covers come from the network; the host snapshot run turns them off.
    void set_load_covers(bool on)
    {
        context_.load_covers = on;
    }
    // The song library. The app makes one for the console's folders (started by start());
    // the host snapshots put one over made-up charts in its place, before anything starts.
    SongLibrary &song_library()
    {
        return *songs_;
    }
    void set_song_library(std::unique_ptr<SongLibrary> songs);
    void set_mixer(audio::Mixer &mixer)
    {
        context_.mixer = &mixer;
    }
    void set_output_levels(audio::LevelRing &levels)
    {
        levels_ = &levels;
    }

    // Where the singers' voices come from (nullptr: no microphone). Not owned;
    // it must outlive the app or be taken away again.
    void set_parts(Parts parts)
    {
        context_.parts = parts;
    }
    bool listening() const
    {
        return voice_.listening() || voice_.has_listener();
    }
    void set_song_video(SongVideo *video)
    {
        context_.song_video = video ? video : video_.get();
    }
    void set_phone_page(const char *root)
    {
        context_.phone_config.page_root = root;
    }
    // For quitting: waits for the server's thread.
    void stop_phones()
    {
        voice_.stop_phones(true);
    }
    void set_online_server(std::string url);
    void stop_online();
    online::OnlineClient *online_client()
    {
        return online_.get();
    }
    void set_mic(audio::MicSource *source)
    {
        voice_.set_source(source);
        context_.mic = source;
    }
    // Times lost microphone audio made the analysis start over, for the log.
    std::uint64_t mic_restarts() const
    {
        return voice_.restarts();
    }

    // ---- the tour (host snapshots and console validation) ----
    std::size_t screen_count() const;
    // Switches to a screen without animation.
    void show(std::size_t index);
    // Advances the script and returns this frame's input.
    InputFrame tour_step(float dt);
    bool tour_finished() const
    {
        return tour_.finished;
    }
    const std::string &tour_capture() const
    {
        return tour_capture_;
    }
    void tour_capture_done()
    {
        tour_capture_.clear();
    }
    void tour_record(float frame_ms, std::size_t draw_calls, std::size_t instances);
    const std::vector<std::string> &tour_report() const
    {
        return tour_report_;
    }
    // Starts the tour at a screen id ("home", "songs", ...), or all.
    void begin_tour(const std::string &only);
    // Added to every picture name of this App's tour ("02-songs-empty"), so a second run
    // over another song library does not overwrite the first one's pictures.
    void set_tour_label(std::string label)
    {
        tour_label_ = std::move(label);
    }

  private:
    void draw_chrome(Frame &frame);
    void handle_global(const InputFrame &input, float dt);
    // Reads the microphone and passes its state to the screens.
    void poll_mic();
    // Polls the online room worker and drives room-triggered screen transitions.
    void pump_online();
    // Leaves LoginScreen after sign-in succeeds or is cancelled, returning to
    // the same online song setup only if that room and round are still preparing.
    void return_from_login();
    std::size_t previous_menu() const
    {
        return last_menu_;
    }

    // ---- auto-update ----
    // Reads the updater's snapshot and reacts to a revision change only, so a
    // card is never pushed twice for the same news.
    void pump_update_card();
    // Answers the card while it is on screen; true when it held the frame.
    bool handle_update_card(const InputFrame &input);
    void show_update_card(const yt::update::Snapshot &snapshot);
    void refresh_update_progress(const yt::update::Snapshot &snapshot);
    void dismiss_update_card();
    void on_update_action(int id, int action);
    ui::Notification update_note(const yt::update::Snapshot &snapshot) const;

    ui::Fonts fonts_;
    std::string data_root_;
    Settings settings_;
    yt::Service &service_;
    std::unique_ptr<ThumbCache> thumbs_;
    // Before the screens: they hold the Library it hands out, and it stops its worker
    // when it goes.
    std::unique_ptr<::karaoke::FileSystem> song_fs_;
    std::unique_ptr<SongLibrary> songs_;
    audio::LevelRing *levels_ = nullptr;
    BleedInputs bleed_;
    audio::VoiceInput voice_;
    std::unique_ptr<online::OnlineClient> online_;
    Context context_;
    std::unique_ptr<SongVideo> video_;
    std::vector<std::unique_ptr<Screen>> screens_;
    std::vector<std::unique_ptr<Screen>>::size_type current_ = 0;
    Action hover_hint_ = Action::count;
    std::size_t last_menu_ = 0;    // the menu screen last shown
    std::size_t login_return_ = 0; // where a finished sign-in goes back to
    std::string login_online_room_;
    int login_online_round_ = 0;
    // A sign-in asked for here and not yet finished or cancelled: the login
    // revision when it was asked, and whether an account was signed in then
    // (a finished sign-in must lead back also when signed_in() stays true).
    bool login_pending_ = false;
    bool login_was_signed_in_ = false;
    std::uint64_t login_asked_revision_ = 0;
    Nav nav_;
    ui::ToastStack toasts_;
    ui::NotificationStack updates_;
    ui::Feedback feedback_;
    Frame frame_;
    std::uint32_t stage_ = 0;
    std::string version_;
    bool quit_ = false;
    bool settings_changed_ = true;
    float save_delay_ = 0.0f;
    float clock_ = 0.0f;
    bool started_ = false;
    bool was_signed_in_ = false; // a fresh sign-in returns from the login screen
    bool was_online_enabled_ = false;
    bool online_had_room_ = false;
    std::string online_away_why_; // empty unless returning to the room
    int online_last_round_ = 0;
    int online_last_phase_ = 0;
    int online_last_results_round_ = 0;

    // auto-update: one card at a time, driven by the updater's revision.
    // update_card_ is the live card (0: none), update_revision_ is what it
    // reflects, update_latest_ is the newer release while one exists, and the
    // flags remember a "Later" dismissal, a forced rebuild, the last attempt
    // and the staged close.
    int update_card_ = 0;
    std::uint64_t update_revision_ = 0;
    yt::update::State update_state_ = yt::update::State::idle;
    std::string update_latest_;
    bool update_dismissed_ = false;
    bool update_forced_ = false;
    bool update_installing_ = false;
    float update_close_in_ = -1.0f;
    bool touring_ = false;

    // tour
    struct TourState
    {
        bool started = false;
        bool finished = false;
        std::size_t index = 0;
        std::size_t step = 0;
        float clock = 0.0f;
        bool intro_done = false;
        bool pictured = false;
        std::string only;
        struct Stats
        {
            int frames = 0;
            double total_ms = 0.0;
            float worst_ms = 0.0f;
            std::size_t draw_calls = 0;
            std::size_t instances = 0;
        } stats;
    } tour_;
    std::string tour_capture_;
    std::vector<std::string> tour_report_;
    std::string tour_label_;
};

} // namespace hui::app
