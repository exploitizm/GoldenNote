// GoldenNote - Real-time YIN pitch detector for one singer's microphone.
// Copyright (C) 2026 GoldenNote contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// Algorithm: YIN, A. de Cheveigne and H. Kawahara, "YIN, a fundamental frequency estimator
// for speech and music", JASA 111(4), 2002, steps 1-5: difference function d(tau),
// cumulative mean normalised difference d'(tau), absolute threshold (first dip below it,
// followed down to its local minimum; global minimum when there is none, then the frame is
// unvoiced), and parabolic interpolation of d(tau) around the chosen lag. Step 6 (best local
// estimate) is left out: it multiplies the cost and the threshold already avoids octave
// errors on the test signals. A silence gate on RMS skips the analysis entirely.
//
// Decimation: the direct difference function costs W * lag_max multiply-adds per frame,
// and both W and lag_max scale with the sample rate, so analysing at 48 kHz / D costs about
// D^2 less. The input is low-passed by a windowed-sinc FIR (Blackman window, 22 * D + 1
// taps, -6 dB at 0.375 * the output rate, stop band from about half the output rate) and
// only every D-th output is computed. At D = 3 (16 kHz) the pass band reaches ~4 kHz, which
// keeps the harmonics up to the 4th of a 1100 Hz soprano note; accuracy stays within the
// tested limits (pure sines within +-10 cents up to 1000 Hz). An FFT difference function
// would cut the cost further but needs an FFT we do not have in the tree; at the cost below
// it is not worth it.
//
// Measured cost, host CPU AMD Ryzen 7 3700X (Zen 2, 3.6 GHz base), clang++ 21,
// -O2 without sanitizers (tools/build-pitch-wav.sh, `pitch-wav --bench`), 60 s of a
// voice-like harmonic tone, window 32 ms, hop 5 ms (200 frames/s), lag range 70-1100 Hz:
//
//   decimation  analysis  window       latency   us CPU per    share of     same, -O2 +
//                         (input)                audio second  one core     ASan/UBSan
//   1 (none)    48 kHz    1536 (32 ms)  15.99 ms  14500         1.45 %       22.9 %
//   1 (none)    48 kHz    2048 (43 ms)  21.32 ms  23300         2.33 %       -
//   2           24 kHz    1536          16.44 ms   4450         0.45 %        5.8 %
//   2           24 kHz    2048          21.77 ms   6800         0.68 %       -
//   3           16 kHz    1536          16.66 ms   2350         0.24 %        2.8 %
//   3           16 kHz    2049 (D=3)    22.00 ms   3450         0.34 %        4.2 %
//
//   (median of four runs, each best of 3 passes; one earlier run was ~1.6x slower across
//   the board, WSL2 scheduling noise. The last column is the DISABLED_ GoogleTest benchmark
//   in the sanitized unit-test build, one run, for comparison only.) Decimating by 3 is ~6x
//   cheaper than analysing at 48 kHz (not 9x: the FIR and per-sample work remain). Two
//   singers at the default cost about 0.5 % of one host core; the PS5's Zen 2 cores run at
//   a similar clock, so the console figure should be of the same order (to be measured).
//
// Default: D = 3, window 1536, hop 240, threshold 0.12. Inherent delay (latency_s()) for
// the default: 16.66 ms (half the window plus the FIR's group delay).
//
// Real-time rules: every buffer is sized in the constructor; ring buffers are written twice
// (at i and i + N) so each window is one contiguous span without wrap handling.

#include "karaoke/pitch.hpp"

#include <algorithm>
#include <cmath>

