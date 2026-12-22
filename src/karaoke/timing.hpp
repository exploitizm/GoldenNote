// GoldenNote - UltraStar beat/second conversion and chart pitch to frequency.
// Copyright (C) 2026 GoldenNote contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// All times here are seconds on the song's *audio* timeline, 0 = the start of the audio
// (for us: the start of the YouTube video's soundtrack). Per the UltraStar spec:
//
// - #BPM is quadrupled: one beat lasts 60 / (BPM * 4) seconds.
// - #GAP is milliseconds from the start of the audio to beat 0, so
//   t(beat) = GAP / 1000 + beat * 60 / (BPM * 4) until the first B marker.
//   Each B marker starts another constant-tempo segment at an absolute beat.
// - #VIDEOGAP is seconds by which the background video is delayed against the audio; a
//   negative value skips that much at the start of the video. So the video frame that shows
//   at audio time t is video time t - VIDEOGAP. The spec writes this for a separate audio
//   file plus a video; how it applies when the video *is* the audio (YouTube) is not stated.
// - #START (seconds) and #END (milliseconds) say where in the audio to start and stop the
//   song. They do not move notes: note times are always relative to the audio start.
//
// None of this reads a clock: callers pass Player::clock_s() (docs/ARCHITECTURE.md).

#pragma once

#include "karaoke/chart.hpp"

#include <optional>

namespace karaoke
{

// Seconds per beat, or 0 when the chart has no usable BPM.
double beat_duration_s(const Chart &chart);

// Beat (absolute, fractional allowed) to audio seconds. Without a BPM every beat maps to GAP.
double beat_to_seconds(const Chart &chart, double beat);
// Audio seconds to a fractional beat. Without a BPM returns 0.
double seconds_to_beat(const Chart &chart, double seconds);

double note_start_s(const Chart &chart, const Note &note);
double note_end_s(const Chart &chart, const Note &note);
// A line runs from its first note's start to its last note's end.
double line_start_s(const Chart &chart, const Line &line);
double line_end_s(const Chart &chart, const Line &line);

// Audio time <-> background video time, applying #VIDEOGAP as the spec describes.
double audio_to_video_s(const Chart &chart, double audio_s);
double video_to_audio_s(const Chart &chart, double video_s);

// #START and #END as audio seconds, when present.
std::optional<double> song_start_s(const Chart &chart);
std::optional<double> song_end_s(const Chart &chart);

// The spec: pitch 0 is C4 (middle C, MIDI note 60), one step per semitone, A4 = 440 Hz.
int pitch_to_midi(int chart_pitch);
double pitch_to_hz(int chart_pitch);

} // namespace karaoke
