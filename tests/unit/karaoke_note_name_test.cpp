// GoldenNote - Unit tests for note names, pitch comparison, delay lookup and anti-flicker hold.
// Copyright (C) 2026 GoldenNote contributors
// SPDX-License-Identifier: GPL-3.0-or-later

#include "karaoke/note_name.hpp"

#include "karaoke/chart.hpp"

#include <cmath>
#include <gtest/gtest.h>
#include <limits>
#include <string>
#include <vector>

namespace
{

using karaoke::compare_pitch;
using karaoke::Difficulty;
using karaoke::folded_signed_diff;
using karaoke::hz_note_name;
using karaoke::midi_note_name;
using karaoke::note_name;
using karaoke::pitch_class_from_chart;
using karaoke::pitch_class_from_hz;
using karaoke::pitch_class_from_midi;
using karaoke::pitched_note_at;
using karaoke::PitchRelation;
using karaoke::ScoringConfig;
using karaoke::SungNoteTracker;
using karaoke::Tolerance;

double midi_to_hz_d(double midi)
{
    return 440.0 * std::pow(2.0, (midi - 69.0) / 12.0);
}

TEST(NoteName, AllTwelvePitchClassesAsciiAndUnicode)
{
    const char *const kAscii[12] = {"C",  "C#", "D",  "D#", "E",  "F",
                                    "F#", "G",  "G#", "A",  "A#", "B"};
    const char *const kUnicode[12] = {"C",  "C♯", "D",  "D♯", "E",  "F",
                                      "F♯", "G",  "G♯", "A",  "A♯", "B"};
    for (int pc = 0; pc < 12; ++pc)
    {
        EXPECT_EQ(note_name(pc, false), kAscii[pc]);
        EXPECT_EQ(note_name(pc, true), kUnicode[pc]);
        // Across octaves C1 (24) through C7 (96).
        for (int oct = 2; oct <= 8; ++oct)
        {
            const double midi = oct * 12.0 + pc;
            EXPECT_EQ(pitch_class_from_midi(midi), pc);
            EXPECT_EQ(midi_note_name(midi, false), kAscii[pc]);
            EXPECT_EQ(hz_note_name(midi_to_hz_d(midi), true), kUnicode[pc]);
        }
    }
    EXPECT_TRUE(note_name(-1).empty());
    EXPECT_TRUE(note_name(12).empty());
    EXPECT_EQ(pitch_class_from_hz(0.0), -1);
    EXPECT_EQ(pitch_class_from_hz(-440.0), -1);
    EXPECT_EQ(pitch_class_from_hz(std::numeric_limits<double>::quiet_NaN()), -1);
    EXPECT_TRUE(hz_note_name(0.0).empty());
}

TEST(NoteName, InBetweenPitchesAndNegativeChartPitches)
{
    // Midpoints round toward +infinity, matching JS Math.round().
    EXPECT_EQ(midi_note_name(60.0), "C");
    EXPECT_EQ(midi_note_name(60.49), "C");
    EXPECT_EQ(midi_note_name(60.50), "C#");
    EXPECT_EQ(midi_note_name(60.51), "C#");
    EXPECT_EQ(midi_note_name(60.49, true), "C");
    EXPECT_EQ(midi_note_name(60.50, true), "C♯");
    EXPECT_EQ(midi_note_name(59.50), "C");
    EXPECT_EQ(midi_note_name(59.49), "B");

    // In-between frequencies match MIDI rounding for every semitone.
    for (int m = 36; m < 84; ++m)
    {
        EXPECT_EQ(hz_note_name(midi_to_hz_d(m + 0.48), true), midi_note_name(m, true));
        EXPECT_EQ(hz_note_name(midi_to_hz_d(m + 0.52), true), midi_note_name(m + 1, true));
    }

    // Negative UltraStar chart pitches (chart pitch 0 = C4 = MIDI 60).
    EXPECT_EQ(pitch_class_from_chart(0), 0);
    EXPECT_EQ(pitch_class_from_chart(-1), 11); // B
    EXPECT_EQ(pitch_class_from_chart(-12), 0); // C
    EXPECT_EQ(pitch_class_from_chart(-15), 9); // A
    EXPECT_EQ(pitch_class_from_chart(-24.4), 0);
    EXPECT_EQ(pitch_class_from_chart(-24.6), 11);
}

TEST(NoteName, ArrowsAtToleranceEdgesForEveryDifficulty)
{
    const ScoringConfig cfg;
    const double target = 69.0; // A4

    for (const Difficulty d : {Difficulty::Easy, Difficulty::Normal, Difficulty::Hard})
    {
        const Tolerance tol = cfg.tolerance_for(d);
        EXPECT_EQ(compare_pitch(target, target, tol), PitchRelation::on_pitch);
        EXPECT_EQ(compare_pitch(target + tol.full_st, target, tol), PitchRelation::on_pitch);
        EXPECT_EQ(compare_pitch(target - tol.full_st, target, tol), PitchRelation::on_pitch);
        EXPECT_EQ(compare_pitch(target + tol.full_st + 0.01, target, tol),
                  PitchRelation::sing_lower);
        EXPECT_EQ(compare_pitch(target - tol.full_st - 0.01, target, tol),
                  PitchRelation::sing_higher);

        // Octave equivalence: +-12 and +-24 semitones give the exact same result.
        EXPECT_EQ(compare_pitch(target + 12.0 + tol.full_st, target, tol), PitchRelation::on_pitch);
        EXPECT_EQ(compare_pitch(target - 24.0 - tol.full_st - 0.02, target, tol),
                  PitchRelation::sing_higher);
        EXPECT_EQ(compare_pitch(target + 12.0 + tol.full_st + 0.02, target, tol),
                  PitchRelation::sing_lower);
    }
}

TEST(NoteName, ArrowsAtHalfAnOctaveTakeShorterWayAround)
{
    const Tolerance normal{1.0, 1.5};
    const double target = 60.0; // C4

    // Just below half an octave sharp (+5.99): shorter way is down -> sing_lower.
    EXPECT_NEAR(folded_signed_diff(target + 5.99, target), 5.99, 1e-9);
    EXPECT_EQ(compare_pitch(target + 5.99, target, normal), PitchRelation::sing_lower);

    // Just past half an octave sharp (+6.01): shorter way around the octave is up -> sing_higher.
    EXPECT_NEAR(folded_signed_diff(target + 6.01, target), -5.99, 1e-9);
    EXPECT_EQ(compare_pitch(target + 6.01, target, normal), PitchRelation::sing_higher);

    // Just below half an octave flat (-5.99): shorter way is up -> sing_higher.
    EXPECT_NEAR(folded_signed_diff(target - 5.99, target), -5.99, 1e-9);
    EXPECT_EQ(compare_pitch(target - 5.99, target, normal), PitchRelation::sing_higher);

    // Just past half an octave flat (-6.01): shorter way around the octave is down -> sing_lower.
    EXPECT_NEAR(folded_signed_diff(target - 6.01, target), 5.99, 1e-9);
    EXPECT_EQ(compare_pitch(target - 6.01, target, normal), PitchRelation::sing_lower);

    // Exact tritone (+6 and -6) is folded deterministically to -6 -> sing_higher.
    EXPECT_NEAR(folded_signed_diff(target + 6.0, target), -6.0, 1e-9);
    EXPECT_NEAR(folded_signed_diff(target - 6.0, target), -6.0, 1e-9);
    EXPECT_EQ(compare_pitch(target + 6.0, target, normal), PitchRelation::sing_higher);
    EXPECT_EQ(compare_pitch(target - 6.0, target, normal), PitchRelation::sing_higher);
}

TEST(NoteName, TrackerHoldsCalmAcrossBoundaryJitterAndReleasesAfterHalfSecond)
{
    const Tolerance normal{1.0, 1.5};
    karaoke::ScoredNote target;
    target.pitched = true;
    target.target_midi = 60.0; // C

    SungNoteTracker tracker;
    EXPECT_FALSE(tracker.current().active());

    // First valid sample shows immediately.
    tracker.update(1.00, 0.0, &target, normal);
    EXPECT_TRUE(tracker.current().active());
    EXPECT_EQ(tracker.current().name(), "C");
    EXPECT_EQ(tracker.current().relation, PitchRelation::on_pitch);

    // Oscillating across the 0.5-semitone midpoint within the 0.65 hysteresis margin never
    // flickers to C#.
    for (int i = 1; i <= 40; ++i)
    {
        const double pitch = (i % 2 == 0) ? 0.45 : 0.60;
        tracker.update(1.00 + i * 0.01, pitch, &target, normal);
        EXPECT_EQ(tracker.current().name(), "C");
    }

    // A brief 20 ms excursion past 0.65 st does not switch (below confirm_s = 40 ms).
    tracker.update(1.50, 2.0, &target, normal);
    tracker.update(1.52, 2.0, &target, normal);
    EXPECT_EQ(tracker.current().name(), "C");
    // Returning to C resets the candidate timer.
    tracker.update(1.53, 0.1, &target, normal);
    EXPECT_EQ(tracker.current().name(), "C");

    // Sustained move to D (chart_pitch = 2.0) switches once confirm_s (40 ms) has elapsed;
    // the relation mark switches once rel_confirm_s (100 ms) has elapsed.
    tracker.update(1.60, 2.0, &target, normal);
    EXPECT_EQ(tracker.current().name(), "C");
    tracker.update(1.62, 2.0, &target, normal);
    EXPECT_EQ(tracker.current().name(), "C");
    tracker.update(1.64, 2.0, &target, normal);
    EXPECT_EQ(tracker.current().name(), "D");
    EXPECT_EQ(tracker.current().relation, PitchRelation::on_pitch);
    tracker.update(1.70, 2.0, &target, normal);
    EXPECT_EQ(tracker.current().relation, PitchRelation::sing_lower);

    // Immediately moving to E must wait at least min_hold_s (80 ms) after switching to D (at 1.64).
    tracker.update(1.71, 4.0, &target, normal);
    EXPECT_EQ(tracker.current().name(), "D");
    tracker.update(1.75, 4.0, &target, normal);
    EXPECT_EQ(tracker.current().name(), "E");

    // Silence holds the last note until 0.50 s have passed, then clears it.
    tracker.silence(2.24);
    EXPECT_TRUE(tracker.current().active());
    EXPECT_EQ(tracker.current().name(), "E");
    tracker.silence(2.25);
    EXPECT_FALSE(tracker.current().active());
    EXPECT_EQ(tracker.current().relation, PitchRelation::none);
}

TEST(NoteName, DelayedSampleComparesAgainstTheNoteAtItsOwnMoment)
{
    // BPM 120 -> 1 beat = 0.125 s, 8 beats = 1.0 s.
    // Note 0: A (pitch 9, target_midi 69) at 0.0..1.0 s.
    // Note 1: E (pitch 4, target_midi 64) at 1.0..2.0 s.
    // Note 2: Rap at 2.0..3.0 s.
    // Note 3: Freestyle at 3.0..4.0 s.
    const std::string text = "#TITLE:Delay Test\n#ARTIST:Test\n#BPM:120\n#GAP:0\n"
                             ": 0 8 9 First\n"
                             ": 8 8 4  second\n"
                             "R 16 8 9  rap\n"
                             "F 24 8 9  free\n"
                             "E\n";
    const auto chart = karaoke::parse_chart(text);
    ASSERT_FALSE(chart.has_fatal());
    const auto prepared = karaoke::prepare_song(chart, 0, Difficulty::Normal);
    const Tolerance tol = prepared.config.tolerance_for(Difficulty::Normal);

    // At song position 1.15 s, the "now" line is already inside Note 1 (E, pitch 4),
    // but a LivePitch delayed by 280 ms belongs to song_s = 0.87 s (Note 0, A, pitch 9).
    const double now_pos_s = 1.15;
    const double delayed_song_s = now_pos_s - 0.280;
    const auto *at_now = pitched_note_at(prepared.notes, now_pos_s);
    const auto *at_sung = pitched_note_at(prepared.notes, delayed_song_s);
    ASSERT_NE(at_now, nullptr);
    ASSERT_NE(at_sung, nullptr);
    EXPECT_EQ(at_now->chart_pitch, 4);
    EXPECT_EQ(at_sung->chart_pitch, 9);

    // Singing A (pitch 9) at delayed_song_s = 0.87 s is on_pitch against Note 0,
    // whereas comparing against Note 1 at "now" would wrongly say sing_lower.
    EXPECT_EQ(compare_pitch(60.0 + 9.0, at_sung->target_midi, tol), PitchRelation::on_pitch);
    EXPECT_EQ(compare_pitch(60.0 + 9.0, at_now->target_midi, tol), PitchRelation::sing_lower);

    // Rap and freestyle return nullptr (no pitch target).
    EXPECT_EQ(pitched_note_at(prepared.notes, 2.5), nullptr);
    EXPECT_EQ(pitched_note_at(prepared.notes, 3.5), nullptr);
    // Before first note or after last note returns nullptr.
    EXPECT_EQ(pitched_note_at(prepared.notes, -0.1), nullptr);
    EXPECT_EQ(pitched_note_at(prepared.notes, 4.5), nullptr);
}

TEST(NoteName, RelationHoldsCalmUnderVibratoAndShortGaps)
{
    const Tolerance normal{1.0, 1.5};
    karaoke::ScoredNote target;
    target.pitched = true;
    target.scored = true;
    target.target_midi = 60.0; // C

    SungNoteTracker tracker;
    // Start steadily on pitch just inside tolerance.
    tracker.update(1.00, 0.90, &target, normal);
    EXPECT_EQ(tracker.current().relation, PitchRelation::on_pitch);

    // Vibrato (5.5 Hz, +-0.25 st) straddling full_st = 1.0 never flickers the mark more than once.
    constexpr double kTwoPi = 6.28318530717958647692;
    int changes = 0;
    PitchRelation prev = tracker.current().relation;
    for (int i = 1; i <= 200; ++i)
    {
        const double t = 1.00 + i * 0.01;
        const double pitch = 1.0 + 0.25 * std::sin(kTwoPi * 5.5 * (t - 1.00));
        tracker.update(t, pitch, &target, normal);
        if (tracker.current().relation != prev)
        {
            ++changes;
            prev = tracker.current().relation;
        }
    }
    EXPECT_LE(changes, 1);

    // Steady voice just past full_st switches to sing_lower within rel_confirm_s (100 ms),
    // and steady voice just inside full_st switches back to on_pitch within rel_min_hold_s (140
    // ms).
    tracker.reset();
    tracker.update(2.00, 0.95, &target, normal);
    EXPECT_EQ(tracker.current().relation, PitchRelation::on_pitch);
    for (int i = 1; i <= 25; ++i)
        tracker.update(2.00 + i * 0.01, 0.95, &target, normal);
    EXPECT_EQ(tracker.current().relation, PitchRelation::on_pitch);
    for (int i = 1; i <= 9; ++i)
        tracker.update(2.25 + i * 0.01, 1.02, &target, normal);
    EXPECT_EQ(tracker.current().relation, PitchRelation::on_pitch);
    tracker.update(2.36, 1.02, &target, normal);
    EXPECT_EQ(tracker.current().relation, PitchRelation::sing_lower);

    // Steady voice back inside full_st switches back to on_pitch.
    for (int i = 1; i <= 14; ++i)
        tracker.update(2.36 + i * 0.01, 0.98, &target, normal);
    EXPECT_EQ(tracker.current().relation, PitchRelation::on_pitch);

    // A 50 ms gap between pitched notes keeps the mark without flickering.
    for (int i = 1; i <= 5; ++i)
        tracker.update(2.50 + i * 0.01, 0.0, nullptr, normal);
    EXPECT_EQ(tracker.current().relation, PitchRelation::on_pitch);
    tracker.update(2.56, 0.0, &target, normal);
    EXPECT_EQ(tracker.current().relation, PitchRelation::on_pitch);

    // A long rest (200 ms > rel_gap_s = 150 ms) clears the mark.
    for (int i = 0; i <= 14; ++i)
        tracker.update(2.60 + i * 0.01, 0.0, nullptr, normal);
    EXPECT_EQ(tracker.current().relation, PitchRelation::on_pitch);
    tracker.update(2.75, 0.0, nullptr, normal);
    EXPECT_EQ(tracker.current().relation, PitchRelation::none);

    // Entering a rap or freestyle note clears the mark immediately.
    tracker.update(3.00, 0.0, &target, normal);
    EXPECT_EQ(tracker.current().relation, PitchRelation::on_pitch);
    karaoke::ScoredNote rap;
    rap.pitched = false;
    rap.scored = true;
    tracker.update(3.01, 0.0, &rap, normal);
    EXPECT_EQ(tracker.current().relation, PitchRelation::none);

    tracker.update(3.10, 0.0, &target, normal);
    EXPECT_EQ(tracker.current().relation, PitchRelation::on_pitch);
    karaoke::ScoredNote free_note;
    free_note.pitched = false;
    free_note.scored = false;
    tracker.update(3.11, 0.0, &free_note, normal);
    EXPECT_EQ(tracker.current().relation, PitchRelation::none);
}

TEST(NoteName, OmittedBarLabelDoesNotHideFollowingSamePitch)
{
    karaoke::NoteLabelLayout layout;
    layout.widths.fill(26.0f);
    layout.median_pitch = 0.0;
    layout.pixels_per_second = 380.0f;

    auto make_note = [](double start_s, double end_s, int pitch, bool pitched = true)
    {
        karaoke::ScoredNote n;
        n.line = 0;
        n.pitched = pitched;
        n.scored = pitched;
        n.chart_pitch = pitch;
        n.target_midi = 60.0 + pitch;
        n.start_s = start_s;
        n.end_s = end_s;
        return n;
    };

    // C, very short D right beside it (label overlaps C and is omitted), then C again:
    // the second C follows D (not C), so it MUST be labelled.
    {
        const std::vector<karaoke::ScoredNote> notes = {
            make_note(0.00, 0.06, 0), // C (22.8 px wide -> label above)
            make_note(0.06, 0.12, 2), // D (overlaps C's label -> omitted)
            make_note(0.22, 0.45, 0), // C (clear of C0, follows D -> must show "C")
        };
        const auto labels = karaoke::plan_note_labels(notes, layout);
        ASSERT_EQ(labels.size(), 3u);
        EXPECT_EQ(labels[0].text, "C");
        EXPECT_TRUE(labels[1].text.empty());
        EXPECT_EQ(labels[2].text, "C");
    }

    // Genuine neighbouring repeats of C still only label the first bar.
    {
        const std::vector<karaoke::ScoredNote> notes = {
            make_note(0.00, 0.25, 0),
            make_note(0.30, 0.55, 0),
            make_note(0.60, 0.85, 0),
        };
        const auto labels = karaoke::plan_note_labels(notes, layout);
        ASSERT_EQ(labels.size(), 3u);
        EXPECT_EQ(labels[0].text, "C");
        EXPECT_TRUE(labels[1].text.empty());
        EXPECT_TRUE(labels[2].text.empty());
    }

    // If the first bar of a new pitch is omitted due to overlap, the next bar of that same pitch
    // gets the label instead of being treated as an already-labelled repeat.
    {
        const std::vector<karaoke::ScoredNote> notes = {
            make_note(0.00, 0.06, 9), // A
            make_note(0.06, 0.12, 0), // C (overlaps A -> omitted)
            make_note(0.22, 0.45, 0), // C (first visible C -> must show "C")
            make_note(0.50, 0.75, 0), // C (repeat of visible C -> omitted)
        };
        const auto labels = karaoke::plan_note_labels(notes, layout);
        ASSERT_EQ(labels.size(), 4u);
        EXPECT_EQ(labels[0].text, "A");
        EXPECT_TRUE(labels[1].text.empty());
        EXPECT_EQ(labels[2].text, "C");
        EXPECT_TRUE(labels[3].text.empty());
    }
}

} // namespace
