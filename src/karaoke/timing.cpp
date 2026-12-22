// GoldenNote - UltraStar beat/second conversion and chart pitch to frequency.
// Copyright (C) 2026 GoldenNote contributors
// SPDX-License-Identifier: GPL-3.0-or-later

#include "karaoke/timing.hpp"

#include <cmath>
#include <algorithm>

namespace karaoke
{

double beat_duration_s(const Chart &chart)
{
    if (!chart.bpm || !(*chart.bpm > 0.0))
    {
        return 0.0;
    }
    return 60.0 / (*chart.bpm * 4.0);
}

double beat_to_seconds(const Chart &chart, double beat)
{
    auto it = std::upper_bound(chart.tempos.begin(), chart.tempos.end(), beat,
                               [](double b, const Chart::Tempo &t) { return b < t.beat; });
    if (it != chart.tempos.begin())
    {
        --it;
        return chart.gap_ms / 1000. + it->seconds + (beat - it->beat) * 15. / it->bpm;
    }
    return chart.gap_ms / 1000.0 + beat * beat_duration_s(chart);
}

double seconds_to_beat(const Chart &chart, double seconds)
{
    const double relative = seconds - chart.gap_ms / 1000.;
    auto it = std::upper_bound(chart.tempos.begin(), chart.tempos.end(), relative,
                               [](double s, const Chart::Tempo &t) { return s < t.seconds; });
    if (it != chart.tempos.begin())
    {
        --it;
        return it->beat + (relative - it->seconds) * it->bpm / 15.;
    }
    const double per_beat = beat_duration_s(chart);
    if (per_beat <= 0.0)
    {
        return 0.0;
    }
    return (seconds - chart.gap_ms / 1000.0) / per_beat;
}

double note_start_s(const Chart &chart, const Note &note)
{
    return beat_to_seconds(chart, note.start_beat);
}

double note_end_s(const Chart &chart, const Note &note)
{
    return beat_to_seconds(chart, note.end_beat());
}

double line_start_s(const Chart &chart, const Line &line)
{
    return beat_to_seconds(chart, line.start_beat());
}

double line_end_s(const Chart &chart, const Line &line)
{
    return beat_to_seconds(chart, line.end_beat());
}

double audio_to_video_s(const Chart &chart, double audio_s)
{
    return audio_s - chart.videogap_s;
}

double video_to_audio_s(const Chart &chart, double video_s)
{
    return video_s + chart.videogap_s;
}

std::optional<double> song_start_s(const Chart &chart)
{
    return chart.start_s;
}

std::optional<double> song_end_s(const Chart &chart)
{
    if (!chart.end_ms)
    {
        return std::nullopt;
    }
    return *chart.end_ms / 1000.0;
}

int pitch_to_midi(int chart_pitch)
{
    return chart_pitch + 60;
}

double pitch_to_hz(int chart_pitch)
{
    return 440.0 * std::exp2((pitch_to_midi(chart_pitch) - 69) / 12.0);
}

} // namespace karaoke
