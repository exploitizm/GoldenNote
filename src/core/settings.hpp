// ps5-homebrew-ui - Player settings and their save format.
// Copyright (C) 2026 BlackBearReloaded
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

#include "yt/types.hpp"
#include "karaoke/scoring.hpp"

#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

namespace hui
{

enum class PreviewMode
{
    on,
    muted,
    off
};

enum class NoteNames
{
    off,
    song,
    song_and_sung
};

// A microphone the player chose on a computer (T-032). It stays known, with its delay, while it
// is unplugged and after it was taken away.
struct MicChoice
{
    enum class Channel : std::uint8_t
    {
        both, // the whole device is one microphone
        left,
        right
    };
    static constexpr int kSlots = 4;                 // in use at once
    static constexpr std::size_t kMost = 12;         // remembered
    static constexpr std::size_t kLongestName = 200; // bytes

    std::string name; // as the system calls the device; never for the log or the network
    int twin = 0;     // which of several devices of that name
    Channel channel = Channel::both;
    int slot = -1;     // its place among the microphones in use, or not in use
    int delay_ms = -1; // not calibrated

    bool operator==(const MicChoice &) const = default;
};

// Everything the settings screen edits. The values are live: the app applies
// them the frame they change (see Shell::take_settings_changed) and stores
// them when the screen is left.
struct Settings
{
    int music_volume = 4; // 0..10
    int sfx_volume = 8;   // 0..10
    int ui_volume = 7;    // 0..10
    bool reduced_motion = false;
    bool countdowns = true;
    bool swap_confirm = false; // Circle confirms, Cross goes back
    bool show_fps = false;
    bool haptics = true;   // controller rumble on errors and big moments
    bool light_bar = true; // the controller's light follows the design's accent
    // Display resolution, an index into kResolutions; applies at the next start.
    int resolution = 2;
    // YouTube playback: which stream codecs may play, the resolution cap of
    // the adaptive format and the video volume (0..10).
    bool codec_avc = true;
#if defined(__PS4__)
    // PS4 decodes in software on Jaguar CPU cores: default to H.264 720p.
    bool codec_vp9 = false;
    bool codec_av1 = false;
    int max_height = 720; // 720 or 1080 on PS4
#else
    bool codec_vp9 = true;
    bool codec_av1 = true;
    int max_height = 1080; // 720, 1080, 1440 or 2160
#endif
    int video_volume = 10;
    PreviewMode song_previews = PreviewMode::on;
    // Which decoder plays the selected stream (see yt::DecodeMode). Stored as a
    // byte, like the codec switches; an older save without it loads as the
    // default through the versioned reader.
    // Software by default: the console decoder's argument layouts are still
    // unverified research (docs/HARDWARE_DECODE.md), so Auto/Hardware are
    // opt-in.
    yt::DecodeMode decode_mode = yt::DecodeMode::software;
    bool sponsorblock = false;
    bool prefer_highest_resolution = false;
    bool show_related = true;
    // Play the first Up next video when one ends.
    bool autoplay = true;
    // Ask YouTube to leave out content it marks as mature.
    bool restricted = false;
    // The content region YouTube answers for: an index into kRegions.
    int region = 0;
    // "Stats for nerds" over every video.
    bool stats_overlay = false;
#if defined(__PS4__)
    static constexpr bool kOnPs4 = true;
#else
    static constexpr bool kOnPs4 = false;
#endif
    // How late the microphones hear the TV until somebody calibrates. The PS4's is one
    // measurement so far: 203 ms, one phone, one TV (2026-12-14).
    static constexpr int kGeneralDelay = 280;
    static constexpr int kDefaultDelay = kOnPs4 ? 200 : kGeneralDelay;
    static constexpr int kMaxDelay = 800;
    static constexpr int kMinDelay = 30; // less can't be measured, or set by hand
    int round_trip_ms = kDefaultDelay;
    bool measured = false;
    // When everything that is drawn against the song's time is drawn: minus is earlier, plus is
    // later. Scoring doesn't know it. The PS4 starts earlier because its sound was heard some
    // 80 ms sooner than the PS5's, so that its lyrics came too late: one user, one TV.
    static constexpr int kDefaultLyrics = kOnPs4 ? -80 : 0;
    static constexpr int kMaxLyrics = 300;
    static constexpr int kLyricsStep = 10;
    int lyrics_ms = kDefaultLyrics;
    bool lyrics_set = false; // by the user: then no new default may replace it
    ::karaoke::Difficulty difficulty = ::karaoke::Difficulty::Normal;
    bool online_enabled = false;
    // Empty, or none in use: the game follows the system's standard microphone, whose delay is
    // round_trip_ms. Consoles never fill it.
    std::vector<MicChoice> mics;
    NoteNames note_names = NoteNames::song_and_sung;
    // Online: the others' pitch as lines on the note track (T-070).
    bool show_others = true;
    bool community_songs = true;
    bool automatic_song_updates = true;

    struct Region
    {
        const char *code; // ISO 3166 code, InnerTube's "gl"
        const char *label;
    };
    static constexpr Region kRegions[] = {
        {"US", "United States"}, {"GB", "United Kingdom"}, {"CA", "Canada"}, {"AU", "Australia"},
        {"NZ", "New Zealand"},   {"IE", "Ireland"},        {"IN", "India"},  {"DE", "Germany"},
        {"FR", "France"},        {"ES", "Spain"},          {"IT", "Italy"},  {"NL", "Netherlands"},
        {"SE", "Sweden"},        {"BR", "Brazil"},         {"MX", "Mexico"}, {"JP", "Japan"},
    };
    static constexpr int kRegionCount = static_cast<int>(sizeof(kRegions) / sizeof(kRegions[0]));
    const char *region_code() const
    {
        return kRegions[region >= 0 && region < kRegionCount ? region : 0].code;
    }
    // How large on-screen controller hints are: 0 small, 1 medium, 2 large.
    int hint_size = 1;
    // The design shown when the app opens (index into the concept list).
    int concept_index = 0;

    struct Resolution
    {
        int width;
        int height;
        const char *label;
    };
    static constexpr int kResolutionCount = 3;
    static constexpr Resolution kResolutions[kResolutionCount] = {
        {1920, 1080, "1080p"}, {2560, 1440, "1440p"}, {3840, 2160, "4K"}};

    // One step earlier (-1) or later (1); false at the end of the range.
    bool move_lyrics(int direction);
    void reset_lyrics()
    {
        lyrics_ms = kDefaultLyrics;
        lyrics_set = false;
    }

    static float gain(int volume)
    {
        // Perceptual curve: 0..10 steps map to roughly -40..0 dB.
        const float t = static_cast<float>(volume) / 10.0f;
        return t * t;
    }

    // The three codec switches by name ("AVC", "VP9", "AV1"); the settings
    // screen and the tests use them, the player reads the fields.
    bool codec_on(const char *id) const;
    // True when switching this codec off would leave none enabled.
    bool is_last_codec(const char *id) const;
    // Refuses to switch the last enabled codec off; false when it did not
    // change anything.
    bool set_codec(const char *id, bool on);
};

std::string encode_settings(const Settings &settings);
// Out-of-range values are clamped. Returns false (leaving settings
// untouched) for malformed data or an unknown version.
bool decode_settings(std::string_view data, Settings *settings);

} // namespace hui
