// ps5-homebrew-ui - Player settings and their save format.
// Copyright (C) 2026 BlackBearReloaded
// SPDX-License-Identifier: GPL-3.0-or-later

#include "core/settings.hpp"

#include "core/bytes.hpp"

#include <algorithm>

namespace hui
{

namespace
{
constexpr std::uint8_t kVersion = 16;
// Version 15 lacks the vocal countdown preference.
// Version 14 lacks community library and automatic song update preferences.
// Older saves still load: 13 lacks the others' singing, 12 lacks note names, 11 lacks the chosen
// microphones, 10 lacks the lyrics timing, 9 online rooms, 8 lacks song previews, 7 lacks
// calibration, 6 lacks difficulty, 5 also the stats overlay, 4 also autoplay, restricted mode and
// the region, 3 also the SponsorBlock / resolution / Up next switches.
} // namespace

std::string encode_settings(const Settings &settings)
{
    bytes::Writer w;
    w.put(kVersion);
    w.put(static_cast<std::uint8_t>(settings.music_volume));
    w.put(static_cast<std::uint8_t>(settings.sfx_volume));
    w.put(static_cast<std::uint8_t>(settings.ui_volume));
    w.put_bool(settings.reduced_motion);
    w.put_bool(settings.swap_confirm);
    w.put_bool(settings.show_fps);
    w.put_bool(settings.haptics);
    w.put_bool(settings.light_bar);
    w.put(static_cast<std::uint8_t>(settings.resolution));
    w.put(static_cast<std::uint8_t>(settings.hint_size));
    w.put(static_cast<std::uint8_t>(settings.concept_index));
    w.put_bool(settings.codec_avc);
    w.put_bool(settings.codec_vp9);
    w.put_bool(settings.codec_av1);
    w.put(static_cast<std::uint16_t>(settings.max_height));
    w.put(static_cast<std::uint8_t>(settings.video_volume));
    w.put(static_cast<std::uint8_t>(settings.decode_mode));
    w.put_bool(settings.sponsorblock);
    w.put_bool(settings.prefer_highest_resolution);
    w.put_bool(settings.show_related);
    w.put_bool(settings.autoplay);
    w.put_bool(settings.restricted);
    w.put(static_cast<std::uint8_t>(settings.region));
    w.put_bool(settings.stats_overlay);
    w.put(static_cast<std::uint8_t>(settings.difficulty));
    w.put(static_cast<std::uint16_t>(std::clamp(settings.round_trip_ms, 0, Settings::kMaxDelay)));
    w.put_bool(settings.measured);
    w.put(static_cast<std::uint8_t>(settings.song_previews));
    w.put_bool(settings.online_enabled);
    w.put(static_cast<std::int16_t>(
        std::clamp(settings.lyrics_ms, -Settings::kMaxLyrics, Settings::kMaxLyrics)));
    w.put_bool(settings.lyrics_set);
    const auto mics = std::min(settings.mics.size(), MicChoice::kMost);
    w.put(static_cast<std::uint8_t>(mics));
    for (std::size_t i = 0; i < mics; ++i)
    {
        const auto &mic = settings.mics[i];
        const auto length = std::min(mic.name.size(), MicChoice::kLongestName);
        w.put(static_cast<std::uint8_t>(length));
        for (std::size_t c = 0; c < length; ++c)
            w.put(mic.name[c]);
        w.put(static_cast<std::uint8_t>(mic.twin));
        w.put(static_cast<std::uint8_t>(mic.channel));
        w.put(static_cast<std::int8_t>(mic.slot));
        w.put(static_cast<std::int16_t>(mic.delay_ms));
    }
    w.put(static_cast<std::uint8_t>(settings.note_names));
    w.put_bool(settings.show_others);
    w.put_bool(settings.community_songs);
    w.put_bool(settings.automatic_song_updates);
    w.put_bool(settings.countdowns);
    return w.data();
}

bool decode_settings(std::string_view data, Settings *settings)
{
    bytes::Reader r(data);
    const auto version = r.get<std::uint8_t>();
    if (version < 3 || version > kVersion)
        return false;
    Settings s;
    s.music_volume = std::clamp<int>(r.get<std::uint8_t>(), 0, 10);
    s.sfx_volume = std::clamp<int>(r.get<std::uint8_t>(), 0, 10);
    s.ui_volume = std::clamp<int>(r.get<std::uint8_t>(), 0, 10);
    s.reduced_motion = r.get_bool();
    s.swap_confirm = r.get_bool();
    s.show_fps = r.get_bool();
    s.haptics = r.get_bool();
    s.light_bar = r.get_bool();
    s.resolution = std::clamp<int>(r.get<std::uint8_t>(), 0, Settings::kResolutionCount - 1);
    s.hint_size = std::clamp<int>(r.get<std::uint8_t>(), 0, 2);
    s.concept_index = r.get<std::uint8_t>();
    s.codec_avc = r.get_bool();
    s.codec_vp9 = r.get_bool();
    s.codec_av1 = r.get_bool();
    s.max_height = r.get<std::uint16_t>();
    if (s.max_height != 720 && s.max_height != 1080 && s.max_height != 1440 && s.max_height != 2160)
        s.max_height = 1080;
    if (!s.codec_avc && !s.codec_vp9 && !s.codec_av1)
        s.codec_avc = true;
    s.video_volume = std::clamp<int>(r.get<std::uint8_t>(), 0, 10);
    {
        const int mode = r.get<std::uint8_t>();
        s.decode_mode = mode <= static_cast<int>(yt::DecodeMode::hardware)
                            ? static_cast<yt::DecodeMode>(mode)
                            : yt::DecodeMode::software;
    }
    if (version >= 4)
    {
        s.sponsorblock = r.get_bool();
        s.prefer_highest_resolution = r.get_bool();
        s.show_related = r.get_bool();
    }
    if (version >= 5)
    {
        s.autoplay = r.get_bool();
        s.restricted = r.get_bool();
        s.region = std::clamp<int>(r.get<std::uint8_t>(), 0, Settings::kRegionCount - 1);
    }
    if (version >= 6)
        s.stats_overlay = r.get_bool();
    if (version >= 7)
    {
        const auto value = r.get<std::uint8_t>();
        if (value > static_cast<unsigned>(::karaoke::Difficulty::Hard))
            return false;
        s.difficulty = static_cast<::karaoke::Difficulty>(value);
    }
    if (version >= 8)
    {
        s.round_trip_ms = std::min<int>(r.get<std::uint16_t>(), Settings::kMaxDelay);
        s.measured = r.get_bool();
        // Not a delay somebody has, but the general one of every system before version 11.
        if (!s.measured && s.round_trip_ms == Settings::kGeneralDelay)
            s.round_trip_ms = Settings::kDefaultDelay;
    }
    if (version >= 9)
    {
        const auto value = r.get<std::uint8_t>();
        if (value > static_cast<unsigned>(PreviewMode::off))
            return false;
        s.song_previews = static_cast<PreviewMode>(value);
    }
    if (version >= 10)
        s.online_enabled = r.get_bool();
    if (version >= 11)
    {
        const int value = r.get<std::int16_t>();
        s.lyrics_set = r.get_bool();
        if (s.lyrics_set)
            s.lyrics_ms = std::clamp(value, -Settings::kMaxLyrics, Settings::kMaxLyrics);
    }
    if (version >= 12)
    {
        const std::size_t mics = r.get<std::uint8_t>();
        if (mics > MicChoice::kMost)
            return false;
        bool taken[MicChoice::kSlots] = {};
        for (std::size_t i = 0; i < mics && r.ok(); ++i)
        {
            MicChoice mic;
            const std::size_t length = r.get<std::uint8_t>();
            if (length > MicChoice::kLongestName)
                return false;
            for (std::size_t c = 0; c < length; ++c)
                mic.name.push_back(r.get<char>());
            mic.twin = r.get<std::uint8_t>();
            const auto channel = r.get<std::uint8_t>();
            if (channel > static_cast<unsigned>(MicChoice::Channel::right))
                return false;
            mic.channel = static_cast<MicChoice::Channel>(channel);
            mic.slot = r.get<std::int8_t>();
            if (mic.slot < 0 || mic.slot >= MicChoice::kSlots || taken[mic.slot])
                mic.slot = -1;
            else
                taken[mic.slot] = true;
            mic.delay_ms = r.get<std::int16_t>();
            if (mic.delay_ms < Settings::kMinDelay || mic.delay_ms > Settings::kMaxDelay)
                mic.delay_ms = -1;
            s.mics.push_back(std::move(mic));
        }
    }
    if (version >= 13)
    {
        const auto value = r.get<std::uint8_t>();
        if (value > static_cast<unsigned>(NoteNames::song_and_sung))
            return false;
        s.note_names = static_cast<NoteNames>(value);
    }
    if (version >= 14)
        s.show_others = r.get_bool();
    if (version >= 15)
    {
        s.community_songs = r.get_bool();
        s.automatic_song_updates = r.get_bool();
    }
    if (version >= 16)
        s.countdowns = r.get_bool();
    if (!r.finished())
        return false;
    *settings = s;
    return true;
}

bool Settings::move_lyrics(int direction)
{
    const int next = std::clamp(lyrics_ms + (direction < 0 ? -kLyricsStep : kLyricsStep),
                                -kMaxLyrics, kMaxLyrics);
    if (next == lyrics_ms)
        return false;
    lyrics_ms = next;
    lyrics_set = true;
    return true;
}

bool Settings::codec_on(const char *id) const
{
    if (id == nullptr)
        return false;
    if (std::string_view(id) == "AVC")
        return codec_avc;
    if (std::string_view(id) == "VP9")
        return codec_vp9;
    if (std::string_view(id) == "AV1")
        return codec_av1;
    return false;
}

bool Settings::is_last_codec(const char *id) const
{
    const int enabled = (codec_avc ? 1 : 0) + (codec_vp9 ? 1 : 0) + (codec_av1 ? 1 : 0);
    return enabled <= 1 && codec_on(id);
}

bool Settings::set_codec(const char *id, bool on)
{
    if (id == nullptr)
        return false;
    if (!on && is_last_codec(id))
        return false;
    if (std::string_view(id) == "AVC")
        codec_avc = on;
    else if (std::string_view(id) == "VP9")
        codec_vp9 = on;
    else if (std::string_view(id) == "AV1")
        codec_av1 = on;
    else
        return false;
    return true;
}

} // namespace hui
