// GoldenNote - T-001 onset test with a narrow-band check for the first arrival.
// Copyright (C) 2026 GoldenNote contributors
// SPDX-License-Identifier: GPL-3.0-or-later

#include "audio/round_trip.hpp"
#include <algorithm>
#include <cmath>
#include <cstdlib>

namespace hui::audio
{
void RoundTrip::start(VoiceInput &voice, Mixer *mixer, std::span<const int> sources)
{
    cancel();
    completed_ = 0;
    count_ = 0;
    for (int source : sources)
    {
        if (source == VoiceInput::none || result(source) != nullptr)
            continue;
        results_[count_] = {};
        results_[count_].source = source;
        results_[count_].state = State::running;
        tracks_[count_] = {};
        tracks_[count_].generation = voice.generation(source);
        ++count_;
    }
    mic_ = &voice;
    out_ = mixer;
    bool any = false;
    for (std::size_t i = 0; i < count_; ++i)
        any |= check(i, voice.status(results_[i].source));
    if (!any || !mixer)
    {
        stop(State::output);
        return;
    }
    static_assert(kSampleRate == 48000 && kSampleRate == kMicSampleRate);
    for (size_t i = 0; i < sine_.size(); ++i)
        sine_[i] = float(std::sin(6.283185307179586 * double(i) / 48));
    listen();
    request();
}
const RoundTrip::Result *RoundTrip::result(int source) const
{
    for (std::size_t i = 0; i < count_; ++i)
        if (results_[i].source == source)
            return &results_[i];
    return nullptr;
}
// Only those still in the running send their numbers.
void RoundTrip::listen()
{
    unsigned phones = 0;
    bool local = false;
    for (const auto &r : results())
    {
        if (r.state != State::running)
            continue;
        if (r.source >= 0)
            phones |= 1u << r.source;
        else
            local = true;
    }
    mic_->set_listener(local ? this : nullptr);
    mic_->measure(phones);
}
void RoundTrip::request()
{
    for (auto &track : tracks_)
        track.cycles.fill({});
    stamped_ = false;
    requested_ = mic_->now_us();
    id_ = out_->request_click();
}
// Ends the clicks. Whoever was still listening gets `rest`.
void RoundTrip::stop(State rest)
{
    for (std::size_t i = 0; i < count_; ++i)
        if (results_[i].state == State::running)
            results_[i].state = rest;
    if (out_)
        out_->end_calibration();
    if (mic_)
    {
        mic_->set_listener(nullptr);
        mic_->measure(0);
    }
    mic_ = nullptr;
    out_ = nullptr;
}
void RoundTrip::cancel()
{
    stop(State::idle);
}
bool RoundTrip::check(std::size_t i, VoiceState status)
{
    if (results_[i].state != State::running)
        return false;
    if (status == VoiceState::connected)
        return true;
    results_[i].state = status == VoiceState::muted ? State::muted : State::missing;
    return false;
}
void RoundTrip::samples(int source, std::span<const float> mono, std::int64_t first,
                        VoiceState status)
{
    std::size_t at = 0;
    while (at < count_ && results_[at].source != source)
        ++at;
    // Looked at for every grain: a mute shorter than a frame spoils the measurement too.
    if (at == count_ || !check(at, status))
        return;
    if (!stamped_)
        stamped_ = out_->click_time(id_, start_);
    if (!stamped_)
        return;
    auto &track = tracks_[at];
    track.heard = true;
    auto position = std::llround(double(first - start_) * .048);
    for (float sample : mono)
    {
        if (position >= 0 && position < static_cast<std::int64_t>(track.cycles.size() * 48))
        {
            auto &cycle = track.cycles[size_t(position) / 48];
            const auto phase = size_t(position) % 48;
            cycle.energy += sample * sample;
            cycle.sine += sample * sine_[phase];
            cycle.cosine += sample * sine_[(phase + 12) % 48];
        }
        ++position;
    }
}
void RoundTrip::update()
{
    if (mic_)
        update(mic_->tones());
}
void RoundTrip::update(std::span<const net::Reading> tones)
{
    if (!mic_)
        return;
    bool any = false, phones = false;
    for (std::size_t i = 0; i < count_; ++i)
    {
        const int source = results_[i].source;
        if (!check(i, mic_->generation(source) == tracks_[i].generation ? mic_->status(source)
                                                                        : VoiceState::none))
            continue;
        any = true;
        phones |= source >= 0;
    }
    if (!any)
    {
        stop(State::missing);
        return;
    }
    listen();
    if (!stamped_)
        stamped_ = out_->click_time(id_, start_);
    const auto now = mic_->now_us();
    if (!stamped_)
    {
        if (now - requested_ > 1000000)
            stop(State::output);
        return;
    }
    for (const auto &r : tones)
        for (std::size_t i = 0; i < count_; ++i)
        {
            if (results_[i].state != State::running || r.phone != results_[i].source ||
                r.generation != tracks_[i].generation)
                continue;
            tracks_[i].heard = true;
            auto ms = (r.us - start_ + 500) / 1000;
            if (ms >= 0 && ms < window_ms)
            {
                tracks_[i].cycles[ms].energy = 48 * r.power;
                tracks_[i].cycles[ms].purity = r.purity;
            }
        }
    // A phone's numbers are on their way a little longer.
    if (now - start_ < (phones ? 1120000 : 850000))
        return;
    const bool last = completed_ + 1 == clicks;
    for (std::size_t i = 0; i < count_; ++i)
    {
        if (results_[i].state != State::running)
            continue;
        analyse(results_[i], tracks_[i]);
        if (last)
            summarize(results_[i], tracks_[i]);
    }
    ++completed_;
    if (last)
        stop(State::idle);
    else
        request();
}
void RoundTrip::analyse(Result &result, Track &track) const
{
    const auto &cycles = track.cycles;
    // T-001 used the room RMS as the onset threshold. Estimate it across
    // the whole interval, excluding the loudest 5% (click and reflections).
    std::array<float, window_ms> powers;
    for (size_t i = 0; i < powers.size(); ++i)
        powers[i] = cycles[i].energy / 48;
    constexpr int quiet = powers.size() * 95 / 100;
    std::nth_element(powers.begin(), powers.begin() + quiet, powers.end());
    float noise = 0;
    for (int i = 0; i < quiet; ++i)
        noise += powers[i] / quiet;
    // Sustained sound above -24 dBFS (speech measured at -8), or a large
    // transient that overloads the mic for tens of ms, spoils this trial.
    if (noise > .004f ||
        std::count_if(powers.begin(), powers.end(), [](float p) { return p > .06f; }) > 24)
    {
        if (completed_)
            ++track.noisy;
        return;
    }
    const float threshold = std::max(0.000012f, noise * 7);
    // Search in time order. Four full cycles fit even when onset straddles
    // a bin. Require most of their power at 1 kHz, with a quiet leading edge.
    for (int i = kMinMs; i <= kMaxMs; ++i)
    {
        float energy = 0, s = 0, c = 0;
        for (int j = i; j < i + 4; ++j)
        {
            const auto &b = cycles[j];
            energy += b.energy;
            s += b.sine;
            c += b.cosine;
        }
        if (energy < 192 * threshold ||
            (result.source >= 0 ? cycles[i].purity < .72f
                                : 2 * (s * s + c * c) < .72f * 192 * energy))
            continue;
        int onset = i;
        // Refine the rising edge like the probe, here in one-cycle steps.
        while (onset > kMinMs && onset > i - 2 && cycles[onset - 1].energy > 48 * threshold * .55f)
            --onset;
        while (onset < i + 3 && cycles[onset].energy < 48 * threshold * .55f)
            ++onset;
        if (onset > kMaxMs || cycles[onset - 3].energy > 48 * threshold)
            continue;
        result.heard_ms[completed_] = onset;
        break;
    }
}
void RoundTrip::summarize(Result &result, const Track &track)
{
    if (!track.heard)
    {
        result.state = State::unheard;
        return;
    }
    // The first click wakes some TVs. Only the remaining eleven vote.
    std::array<int, clicks> values{};
    int n = 0;
    for (int i = 1; i < clicks; ++i)
        if (result.heard_ms[i])
            values[n++] = result.heard_ms[i];
    std::sort(values.begin(), values.begin() + n);
    int first = 0;
    for (int i = 0, j = 0; i < n; ++i)
    {
        while (j < n && values[j] - values[i] <= 15)
            ++j;
        if (j - i > result.good)
        {
            first = i;
            result.good = j - i;
        }
    }
    if (result.good)
        result.spread_ms = values[first + result.good - 1] - values[first];
    if (result.good >= 6)
    {
        result.delay_ms =
            (values[first + (result.good - 1) / 2] + values[first + result.good / 2] + 1) / 2;
        result.state = State::success;
    }
    else
        result.state = track.noisy >= 6 ? State::noisy
                       : n >= 6         ? State::inconsistent
                                        : State::silent;
}

std::array<bool, RoundTrip::kInputs> far_off(std::span<const int> delays)
{
    // Generous guesses: the TV's part is the same for all, only the phones' own parts differ.
    constexpr int kApart = 200, kFewest = 50, kMost = 600;
    std::array<bool, RoundTrip::kInputs> result{};
    const std::size_t n = std::min(delays.size(), result.size());
    std::array<int, RoundTrip::kInputs> sorted{};
    std::copy_n(delays.begin(), n, sorted.begin());
    std::sort(sorted.begin(), sorted.begin() + n);
    const int middle = n ? (sorted[(n - 1) / 2] + sorted[n / 2]) / 2 : 0;
    // Of two, either may be the wrong one.
    const int limit = n == 2 ? kApart / 2 : kApart;
    for (std::size_t i = 0; i < n; ++i)
        result[i] =
            delays[i] < kFewest || delays[i] > kMost || std::abs(delays[i] - middle) > limit;
    return result;
}
} // namespace hui::audio
