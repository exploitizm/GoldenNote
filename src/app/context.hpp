// youtube-tv - What a screen receives: fonts, settings, the worker service,
// thumbnails, toasts, the singers' mic status and the way to ask the app for something.
// Copyright (C) 2026 BlackBearReloaded
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

#include "app/party_controller.hpp"
#include "app/modifiers.hpp"
#include "app/song_preview.hpp"
#include "app/sing_session.hpp"
#include "app/results_model.hpp"
#include "app/high_scores.hpp"
#include "app/lyrics_timing.hpp"
#include "core/settings.hpp"
#include "online/storage.hpp"
#include "ui/components/level_strip.hpp"
#include "ui/fonts.hpp"

#include <cstdint>
#include <string>

namespace yt
{
class Service;
}

namespace hui::gfx
{
class TextureHost;
}

namespace hui
{
namespace online
{
class OnlineClient;
} // namespace online
namespace audio
{
class VoiceInput;
class Mixer;
class MicSource;
} // namespace audio
namespace ui
{
class ToastStack;
}
namespace app
{

// For Context::calibrate, beside the sources of audio::VoiceInput.
inline constexpr int kCalibrateAll = -2;

class ThumbCache;
class SongLibrary;
struct SongVideo;

// What a screen asks the app to do; the app clears it after every update.
struct Nav
{
    bool go_to = false;   // switch to another screen (app/screens.hpp)
    int screen_index = 0; // index into App::screen_count()
    bool start_login = false;
    bool cancel_login = false;
    bool sign_out = false;
    bool quit = false; // leave the app
};

// Each singer's microphone as the menus show it. The app fills it in from the
// VoiceInput every frame.
struct MicStatus
{
    ui::MicState singer[kMaxSingers] = {ui::MicState::none, ui::MicState::none};
    float level[kMaxSingers] = {0.0f, 0.0f}; // 0..1 input loudness while connected
};

} // namespace app
} // namespace hui

namespace hui::app
{

struct Context
{
    const ui::Fonts &fonts;
    Settings &settings;
    bool settings_changed = false;
    ThumbCache &thumbs;
    // For whatever owns a texture of its own (the song video's frame).
    gfx::TextureHost &textures;
    yt::Service &service;
    ui::ToastStack &toasts;
    Nav &nav;
    // Where the app keeps its own files (settings.bin).
    std::string data_root = {};
    std::uint32_t logo = 0;
    // The singers' microphones this frame.
    MicStatus mics = {};
    // The same microphones' pitch frames, for a screen that turns them on
    // (VoiceInput::set_listening) while it shows and off when it leaves. The
    // app polls it before the screen's update.
    BleedInputs *bleed = nullptr;
    audio::VoiceInput *voice = nullptr;
    audio::Mixer *mixer = nullptr;
    SongPreview preview = {};
    bool preview_blocked = false;
    // Song covers load from YouTube's thumbnail server; the host snapshot run
    // turns this off so it never touches the network.
    bool load_covers = true;
    // The song library the app owns (app/song_library.hpp). Read it through
    // this pointer every frame: the app may replace it (the host snapshots do).
    SongLibrary *songs = nullptr;
    std::string song_id = {};
    Results results = {};
    HighScores high_scores = {};
    TimingReports timing_reports = {};
    Parts parts = {Part{true}, Part{}};
    SongVideo *song_video = nullptr;
    audio::MicSource *mic = nullptr;
    net::ServerConfig phone_config{};
    // Where Circle on the Microphones screen leads, and what the calibration screen measures.
    int mics_return = 0;
    int calibrate = kCalibrateAll;
    // Online rooms (T-043): owned by App, polled every frame. OnlineClient is the single
    // owner of OnlineData (names + saved room on disk and in memory).
    online::OnlineClient *online = nullptr;
    std::string online_server = {};
    std::uint64_t online_rng = 0;
    bool online_picking_song = false;
    bool online_video_preloaded = false;
    int online_sat_out_round = -1;
    // Set when YouTube refuses playback with login_required while signed out;
    // cleared once signed in or when any video plays (T-069).
    bool youtube_wants_sign_in = false;
    party::Controller party{};
    // Phase 3B gameplay modifiers & presets (disabled by default).
    mods::ModifierConfig modifiers{};
    mods::PresetStore challenge_presets{};
    int challenges_return = 5; // kSongSetupScreen
    // Mystery Song runtime state (local karaoke).
    bool mystery_revealed = true;
    std::string mystery_song_id = {};
    int mystery_rerolls_left = 0;
    std::uint64_t mystery_roll = 0;
    std::vector<std::string> mystery_excluded = {};
};

} // namespace hui::app
