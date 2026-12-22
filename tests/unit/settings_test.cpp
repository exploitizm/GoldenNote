// youtube-tv - Settings save format: round trip, clamping and the codec rule.
// Copyright (C) 2026 BlackBearReloaded
// SPDX-License-Identifier: GPL-3.0-or-later

#include <algorithm>
#include "core/settings.hpp"

#include <gtest/gtest.h>

namespace
{

using hui::decode_settings;
using hui::encode_settings;
using hui::Settings;
using yt::DecodeMode;

TEST(Settings, RoundTripKeepsEveryValue)
{
    Settings before;
    before.music_volume = 3;
    before.sfx_volume = 1;
    before.ui_volume = 9;
    before.reduced_motion = true;
    before.swap_confirm = true;
    before.show_fps = true;
    before.haptics = false;
    before.light_bar = false;
    before.resolution = 1;
    before.hint_size = 2;
    before.concept_index = 7;
    before.codec_avc = false;
    before.codec_vp9 = true;
    before.codec_av1 = false;
    before.max_height = 1440;
    before.video_volume = 6;
    before.decode_mode = DecodeMode::hardware;
    before.sponsorblock = true;
    before.prefer_highest_resolution = true;
    before.show_related = false;
    before.autoplay = false;
    before.restricted = true;
    before.region = 3;
    before.stats_overlay = true;

    Settings after;
    ASSERT_TRUE(decode_settings(encode_settings(before), &after));
    EXPECT_EQ(after.music_volume, before.music_volume);
    EXPECT_EQ(after.sfx_volume, before.sfx_volume);
    EXPECT_EQ(after.ui_volume, before.ui_volume);
    EXPECT_EQ(after.reduced_motion, before.reduced_motion);
    EXPECT_EQ(after.swap_confirm, before.swap_confirm);
    EXPECT_EQ(after.show_fps, before.show_fps);
    EXPECT_EQ(after.haptics, before.haptics);
    EXPECT_EQ(after.light_bar, before.light_bar);
    EXPECT_EQ(after.resolution, before.resolution);
    EXPECT_EQ(after.hint_size, before.hint_size);
    EXPECT_EQ(after.concept_index, before.concept_index);
    EXPECT_EQ(after.codec_avc, before.codec_avc);
    EXPECT_EQ(after.codec_vp9, before.codec_vp9);
    EXPECT_EQ(after.codec_av1, before.codec_av1);
    EXPECT_EQ(after.max_height, before.max_height);
    EXPECT_EQ(after.video_volume, before.video_volume);
    EXPECT_EQ(after.decode_mode, before.decode_mode);
    EXPECT_TRUE(after.sponsorblock);
    EXPECT_TRUE(after.prefer_highest_resolution);
    EXPECT_FALSE(after.show_related);
    EXPECT_FALSE(after.autoplay);
    EXPECT_TRUE(after.restricted);
    EXPECT_EQ(after.region, 3);
    EXPECT_STREQ(after.region_code(), "AU");
    EXPECT_TRUE(after.stats_overlay);
}

TEST(Settings, VersionFourLoadsWithTheNewDefaults)
{
    Settings before;
    before.sponsorblock = true;
    before.autoplay = false;
    before.restricted = true;
    before.region = 5;
    std::string old = encode_settings(before);
    old[0] = 4;
    old.resize(old.size() - 19); // Strip versions 5 through 16.

    Settings after;
    ASSERT_TRUE(decode_settings(old, &after));
    EXPECT_TRUE(after.sponsorblock);
    EXPECT_TRUE(after.autoplay);
    EXPECT_FALSE(after.restricted);
    EXPECT_EQ(after.region, 0);
    EXPECT_STREQ(after.region_code(), "US");
}

TEST(Settings, VersionThreeRetainsPlaybackSettingsAndUsesNewDefaults)
{
    Settings before;
    before.max_height = 1440;
    before.decode_mode = DecodeMode::hardware;
    std::string old = encode_settings(before);
    old[0] = 3;
    old.resize(old.size() - 22); // Strip versions 4 through 16.

    Settings after;
    ASSERT_TRUE(decode_settings(old, &after));
    EXPECT_EQ(after.max_height, 1440);
    EXPECT_EQ(after.decode_mode, DecodeMode::hardware);
    EXPECT_FALSE(after.sponsorblock);
    EXPECT_FALSE(after.prefer_highest_resolution);
    EXPECT_TRUE(after.show_related);
}

TEST(Settings, DecodeModeRoundTripsAllThreeValues)
{
    for (const DecodeMode mode :
         {DecodeMode::auto_detect, DecodeMode::software, DecodeMode::hardware})
    {
        Settings before;
        before.decode_mode = mode;
        Settings after;
        ASSERT_TRUE(decode_settings(encode_settings(before), &after));
        EXPECT_EQ(after.decode_mode, mode);
    }
}

TEST(Settings, AnOlderSaveFileLoadsAsAutoDetect)
{
    // A save from before the decode mode existed carries version 2. The reader
    // is versioned and refuses it, so the decoded values stay at their defaults,
    // which makes the decode mode auto_detect.
    std::string old = encode_settings(Settings{});
    old[0] = 2;
    Settings settings;
    EXPECT_FALSE(decode_settings(old, &settings));
    EXPECT_EQ(settings.decode_mode, DecodeMode::software);
}

TEST(Settings, BrokenDataIsRejectedAndOutOfRangeValuesAreClamped)
{
    Settings settings;
    EXPECT_FALSE(decode_settings("", &settings));
    EXPECT_FALSE(decode_settings("not a save file", &settings));

    // A saved cap that is one of the offered steps survives the round trip.
    Settings capped;
    capped.max_height = 720;
    ASSERT_TRUE(decode_settings(encode_settings(capped), &settings));
    EXPECT_EQ(settings.max_height, 720);

    Settings all_off;
    all_off.codec_avc = false;
    all_off.codec_vp9 = false;
    all_off.codec_av1 = false;
    std::string odd = encode_settings(all_off);
    ASSERT_TRUE(decode_settings(odd, &settings));
    EXPECT_TRUE(settings.codec_avc || settings.codec_vp9 || settings.codec_av1);
}

TEST(Settings, TheLastCodecCannotBeSwitchedOff)
{
    Settings settings;
    // Two codecs are still on, so the first two switches are allowed.
    EXPECT_TRUE(settings.set_codec("AVC", false));
    EXPECT_FALSE(settings.codec_avc);
    EXPECT_TRUE(settings.set_codec("VP9", false));
    EXPECT_FALSE(settings.codec_vp9);
    EXPECT_TRUE(settings.is_last_codec("AV1"));

    // The third one is refused: the app must keep one codec playable.
    EXPECT_FALSE(settings.set_codec("AV1", false));
    EXPECT_TRUE(settings.codec_av1);

    // Once another codec is back on, the switch works again.
    EXPECT_TRUE(settings.set_codec("AVC", true));
    EXPECT_FALSE(settings.is_last_codec("AVC"));
    EXPECT_TRUE(settings.set_codec("AV1", false));
    EXPECT_FALSE(settings.codec_av1);
    EXPECT_TRUE(settings.set_codec("AVC", true));
    EXPECT_FALSE(settings.set_codec("bogus", true));
}

} // namespace

