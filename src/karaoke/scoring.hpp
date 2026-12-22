// GoldenNote - Scores one singer's pitch frames against a chart track (docs/SCORING.md).
// Copyright (C) 2026 GoldenNote contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// prepare_song() turns a chart track into scored notes and phrases, allocating everything a
// Scorer will need. A Scorer (one per singer) is then fed PitchFrames in time order; push(),
// advance() and finish() never allocate, so they may run every frame while the song plays.
// score_all() scores a recorded frame list in one call and gives the same result.

#pragma once

#include "karaoke/chart.hpp"
#include "karaoke/pitch.hpp"

#include <array>
#include <cstddef>
#include <span>
#include <string_view>
#include <vector>

namespace karaoke
{

enum class Difficulty
{
    Easy,
    Normal,
    Hard,
};

// Pitch distance in semitones (octave-folded, 0..6): full credit up to full_st, falling in a
// straight line to no credit at zero_st and beyond.
struct Tolerance
{
    double full_st = 1.0;
    double zero_st = 1.5;
};

struct RatingStep
{
    int min_score = 0;
    std::string_view word;
};

struct PhraseWordStep
{
    double min_accuracy = 0.0;
    std::string_view word;
};

// Every value SCORING.md marks *(tunable)*, with its defaults. The fixed rules (10 000 points
// split 9 000 / 1 000, note weights, grace at most a third of a note) are not here.
struct ScoringConfig
{
    double grace_s = 0.060;      // attack grace at the start of every scored note
    float min_confidence = 0.5f; // pitched frames below this confidence earn nothing
    std::array<Tolerance, 3> tolerance = {{
        {1.5, 2.0}, // Easy
        {1.0, 1.5}, // Normal
        {0.5, 1.0}, // Hard
    }};
    float rap_min_db = -40.0f;         // rap frames at least this loud are right
    double bonus_min_accuracy = 0.40;  // phrase accuracy at or below this: no bonus
    double bonus_full_accuracy = 0.90; // at or above this: the phrase's full bonus share
    std::array<RatingStep, 6> ratings = {{
        {9000, "Legendary"},
        {7500, "Brilliant"},
        {6000, "Strong"},
        {4000, "Not bad"},
        {2000, "Getting there"},
        {0, "Warming up"},
    }};
    std::array<PhraseWordStep, 3> phrase_words = {{
        {0.90, "Perfect"},
        {0.70, "Great"},
        {0.50, "Good"},
    }};

    // Not in SCORING.md's tunables, but they belong with them:
    // Seconds of singing each frame stands for (the detector's hop, PitchConfig::hop).
    double frame_s = 0.005;
    // Hit stretches kept per note for drawing; when full, the last one is stretched over
    // the gap to the next hit rather than allocating.
    std::size_t max_hit_stretches = 32;

    const Tolerance &tolerance_for(Difficulty difficulty) const
    {
        return tolerance[static_cast<std::size_t>(difficulty)];
    }
};

// Raise this whenever the same singing could give another score (tolerance,
// grace, bonus, pitch/rap thresholds, weighting or rounding). All consoles in
// an online room must agree on this version (server/PROTOCOL.md).
inline constexpr int kScoringVersion = 1;

constexpr double kNotePoints = 9000.0;
constexpr double kBonusPoints = 1000.0;
constexpr int kMaxScore = 10000;

// One chart note as the scorer sees it. Times are seconds on the song's audio timeline.
struct ScoredNote
{
    std::size_t line = 0;  // index into Track::lines
    std::size_t index = 0; // index into Line::notes
    NoteType type = NoteType::Normal;
    bool scored = false;  // false: freestyle, or zero length after overlaps were trimmed
    bool pitched = false; // scored on pitch (normal / golden) rather than loudness (rap)
    int chart_pitch = 0;
    double target_midi = 60.0; // 60 + chart pitch (D-019: pitches kept as written)
    double start_s = 0.0;
    // Note end. If the next scored note starts earlier, this is that start: every moment of
    // the song belongs to at most one scored note.
    double end_s = 0.0;
    double counted_start_s = 0.0; // start_s + attack grace (at most a third of the note)
    double weight = 0.0;          // per second: 1, 2 for golden, 0 when not scored
    double points = 0.0;          // share of the 9 000 note points
    std::size_t phrase = 0;       // index into PreparedSong::phrases (scored notes only)
};

struct ScoredPhrase
{
    std::size_t line = 0;       // index into Track::lines
    double weight_time = 0.0;   // sum of weight x length of its scored notes
    double bonus = 0.0;         // share of the 1 000 bonus points
    std::size_t note_count = 0; // scored notes in it
};

// A chart track ready for scoring. Build once per singer (or share between singers: a Scorer
// only reads it, but keeps its own copy).
struct PreparedSong
{
    ScoringConfig config;
    Difficulty difficulty = Difficulty::Normal;
    std::vector<ScoredNote> notes;     // every note of the track with length > 0, by start
    std::vector<ScoredPhrase> phrases; // only lines with at least one scored note
    double total_weight_time = 0.0;
    // False when the track has no scored note (only freestyle, missing track, ...): every
    // score is then 0 and nothing can be earned.
    bool scorable = false;
};

PreparedSong prepare_song(const Chart &chart, std::size_t track, Difficulty difficulty,
                          const ScoringConfig &config = {});

// A stretch of a note sung right (credit above zero), in song seconds.
struct HitStretch
{
    double start_s = 0.0;
    double end_s = 0.0;
};

struct PhraseResult
{
    std::size_t phrase = 0; // index into PreparedSong::phrases
    std::size_t line = 0;   // index into Track::lines
    double accuracy = 0.0;  // 0..1, weighted share of its notes sung right
    double bonus = 0.0;     // points paid from the phrase bonus
};

// The sung pitch for drawing, moved by whole octaves to sit nearest the current note.
struct LivePitch
{
    double song_s = 0.0;
    double chart_pitch = 0.0; // in chart pitch units (target note's pitch +- 6)
    bool valid = false;       // voiced and confident enough
};

struct ScoreResult
{
    int score = 0;      // rounded to nearest
    double exact = 0.0; // note_points + bonus_points
    double note_points = 0.0;
    double bonus_points = 0.0;
    bool scorable = false; // false: nothing in the track could be scored (score is 0)
};

class Scorer
{
  public:
    explicit Scorer(PreparedSong song);

