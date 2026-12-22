// GoldenNote - Real-time YIN pitch detector for one singer's microphone.
// Copyright (C) 2026 GoldenNote contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// One PitchDetector per singer; detectors share no state. Construction allocates every
// buffer; push(), pop() and the rest never allocate, lock or do I/O, so they may run on the
// mic or frame thread. Algorithm, decimation choice and measured cost: see pitch.cpp.

#pragma once

#include <cstddef>
#include <cstdint>
#include <vector>

namespace karaoke
{

struct PitchConfig
{
    int sample_rate = 48000; // input rate, Hz
    float min_hz = 70.0f;    // lowest pitch searched (bass)
    float max_hz = 1100.0f;  // highest pitch searched (soprano)
    // Integer factor the input is low-passed and decimated by before analysis:
    // 1 = none, 2 = 24 kHz, 3 = 16 kHz (default; see pitch.cpp for the numbers).
    int decimation = 3;
    // Input samples per analysis frame and between frames. Both are rounded to a multiple
    // of `decimation`, and the window is enlarged if it cannot hold two periods of min_hz.
    std::size_t window = 1536; // 32 ms at 48 kHz
    std::size_t hop = 240;     // 5 ms at 48 kHz
    // YIN absolute threshold on the cumulative mean normalised difference: the first dip
    // below it is the period. Lower = stricter voicing, fewer octave-down errors.
    float threshold = 0.12f;
    // Frames whose RMS (after the decimation low-pass) is below this are unvoiced and are
    // not analysed at all.
    float silence_db = -50.0f;
    // Frames waiting for pop(); when full the oldest frame is dropped.
    std::size_t queue_capacity = 256;
};

struct PitchFrame
{
    // Centre of the analysed audio, seconds after the first sample pushed (filter delay
    // already removed): the frame describes the input at this instant.
    double t_s = 0.0;
    float hz = 0.0f;         // best period estimate; 0 when the frame is below silence_db
    float confidence = 0.0f; // 1 - CMNDF at the chosen lag, clamped to [0, 1]
    float rms_db = -120.0f;  // dBFS of the analysed (low-passed) window, floor -120
    bool voiced = false;     // above silence_db and a dip below threshold was found
};

class PitchDetector
{
  public:
    explicit PitchDetector(const PitchConfig &config);

    // Feeds mono samples in [-1, 1], any chunk size. Analyses one frame per hop once a
    // full window is buffered and queues it. Returns the number of frames produced.
    std::size_t push(const float *mono, std::size_t frames);

    // Takes the oldest queued frame. Returns false when the queue is empty.
    bool pop(PitchFrame &out);
    std::size_t pending() const
    {
        return queue_count_;
    }
    // Frames lost because the queue was full.
    std::uint64_t dropped() const
    {
        return dropped_;
    }

    // Forgets all audio and queued frames; times restart at 0.
    void reset();

    // The configuration after rounding (window, hop) and clamping.
    const PitchConfig &config() const
    {
        return config_;
    }
    // Analysis sample rate, sample_rate / decimation.
    double analysis_rate() const
    {
        return static_cast<double>(config_.sample_rate) / config_.decimation;
    }
    // Seconds from a frame's t_s to the moment the frame is produced (the push() call that
    // delivers the last sample of its window): half the window plus the decimation
    // filter's group delay. A caller that stamps frames by arrival subtracts this.
    double latency_s() const;

  private:
    void process_sample(float x);
    void analyse();
    void enqueue(const PitchFrame &frame);

    PitchConfig config_;
    std::size_t lag_min_ = 0;   // analysis samples
    std::size_t lag_max_ = 0;   // analysis samples
    std::size_t length_ = 0;    // analysis samples per window
    std::size_t integrate_ = 0; // YIN integration window W, analysis samples
    std::size_t taps_ = 0;      // decimation FIR length (1 = no filter)

    std::vector<float> fir_;     // taps_ coefficients
    std::vector<float> history_; // 2 * taps_, input samples written twice
    std::size_t history_pos_ = 0;
    int phase_ = 0; // input samples since the last decimated output

    std::vector<float> buffer_; // 2 * length_, analysis samples written twice
    std::size_t buffer_pos_ = 0;

    std::vector<float> diff_; // d(tau), tau in [0, lag_max_ + 1]
    std::vector<float> cmnd_; // d'(tau)

    std::vector<PitchFrame> queue_;
    std::size_t queue_head_ = 0;
    std::size_t queue_count_ = 0;
    std::uint64_t dropped_ = 0;

    std::uint64_t samples_in_ = 0;
    std::size_t until_frame_ = 0; // input samples until the next frame is due
};

// MIDI note number (69 = A4 = 440 Hz) for a frequency, fractional. hz must be > 0.
float hz_to_midi(float hz);
float midi_to_hz(float midi);
// Signed distance from a to b in cents (1200 per octave). Both must be > 0.
float cents_between(float a_hz, float b_hz);

} // namespace karaoke
