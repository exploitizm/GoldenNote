// GoldenNote - Map delayed microphone batches to the performance timeline.
// Copyright (C) 2026 GoldenNote contributors
// SPDX-License-Identifier: GPL-3.0-or-later

#include "app/sing_session.hpp"
#include "karaoke/timing.hpp"
#include <cmath>
#include <limits>

namespace hui::app
{
namespace k = ::karaoke;
std::int64_t PitchGrid::slot_at(double song_s)
{
    return std::int64_t(std::floor(song_s * (1000. / kStepMs) + .5));
}
void PitchGrid::open_to(std::int64_t slot)
{
    if (open != kNoSlot && slot <= open)
        return;
    // A long jump (a seek) leaves nothing worth keeping.
    std::int64_t from =
        open == kNoSlot || slot - open > std::int64_t(kSlots) ? slot - kSlots + 1 : open + 1;
    for (auto n = from; n <= slot; ++n)
        tenths[std::size_t(((n % std::int64_t(kSlots)) + kSlots) % kSlots)] = kNone;
    open = slot;
}
void PitchGrid::add(double t, double chart_pitch, bool valid)
{
    // Frames before the song (the clock not yet running) belong to no slot.
    if (!(t > -1e6))
        return;
    const auto slot = slot_at(t);
    if (sealed != kNoSlot && slot <= sealed)
        return;
    open_to(slot);
    if (valid && slot == open)
        tenths[std::size_t(((slot % std::int64_t(kSlots)) + kSlots) % kSlots)] =
            std::int16_t(std::clamp(std::lround(chart_pitch * 10.), -2000L, 2000L));
}
void PitchGrid::seal(double t)
{
    if (!(t > -1e6))
        return;
    // A slot is complete once frames have come for the whole of its 50 ms.
    const auto slot = std::int64_t(std::floor(t * (1000. / kStepMs) - .5));
    if (sealed != kNoSlot && slot <= sealed)
        return;
    open_to(slot);
    sealed = slot;
}
void PitchGrid::recent(std::int64_t last, std::size_t most,
                       std::vector<std::optional<int>> &out) const
{
    out.clear();
    if (sealed == kNoSlot || last > sealed || most == 0)
        return;
    const std::size_t count = std::min(most, kSlots);
    for (auto n = last - std::int64_t(count) + 1; n <= last; ++n)
    {
        const auto v = tenths[std::size_t(((n % std::int64_t(kSlots)) + kSlots) % kSlots)];
        // Slots before the first frame, or overwritten since, are not known.
        if (open - n >= std::int64_t(kSlots) || v == kNone)
            out.push_back(std::nullopt);
        else
            out.push_back(int(v));
    }
}
SingSession::SingSession(k::Chart song, Parts setup, std::int64_t delay)
    : chart(std::move(song)), parts(setup), fallback_us(delay)
{
    restart();
}
// D-020: for YouTube, chart zero is at VIDEOGAP on the media clock.
double SingSession::chart_time(double media) const
{
    return media - chart.videogap_s;
}
double SingSession::seek_s() const
{
    return chart.start_s ? std::max(0., *chart.start_s + chart.videogap_s) : 0.;
}
void SingSession::restart()
{
    clock_.reset();
    draining = finished = false;
    position = chart_time(seek_s());
    picture = position - lyrics_s_;
    end = position;
    for (size_t i = 0; i < parts.size(); ++i)
    {
        auto p = parts[i];
        auto &s = singers[i];
        auto sung = std::move(s.sung);
        s = Singer{};
        s.sung = std::move(sung);
        s.sung.clear();
        s.round_trip_us = fallback_us;
        if (!p.on || p.track >= chart.tracks.size())
            continue;
        s.scorer.emplace(k::prepare_song(chart, p.track, p.difficulty));
        for (const auto &line : chart.tracks[p.track].lines)
            end = std::max(end, k::line_end_s(chart, line) + 2.);
    }
    end = std::min(end, k::song_end_s(chart).value_or(std::numeric_limits<double>::max()));
    // Once for the whole song: nothing is allocated while somebody sings.
    for (auto &s : singers)
        if (s.scorer)
            s.sung.reserve(k::sung_moments(end - position, s.scorer->song().config.frame_s));
}

void SingSession::update(std::int64_t now, double raw, bool playing, bool ended,
                         const std::array<VoiceBatch, kMaxSingers> &voices, BleedInputs *bleed)
{
    if (finished)
        return;
    if (!draining)
    {
        position = chart_time(clock_.sample(now, raw, playing || ended));
        if (ended || position >= end)
        {
            draining = true;
            end = position = std::min(position, end);
            // Include the detector window and a few late polls.
            deadline_ = now;
        }
        picture = position - lyrics_s_;
    }
    bool all_done = draining;
    for (size_t i = 0; i < singers.size(); ++i)
    {
        auto &s = singers[i];
        if (!s.scorer || s.closed)
            continue;
        auto &score = *s.scorer;
        const auto &batch = voices[i];
        const auto allowance = batch.source >= 0 ? 300000 : 100000;
        s.round_trip_us = batch.delay_ms < 0 ? fallback_us : batch.delay_ms * 1000;
        const auto round_trip_us = s.round_trip_us;
        if (bleed &&
            (bleed->sources[i] != batch.source || bleed->generations[i] != batch.generation))
        {
            bleed->sources[i] = batch.source;
            bleed->generations[i] = batch.generation;
            bleed->gates[i] = {};
            s.bleed = {};
        }

        auto phrases = score.finished_phrases().size();
        for (auto &v : voices[i].frames)
        {
            auto pos = clock_.position_at(v.time_us - round_trip_us);
            if (voices[i].state != audio::VoiceState::connected || !pos || chart_time(*pos) >= end)
            {
                ++s.dropped;
                continue;
            }
            double t = chart_time(*pos);
            if (t < s.advanced)
            {
                ++s.late;
                continue;
            }
            s.advanced = s.framed = t;
            bool pass = true;
            if (bleed)
            {
                const bool phone = batch.source >= 0;
                const auto *profile =
                    !phone && v.rms_db >= audio::BleedConfig::silence_db ? &v.spectrum : nullptr;
                const auto ref = bleed->output.compare(v.time_us - round_trip_us, profile);
                pass = bleed->gates[i].accept(v.time_us, v.rms_db, ref.peak, s.bleed, phone,
                                              ref.match);
            }
            // An invalid live pitch also breaks the line across the gap.
            score.push({t, v.hz, v.confidence, pass ? v.rms_db : -120.f, pass && v.voiced}, 0);
            score.advance(t);
            const auto &live = score.live_pitch();
            s.trail[s.used++ % s.trail.size()] = live;
            s.grid.add(t, live.chart_pitch, live.valid);
            if (pass && v.voiced && v.hz > 0 &&
                v.confidence >= score.song().config.min_confidence &&
                s.sung.size() < s.sung.capacity())
                s.sung.push_back({float(t), float(k::hz_to_midi(v.hz))});
            s.heard |= pass && (v.voiced || v.rms_db >= score.song().config.rap_min_db);
        }
        // Silence can produce no frames at all. Leave room for the detector's backlog.
        if (auto pos = clock_.position_at(now - round_trip_us - allowance))
        {
            s.advanced = std::max(s.advanced, std::min(end, chart_time(*pos)));
            score.advance(s.advanced);
        }
        s.grid.seal(s.advanced);
        if (score.finished_phrases().size() > phrases)
        {
            s.word = k::phrase_word(score.finished_phrases().back().accuracy, score.song().config);
            s.word_until = position + 1;
        }
        if (draining && now >= deadline_ + round_trip_us + allowance)
        {
            score.finish();
            s.closed = true;
        }
        else
            all_done = false;
    }
    finished = all_done;
}
} // namespace hui::app
