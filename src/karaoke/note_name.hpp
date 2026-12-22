// GoldenNote - Pitch-class note names, target comparison and anti-flicker hold.
// Copyright (C) 2026 GoldenNote contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// Platform-neutral logic shared by the karaoke screen and unit tests. Note names use the same
// pitch-class rule as the phone page (assets/phone/timing.js: Math.round(69 + 12*log2(hz/440))),
// with ASCII "#" on the TV (baked fonts lack U+266F) and "♯" available for parity checks.

#pragma once

#include "karaoke/scoring.hpp"

#include <array>
#include <span>
#include <string_view>
#include <vector>

namespace karaoke
{

// How a singer's pitch compares to the song's pitched note at the same song moment.
enum class PitchRelation
{
    none,        // no pitched note at this moment (rest, rap, freestyle) or not singing
    on_pitch,    // within the difficulty's full-credit tolerance
    sing_higher, // flat: shorter way around the octave is up
    sing_lower,  // sharp: shorter way around the octave is down
};

// Pitch class 0..11 (C..B) from a MIDI note number, rounding half-semitones toward +infinity
// to match JavaScript's Math.round(). Returns -1 for non-finite values.
int pitch_class_from_midi(double midi);

// Pitch class 0..11 from a frequency in Hz; -1 when hz <= 0 or non-finite.
int pitch_class_from_hz(double hz);

// Pitch class 0..11 from an UltraStar chart pitch (target_midi = 60 + chart_pitch, D-019).
int pitch_class_from_chart(double chart_pitch);

// Name for a pitch class 0..11 ("C".."B"), empty if out of range.
// unicode_sharp=false uses ASCII "#" (for baked TV fonts); true uses "♯" (matching the phone).
std::string_view note_name(int pitch_class, bool unicode_sharp = false);

// Convenience wrappers matching the phone's noteName(hz) rule.
std::string_view midi_note_name(double midi, bool unicode_sharp = false);
std::string_view hz_note_name(double hz, bool unicode_sharp = false);

// Signed distance (sung_midi - target_midi) folded by whole octaves into [-6, 6).
double folded_signed_diff(double sung_midi, double target_midi);

// Compares sung_midi to target_midi using the difficulty's full-credit tolerance, taking the
// shorter way around the octave.
PitchRelation compare_pitch(double sung_midi, double target_midi, const Tolerance &tolerance);

// Finds the ScoredNote covering song_s (start_s <= song_s < end_s), preferring a pitched note
// over an overlapping freestyle note, or nullptr in a gap/rest. `notes` must be sorted by start_s.
const ScoredNote *note_at(std::span<const ScoredNote> notes, double song_s);

// Finds the pitched ScoredNote covering song_s (start_s <= song_s < end_s), or nullptr if none
// (between notes, rap, or freestyle). `notes` must be sorted by start_s (PreparedSong::notes).
const ScoredNote *pitched_note_at(std::span<const ScoredNote> notes, double song_s);

// Layout parameters for precomputing bar note-name labels once per song.
struct NoteLabelLayout
{
    std::array<float, 12> widths{};
    double median_pitch = 0.0;
    float pixels_per_second = 380.0f;
    float pitch_step = 8.0f;
    float track_half = 84.0f;
    float font_size = 24.0f;
    bool unicode_sharp = false;
};

// Precomputed bar label (measured once per song, never per frame).
struct PlacedNoteLabel
{
    std::string_view text;
    float x_offset = 0.0f;    // horizontal centre offset from x(note.start_s)
    float baseline_dy = 0.0f; // vertical baseline offset from track centre y
};

// Computes non-overlapping note-name labels for a track. Returns one entry per note in `notes`;
// omitted, rap, freestyle, or repeated neighbouring notes have empty `text`.
std::vector<PlacedNoteLabel> plan_note_labels(std::span<const ScoredNote> notes,
                                              const NoteLabelLayout &layout);

// Tuning for SungNoteTracker: keeps the displayed note and comparison mark calm under vibrato and
// boundary jitter without feeling sluggish when the singer actually changes pitch.
struct SungNoteConfig
{
    // Hysteresis distance from the shown note's centre before a new note is considered
    // (0.15 semitones = 15 cents past the 0.5-semitone midpoint).
    double switch_margin_st = 0.65;
    // Minimum time a shown note stays before switching to a different note.
    double min_hold_s = 0.08;
    // How long a new candidate note must persist before replacing the shown note.
    double confirm_s = 0.04;
    // How long the last sung note stays visible after the singer stops (half a second).
    double release_s = 0.50;
    // Minimum time a shown pitch relation (tick/arrow) stays before switching to another.
    double rel_min_hold_s = 0.14;
    // How long a new candidate relation must persist before replacing the shown mark.
    double rel_confirm_s = 0.10;
    // How long the shown relation bridges a gap between pitched notes before clearing.
    double rel_gap_s = 0.15;
};

struct SungNoteDisplay
{
    int pitch_class = -1;
    PitchRelation relation = PitchRelation::none;
    double chart_pitch = 0.0;

    bool active() const
    {
        return pitch_class >= 0;
    }
    std::string_view name(bool unicode_sharp = false) const
    {
        return note_name(pitch_class, unicode_sharp);
    }
};

// Stabilises one singer's displayed note name and pitch relation over time.
class SungNoteTracker
{
  public:
    explicit SungNoteTracker(SungNoteConfig config = {}) : config_(config)
    {
    }

    void reset();

    // Feed a valid voice sample at `now_s` (typically LivePitch::song_s).
    void update(double now_s, double sung_chart_pitch, const ScoredNote *target,
                const Tolerance &tolerance);

    // Advance without a valid voice sample; clears the display once `release_s` has elapsed
    // since the last valid sample.
    void silence(double now_s);

    SungNoteDisplay current() const
    {
        return display_;
    }

    const SungNoteConfig &config() const
    {
        return config_;
    }

  private:
    SungNoteConfig config_;
    SungNoteDisplay display_;
    double last_valid_s_ = 0.0;
    double shown_since_s_ = 0.0;
    int candidate_pc_ = -1;
    double candidate_since_s_ = 0.0;
    double rel_shown_since_s_ = 0.0;
    PitchRelation rel_candidate_ = PitchRelation::none;
    double rel_candidate_since_s_ = 0.0;
    double rel_gap_since_s_ = -1.0;
};

} // namespace karaoke