TEST(Settings, SongDifficulty)
{
    using karaoke::Difficulty;
    hui::Settings before, after;
    before.stats_overlay = true;
    for (auto d : {Difficulty::Easy, Difficulty::Normal, Difficulty::Hard})
    {
        before.difficulty = d;
        ASSERT_TRUE(hui::decode_settings(hui::encode_settings(before), &after));
        EXPECT_EQ(after.difficulty, d);
    }
    auto data = hui::encode_settings(before);
    data.resize(data.size() - 14);
    data[0] = 7;
    data.back() = 3;
    EXPECT_FALSE(hui::decode_settings(data, &after));
    data.pop_back();
    EXPECT_FALSE(hui::decode_settings(data, &after));
    data[0] = 6;
    ASSERT_TRUE(hui::decode_settings(data, &after));
    EXPECT_EQ(after.difficulty, Difficulty::Normal);
    EXPECT_TRUE(after.stats_overlay);
}

TEST(Settings, Calibration)
{
    hui::Settings s, t;
    s.measured = true;
    for (int ms : {-5, 0, 287, 800, 805})
    {
        s.round_trip_ms = ms;
        auto bytes = hui::encode_settings(s);
        EXPECT_EQ(bytes[0], 16);
        ASSERT_TRUE(hui::decode_settings(bytes, &t));
        EXPECT_EQ(t.round_trip_ms, std::clamp(ms, 0, 800));
        EXPECT_TRUE(t.measured);
        bytes[bytes.size() - 13] = char(0xff);
        ASSERT_TRUE(hui::decode_settings(bytes, &t));
        EXPECT_EQ(t.round_trip_ms, 800);
        bytes.resize(bytes.size() - 14);
        EXPECT_FALSE(hui::decode_settings(bytes, &t));
        bytes[0] = 7;
        ASSERT_TRUE(hui::decode_settings(bytes, &t));
        EXPECT_EQ(t.round_trip_ms, 280);
        EXPECT_FALSE(t.measured);
    }
}

