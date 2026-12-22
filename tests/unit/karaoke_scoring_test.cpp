// GoldenNote - Host tests and benchmark for the scorer (docs/SCORING.md).
// Copyright (C) 2026 GoldenNote contributors
// SPDX-License-Identifier: GPL-3.0-or-later

#include "karaoke/chart.hpp"
#include "karaoke/pitch.hpp"
#include "karaoke/scoring.hpp"
#include "karaoke/timing.hpp"

#include <gtest/gtest.h>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <functional>
#include <new>
#include <random>
#include <string>
#include <vector>

// Counting global operator new: proves Scorer::push() and friends never allocate. Only
// counts while g_counting is set on the calling thread; otherwise a plain malloc wrapper.
namespace
{
thread_local bool g_counting = false;
std::atomic<long> g_allocations{0};

void *counted_alloc(std::size_t size)
{
    if (g_counting)
    {
        g_allocations.fetch_add(1);
    }
    if (void *p = std::malloc(size != 0 ? size : 1))
    {
        return p;
    }
    throw std::bad_alloc();
}
} // namespace

void *operator new(std::size_t size)
{
    return counted_alloc(size);
}
void *operator new[](std::size_t size)
{
    return counted_alloc(size);
}
// The nothrow forms too: the sanitizer runtime would otherwise supply them, and its
// allocations must not reach our free().
void *operator new(std::size_t size, const std::nothrow_t &) noexcept
{
    if (g_counting)
    {
        g_allocations.fetch_add(1);
    }
    return std::malloc(size != 0 ? size : 1);
}
void *operator new[](std::size_t size, const std::nothrow_t &tag) noexcept
{
    return operator new(size, tag);
}
void operator delete(void *p, const std::nothrow_t &) noexcept
{
    std::free(p);
}
void operator delete[](void *p, const std::nothrow_t &) noexcept
{
    std::free(p);
}
void operator delete(void *p) noexcept
{
    std::free(p);
}
void operator delete[](void *p) noexcept
{
    std::free(p);
}
void operator delete(void *p, std::size_t) noexcept
{
    std::free(p);
}
void operator delete[](void *p, std::size_t) noexcept
{
    std::free(p);
}