    // Feeds one frame. song time = frame.t_s + offset_s. Frames must come in time order;
    // one at or before the previous frame's song time is ignored. Never allocates.
    void push(const PitchFrame &frame, double offset_s);
    // Finishes every note that ends at or before song_s (a frame gap counts as silence).
    void advance(double song_s);
    // Finishes every remaining note and phrase (the song is over).
    void finish();

    // Points earned so far, rounded down. Never decreases.
    int running_score() const;
    double running_exact() const;
    // The final score: call after finish() (before, it counts unfinished notes as they are).
    ScoreResult result() const;

    const PreparedSong &song() const
    {
        return song_;
    }
    // Stretches sung right in song_.notes[note], in time order.
    std::span<const HitStretch> hits(std::size_t note) const;
    // Credited share of a note so far, 0..1.
    double note_share(std::size_t note) const;
    // Phrases finished so far, in the order they finished. Grows by appending only: a screen
    // remembers how many it has seen and reads the new ones.
    std::span<const PhraseResult> finished_phrases() const
    {
        return {finished_.data(), finished_.size()};
    }
    const LivePitch &live_pitch() const
    {
        return live_;
    }

  private:
    struct NoteState
    {
        double credited_s = 0.0;
        double covered_until = 0.0; // song time up to which frames have been counted
        std::size_t hit_begin = 0;  // offset into hits_
        std::size_t hit_cap = 0;
        std::size_t hit_count = 0;
        bool finished = false;
    };

    double frame_credit(const ScoredNote &note, const PitchFrame &frame) const;
    void credit_note(std::size_t i, double from, double to, double credit);
    void finish_note(std::size_t i);
    void update_live(const PitchFrame &frame, double song_s);

    PreparedSong song_;
    Tolerance tolerance_;
    std::vector<NoteState> state_;
    std::vector<HitStretch> hits_;
    std::vector<double> phrase_credit_;    // sum of weight x length x share of finished notes
    std::vector<std::size_t> phrase_left_; // unfinished scored notes per phrase
    std::vector<PhraseResult> finished_;
    std::size_t cursor_ = 0;      // first note not yet finished
    std::size_t live_cursor_ = 0; // display lookup
    double last_song_s_ = 0.0;
    bool any_frame_ = false;
    double finished_points_ = 0.0;
    double bonus_points_ = 0.0;
    LivePitch live_;
};

// Scores frames in one go; equals feeding a Scorer frame by frame and calling finish().
ScoreResult score_all(const PreparedSong &song, std::span<const PitchFrame> frames,
                      double offset_s);

// Octave-folded distance between two MIDI pitches, in semitones, 0..6.
double folded_distance(double a_midi, double b_midi);
// Credit 0..1 for a folded distance under a tolerance.
double pitch_credit(double distance_st, const Tolerance &tolerance);
// Share 0..1 of a phrase's bonus earned at this accuracy.
double bonus_fraction(double accuracy, const ScoringConfig &config);
// Results-screen word for a final score, and the karaoke-screen word for a phrase (empty
// below the lowest step).
std::string_view rating_word(int score, const ScoringConfig &config);
std::string_view phrase_word(double accuracy, const ScoringConfig &config);

} // namespace karaoke