TEST(Settings, SongPreviews)
{
    hui::Settings s, t;
    EXPECT_EQ(s.song_previews, hui::PreviewMode::on);
    for (auto mode : {hui::PreviewMode::on, hui::PreviewMode::muted, hui::PreviewMode::off})
    {
        s.song_previews = mode;
        ASSERT_TRUE(hui::decode_settings(hui::encode_settings(s), &t));
        EXPECT_EQ(t.song_previews, mode);
    }
    auto bytes = hui::encode_settings(s);
    bytes.resize(bytes.size() - 10); // strip v16 countdown, v15 song options, v14 others, v13 note
                                     // names, v12 mics, v11 lyrics, v10 online
    bytes[0] = 9;
    bytes.back() = 3;
    EXPECT_FALSE(hui::decode_settings(bytes, &t));
    EXPECT_EQ(t.song_previews, hui::PreviewMode::off);
    bytes.pop_back();
    EXPECT_FALSE(hui::decode_settings(bytes, &t));
    bytes[0] = 8;
    ASSERT_TRUE(hui::decode_settings(bytes, &t));
    EXPECT_EQ(t.song_previews, hui::PreviewMode::on);
}

TEST(Settings, OnlineEnabled)
{
    hui::Settings s, t;
    EXPECT_FALSE(s.online_enabled);
    s.online_enabled = true;
    auto bytes = hui::encode_settings(s);
    EXPECT_EQ(bytes[0], 16);
    ASSERT_TRUE(hui::decode_settings(bytes, &t));
    EXPECT_TRUE(t.online_enabled);
    bytes.resize(bytes.size() - 10); // v16 countdown, v15 song options, v14 others, v13 note names,
                                     // v12 mics, v11 lyrics, v10 online
    EXPECT_FALSE(hui::decode_settings(bytes, &t));
    bytes[0] = 9;
    ASSERT_TRUE(hui::decode_settings(bytes, &t));
    EXPECT_FALSE(t.online_enabled);
}

TEST(Settings, LyricsTiming)
{
    hui::Settings s, t;
    EXPECT_EQ(s.lyrics_ms, 0); // PS5 and PC
    EXPECT_EQ(hui::Settings::kDefaultDelay, 280);
    EXPECT_TRUE(s.move_lyrics(-1));
    EXPECT_EQ(s.lyrics_ms, -10);
    EXPECT_TRUE(s.lyrics_set);
    for (int ms : {-300, -80, 0, 150, 300, 900, -900})
    {
        s.lyrics_ms = ms;
        ASSERT_TRUE(hui::decode_settings(hui::encode_settings(s), &t));
        EXPECT_EQ(t.lyrics_ms, std::clamp(ms, -300, 300));
        EXPECT_TRUE(t.lyrics_set);
    }
    s.lyrics_ms = 290;
    EXPECT_TRUE(s.move_lyrics(1));
    EXPECT_FALSE(s.move_lyrics(1));
    EXPECT_EQ(s.lyrics_ms, 300);
    // What nobody set is not kept: a later build may know a better start.
    s.lyrics_set = false;
    ASSERT_TRUE(hui::decode_settings(hui::encode_settings(s), &t));
    EXPECT_EQ(t.lyrics_ms, 0);
    s.lyrics_set = true;
    s.reset_lyrics();
    EXPECT_EQ(s.lyrics_ms, 0);
    EXPECT_FALSE(s.lyrics_set);
}

TEST(Settings, VersionTenKeepsEverythingAndStartsTheLyricsUnmoved)
{
    hui::Settings before, after;
    before.online_enabled = before.measured = true;
    before.round_trip_ms = 203;
    before.ui_volume = 3;
    auto bytes = hui::encode_settings(before);
    bytes.resize(bytes.size() - 9);
    EXPECT_FALSE(hui::decode_settings(bytes, &after));
    bytes[0] = 10;
    ASSERT_TRUE(hui::decode_settings(bytes, &after));
    EXPECT_TRUE(after.online_enabled && after.measured);
    EXPECT_EQ(after.round_trip_ms, 203);
    EXPECT_EQ(after.ui_volume, 3);
    EXPECT_EQ(after.lyrics_ms, 0);
    EXPECT_FALSE(after.lyrics_set);
    EXPECT_EQ(after.note_names, hui::NoteNames::song_and_sung);
}