namespace
{

using karaoke::Chart;
using karaoke::Difficulty;
using karaoke::PitchFrame;
using karaoke::PreparedSong;
using karaoke::Scorer;
using karaoke::ScoreResult;
using karaoke::ScoringConfig;

constexpr double kHop = 0.005;

// BPM 150 -> one beat is 60 / 600 = 0.1 s; GAP 1000 ms -> beat 0 at 1.0 s.
std::string chart_text(const std::string &body)
{
    return "#TITLE:Scoring test\n#ARTIST:GoldenNote\n#BPM:150\n#GAP:1000\n" + body + "E\n";
}

Chart make_chart(const std::string &body)
{
    Chart chart = karaoke::parse_chart(chart_text(body));
    EXPECT_FALSE(chart.has_fatal());
    return chart;
}

PreparedSong prepare(const std::string &body, Difficulty difficulty = Difficulty::Normal,
                     std::size_t track = 0, const ScoringConfig &config = {})
{
    return karaoke::prepare_song(make_chart(body), track, difficulty, config);
}

PitchFrame silence()
{
    PitchFrame f;
    f.rms_db = -120.0f;
    return f;
}

PitchFrame sung(double midi, float confidence = 0.95f, float db = -20.0f)
{
    PitchFrame f;
    f.hz = karaoke::midi_to_hz(static_cast<float>(midi));
    f.voiced = true;
    f.confidence = confidence;
    f.rms_db = db;
    return f;
}

// What the singer does at a song time.
using Voice = std::function<PitchFrame(double song_s)>;

// Frames every 5 ms, centred half a hop off the beat grid so that note edges (multiples of
// 5 ms in these charts) fall between frames. delay_s: frames are stamped this much later
// than the moment they describe (a late singer / uncompensated latency).
std::vector<PitchFrame> sing(const Voice &voice, double until_s, double delay_s = 0.0)
{
    std::vector<PitchFrame> frames;
    for (int k = 0;; ++k)
    {
        const double t = (k + 0.5) * kHop;
        if (t > until_s)
        {
            break;
        }
        PitchFrame f = voice(t - delay_s);
        f.t_s = t;
        frames.push_back(f);
    }
    return frames;
}

const karaoke::ScoredNote *note_at(const PreparedSong &song, double s)
{
    for (const auto &note : song.notes)
    {
        if (note.scored && s >= note.start_s && s < note.end_s)
        {
            return &note;
        }
    }
    return nullptr;
}

// Sings every scored note, shifted by `semitones`; rap notes loud at a random-ish pitch.
Voice follow(const PreparedSong &song, double semitones = 0.0)
{
    return [&song, semitones](double s)
    {
        const auto *note = note_at(song, s);
        if (note == nullptr)
        {
            return silence();
        }
        if (!note->pitched)
        {
            return sung(55.3); // pitch ignored for rap
        }
        return sung(note->target_midi + semitones);
    };
}

double song_end(const PreparedSong &song)
{
    double end = 0.0;
    for (const auto &note : song.notes)
    {
        end = std::max(end, note.end_s);
    }
    return end + 1.0;
}

ScoreResult run(const PreparedSong &song, const Voice &voice, double offset_s = 0.0,
                double delay_s = 0.0)
{
    const auto frames = sing(voice, song_end(song), delay_s);
    return karaoke::score_all(song, frames, offset_s);
}

// A mixed chart: touching notes, golden, rap, freestyle, a freestyle-only phrase.
const std::string kMixed = ": 0 4 0 la\n"
                           ": 4 4 2 la\n"
                           "* 10 6 4 la\n"
                           "- 18\n"
                           ": 20 5 -3 la\n"
                           "R 26 4 0 ra\n"
                           "F 31 2 0 hey\n"
                           "- 35\n"
                           "F 36 4 0 free\n"
                           "- 42\n"
                           ": 44 8 7 end\n";

// Pitched notes only, several phrases of different lengths.
const std::string kPitched = ": 0 4 0 a\n"
                             ": 5 3 4 b\n"
                             "- 9\n"
                             "* 10 6 7 c\n"
                             ": 17 2 -5 d\n"
                             "- 20\n"
                             ": 22 9 12 e\n";

// ---------------------------------------------------------------------------------------
// Exact rules

TEST(Scoring, PerfectSingerScoresExactly10000)
{
    for (Difficulty d : {Difficulty::Easy, Difficulty::Normal, Difficulty::Hard})
    {
        const PreparedSong song = prepare(kMixed, d);
        ASSERT_TRUE(song.scorable);
        const ScoreResult r = run(song, follow(song));
        EXPECT_EQ(r.score, 10000);
        EXPECT_NEAR(r.exact, 10000.0, 1e-6);
        EXPECT_NEAR(r.bonus_points, 1000.0, 1e-6);
    }
}

TEST(Scoring, SilenceScoresZero)
{
    const PreparedSong song = prepare(kMixed);
    const ScoreResult r = run(song, [](double) { return silence(); });
    EXPECT_TRUE(r.scorable);
    EXPECT_EQ(r.score, 0);
    EXPECT_EQ(r.exact, 0.0);
}

TEST(Scoring, OctaveOffScores10000)
{
    const PreparedSong song = prepare(kPitched, Difficulty::Hard);
    EXPECT_EQ(run(song, follow(song, -12.0)).score, 10000);
    EXPECT_EQ(run(song, follow(song, +12.0)).score, 10000);
    EXPECT_EQ(run(song, follow(song, -24.0)).score, 10000);
}

TEST(Scoring, ThreeQuarterSemitoneOff)
{
    // 0.75 st is inside Easy's (1.5) and Normal's (1.0) full-credit band: 10 000 both.
    // Hard: full within 0.5, none beyond 1.0 -> credit (1.0 - 0.75) / 0.5 = 0.5 on every
    // frame. Notes: 9 000 x 0.5 = 4 500. Every phrase has accuracy 0.5 -> bonus fraction
    // (0.5 - 0.4) / (0.9 - 0.4) = 0.2 -> 1 000 x 0.2 = 200. Total 4 700.
    // (The task prompt expected "partial on Normal, 0 on Hard"; the approved table gives
    // this instead - see the T-004 report. OneAndAQuarterSemitoneOff below covers the
    // prompt's intent with 1.25 st.)
    const PreparedSong easy = prepare(kPitched, Difficulty::Easy);
    const PreparedSong normal = prepare(kPitched, Difficulty::Normal);
    const PreparedSong hard = prepare(kPitched, Difficulty::Hard);
    EXPECT_EQ(run(easy, follow(easy, 0.75)).score, 10000);
    EXPECT_EQ(run(normal, follow(normal, -0.75)).score, 10000);
    const ScoreResult h = run(hard, follow(hard, 0.75));
    // PitchFrame::hz is a float: ~1e-6 semitone of rounding, a few hundredths of a point.
    EXPECT_NEAR(h.note_points, 4500.0, 0.05);
    EXPECT_NEAR(h.bonus_points, 200.0, 0.05);
    EXPECT_EQ(h.score, 4700);
}

TEST(Scoring, OneAndAQuarterSemitoneOff)
{
    // The prompt's "full / partial / none" pattern with 1.25 st: Easy full (<= 1.5);
    // Normal credit (1.5 - 1.25) / 0.5 = 0.5 -> 4 500 + 200 = 4 700 (as above); Hard none.
    const PreparedSong easy = prepare(kPitched, Difficulty::Easy);
    const PreparedSong normal = prepare(kPitched, Difficulty::Normal);
    const PreparedSong hard = prepare(kPitched, Difficulty::Hard);
    EXPECT_EQ(run(easy, follow(easy, 1.25)).score, 10000);
    EXPECT_EQ(run(normal, follow(normal, 1.25)).score, 4700);
    EXPECT_EQ(run(hard, follow(hard, 1.25)).score, 0);
}

TEST(Scoring, GoldenNotesCountDouble)
{
    // Two notes of 0.4 s in two phrases; the golden one weighs 2: note points 3 000 and
    // 6 000, each phrase 500 bonus.
    const PreparedSong song = prepare(": 0 4 0 a\n- 6\n* 8 4 0 b\n");
    ASSERT_EQ(song.notes.size(), 2u);
    EXPECT_NEAR(song.notes[0].points, 3000.0, 1e-9);
    EXPECT_NEAR(song.notes[1].points, 6000.0, 1e-9);
    const double golden_start = song.notes[1].start_s;
    const Voice golden_only = [&](double s)
    { return s >= golden_start ? follow(song)(s) : silence(); };
    const Voice normal_only = [&](double s)
    { return s < golden_start ? follow(song)(s) : silence(); };
    EXPECT_EQ(run(song, golden_only).score, 6500);
    EXPECT_EQ(run(song, normal_only).score, 3500);
}

// One phrase, one Normal note sung with constant credit c (distance 1.5 - 0.5 c).
ScoreResult sing_with_credit(double c, std::vector<karaoke::PhraseResult> *phrases = nullptr)
{
    const PreparedSong song = prepare(": 0 10 0 a\n");
    const auto frames = sing(follow(song, 1.5 - 0.5 * c), song_end(song));
    Scorer scorer(song);
    for (const auto &f : frames)
    {
        scorer.push(f, 0.0);
    }
    scorer.finish();
    if (phrases != nullptr)
    {
        phrases->assign(scorer.finished_phrases().begin(), scorer.finished_phrases().end());
    }
    return scorer.result();
}

TEST(Scoring, PhraseBonusIsLinearBetween40And90Percent)
{
    std::vector<karaoke::PhraseResult> phrases;
    // 40 %: 9 000 x 0.4 = 3 600 notes, no bonus.
    ScoreResult r = sing_with_credit(0.40, &phrases);
    ASSERT_EQ(phrases.size(), 1u);
    EXPECT_NEAR(phrases[0].accuracy, 0.40, 1e-5); // float hz: see ThreeQuarterSemitoneOff
    EXPECT_NEAR(r.bonus_points, 0.0, 0.05);
    EXPECT_EQ(r.score, 3600);
    // 65 %: 5 850 + 1 000 x (0.25 / 0.5) = 500 -> 6 350.
    r = sing_with_credit(0.65, &phrases);
    EXPECT_NEAR(phrases[0].accuracy, 0.65, 1e-5);
    EXPECT_NEAR(r.bonus_points, 500.0, 0.05);
    EXPECT_EQ(r.score, 6350);
    // 90 %: 8 100 + 1 000 -> 9 100.
    r = sing_with_credit(0.90, &phrases);
    EXPECT_NEAR(r.bonus_points, 1000.0, 0.05);
    EXPECT_EQ(r.score, 9100);
    EXPECT_EQ(karaoke::phrase_word(phrases[0].accuracy, ScoringConfig{}), "Perfect");
}

TEST(Scoring, RapNotesScoredByLoudnessOnly)
{
    const PreparedSong song = prepare("R 0 4 0 ra\n- 6\nG 8 4 5 ra\n");
    ASSERT_TRUE(song.scorable);
    EXPECT_FALSE(song.notes[0].pitched);
    EXPECT_NEAR(song.notes[1].points, 6000.0, 1e-9); // golden rap weighs 2
    // Loud at a wrong pitch: full marks.
    EXPECT_EQ(run(song, [&](double s) { return note_at(song, s) ? sung(81.4) : silence(); }).score,
              10000);
    // Loud but unvoiced (a whisper-shout, noise): full marks, pitch is ignored.
    EXPECT_EQ(run(song,
                  [&](double s)
                  {
                      PitchFrame f = silence();
                      if (note_at(song, s))
                      {
                          f.rms_db = -40.0f; // exactly the threshold counts
                      }
                      return f;
                  })
                  .score,
              10000);
    // Right pitch but too quiet: nothing.
    EXPECT_EQ(run(song, [&](double s)
                  { return note_at(song, s) ? sung(60.0, 0.99f, -45.0f) : silence(); })
                  .score,
              0);
}

TEST(Scoring, RunningScoreRoundsDownFinalRoundsToNearest)
{
    // c = 0.50007: notes 9 000 c = 4 500.63; phrase accuracy c -> bonus
    // 1 000 x (0.10007 / 0.5) = 200.14; total 4 700.77.
    const PreparedSong song = prepare(": 0 10 0 a\n");
    const auto frames = sing(follow(song, 1.5 - 0.5 * 0.50007), song_end(song));
    Scorer scorer(song);
    int last = 0;
    std::size_t i = 0;
    // Frames up to the note's end (2.0 s): the note is fully counted, the phrase not closed.
    for (; i < frames.size() && frames[i].t_s < 2.0; ++i)
    {
        scorer.push(frames[i], 0.0);
        EXPECT_GE(scorer.running_score(), last); // never taken away
        last = scorer.running_score();
    }
    EXPECT_EQ(scorer.finished_phrases().size(), 0u);
    EXPECT_EQ(scorer.running_score(), 4500); // 4 500.63 rounded down
    for (; i < frames.size(); ++i)
    {
        scorer.push(frames[i], 0.0);
    }
    scorer.finish();
    EXPECT_NEAR(scorer.running_exact(), 4700.77, 0.05); // float hz rounding
    EXPECT_EQ(scorer.running_score(), 4700);
    EXPECT_EQ(scorer.result().score, 4701);
}

TEST(Scoring, RatingWords)
{
    const ScoringConfig config;
    EXPECT_EQ(karaoke::rating_word(10000, config), "Legendary");
    EXPECT_EQ(karaoke::rating_word(9000, config), "Legendary");
    EXPECT_EQ(karaoke::rating_word(8999, config), "Brilliant");
    EXPECT_EQ(karaoke::rating_word(6000, config), "Strong");
    EXPECT_EQ(karaoke::rating_word(4000, config), "Not bad");
    EXPECT_EQ(karaoke::rating_word(2000, config), "Getting there");
    EXPECT_EQ(karaoke::rating_word(1999, config), "Warming up");
    EXPECT_EQ(karaoke::phrase_word(0.7, config), "Great");
    EXPECT_EQ(karaoke::phrase_word(0.5, config), "Good");
    EXPECT_EQ(karaoke::phrase_word(0.49, config), "");
}

TEST(Scoring, ToleranceAndDistanceHelpers)
{
    EXPECT_NEAR(karaoke::folded_distance(60.0, 72.0), 0.0, 1e-12);
    EXPECT_NEAR(karaoke::folded_distance(60.0, 67.0), 5.0, 1e-12);
    EXPECT_NEAR(karaoke::folded_distance(60.0, 66.0), 6.0, 1e-12);
    EXPECT_NEAR(karaoke::folded_distance(61.0, 48.0), 1.0, 1e-12);
    const karaoke::Tolerance normal{1.0, 1.5};
    EXPECT_EQ(karaoke::pitch_credit(1.0, normal), 1.0);
    EXPECT_NEAR(karaoke::pitch_credit(1.25, normal), 0.5, 1e-12);
    EXPECT_EQ(karaoke::pitch_credit(1.5, normal), 0.0);
}

// ---------------------------------------------------------------------------------------
// Edge cases

TEST(Scoring, FreestyleOnlyChartIsNotScorable)
{
    const PreparedSong song = prepare("F 0 4 0 a\n- 6\nF 8 4 3 b\n");
    EXPECT_FALSE(song.scorable);
    EXPECT_TRUE(song.phrases.empty());
    Scorer scorer(song);
    for (const auto &f : sing(follow(song), 3.0))
    {
        scorer.push(f, 0.0);
    }
    scorer.finish();
    EXPECT_EQ(scorer.running_score(), 0);
    const ScoreResult r = scorer.result();
    EXPECT_FALSE(r.scorable);
    EXPECT_EQ(r.score, 0);
    EXPECT_TRUE(std::isfinite(r.exact));
    // A missing track behaves the same.
    EXPECT_FALSE(karaoke::prepare_song(make_chart(": 0 4 0 a\n"), 3, Difficulty::Easy).scorable);
}

TEST(Scoring, PhraseWithoutScoredNotesGetsNoBonusShare)
{
    const PreparedSong song = prepare(kMixed);
    // Lines: [la la la] [la ra hey] [free] [end] -> 3 phrases with scored notes.
    ASSERT_EQ(song.phrases.size(), 3u);
    EXPECT_EQ(song.phrases[0].line, 0u);
    EXPECT_EQ(song.phrases[1].line, 1u);
    EXPECT_EQ(song.phrases[2].line, 3u);
    for (const auto &p : song.phrases)
    {
        EXPECT_NEAR(p.bonus, 1000.0 / 3.0, 1e-9);
    }
}

TEST(Scoring, VeryShortNoteGraceIsAtMostAThird)
{
    // 1 beat = 0.1 s: grace min(0.06, 0.1 / 3) = 0.0333 s. 10 beats: grace 0.06 s.
    const PreparedSong song = prepare(": 0 1 0 a\n: 3 10 2 b\n");
    ASSERT_EQ(song.notes.size(), 2u);
    EXPECT_NEAR(song.notes[0].counted_start_s - song.notes[0].start_s, 0.1 / 3.0, 1e-12);
    EXPECT_NEAR(song.notes[1].counted_start_s - song.notes[1].start_s, 0.06, 1e-12);
    // Silent in the grace, right after it: full marks.
    const Voice late_start = [&](double s)
    {
        const auto *n = note_at(song, s);
        // Right on every frame that reaches into the counted span.
        return n != nullptr && s + kHop / 2.0 > n->counted_start_s ? sung(n->target_midi)
                                                                   : silence();
    };
    EXPECT_EQ(run(song, late_start).score, 10000);
    // Right only in the grace: nothing.
    const Voice grace_only = [&](double s)
    {
        const auto *n = note_at(song, s);
        return n != nullptr && s < n->counted_start_s - kHop ? sung(n->target_midi) : silence();
    };
    EXPECT_EQ(run(song, grace_only).score, 0);
}

TEST(Scoring, TouchingAndOverlappingNotes)
{
    // Touching: both fully singable.
    const PreparedSong touching = prepare(": 0 4 0 a\n: 4 4 5 b\n");
    EXPECT_EQ(run(touching, follow(touching)).score, 10000);

    // Overlapping: the first ends where the second starts (0.4 s each, 4 500 points each).
    const PreparedSong overlap = prepare(": 0 6 0 a\n: 4 4 5 b\n");
    ASSERT_EQ(overlap.notes.size(), 2u);
    EXPECT_NEAR(overlap.notes[0].end_s, overlap.notes[1].start_s, 1e-12);
    EXPECT_NEAR(overlap.notes[0].points, 4500.0, 1e-9);
    EXPECT_NEAR(overlap.notes[1].points, 4500.0, 1e-9);
    EXPECT_EQ(run(overlap, follow(overlap)).score, 10000);

    // Same start: the earlier-written note is swallowed and not scored.
    const PreparedSong same = prepare(": 0 4 0 a\n: 0 2 3 b\n");
    ASSERT_EQ(same.notes.size(), 2u);
    EXPECT_FALSE(same.notes[0].scored);
    EXPECT_TRUE(same.notes[1].scored);
    EXPECT_NEAR(same.notes[1].points, 9000.0, 1e-9);
    EXPECT_EQ(run(same, follow(same)).score, 10000);

    // Nested: [0, 10) contains [2, 3) and [4, 5): first trimmed to [0, 2).
    const PreparedSong nested = prepare(": 0 10 0 a\n: 2 1 4 b\n: 4 1 7 c\n");
    EXPECT_EQ(run(nested, follow(nested)).score, 10000);
}

TEST(Scoring, FramesOutsideNotesAreIgnored)
{
    const PreparedSong song = prepare(kPitched);
    const double first = song.notes.front().start_s;
    const double last = song_end(song) - 1.0;
    // Loud, confident, "right" for every note's pitch class... but before/after the song.
    const Voice outside = [&](double s)
    {
        if (s < first || s >= last)
        {
            return sung(60.0);
        }
        return follow(song)(s);
    };
    EXPECT_EQ(run(song, outside).score, 10000);
    const Voice only_outside = [&](double s)
    { return s < first || s >= last ? sung(60.0) : silence(); };
    EXPECT_EQ(run(song, only_outside).score, 0);
}

TEST(Scoring, BackwardFramesAreIgnored)
{
    const PreparedSong song = prepare(kPitched);
    auto frames = sing([](double) { return silence(); }, song_end(song));
    const auto right = sing(follow(song), song_end(song));
    std::vector<PitchFrame> mixed;
    for (std::size_t i = 0; i < frames.size(); ++i)
    {
        mixed.push_back(frames[i]);
        if (i % 7 == 6)
        {
            // A right frame from the past, and a duplicate of now: both dropped.
            mixed.push_back(right[i - 5]);
            mixed.push_back(right[i]);
        }
    }
    PitchFrame nan_frame = right[100];
    nan_frame.t_s = std::nan("");
    mixed.insert(mixed.begin() + 50, nan_frame);
    const ScoreResult r = karaoke::score_all(song, mixed, 0.0);
    EXPECT_EQ(r.score, 0);
    EXPECT_EQ(r.exact, 0.0);
}

TEST(Scoring, GapInFramesCountsAsSilence)
{
    // One note [1.0, 2.0) s, counted from 1.06: 0.94 s. Frames covering [1.5, 1.6) missing.
    const PreparedSong song = prepare(": 0 10 0 a\n");
    auto frames = sing(follow(song), song_end(song));
    frames.erase(std::remove_if(frames.begin(), frames.end(),
                                [](const PitchFrame &f) { return f.t_s > 1.5 && f.t_s < 1.6; }),
                 frames.end());
    const double share = 0.84 / 0.94;
    const double expected = 9000.0 * share + 1000.0 * (share - 0.4) / 0.5;
    const ScoreResult r = karaoke::score_all(song, frames, 0.0);
    EXPECT_NEAR(r.exact, expected, 1e-6); // 8 042.55 + 987.23 = 9 029.79
    EXPECT_EQ(r.score, 9030);
}

TEST(Scoring, LatencyOffsets)
{
    const PreparedSong song = prepare(kPitched);
    // Frames stamped 100 ms late (more than the grace): lost unless the offset says so.
    EXPECT_LT(run(song, follow(song), 0.0, 0.100).score, 9500); // 40 ms past the grace lost
    EXPECT_EQ(run(song, follow(song), -0.100, 0.100).score, 10000);
    // Frames stamped 30 ms early: each note's end is lost without the offset.
    EXPECT_LT(run(song, follow(song), 0.0, -0.030).score, 10000);
    EXPECT_EQ(run(song, follow(song), +0.030, -0.030).score, 10000);
}

const std::string kDuet = "P1\n: 0 4 0 a\n- 6\n: 8 4 2 b\n"
                          "P2\n: 0 4 7 c\n- 6\n: 8 4 9 d\n: 13 2 9 e\n";

TEST(Scoring, DuetSingersScoreAgainstTheirOwnTrack)
{
    const Chart chart = make_chart(kDuet);
    ASSERT_EQ(chart.tracks.size(), 2u);
    const PreparedSong one = karaoke::prepare_song(chart, 0, Difficulty::Hard);
    const PreparedSong two = karaoke::prepare_song(chart, 1, Difficulty::Hard);
    const auto sings_one = sing(follow(one), song_end(two));
    const auto sings_two = sing(follow(two), song_end(two));
    EXPECT_EQ(karaoke::score_all(one, sings_one, 0.0).score, 10000);
    EXPECT_EQ(karaoke::score_all(two, sings_two, 0.0).score, 10000);
    // Part 1's melody against part 2 (5 and 7 semitones away): nothing.
    EXPECT_EQ(karaoke::score_all(two, sings_one, 0.0).score, 0);
}

TEST(Scoring, TwoSingersOnTheSameTrackAreIndependent)
{
    const PreparedSong song = prepare(kMixed);
    Scorer good(song);
    Scorer quiet(song);
    const auto right = sing(follow(song), song_end(song));
    const auto none = sing([](double) { return silence(); }, song_end(song));
    for (std::size_t i = 0; i < right.size(); ++i)
    {
        good.push(right[i], 0.0);
        quiet.push(none[i], 0.0);
    }
    good.finish();
    quiet.finish();
    EXPECT_EQ(good.result().score, 10000);
    EXPECT_EQ(quiet.result().score, 0);
}

TEST(Scoring, MidiStylePitchesScoreLikeSpecPitches)
{
    // The same melody written near 0 (spec) and near 60 (AllKaraoke style), sung with a
    // wobble that gives partial credit: identical results.
    const std::string low = ": 0 4 0 a\n: 5 3 4 b\n- 9\n* 10 6 -5 c\nR 17 2 2 d\n";
    const std::string high = ": 0 4 60 a\n: 5 3 64 b\n- 9\n* 10 6 55 c\nR 17 2 62 d\n";
    const PreparedSong a = prepare(low, Difficulty::Hard);
    const PreparedSong b = prepare(high, Difficulty::Hard);
    const Voice wobble = [&](double s)
    {
        const auto *n = note_at(a, s);
        if (n == nullptr)
        {
            return silence();
        }
        return sung(n->target_midi + 0.9 * std::sin(s * 9.0));
    };
    const auto frames = sing(wobble, song_end(a));
    const ScoreResult ra = karaoke::score_all(a, frames, 0.0);
    const ScoreResult rb = karaoke::score_all(b, frames, 0.0);
    EXPECT_GT(ra.score, 1000);
    EXPECT_LT(ra.score, 9000);
    EXPECT_EQ(ra.score, rb.score);
    EXPECT_NEAR(ra.exact, rb.exact, 1e-9);
}

// ---------------------------------------------------------------------------------------
// What the screen reads

TEST(Scoring, HitStretchesAreMergedAndCapped)
{
    // Note [1.0, 2.0), counted from 1.06. Right in [1.06, 1.3) and [1.5, 2.0).
    const PreparedSong song = prepare(": 0 10 0 a\n");
    const Voice two_parts = [&](double s)
    { return (s < 1.3 || s >= 1.5) && s < 2.0 && s >= 1.0 ? sung(60.0) : silence(); };
    Scorer scorer(song);
    for (const auto &f : sing(two_parts, 2.5))
    {
        scorer.push(f, 0.0);
    }
    scorer.finish();
    const auto hits = scorer.hits(0);
    ASSERT_EQ(hits.size(), 2u);
    EXPECT_NEAR(hits[0].start_s, 1.06, 1e-9);
    EXPECT_NEAR(hits[0].end_s, 1.3, 1e-9);
    EXPECT_NEAR(hits[1].start_s, 1.5, 1e-9);
    EXPECT_NEAR(hits[1].end_s, 2.0, 1e-9);

    // Alternating right / wrong every frame, at most 4 stretches: the 4th runs to the end.
    ScoringConfig config;
    config.max_hit_stretches = 4;
    const PreparedSong capped = prepare(": 0 10 0 a\n", Difficulty::Normal, 0, config);
    Scorer alt(capped);
    int k = 0;
    for (const auto &f : sing(follow(capped), 2.5))
    {
        PitchFrame g = f;
        if (k++ % 2 == 1)
        {
            g = silence();
            g.t_s = f.t_s;
        }
        alt.push(g, 0.0);
    }
    alt.finish();
    const auto few = alt.hits(0);
    ASSERT_EQ(few.size(), 4u);
    EXPECT_GT(few[3].end_s, 1.98);
    EXPECT_NEAR(alt.note_share(0), 0.5, 0.01);
}

TEST(Scoring, LivePitchIsMovedNextToTheCurrentNote)
{
    const PreparedSong spec = prepare(": 0 4 0 a\n- 6\n: 10 4 9 b\n");
    const PreparedSong midi = prepare(": 0 4 60 a\n- 6\n: 10 4 69 b\n");
    Scorer a(spec);
    Scorer b(midi);
    auto at = [](double t, double note)
    {
        PitchFrame f = sung(note);
        f.t_s = t;
        return f;
    };
    // During the first note (C4), singing C3 + 0.3: drawn at 0.3 (spec) / 60.3 (MIDI style).
    a.push(at(1.2, 48.3), 0.0);
    b.push(at(1.2, 48.3), 0.0);
    EXPECT_TRUE(a.live_pitch().valid);
    EXPECT_NEAR(a.live_pitch().chart_pitch, 0.3, 1e-4);
    EXPECT_NEAR(b.live_pitch().chart_pitch, 60.3, 1e-4);
    // After it, nearer the second note (A4 = 9): F#5 is 3 below A -> drawn at 6.
    a.push(at(1.85, 78.0), 0.0);
    EXPECT_NEAR(a.live_pitch().chart_pitch, 6.0, 1e-4);
    // Unvoiced: not drawn.
    PitchFrame quiet = silence();
    quiet.t_s = 1.9;
    a.push(quiet, 0.0);
    EXPECT_FALSE(a.live_pitch().valid);
    EXPECT_NEAR(a.live_pitch().song_s, 1.9, 1e-12);
}

TEST(Scoring, FinishedPhrasesAppearOnceInOrder)
{
    const PreparedSong song = prepare(kPitched);
    ASSERT_EQ(song.phrases.size(), 3u);
    Scorer scorer(song);
    std::size_t seen = 0;
    std::vector<std::size_t> order;
    for (const auto &f : sing(follow(song), song_end(song)))
    {
        scorer.push(f, 0.0);
        const auto done = scorer.finished_phrases();
        for (; seen < done.size(); ++seen)
        {
            order.push_back(done[seen].phrase);
            EXPECT_NEAR(done[seen].accuracy, 1.0, 1e-9);
            EXPECT_NEAR(done[seen].bonus, 1000.0 / 3.0, 1e-9);
        }
    }
    // The last phrase closes as soon as a frame passes its end (the song keeps going).
    EXPECT_EQ(order, (std::vector<std::size_t>{0, 1, 2}));
    scorer.finish();
    EXPECT_EQ(scorer.finished_phrases().size(), 3u);
}

// ---------------------------------------------------------------------------------------
// Streaming = all at once, on random input

std::string random_chart(std::mt19937 &rng)
{
    std::uniform_int_distribution<int> type(0, 9);
    std::uniform_int_distribution<int> step(-2, 7);
    std::uniform_int_distribution<int> length(0, 9);
    std::uniform_int_distribution<int> pitch(-14, 26);
    std::uniform_int_distribution<int> breaks(0, 3);
    std::uniform_int_distribution<int> count(1, 40);
    std::string body;
    int beat = 0;
    const int notes = count(rng);
    for (int i = 0; i < notes; ++i)
    {
        const int t = type(rng);
        const char c = t < 5 ? ':' : t < 7 ? '*' : t < 8 ? 'R' : t < 9 ? 'G' : 'F';
        beat = std::max(0, beat + step(rng));
        const int len = length(rng);
        body += std::string(1, c) + " " + std::to_string(beat) + " " + std::to_string(len) + " " +
                std::to_string(pitch(rng)) + " x\n";
        if (breaks(rng) == 0 && i + 1 < notes)
        {
            body += "- " + std::to_string(beat + len) + "\n";
        }
    }
    return body;
}

std::vector<PitchFrame> random_frames(std::mt19937 &rng, const PreparedSong &song)
{
    std::uniform_real_distribution<double> unit(0.0, 1.0);
    std::vector<PitchFrame> frames;
    const double end = song_end(song) + 0.5;
    double t = unit(rng) * 0.01;
    while (t < end)
    {
        const double roll = unit(rng);
        if (roll < 0.01)
        {
            t += unit(rng) * 0.3; // a gap
        }
        PitchFrame f = silence();
        if (unit(rng) < 0.85)
        {
            const auto *n = note_at(song, t);
            const double target = n != nullptr ? n->target_midi : 60.0;
            const double midi =
                unit(rng) < 0.6 ? target + (unit(rng) - 0.5) * 5.0 : 40.0 + unit(rng) * 45.0;
            f = sung(midi, static_cast<float>(unit(rng)),
                     static_cast<float>(-60.0 + 50.0 * unit(rng)));
            f.voiced = unit(rng) < 0.9;
        }
        f.t_s = t;
        if (unit(rng) < 0.01)
        {
            f.t_s -= unit(rng) * 0.05; // a jump backwards
        }
        frames.push_back(f);
        t += kHop + (unit(rng) - 0.5) * 0.004; // jitter
    }
    return frames;
}

// Independent per-note reimplementation of SCORING.md, straight from the rules.
double reference_score(const PreparedSong &song, const std::vector<PitchFrame> &frames,
                       double offset)
{
    if (!song.scorable)
    {
        return 0.0;
    }
    std::vector<std::pair<double, PitchFrame>> kept;
    for (const auto &f : frames)
    {
        const double s = f.t_s + offset;
        if (std::isfinite(s) && (kept.empty() || s > kept.back().first))
        {
            kept.emplace_back(s, f);
        }
    }
    const ScoringConfig &config = song.config;
    const auto tol = config.tolerance_for(song.difficulty);
    std::vector<double> phrase_sum(song.phrases.size(), 0.0);
    double notes = 0.0;
    for (const auto &n : song.notes)
    {
        if (!n.scored)
        {
            continue;
        }
        double covered = n.counted_start_s;
        double credited = 0.0;
        for (const auto &[s, f] : kept)
        {
            const double a = std::max(s - config.frame_s / 2, covered);
            const double b = std::min(s + config.frame_s / 2, n.end_s);
            if (b <= a)
            {
                continue;
            }
            covered = b;
            double c = 0.0;
            if (!n.pitched)
            {
                c = f.rms_db >= config.rap_min_db ? 1.0 : 0.0;
            }
            else if (f.voiced && f.confidence >= config.min_confidence && f.hz > 0)
            {
                const double midi = 69.0 + 12.0 * std::log2(f.hz / 440.0);
                double d = std::fmod(std::fabs(midi - n.target_midi), 12.0);
                d = std::min(d, 12.0 - d);
                c = d <= tol.full_st   ? 1.0
                    : d >= tol.zero_st ? 0.0
                                       : (tol.zero_st - d) / (tol.zero_st - tol.full_st);
            }
            credited += (b - a) * c;
        }
        const double share = std::min(1.0, credited / (n.end_s - n.counted_start_s));
        notes += n.points * share;
        phrase_sum[n.phrase] += n.weight * (n.end_s - n.start_s) * share;
    }
    double bonus = 0.0;
    for (std::size_t p = 0; p < song.phrases.size(); ++p)
    {
        const double acc = phrase_sum[p] / song.phrases[p].weight_time;
        bonus += song.phrases[p].bonus * karaoke::bonus_fraction(acc, config);
    }
    return notes + bonus;
}

TEST(Scoring, ScoreAllEqualsStreamingOnRandomInput)
{
    constexpr int kCases = 500;
    std::mt19937 rng(20261212);
    std::uniform_real_distribution<double> unit(0.0, 1.0);
    int scorable = 0;
    for (int c = 0; c < kCases; ++c)
    {
        const auto difficulty = static_cast<Difficulty>(c % 3);
        const PreparedSong song = prepare(random_chart(rng), difficulty);
        const auto frames = random_frames(rng, song);
        const double offset = (unit(rng) - 0.5) * 0.4;

        Scorer scorer(song);
        int last = 0;
        double last_s = -1e9;
        for (const auto &f : frames)
        {
            scorer.push(f, offset);
            last_s = std::max(last_s, f.t_s + offset);
            if (unit(rng) < 0.05)
            {
                scorer.advance(last_s - 0.01); // closing notes early must change nothing
            }
            const int now = scorer.running_score();
            ASSERT_GE(now, last) << "case " << c;
            last = now;
        }
        scorer.finish();
        const ScoreResult streamed = scorer.result();
        const ScoreResult all = karaoke::score_all(song, frames, offset);
        ASSERT_EQ(streamed.exact, all.exact) << "case " << c;
        ASSERT_EQ(streamed.score, all.score) << "case " << c;
        ASSERT_NEAR(all.exact, reference_score(song, frames, offset), 1e-6) << "case " << c;
        ASSERT_GE(all.score, 0);
        ASSERT_LE(all.score, 10000);
        scorable += song.scorable ? 1 : 0;
    }
    std::printf("[ scoring  ] %d random cases (%d scorable): streaming == score_all == "
                "reference\n",
                kCases, scorable);
}

// ---------------------------------------------------------------------------------------
// No allocation, cost

TEST(Scoring, PushNeverAllocates)
{
    const PreparedSong song = prepare(kMixed);
    std::mt19937 rng(7);
    const auto frames = random_frames(rng, song);
    Scorer scorer(song);
    long sink = 0;
    g_allocations = 0;
    g_counting = true;
    for (const auto &f : frames)
    {
        scorer.push(f, 0.01);
        sink += scorer.running_score();
        sink += static_cast<long>(scorer.finished_phrases().size());
        sink += static_cast<long>(scorer.hits(0).size());
        sink += scorer.live_pitch().valid ? 1 : 0;
    }
    scorer.finish();
    sink += scorer.result().score;
    g_counting = false;
    EXPECT_EQ(g_allocations.load(), 0);
    EXPECT_GE(sink, 0);
    // The hook itself works.
    g_counting = true;
    auto *probe = new int(5);
    g_counting = false;
    delete probe;
    EXPECT_EQ(g_allocations.load(), 1);
}

TEST(Scoring, Cost)
{
    // A 10-minute song with 600 notes; one singer, realistic noisy frames.
    std::string body;
    for (int i = 0; i < 600; ++i)
    {
        body += ": " + std::to_string(i * 10) + " 8 " + std::to_string(i % 13) + " x\n";
        if (i % 8 == 7)
        {
            body += "- " + std::to_string(i * 10 + 9) + "\n";
        }
    }
    const PreparedSong song = prepare(body);
    std::mt19937 rng(11);
    const auto frames = random_frames(rng, song);
    const auto begin = std::chrono::steady_clock::now();
    constexpr int kRepeats = 5;
    long sink = 0;
    for (int r = 0; r < kRepeats; ++r)
    {
        Scorer scorer(song);
        for (const auto &f : frames)
        {
            scorer.push(f, 0.0);
            sink += scorer.running_score();
        }
        scorer.finish();
        sink += scorer.result().score;
    }
    const double seconds =
        std::chrono::duration<double>(std::chrono::steady_clock::now() - begin).count();
    const double per_second = static_cast<double>(frames.size()) * kRepeats / seconds;
    std::printf("[ scoring  ] %.0f frames/s with running_score() each frame (sanitizer build); "
                "200 needed = %.4f %% of one core\n",
                per_second, 100.0 * 200.0 / per_second);
    EXPECT_GT(per_second, 200.0 * 100.0);
    EXPECT_GE(sink, 0);
}

// ---------------------------------------------------------------------------------------
// End to end: synthetic voice -> PitchDetector -> Scorer

std::vector<float> synth_song(const Chart &chart, double semitones, double seconds)
{
    constexpr int kRate = 48000;
    constexpr double kPi = 3.14159265358979323846;
    const double harmonics[] = {0.15, 1.0, 0.8, 0.5, 0.35, 0.2, 0.1}; // weak fundamental
    double total = 0.0;
    for (double h : harmonics)
    {
        total += h;
    }
    std::vector<float> out(static_cast<std::size_t>(seconds * kRate));
    double phase = 0.0;
    double level = 0.0;
    for (std::size_t i = 0; i < out.size(); ++i)
    {
        const double t = static_cast<double>(i) / kRate;
        double hz = 0.0;
        for (const auto &line : chart.tracks[0].lines)
        {
            for (const auto &note : line.notes)
            {
                if (t >= karaoke::note_start_s(chart, note) && t < karaoke::note_end_s(chart, note))
                {
                    hz = karaoke::pitch_to_hz(note.pitch) * std::exp2(semitones / 12.0);
                }
            }
        }
        // 5 ms fades in and out so note edges don't click.
        level = hz > 0.0 ? std::min(1.0, level + 1.0 / 240.0) : std::max(0.0, level - 1.0 / 240.0);
        if (hz > 0.0)
        {
            phase = std::fmod(phase + 2.0 * kPi * hz / kRate, 2.0 * kPi);
        }
        double v = 0.0;
        for (std::size_t k = 0; k < std::size(harmonics); ++k)
        {
            v += harmonics[k] * std::sin(static_cast<double>(k + 1) * phase);
        }
        out[i] = static_cast<float>(0.3 * level * v / total);
    }
    return out;
}

ScoreResult detect_and_score(const Chart &chart, Difficulty difficulty, double semitones)
{
    const PreparedSong song = karaoke::prepare_song(chart, 0, difficulty);
    const auto audio = synth_song(chart, semitones, song_end(song));
    karaoke::PitchDetector detector(karaoke::PitchConfig{});
    Scorer scorer(song);
    PitchFrame f;
    for (std::size_t i = 0; i < audio.size(); i += 480)
    {
        detector.push(audio.data() + i, std::min<std::size_t>(480, audio.size() - i));
        while (detector.pop(f))
        {
            scorer.push(f, 0.0); // t_s is already the input time (D-021)
        }
    }
    scorer.finish();
    return scorer.result();
}

TEST(Scoring, SyntheticVoiceThroughDetectorEndToEnd)
{
    // Pitches 196-523 Hz, notes 0.2-0.8 s, touching notes, a golden note, three phrases.
    const Chart chart = make_chart(": 0 4 0 la\n: 4 4 2 la\n: 8 6 4 la\n- 16\n"
                                   "* 18 8 7 la\n: 26 2 5 la\n: 29 3 -5 la\n- 34\n"
                                   ": 36 4 9 la\n: 40 4 12 la\n: 45 7 0 la\n");
    const ScoreResult hard = detect_and_score(chart, Difficulty::Hard, 0.0);
    const ScoreResult flat_hard = detect_and_score(chart, Difficulty::Hard, -1.0);
    const ScoreResult flat_easy = detect_and_score(chart, Difficulty::Easy, -1.0);
    std::printf("[ scoring  ] synthetic voice via PitchDetector: in tune Hard %d, a semitone flat "
                "Hard %d, Easy %d\n",
                hard.score, flat_hard.score, flat_easy.score);
    EXPECT_GE(hard.score, 9500);
    EXPECT_LE(flat_hard.score, 500);
    EXPECT_GE(flat_easy.score, 9500);
}

} // namespace
