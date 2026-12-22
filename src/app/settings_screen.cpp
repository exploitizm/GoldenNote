// youtube-tv - Settings, laid out like the TV's: the page title, a list of
// settings under section headings on the left, and on the right the focused
// setting's title, what it does and its options as pills (a check on the
// chosen one). Right (or Cross) moves into the options, Left or Circle back.
// Copyright (C) 2026 BlackBearReloaded
// SPDX-License-Identifier: GPL-3.0-or-later

#include "app/settings_screen.hpp"

#include "app/karaoke_layout.hpp"
#include "app/mic_cards.hpp"
#include "app/screens.hpp"
#include "app/song_library.hpp"
#include "core/folders.hpp"
#include "app/theme.hpp"
#include "app/tv_layout.hpp"
#include "audio/voice_input.hpp"
#include "yt/log.hpp"
#include "yt/service.hpp"
#include "yt/update.hpp"
#include "ui/components.hpp"

#include <algorithm>
#include <cstdlib>
#include <ctime>
#include <string>

namespace hui::app
{
namespace
{

enum : int
{
    kCodecAvc = 1,
    kCodecVp9,
    kCodecAv1,
    kMaxHeight,
    kDecodeMode,
    kPreferHighestResolution,
    kHaptics,
    kSaveAccount,
    kSignOut,
    kAbout,
    kCheckUpdates,
    kSwapConfirm,
    kMenuSounds,
    kSignIn,
    kSongsCheck,
    kCommunity,
    kAutomatic,
    kSongsRescan,
    kSongsSkipped,
    kSongPreviews,
    kMicrophones,
    kOnline,
    kLyricsTiming,
    kNoteNames,
    kShowOthers,
    kCountdown,
};

constexpr std::uint32_t bit(Action action)
{
    return action_bit(action);
}

// Menu sound levels: Off, Quiet, Normal, Loud (Settings::ui_volume, 0..10).
constexpr int kMenuVolumes[] = {0, 4, 7, 10};
constexpr int kMenuVolumeCount = 4;

int menu_volume_index(int volume)
{
    int best = 0;
    for (int i = 1; i < kMenuVolumeCount; ++i)
    {
        if (std::abs(kMenuVolumes[i] - volume) < std::abs(kMenuVolumes[best] - volume))
            best = i;
    }
    return best;
}

constexpr int kVisibleOptions = 4; // a longer list scrolls with its focus

constexpr int kHeights[] = {720, 1080, 1440, 2160};

int height_to_index(int height)
{
    for (int i = 0; i < 4; ++i)
    {
        if (kHeights[i] == height)
            return i;
    }
    return 1; // 1080p
}

int index_to_height(int index)
{
    if (index < 0)
        index = 0;
    if (index > 3)
        index = 3;
    return kHeights[index];
}

// The stepper's order is the one a user reads (Software, Auto, Hardware); the
// enum's is auto = 0, software = 1, hardware = 2, so the two are mapped.
int decode_mode_to_index(yt::DecodeMode mode)
{
    switch (mode)
    {
    case yt::DecodeMode::software:
        return 0;
    case yt::DecodeMode::hardware:
        return 2;
    case yt::DecodeMode::auto_detect:
    default:
        return 1;
    }
}

yt::DecodeMode index_to_decode_mode(int index)
{
    if (index <= 0)
        return yt::DecodeMode::software;
    if (index >= 2)
        return yt::DecodeMode::hardware;
    return yt::DecodeMode::auto_detect;
}

constexpr const char *kAboutText[] = {
    "GoldenNote is free software under GPL-3.0-or-later. See LICENSE in the source folder.",
    "Videos come from YouTube. GoldenNote is independent of Sony, YouTube and other karaoke games.",
    "Built on ytps5, PS5 Native App Boilerplate and the PS5 Payload SDK.",
    "Graphics use ps5-opengl and code from EVO-PLAYER-PS5. Video decoding uses dav1d for AV1.",
    "Menu sounds made for GoldenNote. Credits in THIRD_PARTY_NOTICES.md.",
};
constexpr int kAboutVisible = 4;
constexpr int kAboutLast = static_cast<int>(std::size(kAboutText)) - kAboutVisible;

// Settings panels and list viewport on the 1920 x 1080 canvas.
constexpr gfx::Rect kListPanel{karaoke::kMarginX, 180.0f, 468.0f, 816.0f};
constexpr gfx::Rect kDetailPanel{600.0f, 180.0f, karaoke::kPageRight - 600.0f, 816.0f};
constexpr float kPanelRadius = 26.0f;
constexpr float kListViewTop = kListPanel.y + 24.0f;
constexpr float kListViewBottom = kListPanel.y + kListPanel.h - 24.0f;
constexpr float kListViewH = kListViewBottom - kListViewTop;
constexpr float kListFadeH = 56.0f;
constexpr float kListPlateX = kListPanel.x + 20.0f;
constexpr float kListPlateW = kListPanel.w - 40.0f;
constexpr float kListTextX = kListPlateX + 20.0f;
constexpr float kDetailCx = kDetailPanel.x + kDetailPanel.w * 0.5f;
constexpr float kOptionX = kDetailCx - tv::kSetOptionW * 0.5f;

// The skipped-songs list inside the right panel.
constexpr float kSkippedTop = 296.0f;
constexpr float kSkippedRow = 88.0f;
constexpr int kSkippedRows = 7;
constexpr float kSkippedViewH = kSkippedRow * kSkippedRows;
constexpr float kSkippedFadeH = 44.0f;
constexpr float kSkippedX = kDetailPanel.x + 48.0f;
constexpr float kSkippedW = kDetailPanel.w - 96.0f;

const TourStep kTour[] = {
    {1.0f, 0, Direction::none, "list"}, // Songs: Check for song updates
    {0.6f, 0, Direction::down, nullptr},
    {0.8f, 0, Direction::none, "skipped"},
    {0.6f, 0, Direction::right, nullptr},
    {0.4f, bit(Action::confirm), Direction::none, nullptr},
    {0.8f, 0, Direction::none, "skipped-list"},
    {0.3f, 0, Direction::down, nullptr},
    {0.6f, 0, Direction::none, "skipped-list-down"},
    {0.4f, bit(Action::back), Direction::none, nullptr}, // closes the list
    {0.3f, 0, Direction::left, nullptr},                 // back to the settings
    {0.6f, 0, Direction::down, nullptr},
    {0.8f, 0, Direction::none, "previews"},
    {0.3f, 0, Direction::down, nullptr},
    {0.6f, 0, Direction::none, "community"},
    {0.3f, 0, Direction::down, nullptr},
    {0.6f, 0, Direction::none, "automatic"},
    {0.3f, 0, Direction::down, nullptr},
    {0.6f, 0, Direction::none, "personal"},
    {0.6f, 0, Direction::down, nullptr},
    {0.8f, 0, Direction::none, "microphones"},
    {0.6f, 0, Direction::down, nullptr},
    {0.8f, 0, Direction::none, "lyrics-timing"},
    {0.6f, 0, Direction::down, nullptr},
    {0.8f, 0, Direction::none, "note-names"},
    {0.6f, 0, Direction::down, nullptr},
    {0.8f, 0, Direction::none, "show-others"},
    {0.6f, 0, Direction::down, nullptr},
    {0.8f, 0, Direction::none, "online"},
    {0.6f, 0, Direction::down, nullptr},
    {0.7f, 0, Direction::none, "countdowns"},
    {.6f, 0, Direction::down, nullptr},
    {0.7f, 0, Direction::none, "menu-sounds"},
    {0.6f, 0, Direction::down, nullptr},
    {0.7f, 0, Direction::none, "confirm"},
    {0.6f, 0, Direction::down, nullptr},
    {0.7f, 0, Direction::none, "rumble"},
    {0.6f, 0, Direction::down, nullptr},
    {0.7f, 0, Direction::none, "codecs"},
    {0.6f, 0, Direction::down, nullptr},
    {0.7f, 0, Direction::none, "resolution"},
    {0.3f, 0, Direction::right, nullptr},
    {0.6f, 0, Direction::none, "options"},
    {0.3f, 0, Direction::left, nullptr},
    {0.6f, 0, Direction::down, nullptr},
    {0.7f, 0, Direction::none, "decoding"},
    {0.6f, 0, Direction::down, nullptr},
    {0.7f, 0, Direction::none, "highest"},
    {0.6f, 0, Direction::down, nullptr},
    {0.7f, 0, Direction::none, "sign-in"},
    {0.6f, 0, Direction::down, nullptr},
    {0.7f, 0, Direction::none, "backup"},
    {0.6f, 0, Direction::down, nullptr},
    {0.7f, 0, Direction::none, "sign-out"},
    {0.6f, 0, Direction::down, nullptr},
    {0.7f, 0, Direction::none, "about"},
    {0.6f, 0, Direction::down, nullptr},
    {0.7f, 0, Direction::none, "about-scrolled"},
};

} // namespace

SettingsScreen::SettingsScreen(Context &context) : context_(context)
{
    // The video-app entries are gone (Autoplay next video, Up next,
    // SponsorBlock, Restricted mode, Location, Stats for nerds): no screen of
    // GoldenNote uses them. Their saved values stay in Settings untouched.
    entries_ = {
        {kSongsCheck, "Songs", "Check for song updates"},
        {kSongsSkipped, nullptr, "Skipped songs"},
        {kSongPreviews, nullptr, "Song previews"},
        {kCommunity, nullptr, "Community catalogue"},
        {kAutomatic, nullptr, "Automatic song updates"},
        {kSongsRescan, nullptr, "Rescan personal songs"},
        {kMicrophones, "Singing", "Microphones"},
        {kLyricsTiming, nullptr, "Lyrics timing"},
        {kNoteNames, nullptr, "Note names"},
        {kShowOthers, nullptr, "Show others' singing"},
        {kOnline, nullptr, "Online rooms"},
        {kCountdown, nullptr, "Vocal countdowns"},
        {kMenuSounds, "Sound", "Menu sounds"},
        {kSwapConfirm, "Controller", "Confirm button"},
        {kHaptics, nullptr, "Rumble"},
        {kCodecAvc, "Video", "Video codecs"},
        {kMaxHeight, nullptr, "Maximum resolution"},
#if !defined(__PS4__)
        {kDecodeMode, nullptr, "Decoding"},
        {kPreferHighestResolution, nullptr, "Prefer highest resolution"},
#endif
        {kSignIn, "YouTube account", "Sign in"},
        {kSaveAccount, nullptr, "Back up sign-in"},
        {kSignOut, nullptr, "Sign out"},
        {kAbout, "About", "About GoldenNote"},
    };
    if (yt::update::feed_enabled())
        entries_.push_back({kCheckUpdates, nullptr, "Check for updates"});
    list_scroll_.snap(0.0f);
}

void SettingsScreen::enter()
{
    if (entries_[list_focus_].id != kMicrophones)
        list_focus_ = 0;
    in_options_ = false;
    skipped_open_ = false;
    about_first_ = 0;
    list_scroll_.snap(0.0f);
}

void SettingsScreen::leave()
{
    stop_timing();
}

void SettingsScreen::start_timing()
{
    timing_open_ = true;
    pulse_.reset();
    mark_ = 0;
    unheard_ = 0;
    if (context_.mixer == nullptr)
        return;
    for (std::int64_t old; context_.mixer->pulse_time(old);)
    {
    }
    context_.mixer->set_pulse(true);
}

void SettingsScreen::stop_timing()
{
    if (timing_open_ && context_.mixer != nullptr)
        context_.mixer->set_pulse(false);
    timing_open_ = false;
}

int SettingsScreen::option_count(int id) const
{
    switch (id)
    {
    case kCodecAvc:
#if defined(__PS4__)
        return 2; // H.264 and VP9 only (no AV1 on PS4)
#else
        return 3;
#endif
    case kDecodeMode:
    case kSongPreviews:
    case kNoteNames:
        return 3;
    case kMaxHeight:
#if defined(__PS4__)
        return 2; // 720p and 1080p only on PS4
#else
        return 4;
#endif
    case kMenuSounds:
        return kMenuVolumeCount;
    case kSignIn:
    case kSaveAccount:
    case kSignOut:
    case kCheckUpdates:
    case kSongsCheck:
    case kSongsRescan:
    case kSongsSkipped:
        return 1;
    case kAbout:
    case kMicrophones:
    case kLyricsTiming:
        return 0; // another screen or a test, nothing to choose here
    default:
        return 2; // On / Off
    }
}

std::string SettingsScreen::option_label(int id, int index) const
{
    switch (id)
    {
    case kCodecAvc:
    {
        static const char *const kLabels[] = {"AVC (H.264)", "VP9", "AV1"};
        return kLabels[index];
    }
    case kMaxHeight:
    {
        static const char *const kLabels[] = {"720p", "1080p", "1440p", "2160p"};
        return kLabels[index];
    }
    case kDecodeMode:
    {
        static const char *const kLabels[] = {"Software", "Auto", "Hardware"};
        return kLabels[index];
    }
    case kSwapConfirm:
        return ui::button_name(index == 0 ? ui::Button::cross : ui::Button::circle);
    case kSongPreviews:
    {
        static const char *const labels[] = {"On", "Muted", "Off"};
        return labels[index];
    }
    case kNoteNames:
    {
        static const char *const labels[] = {"Off", "Song's notes", "Song's and yours"};
        return labels[index];
    }
    case kMenuSounds:
    {
        static const char *const kLabels[] = {"Off", "Quiet", "Normal", "Loud"};
        return kLabels[index];
    }
    case kSignIn:
        return context_.service.signed_in() ? "Signed in" : "Sign in now";
    case kSaveAccount:
        return "Back up now";
    case kSignOut:
        return context_.service.signed_in() ? "Sign out" : "Not signed in";
    case kCheckUpdates:
        return "Check now";
    case kSongsCheck:
        if (!context_.settings.community_songs)
            return "Catalogue off";
        if (context_.songs && context_.songs->progress().syncing)
            return context_.songs->progress().label();
        return "Check now";
    case kSongsRescan:
    {
        const SongLibrary *songs = context_.songs;
        if (songs == nullptr || !songs->progress().scanning)
            return "Rescan now";
        const SongLibrary::Progress progress = songs->progress();
        if (progress.syncing)
            return "Updating community songs...";
        if (!progress.walk_done)
            return "Scanning\u2026 " + std::to_string(progress.files_found) + " found";
        return "Scanning\u2026 " + std::to_string(progress.files_done) + " of " +
               std::to_string(progress.files_found);
    }
    case kSongsSkipped:
    {
        const std::size_t count =
            context_.songs != nullptr ? context_.songs->library()->skipped().size() : 0;
        return count == 0 ? std::string("None") : "Show the list (" + std::to_string(count) + ")";
    }
    default:
        return index == 0 ? "On" : "Off";
    }
}

bool SettingsScreen::option_checked(int id, int index) const
{
    const Settings &set = context_.settings;
    switch (id)
    {
    case kCodecAvc:
        return index == 0 ? set.codec_avc : index == 1 ? set.codec_vp9 : set.codec_av1;
    case kMaxHeight:
        return height_to_index(set.max_height) == index;
    case kDecodeMode:
        return decode_mode_to_index(set.decode_mode) == index;
    case kPreferHighestResolution:
        return set.prefer_highest_resolution == (index == 0);
    case kHaptics:
        return set.haptics == (index == 0);
    case kCommunity:
        return set.community_songs == (index == 0);
    case kAutomatic:
        return set.automatic_song_updates == (index == 0);
    case kShowOthers:
        return set.show_others == (index == 0);
    case kCountdown:
        return set.countdowns == (index == 0);
    case kOnline:
        return set.online_enabled == (index == 0);
    case kSwapConfirm:
        return set.swap_confirm == (index == 1);
    case kSongPreviews:
        return static_cast<int>(set.song_previews) == index;
    case kNoteNames:
        return static_cast<int>(set.note_names) == index;
    case kMenuSounds:
        return menu_volume_index(set.ui_volume) == index;
    case kSignIn:
        return context_.service.signed_in();
    default:
        return false; // actions carry no check
    }
}

int SettingsScreen::first_checked(int id) const
{
    for (int i = 0; i < option_count(id); ++i)
    {
        if (option_checked(id, i))
            return i;
    }
    return 0;
}

std::string SettingsScreen::description(int id) const
{
    switch (id)
    {
    case kCodecAvc:
        return "Choose which video formats to allow. Keep at least one on.";
    case kMaxHeight:
        return "Lower this if songs keep stopping to load.";
    case kDecodeMode:
        return "Try Auto if video stutters. Try Software if the picture breaks up.";
    case kAbout:
    {
        const auto version = yt::update::snapshot().current_version;
        return "Version " + (version.empty() ? std::string("unknown") : version) + "      Build " +
               yt::log::build_stamp();
    }
    case kPreferHighestResolution:
        return "Let AVC and VP9 use your full resolution limit. AV1 stays at 1080p or below.";
    case kHaptics:
        return "Feel a buzz when typing or when song setup blocks a change.";
    case kSwapConfirm:
        return "Choose which button confirms. The other goes back.";
    case kSongPreviews:
        return "Preview songs with sound, mute them or turn previews off.";
    case kCountdown:
        return "Show the time until singing starts or resumes after an instrumental break.";
    case kMenuSounds:
        return "Set the volume of menu sounds.";
    case kSignIn:
        return "YouTube may ask you to sign in for some songs.";
    case kSaveAccount:
        return "Save a copy of your YouTube sign-in. Keep the file private.";
    case kSignOut:
        return "Sign out of YouTube in GoldenNote and remove saved sign-in details.";
    case kCheckUpdates:
        return "Check for a newer version of GoldenNote.";
    case kCommunity:
        return "Show community songs alongside your own. Your songs take priority.";
    case kAutomatic:
        return "Check for new and updated charts when GoldenNote starts.";
    case kSongsCheck:
        if (!context_.settings.community_songs)
            return "Turn on Community catalogue to check for updates.";
        if (context_.songs)
            return "Community songs: " + std::to_string(context_.songs->progress().community) +
                   "     Personal songs: " + std::to_string(context_.songs->personal_count());
        return {};
    case kSongsRescan:
    {
        return context_.songs ? context_.songs->summary().settings : "0 songs";
    }
    case kMicrophones:
        return std::string("Add phones, choose who sings, calibrate. Press ") +
               karaoke::confirm_name(context_.settings) + ".";
    case kLyricsTiming:
        return "Move the marks until each one meets the line exactly when you hear the click.";
    case kNoteNames:
        return "Show the notes the song wants on the bars, and the note each singer hits.";
    case kShowOthers:
        return "In online rooms, draw what the others sing on your notes, a little later.";
    case kOnline:
        return "Sing together with other consoles. Turning this off forgets your online names and "
               "saved room.";
    case kSongsSkipped:
        return "See song files and folders that could not be read, and duplicates.";
    default:
        return {};
    }
}

std::string SettingsScreen::note(int id) const
{
    switch (id)
    {
    case kSignIn:
        return context_.service.signed_in() ? "" : "Enter the code on your phone or computer.";
    case kCodecAvc:
    case kMaxHeight:
    case kDecodeMode:
    case kPreferHighestResolution:
        return "Applies to the next song.";
    case kSaveAccount:
    {
        if (!context_.service.signed_in())
            return "Not signed in.";
        const std::string backup = folders::format_display_path(
            ::karaoke::join_path(context_.data_root, "auth.json.backup"));
        return "Saves to /app0/yt-token.json if possible, otherwise to " + backup + ".";
    }
    case kSongsCheck:
    {
        const auto stamp = context_.songs ? context_.songs->progress().last_update : 0;
        if (stamp <= 0)
            return "No community songs downloaded yet.";
        const auto minutes = (std::time(nullptr) - stamp) / 60;
        if (minutes < 1)
            return "Last updated just now";
        if (minutes < 60)
            return "Last updated " + std::to_string(minutes) + " min ago";
        if (minutes < 1440)
            return "Last updated " + std::to_string(minutes / 60) + " hr ago";
        return "Last updated " + std::to_string(minutes / 1440) +
               (minutes < 2880 ? " day ago" : " days ago");
    }
    case kAutomatic:
        return "Turn this off to update manually. Downloaded songs stay available.";
    case kCommunity:
        return "Turning this off hides downloaded charts and stops song updates.";
    case kSongsRescan:
    {
        const std::string folder = (context_.songs && !context_.songs->song_folder().empty())
                                       ? folders::format_display_path(context_.songs->song_folder())
                                       : std::string("/data/GoldenNote/songs");
        return "Put song folders in " + folder + ", one folder per song.";
    }
    case kOnline:
        return "Only made-up names, scores and notes are sent, never voice or PSN details.";
    case kCheckUpdates:
    {
        const yt::update::Snapshot snapshot = yt::update::snapshot();
        return snapshot.current_version.empty() ? std::string()
                                                : "Running version " + snapshot.current_version;
    }
    default:
        return {};
    }
}

void SettingsScreen::choose(int id, int index, ui::Feedback &feedback)
{
    Settings &set = context_.settings;
    switch (id)
    {
    case kCodecAvc:
    {
        bool *codec = index == 0 ? &set.codec_avc : index == 1 ? &set.codec_vp9 : &set.codec_av1;
        const int enabled =
            (set.codec_avc ? 1 : 0) + (set.codec_vp9 ? 1 : 0) + (set.codec_av1 ? 1 : 0);
        // Turning off the last enabled codec must not stick.
        if (*codec && enabled <= 1)
        {
            context_.toasts.push(ui::StatusKind::warning, "Keep at least one video format on");
            feedback.play(audio::Cue::error);
            return;
        }
        *codec = !*codec;
        break;
    }
    case kMaxHeight:
        set.max_height = index_to_height(index);
        break;
    case kDecodeMode:
        set.decode_mode = index_to_decode_mode(index);
        break;
    case kPreferHighestResolution:
        set.prefer_highest_resolution = index == 0;
        break;
    case kHaptics:
        set.haptics = index == 0;
        break;
    case kShowOthers:
        set.show_others = index == 0;
        break;
    case kOnline:
        set.online_enabled = index == 0;
        if (!set.online_enabled)
            context_.toasts.push(ui::StatusKind::info, "Online turned off",
                                 "Names and saved rooms cleared");
        break;
    case kSwapConfirm:
        set.swap_confirm = index == 1;
        break;
    case kSongPreviews:
        set.song_previews = static_cast<PreviewMode>(index);
        break;
    case kCountdown:
        set.countdowns = index == 0;
        break;
    case kNoteNames:
        set.note_names = static_cast<NoteNames>(index);
        break;
    case kMenuSounds:
        set.ui_volume = kMenuVolumes[index];
        break;
    case kSignIn:
        if (context_.service.signed_in())
            context_.toasts.push(ui::StatusKind::info, "Already signed in");
        else
            context_.nav.start_login = true;
        feedback.play(audio::Cue::select);
        return;
    case kSaveAccount:
    {
        // The sandbox copy in /download0 survives reboots and re-jailbreaks;
        // this writes the second copy the user can carry to a new install.
        std::string where;
        if (!context_.service.signed_in())
            context_.toasts.push(ui::StatusKind::warning, "Not signed in");
        else if (context_.service.export_token(&where))
            context_.toasts.push(ui::StatusKind::success, "Sign-in backed up", where);
        else
            context_.toasts.push(ui::StatusKind::warning, "Could not back up your sign-in", where);
        feedback.play(audio::Cue::select);
        return;
    }
    case kSignOut:
    {
        const bool was_signed_in = context_.service.signed_in();
        if (was_signed_in)
            context_.nav.sign_out = true;
        context_.toasts.push(ui::StatusKind::info, was_signed_in ? "Signed out" : "Not signed in");
        feedback.play(audio::Cue::select);
        return;
    }
    case kCommunity:
    case kAutomatic:
        if (id == kCommunity)
            set.community_songs = index == 0;
        else
            set.automatic_song_updates = index == 0;
        if (context_.songs)
            context_.songs->set_community(set.community_songs, set.automatic_song_updates);
        break;
    case kSongsCheck:
        if (!set.community_songs)
        {
            context_.toasts.push(ui::StatusKind::info, "Turn on Community catalogue first");
            return;
        }
        if (context_.songs && !context_.songs->progress().syncing)
        {
            context_.songs->rescan(true);
            context_.toasts.push(ui::StatusKind::info, "Checking for song updates");
        }
        feedback.play(audio::Cue::select);
        return;
    case kSongsRescan:
        if (context_.songs != nullptr)
        {
            // A rescan while one runs is remembered by the library and follows it.
            context_.songs->rescan();
            context_.toasts.push(ui::StatusKind::info, "Looking for songs");
        }
        feedback.play(audio::Cue::select);
        return;
    case kSongsSkipped:
        if (context_.songs != nullptr && !context_.songs->library()->skipped().empty())
        {
            skipped_open_ = true;
            skipped_focus_ = 0;
            skipped_scroll_.snap(0.0f);
            feedback.play(audio::Cue::modal_open);
        }
        else
        {
            feedback.play(audio::Cue::error, 1.0f, 0.0f, 0.6f);
        }
        return;
    case kCheckUpdates:
        if (!yt::update::feed_enabled())
        {
            // Self-update is off until GoldenNote has its own release feed.
            context_.toasts.push(ui::StatusKind::info, "No update feed yet",
                                 "Updates come with new builds for now");
            feedback.play(audio::Cue::select);
            return;
        }
        // The check runs in the background; update() reports how it settled.
        yt::update::check();
        update_watching_ = true;
        update_watch_revision_ = yt::update::revision();
        feedback.play(audio::Cue::select);
        return;
    default:
        return;
    }
    feedback.play(audio::Cue::toggle);
    context_.settings_changed = true;
}

float SettingsScreen::row_top(int index) const
{
    float y = 0.0f;
    for (int i = 0; i <= index && i < static_cast<int>(entries_.size()); ++i)
    {
        if (entries_[static_cast<std::size_t>(i)].section != nullptr)
            y += tv::kSetSection;
        if (i < index)
            y += tv::kSetRowPitch;
    }
    return y;
}

float SettingsScreen::list_total_height() const
{
    if (entries_.empty())
        return 0.0f;
    return row_top(static_cast<int>(entries_.size()) - 1) + tv::kSetRow;
}

bool SettingsScreen::is_action(int id) const
{
    switch (id)
    {
    case kSongsCheck:
    case kSongsRescan:
    case kSongsSkipped:
    case kSignIn:
    case kSaveAccount:
    case kSignOut:
    case kCheckUpdates:
        return true;
    default:
        return false;
    }
}

int SettingsScreen::step_list(int from, int direction) const
{
    const int next = from + direction;
    return next >= 0 && next < static_cast<int>(entries_.size()) ? next : from;
}

void SettingsScreen::update_skipped(const InputFrame &input, ui::Feedback &feedback)
{
    const int count = context_.songs != nullptr
                          ? static_cast<int>(context_.songs->library()->skipped().size())
                          : 0;
    if (input.is_pressed(Action::back) || input.nav == Direction::left || count == 0)
    {
        skipped_open_ = false;
        feedback.play(audio::Cue::modal_close);
        return;
    }
    int next = skipped_focus_;
    if (input.nav == Direction::up)
        next -= 1;
    else if (input.nav == Direction::down)
        next += 1;
    else if (input.is_pressed(Action::page_prev))
        next -= kSkippedRows;
    else if (input.is_pressed(Action::page_next))
        next += kSkippedRows;
    next = std::clamp(next, 0, count - 1);
    if (next != skipped_focus_)
    {
        skipped_focus_ = next;
        feedback.play(audio::Cue::focus);
    }
    skipped_focus_ = std::min(skipped_focus_, count - 1);
}

void SettingsScreen::update_timing(const InputFrame &input, float dt, ui::Feedback &feedback)
{
    Settings &set = context_.settings;
    if (input.is_pressed(Action::back) || input.is_pressed(Action::confirm))
    {
        stop_timing();
        feedback.play(audio::Cue::back);
        return;
    }
    if (input.target == 300 && (input.pointer.drag || input.pointer.click))
    {
        set.lyrics_ms = (int(input.fraction * 60 + .5f) - 30) * 10;
        set.lyrics_set = true;
        context_.settings_changed = true;
    }
    // Silent, unlike other sliders: only the click shall be heard.
    if (input.nav == Direction::left || input.nav == Direction::right)
        context_.settings_changed |= set.move_lyrics(input.nav == Direction::left ? -1 : 1);
    else if (input.is_pressed(Action::west))
    {
        set.reset_lyrics();
        context_.settings_changed = true;
    }
    unheard_ += dt;
    if (context_.mixer != nullptr)
        for (std::int64_t us; context_.mixer->pulse_time(us);)
        {
            pulse_.heard(us);
            unheard_ = 0;
        }
    // The same sum as a song's picture.
    if (pulse_.known())
        mark_ = pulse_.position(context_.voice->now_us() - set.lyrics_ms * std::int64_t{1000});
}

void SettingsScreen::draw_timing(gfx::DrawList &list, const Context &context) const
{
    namespace song = karaoke::performance;
    const KaraokePalette &p = karaoke_palette();
    const gfx::Rect track{kDetailPanel.x + 48, 500, kDetailPanel.w - 96, 168};
    list.rounded_rect(track, 26, p.background_top);
    list.bordered_rect(track, 26, gfx::Color{0, 0, 0, 0}, 2,
                       karaoke_theme().outline.with_alpha(.75f));
    const bool silent = timing_open_ && unheard_ > 2;
    if (silent)
        ui::text(list, context.fonts.semibold, "No sound from the game", track.cx(),
                 track.cy() + 12, 34, p.warning, gfx::Align::center);
    else
    {
        // At the notes' speed, from the same side.
        const float apart = song::pixelsPerSecond * float(PulseClock::kPeriodUs * 1e-6);
        const double past = mark_ - std::round(mark_); // since the nearest mark met the line
        const float met = !timing_open_ ? 0.f : std::clamp(1 - float(std::abs(past)) * 8, 0.f, 1.f);
        const gfx::Rect now{track.cx() - 2, track.y + 14, 4, track.h - 28};
        list.push_clip(track.inset(2));
        list.glow(now, 2, 15 + 20 * met, p.accent2);
        list.rounded_rect(now, 2, p.text);
        for (int n = -2; n <= 2; ++n)
        {
            const float x = track.cx() + float(n - past) * apart;
            list.circle(x, track.cy(), 24, p.background_top);
            list.circle(
                x, track.cy(), 21,
                gfx::mix(p.accent, p.text, n == 0 ? met : 0).with_alpha(timing_open_ ? 1 : .6f));
        }
        list.pop_clip();
    }
    if (timing_open_)
    {
        targets.add({kDetailCx - 330, 705, 660, 80}, 300, Action::count, true);
        list.rounded_rect({kDetailCx - 330, 790, 660, 5}, 2, p.background_top);
        list.circle(kDetailCx + context.settings.lyrics_ms * 1.1f, 792, 9, p.accent2);
        targets.add({kDetailCx - 355, 705, 75, 80}, 301, Action::left);
        targets.add({kDetailCx + 280, 705, 75, 80}, 302, Action::right);
    }
    mics::draw_choice(list, context, lyrics_timing_words(context.settings.lyrics_ms),
                      kDetailCx - 330, kDetailCx + 330, 764, 56, tv::kInk, timing_open_ ? 1 : 0);
    ui::paragraph(list, context.fonts.regular,
                  timing_open_ ? "Left: earlier      Right: later"
                               : "For the lyrics and notes of every song. You can also change it "
                                 "while you sing, in the pause menu.",
                  kDetailCx, 832, 27, tv::kSetDescW, 36, gfx::mix(p.text_muted, p.text, .5f), 2,
                  gfx::Align::center);
}

void SettingsScreen::update(const InputFrame &input, float dt, ui::Feedback &feedback)
{
    clock_ += dt;
    if (skipped_open_)
    {
        hint_ = std::string("Up / Down: scroll      ") + ui::button_name(ui::Button::l1) + " / " +
                ui::button_name(ui::Button::r1) + ": page      " +
                karaoke::back_name(context_.settings) + ": close";
        hints_[0] = {ui::Button::dpad, "Scroll"};
        hints_[1] = {ui::Button::l1, "Page", ui::Button::r1};
        hints_[2] = {karaoke::back_button(context_.settings), "Close"};
        hint_count_ = 3;
        update_skipped(input, feedback);
        const float total_h =
            context_.songs != nullptr
                ? static_cast<float>(context_.songs->library()->skipped().size()) * kSkippedRow
                : 0.0f;
        const float focus_top = static_cast<float>(skipped_focus_) * kSkippedRow;
        const ScrollEdge edge =
            settings_scroll_edge(focus_top, focus_top + kSkippedRow, total_h, kSkippedViewH,
                                 skipped_scroll_.target, skipped_scroll_.value, kSkippedFadeH);
        skipped_scroll_.target = edge.target;
        skipped_scroll_.update(dt, 14.0f);
        return;
    }
    if (!timing_open_ && input.target >= 0)
    {
        if (input.target == 200)
        {
            if (input.pointer.click || input.pointer.drag)
            {
                list_focus_ = int(input.fraction * (entries_.size() - 1) + .5f);
                in_options_ = false;
            }
        }
        else if (input.target >= 100)
        {
            in_options_ = true;
            option_focus_ = input.target - 100;
        }
        else
        {
            in_options_ = false;
            list_focus_ = input.target;
        }
    }
    const int id = entries_[static_cast<std::size_t>(list_focus_)].id;
    const int count = option_count(id);
    if (timing_open_)
        update_timing(input, dt, feedback);
    else if (!in_options_)
    {
        if (input.nav == Direction::up || input.nav == Direction::down)
        {
            const int step = input.nav == Direction::down ? 1 : -1;
            const int next = step_list(list_focus_, step);
            if (id == kAbout && about_first_ + step >= 0 && about_first_ + step <= kAboutLast)
            {
                about_first_ += step;
                feedback.play(audio::Cue::focus);
            }
            else if (next != list_focus_)
            {
                about_first_ = 0;
                list_focus_ = next;
                feedback.play(audio::Cue::focus);
            }
        }
        else if (input.is_pressed(Action::back))
        {
            context_.nav.go_to = true;
            context_.nav.screen_index = static_cast<int>(kHomeScreen);
            feedback.play(audio::Cue::back);
        }
        else if (id == kMicrophones &&
                 (input.nav == Direction::right || input.is_pressed(Action::confirm)))
        {
            context_.nav.go_to = true;
            context_.nav.screen_index = static_cast<int>(kMicrophonesScreen);
            context_.mics_return = static_cast<int>(kSettingsScreen);
        }
        else if (id == kLyricsTiming &&
                 (input.nav == Direction::right || input.is_pressed(Action::confirm)))
        {
            start_timing();
            feedback.play(audio::Cue::focus);
        }
        else if (count > 0 && (input.nav == Direction::right || input.is_pressed(Action::confirm)))
        {
            in_options_ = true;
            option_focus_ = first_checked(id);
            feedback.play(audio::Cue::focus);
        }
    }
    else
    {
        if (input.nav == Direction::left || input.is_pressed(Action::back))
        {
            in_options_ = false;
            feedback.play(audio::Cue::back);
        }
        else if (input.nav == Direction::up && option_focus_ > 0)
        {
            --option_focus_;
            feedback.play(audio::Cue::focus);
        }
        else if (input.nav == Direction::down && option_focus_ + 1 < count)
        {
            ++option_focus_;
            feedback.play(audio::Cue::focus);
        }
        else if (input.is_pressed(Action::confirm))
        {
            choose(id, option_focus_, feedback);
        }
    }

    const int focused = entries_[static_cast<std::size_t>(list_focus_)].id;
    const std::string back = karaoke::back_name(context_.settings);
    const ui::Button ok_btn = karaoke::confirm_button(context_.settings);
    const ui::Button back_btn = karaoke::back_button(context_.settings);
    if (timing_open_)
    {
        hint_ = std::string("Left: earlier      Right: later      ") +
                ui::button_name(ui::Button::square) + ": reset      " + back + ": done";
        hints_[0] = {ui::Button::dpad, "Earlier, later"};
        hints_[1] = {ui::Button::square, "Reset"};
        hints_[2] = {back_btn, "Done"};
        hint_count_ = 3;
    }
    else if (focused == kAbout)
    {
        hint_ =
            std::string(about_first_ < kAboutLast ? "Down: more      " : "Up: scroll back      ") +
            back + ": Home";
        hints_[0] = {ui::Button::dpad, about_first_ < kAboutLast ? "More" : "Scroll"};
        hints_[1] = {back_btn, "Home"};
        hint_count_ = 2;
    }
    else if (in_options_)
    {
        hint_ = std::string(karaoke::confirm_name(context_.settings)) + ": choose      " + back +
                ": back";
        hints_[0] = {ok_btn, "Choose"};
        hints_[1] = {back_btn, "Back"};
        hint_count_ = 2;
    }
    else
    {
        hint_ =
            (focused == kMicrophones
                 ? std::string(karaoke::confirm_name(context_.settings)) + ": open      "
             : focused == kLyricsTiming
                 ? std::string(karaoke::confirm_name(context_.settings)) + ": test and change      "
                 : std::string(option_count(focused) > 0 ? "Right: options      " : "")) +
            back + ": Home";
        hint_count_ = 0;
        if (focused == kMicrophones)
            hints_[hint_count_++] = {ok_btn, "Open"};
        else if (focused == kLyricsTiming)
            hints_[hint_count_++] = {ok_btn, "Test and change"};
        else if (option_count(focused) > 0)
            hints_[hint_count_++] = {ok_btn, "Options"};
        hints_[hint_count_++] = {back_btn, "Home"};
    }

    // Keep the focused row (and its section heading, if any) clear of the top/bottom fade edges.
    const float focus_top =
        row_top(list_focus_) - (entries_[static_cast<std::size_t>(list_focus_)].section != nullptr
                                    ? tv::kSetSection
                                    : 0.0f);
    const float focus_bottom = row_top(list_focus_) + tv::kSetRow;
    const ScrollEdge edge =
        settings_scroll_edge(focus_top, focus_bottom, list_total_height(), kListViewH,
                             list_scroll_.target, list_scroll_.value, kListFadeH);
    list_scroll_.target = edge.target;
    list_scroll_.update(dt, 14.0f);

    if (!update_watching_)
        return;
    const std::uint64_t revision = yt::update::revision();
    if (revision == update_watch_revision_)
        return;
    update_watch_revision_ = revision;
    const yt::update::Snapshot snapshot = yt::update::snapshot();
    switch (snapshot.state)
    {
    case yt::update::State::idle:
    case yt::update::State::checking:
        break; // still working
    case yt::update::State::up_to_date:
        update_watching_ = false;
        context_.toasts.push(ui::StatusKind::success, "Up to date",
                             snapshot.current_version.empty()
                                 ? std::string("This is the newest version")
                                 : "Version " + snapshot.current_version);
        break;
    case yt::update::State::no_release:
        // The repository has no published release yet: nothing to update to, and
        // nothing to retry - report it once, like "up to date".
        update_watching_ = false;
        context_.toasts.push(ui::StatusKind::success, "No release published yet",
                             "Nothing to update to");
        break;
    case yt::update::State::available:
        update_watching_ = false;
        context_.toasts.push(ui::StatusKind::info, "Update available",
                             "Version " + snapshot.latest_version);
        break;
    case yt::update::State::failed:
        update_watching_ = false;
        context_.toasts.push(ui::StatusKind::warning, "Update check failed", snapshot.error);
        break;
    default: // downloading or staged: the app's own card owns that
        update_watching_ = false;
        break;
    }
}

void SettingsScreen::draw_skipped(ui::Canvas &canvas, const Context &context) const
{
    gfx::DrawList &list = canvas.list;
    const KaraokePalette &p = karaoke_palette();
    const gfx::Color note_ink = gfx::mix(p.text_muted, p.text, 0.50f);
    const ::karaoke::Library &library = *context.songs->library();
    const std::vector<::karaoke::SkippedChart> &skipped = library.skipped();
    ui::text(list, context.fonts.display, "Skipped songs", kSkippedX, kDetailPanel.y + 68.0f, 42.0f,
             tv::kInk);
    const std::string count =
        std::to_string(skipped_focus_ + 1) + " of " + std::to_string(skipped.size());
    ui::text(list, context.fonts.regular, count, kSkippedX + kSkippedW, kDetailPanel.y + 68.0f,
             26.0f, note_ink, gfx::Align::right);
    const float total_h = static_cast<float>(skipped.size()) * kSkippedRow;
    const ScrollEdge edge = settings_scroll_edge(
        static_cast<float>(skipped_focus_) * kSkippedRow,
        static_cast<float>(skipped_focus_ + 1) * kSkippedRow, total_h, kSkippedViewH,
        skipped_scroll_.target, skipped_scroll_.value, kSkippedFadeH);
    list.push_clip({kSkippedX - 20.0f, kSkippedTop, kSkippedW + 40.0f, kSkippedViewH});
    for (int i = 0; i < static_cast<int>(skipped.size()); ++i)
    {
        const float top = kSkippedTop + static_cast<float>(i) * kSkippedRow - skipped_scroll_.value;
        if (top + kSkippedRow < kSkippedTop || top > kSkippedTop + kSkippedViewH)
            continue;
        const ::karaoke::SkippedChart &chart = skipped[static_cast<std::size_t>(i)];
        const bool focused = i == skipped_focus_;
        if (focused)
            list.rounded_rect(
                {kSkippedX - 20.0f, top + 2.0f, kSkippedW + 40.0f, kSkippedRow - 8.0f}, 14.0f,
                tv::kFocusPill);
        const std::string root =
            chart.root >= 0 && static_cast<std::size_t>(chart.root) < library.roots().size()
                ? library.roots()[static_cast<std::size_t>(chart.root)]
                : std::string();
        const std::string path = ::karaoke::join_path(root, chart.path);
        const gfx::Color ink = focused ? tv::kOnFocus : tv::kInk;
        const float room = kSkippedW;
        ui::text(list, context.fonts.semibold,
                 context.fonts.semibold.font != nullptr
                     ? context.fonts.semibold.font->fit(path, 27.0f, room)
                     : path,
                 kSkippedX, top + 36.0f, 27.0f, ink);
        ui::text(list, context.fonts.regular,
                 context.fonts.regular.font != nullptr
                     ? context.fonts.regular.font->fit(chart.message, 25.0f, room)
                     : chart.message,
                 kSkippedX, top + 68.0f, 25.0f, focused ? tv::kOnFocus : note_ink);
    }
    if (edge.top_fade > 0.001f)
        list.gradient_rect({kSkippedX - 20.0f, kSkippedTop, kSkippedW + 40.0f, kSkippedFadeH}, 0.0f,
                           p.panel_solid.with_alpha(edge.top_fade), p.panel_solid.with_alpha(0.0f));
    if (edge.bottom_fade > 0.001f)
        list.gradient_rect({kSkippedX - 20.0f, kSkippedTop + kSkippedViewH - kSkippedFadeH,
                            kSkippedW + 40.0f, kSkippedFadeH},
                           0.0f, p.panel_solid.with_alpha(0.0f),
                           p.panel_solid.with_alpha(edge.bottom_fade));
    list.pop_clip();
}

void SettingsScreen::draw(const Context &context, Frame &frame) const
{
    ui::Canvas canvas{frame.scene, context.fonts, frame.glass_texture, clock_};
    gfx::DrawList &list = canvas.list;
    const KaraokePalette &p = karaoke_palette();
    const ui::Theme &theme = karaoke_theme();
    const gfx::Color note_ink = gfx::mix(p.text_muted, p.text, 0.50f);

    ui::text(list, context.fonts.display, "Settings", karaoke::kMarginX, 130.0f, 62.0f, tv::kInk);

    // Calm solid panels behind the list and detail content so drifting backdrop discs never cross
    // the text, while the stage remains visible around the margins and between panels.
    list.rounded_rect(kListPanel, kPanelRadius, p.panel_solid);
    list.bordered_rect(kListPanel, kPanelRadius, gfx::Color{0.0f, 0.0f, 0.0f, 0.0f}, 2.0f,
                       theme.outline.with_alpha(0.60f));
    list.rounded_rect(kDetailPanel, kPanelRadius, p.panel_solid);
    list.bordered_rect(kDetailPanel, kPanelRadius, gfx::Color{0.0f, 0.0f, 0.0f, 0.0f}, 2.0f,
                       theme.outline.with_alpha(0.60f));

    // ---- the list: headings and settings, the focused one on a plate ----
    const float focus_top =
        row_top(list_focus_) - (entries_[static_cast<std::size_t>(list_focus_)].section != nullptr
                                    ? tv::kSetSection
                                    : 0.0f);
    const ScrollEdge list_edge =
        settings_scroll_edge(focus_top, row_top(list_focus_) + tv::kSetRow, list_total_height(),
                             kListViewH, list_scroll_.target, list_scroll_.value, kListFadeH);
    if (!timing_open_ && !skipped_open_ && list_edge.max_scroll > 0)
    {
        gfx::Rect bar{kListPanel.x + kListPanel.w - 15, kListViewTop, 8, kListViewH};
        targets.add({bar.x - 5, bar.y, 18, bar.h}, 200, Action::count, true);
        list.rounded_rect(bar, 4, p.background_top);
        float h = bar.h * bar.h / list_total_height();
        list.rounded_rect(
            {bar.x,
             bar.y + (bar.h - h) * std::clamp(list_scroll_.value / list_edge.max_scroll, 0.f, 1.f),
             8, h},
            4, p.accent2);
    }
    list.push_clip({kListPanel.x + 8.0f, kListViewTop, kListPanel.w - 16.0f, kListViewH});
    for (int i = 0; i < static_cast<int>(entries_.size()); ++i)
    {
        const Entry &entry = entries_[static_cast<std::size_t>(i)];
        const float top = kListViewTop + row_top(i) - list_scroll_.value;
        const float item_top = entry.section != nullptr ? top - tv::kSetSection : top;
        if (top + tv::kSetRow < kListViewTop || item_top > kListViewBottom)
            continue;
        if (entry.section != nullptr)
            ui::text(list, context.fonts.semibold, ui::upper(entry.section), kListTextX,
                     top - tv::kSetSection * 0.36f, 24.0f, note_ink);
        if (!timing_open_ && !skipped_open_)
        {
            float y = std::max(top, kListViewTop);
            targets.add(
                {kListPlateX, y, kListPlateW, std::min(kListViewBottom, top + tv::kSetRow) - y}, i);
        }
        const bool focused = i == list_focus_;
        // The focused row is a light plate while the list has the focus, a
        // quiet one while its options do.
        if (focused)
            list.rounded_rect({kListPlateX, top, kListPlateW, tv::kSetRow}, 14.0f,
                              in_options_ || timing_open_ ? gfx::Color::rgb(0xffffff, 0.14f)
                                                          : tv::kFocusPill);
        const gfx::Color ink = focused && !in_options_ && !timing_open_ ? tv::kOnFocus : tv::kInk;
        const float room = kListPlateW - (kListTextX - kListPlateX) - 18.0f;
        ui::text(list, context.fonts.semibold,
                 context.fonts.semibold.font != nullptr
                     ? context.fonts.semibold.font->fit(entry.title, tv::kSubsText, room)
                     : std::string(entry.title),
                 kListTextX, top + tv::kSetRow * 0.5f + tv::kSubsText * 0.36f, tv::kSubsText, ink);
    }
    if (list_edge.top_fade > 0.001f)
        list.gradient_rect({kListPanel.x + 8.0f, kListViewTop, kListPanel.w - 16.0f, kListFadeH},
                           0.0f, p.panel_solid.with_alpha(list_edge.top_fade),
                           p.panel_solid.with_alpha(0.0f));
    if (list_edge.bottom_fade > 0.001f)
        list.gradient_rect(
            {kListPanel.x + 8.0f, kListViewBottom - kListFadeH, kListPanel.w - 16.0f, kListFadeH},
            0.0f, p.panel_solid.with_alpha(0.0f), p.panel_solid.with_alpha(list_edge.bottom_fade));
    list.pop_clip();

    if (skipped_open_ && context.songs != nullptr)
    {
        draw_skipped(canvas, context);
        return;
    }

    // ---- the detail pane: title, what it does, the options, a note ----
    const Entry &entry = entries_[static_cast<std::size_t>(list_focus_)];
    ui::text(list, context.fonts.display, entry.title, kDetailCx,
             tv::kSetTitleY + tv::kSetTitleSize * 0.36f, tv::kSetTitleSize, tv::kInk,
             gfx::Align::center);
    ui::paragraph(list, context.fonts.regular, description(entry.id), kDetailCx,
                  tv::kSetDescY + 29.0f * 0.36f, 29.0f, tv::kSetDescW, 40.0f, note_ink, 2,
                  gfx::Align::center);
    if (entry.id == kAbout)
    {
        for (int i = 0; i < kAboutVisible; ++i)
            ui::paragraph(list, context.fonts.regular, kAboutText[about_first_ + i], kDetailCx,
                          tv::kSetOptionY + 28 + i * tv::kSetOptionPitch, 28, tv::kSetDescW, 38,
                          tv::kInk, 2, gfx::Align::center);
        return;
    }
    if (entry.id == kLyricsTiming)
    {
        draw_timing(list, context);
        return;
    }
    const int count = option_count(entry.id);
    // A long list (Location) shows a window of it that follows the focus.
    const int shown = std::min(count, kVisibleOptions);
    const int focus_at = in_options_ ? option_focus_ : first_checked(entry.id);
    const int first = std::clamp(focus_at - shown / 2, 0, count - shown);
    const bool action_entry = is_action(entry.id);
    for (int i = first; i < first + shown; ++i)
    {
        const gfx::Rect pill{kOptionX,
                             tv::kSetOptionY + static_cast<float>(i - first) * tv::kSetOptionPitch,
                             tv::kSetOptionW, tv::kSetOptionH};
        targets.add(pill, 100 + i);
        const bool focused = in_options_ && i == option_focus_;
        if (action_entry)
        {
            draw_menu_button(list, context.fonts, pill, option_label(entry.id, i),
                             focused ? 1.0f : 0.0f, 34.0f, !context.settings.reduced_motion);
        }
        else
        {
            const float radius = pill.h * 0.5f;
            if (focused)
                ui::hard_shadow(list, pill, radius, theme, 1.0f);
            list.rounded_rect(pill, radius, focused ? tv::kFocusPill : tv::kPill);
            if (!focused)
                list.bordered_rect(pill, radius, gfx::Color{0.0f, 0.0f, 0.0f, 0.0f}, 2.0f,
                                   theme.outline.with_alpha(0.75f));
            const gfx::Color ink = focused ? tv::kOnFocus : tv::kInk;
            ui::text(list, context.fonts.semibold, option_label(entry.id, i), pill.x + 56.0f,
                     pill.cy() + 30.0f * 0.36f, 30.0f, ink);
            if (option_checked(entry.id, i))
            {
                // A check mark at the pill's right end.
                const float cx = pill.x + pill.w - 62.0f;
                const float cy = pill.cy();
                list.line(cx - 13.0f, cy, cx - 4.0f, cy + 10.0f, 4.0f, ink);
                list.line(cx - 4.0f, cy + 10.0f, cx + 14.0f, cy - 11.0f, 4.0f, ink);
            }
        }
    }
    // Small marks where the list goes on.
    if (first > 0)
        list.triangle({kDetailCx - 12.0f, tv::kSetOptionY - 30.0f, 24.0f, 14.0f}, note_ink);
    if (first + shown < count)
        list.triangle({kDetailCx - 12.0f,
                       tv::kSetOptionY + static_cast<float>(shown) * tv::kSetOptionPitch, 24.0f,
                       14.0f},
                      note_ink, 0.0f, 3.14159f);
    const std::string text = note(entry.id);
    if (!text.empty())
        ui::paragraph(list, context.fonts.regular, text, kDetailCx,
                      tv::kSetOptionY + static_cast<float>(shown) * tv::kSetOptionPitch + 54.0f,
                      27.0f, tv::kSetDescW, 36.0f, note_ink, 2, gfx::Align::center);
}

std::span<const TourStep> SettingsScreen::tour() const
{
    return kTour;
}

std::unique_ptr<Screen> make_settings_screen(Context &context)
{
    return std::make_unique<SettingsScreen>(context);
}

} // namespace hui::app