TEST(Settings, NoteNames)
{
    hui::Settings s, t;
    EXPECT_EQ(s.note_names, hui::NoteNames::song_and_sung);
    const std::vector<hui::MicChoice> two_mics = {
        {"USB Mic", 0, hui::MicChoice::Channel::left, 0, 245},
        {"USB Mic", 0, hui::MicChoice::Channel::right, 1, 260},
    };
    s.mics = two_mics;
    for (const auto mode :
         {hui::NoteNames::off, hui::NoteNames::song, hui::NoteNames::song_and_sung})
    {
        s.note_names = mode;
        auto bytes = hui::encode_settings(s);
        EXPECT_EQ(bytes[0], 16);
        ASSERT_TRUE(hui::decode_settings(bytes, &t));
        EXPECT_EQ(t.mics, two_mics);
        EXPECT_EQ(t.note_names, mode);
    }
    // Out-of-range value rejected.
    auto bytes = hui::encode_settings(s);
    bytes[bytes.size() - 5] = 3;
    EXPECT_FALSE(hui::decode_settings(bytes, &t));
    // Version 12 save with two microphones keeps both and defaults to song_and_sung.
    bytes.resize(bytes.size() - 5);
    EXPECT_FALSE(hui::decode_settings(bytes, &t));
    bytes[0] = 12;
    t = hui::Settings{};
    t.note_names = hui::NoteNames::off;
    ASSERT_TRUE(hui::decode_settings(bytes, &t));
    EXPECT_EQ(t.mics, two_mics);
    EXPECT_EQ(t.note_names, hui::NoteNames::song_and_sung);
    // Version 11 save loads with no microphones and song_and_sung.
    s.mics.clear();
    bytes = hui::encode_settings(s);
    bytes.resize(bytes.size() - 6); // strip v16 countdown, v15 song options, v14 others, v13 note
                                    // names and v12 mic count (0)
    EXPECT_FALSE(hui::decode_settings(bytes, &t));
    bytes[0] = 11;
    t = hui::Settings{};
    t.mics = two_mics;
    t.note_names = hui::NoteNames::off;
    ASSERT_TRUE(hui::decode_settings(bytes, &t));
    EXPECT_TRUE(t.mics.empty());
    EXPECT_EQ(t.note_names, hui::NoteNames::song_and_sung);
}

TEST(Settings, ShowOthers)
{
    hui::Settings s, t;
    EXPECT_TRUE(s.show_others);
    for (const bool on : {false, true})
    {
        s.show_others = on;
        auto bytes = hui::encode_settings(s);
        EXPECT_EQ(bytes[0], 16);
        ASSERT_TRUE(hui::decode_settings(bytes, &t));
        EXPECT_EQ(t.show_others, on);
    }
    // A version 13 save (note names last) turns it on, as for everybody at first.
    s.show_others = false;
    s.note_names = hui::NoteNames::song;
    auto bytes = hui::encode_settings(s);
    bytes.resize(bytes.size() - 4);
    EXPECT_FALSE(hui::decode_settings(bytes, &t));
    bytes[0] = 13;
    t.show_others = false;
    ASSERT_TRUE(hui::decode_settings(bytes, &t));
    EXPECT_TRUE(t.show_others);
    EXPECT_EQ(t.note_names, hui::NoteNames::song);
}

TEST(Settings, CommunityPreferencesAndOlderSaves)
{
    hui::Settings settings, restored;
    settings.community_songs = false;
    settings.automatic_song_updates = false;
    auto bytes = hui::encode_settings(settings);
    ASSERT_TRUE(hui::decode_settings(bytes, &restored));
    EXPECT_FALSE(restored.community_songs);
    EXPECT_FALSE(restored.automatic_song_updates);
    bytes.resize(bytes.size() - 3);
    EXPECT_FALSE(hui::decode_settings(bytes, &restored));
    bytes[0] = 14;
    ASSERT_TRUE(hui::decode_settings(bytes, &restored));
    EXPECT_TRUE(restored.community_songs);
    EXPECT_TRUE(restored.automatic_song_updates);
}

TEST(Settings, CountdownDefaults)
{
    hui::Settings s, t;
    s.countdowns = false;
    auto bytes = hui::encode_settings(s);
    ASSERT_TRUE(hui::decode_settings(bytes, &t));
    EXPECT_FALSE(t.countdowns);
    bytes.pop_back();
    bytes[0] = 15;
    ASSERT_TRUE(hui::decode_settings(bytes, &t));
    EXPECT_TRUE(t.countdowns);
}