namespace karaoke
{

namespace
{

constexpr double kPi = 3.14159265358979323846;

std::size_t round_up(std::size_t value, std::size_t multiple)
{
    return (value + multiple - 1) / multiple * multiple;
}

} // namespace

PitchDetector::PitchDetector(const PitchConfig &config) : config_(config)
{
    if (config_.sample_rate <= 0)
    {
        config_.sample_rate = 48000;
    }
    config_.decimation = std::max(config_.decimation, 1);
    if (!(config_.min_hz > 0.0f))
    {
        config_.min_hz = 70.0f;
    }
    if (!(config_.max_hz > config_.min_hz))
    {
        config_.max_hz = config_.min_hz * 2.0f;
    }
    const auto dec = static_cast<std::size_t>(config_.decimation);
    const double rate = analysis_rate();
    lag_min_ = std::max<std::size_t>(2, static_cast<std::size_t>(rate / config_.max_hz));
    lag_max_ = std::max(lag_min_ + 1, static_cast<std::size_t>(std::ceil(rate / config_.min_hz)));

    config_.hop = std::max(dec, config_.hop / dec * dec);
    // The window must hold the longest lag plus an integration span at least as long.
    length_ =
        std::max(round_up(std::max<std::size_t>(config_.window, 1), dec) / dec, 2 * lag_max_ + 2);
    config_.window = length_ * dec;
    integrate_ = length_ - lag_max_ - 1;
    config_.queue_capacity = std::max<std::size_t>(config_.queue_capacity, 1);

    if (dec > 1)
    {
        taps_ = 22 * dec + 1;
        fir_.resize(taps_);
        const double cutoff = 0.375 / static_cast<double>(dec); // cycles per input sample
        const double middle = static_cast<double>(taps_ - 1) / 2.0;
        double sum = 0.0;
        for (std::size_t k = 0; k < taps_; ++k)
        {
            const double n = static_cast<double>(k) - middle;
            const double sinc =
                n == 0.0 ? 2.0 * cutoff : std::sin(2.0 * kPi * cutoff * n) / (kPi * n);
            const double phase =
                2.0 * kPi * static_cast<double>(k) / static_cast<double>(taps_ - 1);
            const double blackman = 0.42 - 0.5 * std::cos(phase) + 0.08 * std::cos(2.0 * phase);
            fir_[k] = static_cast<float>(sinc * blackman);
            sum += sinc * blackman;
        }
        for (float &tap : fir_)
        {
            tap = static_cast<float>(tap / sum);
        }
    }
    else
    {
        taps_ = 1;
        fir_.assign(1, 1.0f);
    }
    history_.assign(2 * taps_, 0.0f);
    buffer_.assign(2 * length_, 0.0f);
    diff_.assign(lag_max_ + 2, 0.0f);
    cmnd_.assign(lag_max_ + 2, 1.0f);
    queue_.assign(config_.queue_capacity, PitchFrame{});
    reset();
}

void PitchDetector::reset()
{
    std::fill(history_.begin(), history_.end(), 0.0f);
    std::fill(buffer_.begin(), buffer_.end(), 0.0f);
    history_pos_ = 0;
    buffer_pos_ = 0;
    phase_ = 0;
    queue_head_ = 0;
    queue_count_ = 0;
    dropped_ = 0;
    samples_in_ = 0;
    until_frame_ = config_.window;
}

double PitchDetector::latency_s() const
{
    const double samples =
        static_cast<double>(taps_ - 1) / 2.0 +
        static_cast<double>(length_ - 1) * static_cast<double>(config_.decimation) / 2.0;
    return samples / static_cast<double>(config_.sample_rate);
}

std::size_t PitchDetector::push(const float *mono, std::size_t frames)
{
    std::size_t produced = 0;
    for (std::size_t i = 0; i < frames; ++i)
    {
        process_sample(mono[i]);
        ++samples_in_;
        if (--until_frame_ == 0)
        {
            // window and hop are multiples of the decimation factor, so a decimated sample
            // was just written and the window ends exactly at this input sample.
            analyse();
            until_frame_ = config_.hop;
            ++produced;
        }
    }
    return produced;
}

void PitchDetector::process_sample(float x)
{
    history_[history_pos_] = x;
    history_[history_pos_ + taps_] = x;
    history_pos_ = history_pos_ + 1 == taps_ ? 0 : history_pos_ + 1;
    if (++phase_ < config_.decimation)
    {
        return;
    }
    phase_ = 0;
    // Oldest to newest; the taps are symmetric so the order does not matter.
    const float *recent = &history_[history_pos_];
    float y = 0.0f;
    for (std::size_t k = 0; k < taps_; ++k)
    {
        y += fir_[k] * recent[k];
    }
    buffer_[buffer_pos_] = y;
    buffer_[buffer_pos_ + length_] = y;
    buffer_pos_ = buffer_pos_ + 1 == length_ ? 0 : buffer_pos_ + 1;
}

void PitchDetector::analyse()
{
    const float *x = &buffer_[buffer_pos_]; // length_ samples, oldest first
    PitchFrame frame;
    const double newest = static_cast<double>(samples_in_ - 1);
    frame.t_s = (newest - static_cast<double>(taps_ - 1) / 2.0 -
                 static_cast<double>(length_ - 1) * static_cast<double>(config_.decimation) / 2.0) /
                static_cast<double>(config_.sample_rate);

    float energy = 0.0f;
    for (std::size_t i = 0; i < length_; ++i)
    {
        energy += x[i] * x[i];
    }
    const float mean_square = energy / static_cast<float>(length_);
    frame.rms_db = mean_square > 1e-12f ? 10.0f * std::log10(mean_square) : -120.0f;
    if (frame.rms_db < config_.silence_db)
    {
        enqueue(frame);
        return;
    }

    // Step 1: d(tau) = sum_j (x_j - x_{j+tau})^2 over the integration span. The lag loop is
    // innermost so it vectorises without reassociating a float reduction.
    const std::size_t lags = lag_max_ + 1; // one extra lag for the interpolation
    float *d = diff_.data();
    std::fill(diff_.begin(), diff_.end(), 0.0f);
    for (std::size_t j = 0; j < integrate_; ++j)
    {
        const float xj = x[j];
        const float *shifted = x + j;
        for (std::size_t tau = 1; tau <= lags; ++tau)
        {
            const float e = xj - shifted[tau];
            d[tau] += e * e;
        }
    }

    // Step 2: cumulative mean normalised difference.
    float *cmnd = cmnd_.data();
    cmnd[0] = 1.0f;
    float running = 0.0f;
    for (std::size_t tau = 1; tau <= lags; ++tau)
    {
        running += d[tau];
        cmnd[tau] = running > 0.0f ? d[tau] * static_cast<float>(tau) / running : 1.0f;
    }

    // Step 3: absolute threshold, then down to the bottom of that dip.
    std::size_t best = 0;
    for (std::size_t tau = lag_min_; tau <= lag_max_; ++tau)
    {
        if (cmnd[tau] < config_.threshold)
        {
            while (tau + 1 <= lag_max_ && cmnd[tau + 1] < cmnd[tau])
            {
                ++tau;
            }
            best = tau;
            break;
        }
    }
    frame.voiced = best != 0;
    if (best == 0)
    {
        best = lag_min_;
        for (std::size_t tau = lag_min_ + 1; tau <= lag_max_; ++tau)
        {
            if (cmnd[tau] < cmnd[best])
            {
                best = tau;
            }
        }
    }

    // Step 4: parabolic interpolation on d(tau) (lag_min_ >= 2, so best - 1 >= 1).
    double period = static_cast<double>(best);
    const double a = d[best - 1];
    const double b = d[best];
    const double c = d[best + 1];
    const double curve = a - 2.0 * b + c;
    if (curve > 0.0)
    {
        const double shift = 0.5 * (a - c) / curve;
        if (std::fabs(shift) < 1.0)
        {
            period += shift;
        }
    }
    frame.hz = static_cast<float>(analysis_rate() / period);
    frame.confidence = std::clamp(1.0f - cmnd[best], 0.0f, 1.0f);
    enqueue(frame);
}

void PitchDetector::enqueue(const PitchFrame &frame)
{
    const std::size_t capacity = queue_.size();
    if (queue_count_ == capacity)
    {
        queue_head_ = queue_head_ + 1 == capacity ? 0 : queue_head_ + 1;
        --queue_count_;
        ++dropped_;
    }
    queue_[(queue_head_ + queue_count_) % capacity] = frame;
    ++queue_count_;
}

bool PitchDetector::pop(PitchFrame &out)
{
    if (queue_count_ == 0)
    {
        return false;
    }
    out = queue_[queue_head_];
    queue_head_ = queue_head_ + 1 == queue_.size() ? 0 : queue_head_ + 1;
    --queue_count_;
    return true;
}

float hz_to_midi(float hz)
{
    return 69.0f + 12.0f * std::log2(hz / 440.0f);
}

float midi_to_hz(float midi)
{
    return 440.0f * std::exp2((midi - 69.0f) / 12.0f);
}

float cents_between(float a_hz, float b_hz)
{
    return 1200.0f * std::log2(b_hz / a_hz);
}

} // namespace karaoke
