// GoldenNote - Song browser playback policy, driven by the app clock.
// Copyright (C) 2026 GoldenNote contributors
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once
#include "app/song_video.hpp"
#include "core/settings.hpp"

namespace karaoke
{
struct SongInfo;
}
namespace hui::app
{
struct SongVideo;
class SongPreview
{
  public:
    enum class State
    {
        idle,
        waiting,
        loading,
        playing,
        fading
    };
    // Advance even on other screens so the network limits span browser visits.
    void advance(double dt)
    {
        now_ += dt;
    }
    void update(SongVideo &video, const ::karaoke::SongInfo *song, PreviewMode mode);
    void stop(SongVideo &video);
    State state() const
    {
        return state_;
    }
    float opacity() const
    {
        return opacity_;
    }
    // Beside a song at the same volume setting: 6 dB lower.
    static constexpr float kGain = .5f;
    float gain() const
    {
        return owns_video() ? (muted_ ? 0.f : kGain * opacity_) : 1.f;
    }
    // The reason a preview just failed, reported once when it happens: the
    // browser must not raise its sign-in line again on every frame after a
    // song has played (T-069 follow-up).
    VideoFailure take_failure()
    {
        const VideoFailure was = failure_;
        failure_ = VideoFailure::none;
        return was;
    }
    // Consumed once when a preview reaches Playback::ready.
    bool take_played()
    {
        const bool was = played_;
        played_ = false;
        return was;
    }

  private:
    bool owns_video() const
    {
        return state_ == State::loading || state_ == State::playing || state_ == State::fading;
    }
    void finish(SongVideo &video);
    State state_ = State::idle;
    std::string focus_;
    double now_ = 0, focused_at_ = 0, next_request_ = 0, started_ = 0, fade_at_ = 0;
    int failures_ = 0;
    float opacity_ = 0, fade_from_ = 0;
    bool muted_ = false, pending_ = false, played_ = false;
    VideoFailure failure_ = VideoFailure::none;
};
} // namespace hui::app
