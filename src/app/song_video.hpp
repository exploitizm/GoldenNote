// GoldenNote - Playback controls shared with deterministic host performances.
// Copyright (C) 2026 GoldenNote contributors
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once
#include "yt/playback_error.hpp"
#include <cstdint>
#include <memory>
#include <string>
#include <string_view>
namespace hui::app
{
struct Context;
enum class Playback
{
    loading,
    ready,
    failed,
    ended
};

// The video-failure reasons told apart everywhere (setup, online setup,
// loading, song and preview), with one shared wording.
enum class VideoFailure
{
    none,
    login_required,
    offline,
    unavailable,
    forbidden,
    incomplete_player,
    // YouTube asked for a sign-in although an account is signed in (age limit,
    // private video, a token it no longer takes): asking to sign in would be wrong.
    account_refused,
};

inline VideoFailure classify_video_failure(std::string_view detail)
{
    if (detail.empty())
        return VideoFailure::none;
    if (detail == "login_required" || detail.find("not a bot") != std::string_view::npos ||
        detail.find("LOGIN_REQUIRED") != std::string_view::npos ||
        detail.find("Sign in") != std::string_view::npos)
        return VideoFailure::login_required;
    if (detail == "incomplete_player")
        return VideoFailure::incomplete_player;
    if (yt::is_http_forbidden(detail))
        return VideoFailure::forbidden;
    for (std::string_view key :
         {"network", "timeout", "connect", "resolve", "offline", "timed out", "Could not resolve",
          "Failed to connect", "Connection refused", "Connection reset"})
    {
        if (detail.find(key) != std::string_view::npos)
            return VideoFailure::offline;
    }
    return VideoFailure::unavailable;
}

// What a failure means for this player: a sign-in request is only one while
// nobody is signed in.
inline VideoFailure classify_video_failure(std::string_view detail, bool signed_in)
{
    const VideoFailure reason = classify_video_failure(detail);
    return reason == VideoFailure::login_required && signed_in ? VideoFailure::account_refused
                                                               : reason;
}

inline const char *video_failure_text(VideoFailure reason)
{
    switch (reason)
    {
    case VideoFailure::login_required:
        return "YouTube wants you to sign in";
    case VideoFailure::offline:
        return "Can't reach YouTube. Check your network";
    case VideoFailure::unavailable:
        return "This video is unavailable";
    case VideoFailure::forbidden:
        return "YouTube refused playback (403)";
    case VideoFailure::incomplete_player:
        return "YouTube playback details are missing";
    case VideoFailure::account_refused:
        return "YouTube doesn't play this video for this account";
    case VideoFailure::none:
    default:
        return "";
    }
}
struct SongVideo
{
    virtual ~SongVideo() = default;
    virtual void open(const std::string &id, double start, int height_cap = 0) = 0;
    virtual void update() = 0;
    virtual void pause(bool on) = 0;
    virtual void seek(double media) = 0;
    virtual void close() = 0;

    Playback state = Playback::loading;
    std::string detail;
    double clock_s = 0;
    bool buffering = false;
    std::uint32_t texture = 0;
    int width = 0, height = 0;
};
// Translates technical service loading stages ("Player info", "Streams",
// "Decoder", "Positioning") into plain words for the loading screen while
// keeping the exact stage names in the log.
inline const char *plain_loading_stage(std::string_view stage)
{
    if (stage.empty() || stage == "Getting ready")
        return "Getting ready\u2026";
    if (stage == "Player info")
        return "Getting the video\u2026";
    if (stage == "Streams")
        return "Loading the video\u2026";
    if (stage == "Decoder")
        return "Preparing playback\u2026";
    if (stage == "Positioning")
        return "Jumping to the start\u2026";
    return "Loading the video\u2026";
}

std::unique_ptr<SongVideo> make_song_video(Context &context);
} // namespace hui::app
