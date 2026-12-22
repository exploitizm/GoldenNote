// youtube-tv - The screen factories, in the app's screen order:
// 0 Home, 1 Song browser, 2 Settings, 3 Login, 4 Karaoke, 5 Song setup, 6 Results,
// 7 Calibration, 8 Add a phone, 9 Microphones, 10 Online, 11 Party, 12 Party games.
// Copyright (C) 2026 BlackBearReloaded
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

#include "app/context.hpp"
#include "app/screen.hpp"

#include <memory>

namespace hui::app
{

// Screen indices the app assumes elsewhere. App::App creates the screens from a table
// in app.cpp that pairs each index with its factory; the build fails when the two disagree.
inline constexpr std::size_t kHomeScreen = 0;
inline constexpr std::size_t kSongBrowserScreen = 1;
inline constexpr std::size_t kSettingsScreen = 2;
inline constexpr std::size_t kLoginScreen = 3;
inline constexpr std::size_t kKaraokeScreen = 4;
inline constexpr std::size_t kSongSetupScreen = 5;
inline constexpr std::size_t kResultsScreen = 6;
inline constexpr std::size_t kCalibrationScreen = 7;
inline constexpr std::size_t kJoinScreen = 8;
inline constexpr std::size_t kMicrophonesScreen = 9;
inline constexpr std::size_t kOnlineScreen = 10;
inline constexpr std::size_t kPartyScreen = 11;
inline constexpr std::size_t kGamesScreen = 12;
inline constexpr std::size_t kChallengesScreen = 13;
inline constexpr std::size_t kChampionshipScreen = 14;
inline constexpr std::size_t kScreenCount = 15;
std::unique_ptr<Screen> make_games_screen(Context &context);
std::unique_ptr<Screen> make_party_screen(Context &context);
std::unique_ptr<Screen> make_join_screen(Context &context);
std::unique_ptr<Screen> make_challenges_screen(Context &context);
std::unique_ptr<Screen> make_championship_screen(Context &context);

// A menu screen: one the app returns to when the sign-in closes (Home, the
// song browser, Settings).
inline constexpr bool is_menu(std::size_t index)
{
    return index == kHomeScreen || index == kSongBrowserScreen || index == kSettingsScreen;
}

std::unique_ptr<Screen> make_karaoke_home_screen(Context &context);
std::unique_ptr<Screen> make_song_browser_screen(Context &context);
std::unique_ptr<Screen> make_settings_screen(Context &context);
std::unique_ptr<Screen> make_login_screen(Context &context);
std::unique_ptr<Screen> make_karaoke_screen(Context &context);
std::unique_ptr<Screen> make_song_setup_screen(Context &context);
std::unique_ptr<Screen> make_results_screen(Context &context);
std::unique_ptr<Screen> make_calibration_screen(Context &context);
std::unique_ptr<Screen> make_microphones_screen(Context &context);
std::unique_ptr<Screen> make_online_screen(Context &context);

} // namespace hui::app
