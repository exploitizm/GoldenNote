// GoldenNote - Compare local frequency profiles and learn the room's playback level.
// Copyright (C) 2026 GoldenNote contributors
// SPDX-License-Identifier: GPL-3.0-or-later

#include "audio/bleed_gate.hpp"
#include <algorithm>
#include <cmath>

namespace hui::audio
{
SpectrumWindow::SpectrumWindow()
{
    constexpr double tau = 6.283185307179586;
    for (size_t i = 0; i < hann_.size(); ++i)
        hann_[i] = static_cast<float>(.5 - .5 * std::cos(tau * i / hann_.size()));
    for (size_t i = 0; i < coeff_.size(); ++i)
        coeff_[i] = static_cast<float>(2 * std::cos(tau * (i + 1) / samples_.size()));
}

void SpectrumWindow::reset()
{
    written_ = phase_ = 0;
    sum_ = 0;
}

void SpectrumWindow::push(float sample)
{
    sum_ += sample;
    if (++phase_ == 8)
    {
        samples_[written_++ % samples_.size()] = sum_ / 8;
        sum_ = 0;
        phase_ = 0;
    }
}

Spectrum SpectrumWindow::profile() const
{
    Spectrum result;
    if (written_ < samples_.size())
        return result;
    // Goertzel recurrence across independent bins, so the inner loop can vectorise.
    std::array<float, 64> prev{}, older{};
    for (size_t i = 0; i < samples_.size(); ++i)
    {
        const float x = samples_[(written_ + i) % samples_.size()] * hann_[i];
        for (size_t k = 0; k < prev.size(); ++k)
        {
            const float next = x + coeff_[k] * prev[k] - older[k];
            older[k] = prev[k];
            prev[k] = next;
        }
    }
    float total = 0;
    for (size_t k = 0; k < prev.size(); ++k)
    {
        prev[k] =
            std::max(0.f, prev[k] * prev[k] + older[k] * older[k] - coeff_[k] * older[k] * prev[k]);
        total += prev[k];
    }
    if (total > 1e-6f)
        for (size_t k = 0; k < prev.size(); ++k)
            result.bins[k] = static_cast<std::uint8_t>(255 * std::sqrt(prev[k] / total) + .5f);
    return result;
}

bool Spectrum::matches(const Spectrum &other) const
{
    // Squared distance of unit vectors. A shared fundamental with different
    // harmonics should not be enough. Empty profiles must never match.
    unsigned distance = 0, power = 0;
    for (size_t i = 0; i < bins.size(); ++i)
    {
        const int delta = bins[i] - other.bins[i];
        distance += delta * delta;
        power += bins[i] * bins[i];
    }
    // At scale 255 this requires roughly 0.992 cosine similarity.
    return power > 0 && distance < 1000;
}

OutputLevel output_level(SpectrumWindow &window, std::int64_t us,
                         std::span<const std::int16_t> stereo)
{
    const float db = output_db(stereo);
    for (size_t i = 1; i < stereo.size(); i += 2)
        window.push((stereo[i - 1] + stereo[i]) / 65536.f);
    return {us, db, db >= BleedConfig::output_floor ? window.profile() : Spectrum{}};
}

float output_db(std::span<const std::int16_t> stereo)
{
    double power = 0;
    for (double sample : stereo)
        power += sample * sample;
    return power > 0
               ? static_cast<float>(10 * std::log10(power / stereo.size() / (32768. * 32768.)))
               : -120.f;
}

void OutputHistory::poll(LevelRing &ring)
{
    OutputLevel level;
    for (size_t i = 0; i < levels_.size() && ring.pop(level); ++i)
        levels_[written_++ % levels_.size()] = level;
}

OutputHistory::Comparison OutputHistory::compare(std::int64_t us, const Spectrum *mic) const
{
    // Output is stamped at the start of its final 256-frame block. The
    // frequency profile is centred 16 ms before the end of that block.
    constexpr auto centre_us = 16000 - 256 * 1000000 / 48000;
    Comparison result;
    unsigned matches = 0;
    for (size_t i = 0; i < std::min(written_, levels_.size()); ++i)
    {
        const auto &level = levels_[(written_ - 1 - i) % levels_.size()];
        const auto delta = level.us - us;
        if (delta < -BleedConfig::radius_us)
            break;
        if (delta <= BleedConfig::radius_us)
            result.peak = std::max(result.peak, level.db);
        // A single output block can overlap many mic frames. Require more
        // than one matching profile, even when playback stalls.
        if (mic && !result.match && std::abs(delta - centre_us) <= BleedConfig::radius_us &&
            level.db >= BleedConfig::output_floor && mic->matches(level.spectrum))
            result.match = ++matches >= 2;
    }
    return result;
}

int LevelHistogram::add(float db)
{
    int bin = std::clamp(static_cast<int>(std::round(db)) + 120, 0, 160);
    ++bins_[bin];
    ++count_;
    return bin;
}
void LevelHistogram::remove(int bin)
{
    --bins_[bin];
    --count_;
}
int LevelHistogram::percentile(unsigned percent) const
{
    unsigned rank = (count_ * percent + 99) / 100;
    for (size_t i = 0; i < bins_.size(); ++i)
    {
        if (rank <= bins_[i])
            return static_cast<int>(i) - 120;
        rank -= bins_[i];
    }
    return -120;
}

bool BleedGate::accept(std::int64_t us, float mic, float reference, BleedStats &song, bool phone,
                       bool match)
{
    using C = BleedConfig;
    // A volume increase otherwise leaves the old low percentile in charge for
    // several seconds. Relearn only if the new offset stays steady below the
    // voice ceiling. An isolated onset or a strong singer cannot trigger this.
    // Unprocessed browser microphones can sit well below the controller's AGC.
    const float ceiling = phone ? -40.f : C::ceiling;
    const float offset = mic - reference;
    const bool near_ceiling = mic >= ceiling - C::hysteresis_db;
    const bool louder = song.learned && offset > song.leak + C::margin_db;
    if (louder && reference >= C::learn_floor && mic < ceiling)
    {
        const float tolerance = near_ceiling ? C::near_ceiling_tolerance : C::step_tolerance;
        if (!song.elevated || std::abs(offset - song.candidate) > tolerance)
        {
            song.candidate = offset;
            song.elevated = 0;
        }
        // Near the ceiling require a second of stable offsets before
        // treating a louder sound as a volume change.
        if (++song.elevated >= (near_ceiling ? C::near_ceiling_frames : C::step_frames))
        {
            song.elevated = 0;
            offsets_ = {};
            next_ = 0;
            song.last_above = us - C::hold_us - 1;
        }
    }
    else
        song.elevated = 0;

    // Brief gaps in the mic can dominate the low percentile and open the gate
    // for the TV. Sustained silence during playback still identifies headphones.
    if (reference >= C::learn_floor && mic < C::silence_db)
    {
        if (song.quiet < C::warmup)
            ++song.quiet;
    }
    else
        song.quiet = 0;

    // Once the room is known, keep a voice near the ceiling from replacing
    // the entire estimate during a long note.
    if (reference >= C::learn_floor && mic < ceiling &&
        (!near_ceiling || !louder || offsets_.count() == 0) &&
        (mic >= C::silence_db || song.quiet == C::warmup))
    {
        if (offsets_.count() == recent_.size())
            offsets_.remove(recent_[next_]);
        recent_[next_] = static_cast<std::uint8_t>(offsets_.add(offset));
        next_ = (next_ + 1) % recent_.size();
    }
    song.learned = offsets_.count() >= C::warmup;
    song.leak = song.learned ? offsets_.percentile(C::percentile) : C::initial_db;
    bool pass = true;
    // Headphones can put the entire estimated range below detector silence.
    float threshold = std::min(ceiling, reference + song.leak + C::margin_db);
    if (reference >= C::output_floor && threshold > C::silence_db)
    {
        bool held = us - song.last_above <= C::hold_us;
        if (held)
            threshold -= C::hysteresis_db;
        song.low = song.high == -120 ? threshold : std::min(song.low, threshold);
        song.high = std::max(song.high, threshold);
        if (mic > threshold)
            song.last_above = us;
        else
            pass = held;
    }
    else
        song.last_above = us - C::hold_us - 1;
    // Eight 5 ms hops guard against coincidental overlap. Release immediately
    // on independent sound and restart after a gap longer than two hops.
    if (!phone && match)
    {
        if (us - song.last_match > 10000)
            song.matches = 0;
        song.last_match = us;
        if (++song.matches >= 8)
        {
            song.suppressed += pass;
            pass = false;
            song.last_above = us - C::hold_us - 1;
        }
    }
    else
        song.matches = 0;
    (pass ? song.accepted : song.rejected).add(mic);
    return pass;
}
} // namespace hui::audio
