// GoldenNote - Play one quiet excerpt per rest on a tile.
// Copyright (C) 2026 GoldenNote contributors
// SPDX-License-Identifier: GPL-3.0-or-later

#include "app/song_preview.hpp"
#include "app/song_video.hpp"
#include "karaoke/library.hpp"
#if PREVIEW_STRESS
#include "platform/ps5/preview_stress.hpp"
#endif
#include <algorithm>

namespace hui::app
{
void SongPreview::finish(SongVideo &video)
{
    if (owns_video())
    {
        if (video.state == Playback::ready || video.state == Playback::ended)
            failures_ = 0;
        video.close();
    }
    state_ = pending_ ? State::waiting : State::idle;
    opacity_ = 0;
}

void SongPreview::stop(SongVideo &video)
{
    pending_ = false;
    finish(video);
    focus_.clear();
}

void SongPreview::update(SongVideo &video, const ::karaoke::SongInfo *song, PreviewMode mode)
{
    constexpr double rest = .6;
    constexpr double fade = .5;
#if PREVIEW_STRESS
    song = ps5::stress::song_to_preview(video, now_);
    mode = PreviewMode::on;
#endif
    if (!song || mode == PreviewMode::off || song->video_id.empty())
    {
        stop(video);
        return;
    }
    muted_ = mode == PreviewMode::muted;
    const bool moved = focus_ != song->id;
    if (moved)
    {
        pending_ = true;
        focus_ = song->id;
        focused_at_ = now_;
        if (state_ == State::playing)
        {
            fade_from_ = opacity_;
            fade_at_ = now_;
            state_ = State::fading;
        }
        else if (state_ != State::fading)
            finish(video);
    }
    if (state_ == State::waiting && now_ - focused_at_ >= rest && now_ >= next_request_)
    {
        // SongInfo has chart times but does not carry VIDEOGAP.
        double start = song->preview_start_s.value_or(song->duration_s * .25);
        video.open(song->video_id, std::max(0., start), 360);
        pending_ = false;
        next_request_ = now_ + 3;
        state_ = State::loading;
        return;
    }
    if (!owns_video())
        return;

    video.update();
    if (video.state == Playback::failed || video.state == Playback::ended)
    {
        if (video.state == Playback::failed)
        {
            const VideoFailure reason = classify_video_failure(video.detail);
            failure_ = reason;
            if (++failures_ >= 3 || reason == VideoFailure::login_required)
            {
                next_request_ = now_ + 600;
                failures_ = 0;
            }
        }
        finish(video);
        return;
    }
    if (state_ == State::loading && video.state == Playback::ready)
    {
        state_ = State::playing;
        started_ = now_;
        failure_ = VideoFailure::none;
        played_ = true;
    }
    if (state_ == State::playing)
    {
        double elapsed = now_ - started_;
        opacity_ = static_cast<float>(std::min(1., elapsed / fade));
        if (elapsed >= 29.5)
        {
            fade_at_ = started_ + 29.5;
            fade_from_ = 1;
            state_ = State::fading;
        }
    }
    if (state_ == State::fading)
    {
        opacity_ = fade_from_ * static_cast<float>(std::max(0., 1 - (now_ - fade_at_) / fade));
        if (opacity_ <= 0)
            finish(video);
    }
}
} // namespace hui::app
