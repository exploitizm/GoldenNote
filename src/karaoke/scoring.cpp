// GoldenNote - Scores one singer's pitch frames against a chart track (docs/SCORING.md).
// Copyright (C) 2026 GoldenNote contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// How a frame is counted: a frame stands for frame_s seconds of singing centred on its song
// time. That interval is clipped to the note's counted span (after the attack grace) and to
// the part of the note no earlier frame has covered yet, so jittery or overlapping frame
// times never count the same moment twice and a gap in the frames simply leaves time
// uncredited (silence). A note's sung share is credited time / counted time, at most 1.
//
// Measured cost: see the Scoring.Cost test (host, one singer) - a few million frames per
// second against the 200 per second the detector produces.

#include "karaoke/scoring.hpp"

#include "karaoke/timing.hpp"

#include <algorithm>
#include <cmath>
#include <limits>
#include <utility>

namespace karaoke
{

namespace
{

constexpr std::size_t kNone = std::numeric_limits<std::size_t>::max();

double note_weight(NoteType type)
{
    switch (type)
    {
    case NoteType::Normal:
    case NoteType::Rap:
        return 1.0;
    case NoteType::Golden:
    case NoteType::RapGolden:
        return 2.0;
    case NoteType::Freestyle:
        break;
    }
    return 0.0;
}

double counted_length(const ScoredNote &note)
{
    return note.end_s - note.counted_start_s;
}

// x moved by whole octaves into [-6, 6).
double fold_signed(double x)
{
    return x - 12.0 * std::floor((x + 6.0) / 12.0);
}

} // namespace

double folded_distance(double a_midi, double b_midi)
{
    double d = std::fmod(std::fabs(a_midi - b_midi), 12.0);
    if (d > 6.0)
    {
        d = 12.0 - d;
    }
    return d;
}

double pitch_credit(double distance_st, const Tolerance &tolerance)
{
    if (distance_st <= tolerance.full_st)
    {
        return 1.0;
    }
    if (distance_st >= tolerance.zero_st || tolerance.zero_st <= tolerance.full_st)
    {
        return 0.0;
    }
    return (tolerance.zero_st - distance_st) / (tolerance.zero_st - tolerance.full_st);
}

double bonus_fraction(double accuracy, const ScoringConfig &config)
{
    if (accuracy <= config.bonus_min_accuracy)
    {
        return 0.0;
    }
    if (accuracy >= config.bonus_full_accuracy ||
        config.bonus_full_accuracy <= config.bonus_min_accuracy)
    {
        return 1.0;
    }
    return (accuracy - config.bonus_min_accuracy) /
           (config.bonus_full_accuracy - config.bonus_min_accuracy);
}

std::string_view rating_word(int score, const ScoringConfig &config)
{
    for (const RatingStep &step : config.ratings)
    {
        if (score >= step.min_score)
        {
            return step.word;
        }
    }
    return config.ratings.back().word;
}

std::string_view phrase_word(double accuracy, const ScoringConfig &config)
{
    for (const PhraseWordStep &step : config.phrase_words)
    {
        if (accuracy >= step.min_accuracy)
        {
            return step.word;
        }
    }
    return {};
}

PreparedSong prepare_song(const Chart &chart, std::size_t track, Difficulty difficulty,
                          const ScoringConfig &config)
{
    PreparedSong song;
    song.config = config;
    song.difficulty = difficulty;
    if (track >= chart.tracks.size())
    {
        return song;
    }
    const Track &source = chart.tracks[track];

    std::size_t total_notes = 0;
    for (const Line &line : source.lines)
    {
        total_notes += line.notes.size();
    }
    song.notes.reserve(total_notes);
    for (std::size_t l = 0; l < source.lines.size(); ++l)
    {
        const Line &line = source.lines[l];
        for (std::size_t n = 0; n < line.notes.size(); ++n)
        {
            const Note &note = line.notes[n];
            ScoredNote out;
            out.line = l;
            out.index = n;
            out.type = note.type;
            out.chart_pitch = note.pitch;
            out.target_midi = static_cast<double>(pitch_to_midi(note.pitch));
            out.start_s = note_start_s(chart, note);
            out.end_s = note_end_s(chart, note);
            if (!(out.end_s > out.start_s) || !std::isfinite(out.start_s) ||
                !std::isfinite(out.end_s))
            {
                continue; // zero or negative length (or no BPM): nothing to sing or draw
            }
            out.scored = note.type != NoteType::Freestyle;
            out.pitched = note.type == NoteType::Normal || note.type == NoteType::Golden;
            song.notes.push_back(out);
        }
    }
    std::stable_sort(song.notes.begin(), song.notes.end(),
                     [](const ScoredNote &a, const ScoredNote &b)
                     { return a.start_s < b.start_s; });

    // Overlapping scored notes: a moment belongs to the note that started last, so each
    // earlier note ends where the next one starts. A note swallowed whole is not scored.
    std::size_t previous = kNone;
    for (std::size_t i = 0; i < song.notes.size(); ++i)
    {
        if (!song.notes[i].scored)
        {
            continue;
        }
        if (previous != kNone && song.notes[previous].end_s > song.notes[i].start_s)
        {
            ScoredNote &earlier = song.notes[previous];
            earlier.end_s = song.notes[i].start_s;
            if (!(earlier.end_s > earlier.start_s))
            {
                earlier.scored = false;
            }
        }
        previous = i;
    }

    std::vector<std::size_t> line_phrase(source.lines.size(), kNone);
    for (ScoredNote &note : song.notes)
    {
        const double length = note.end_s - note.start_s;
        note.counted_start_s = note.start_s + std::min(config.grace_s, length / 3.0);
        if (!note.scored)
        {
            note.counted_start_s = note.start_s;
            continue;
        }
        note.weight = note_weight(note.type);
        line_phrase[note.line] = 0; // marked; numbered below in line order
    }
    for (std::size_t l = 0; l < line_phrase.size(); ++l)
    {
        if (line_phrase[l] != kNone)
        {
            line_phrase[l] = song.phrases.size();
            ScoredPhrase phrase;
            phrase.line = l;
            song.phrases.push_back(phrase);
        }
    }
    for (ScoredNote &note : song.notes)
    {
        if (!note.scored)
        {
            continue;
        }
        const double weight_time = note.weight * (note.end_s - note.start_s);
        note.phrase = line_phrase[note.line];
        song.phrases[note.phrase].weight_time += weight_time;
        song.phrases[note.phrase].note_count += 1;
        song.total_weight_time += weight_time;
    }
    song.scorable = song.total_weight_time > 0.0 && !song.phrases.empty();
    if (!song.scorable)
    {
        return song;
    }
    for (ScoredNote &note : song.notes)
    {
        if (note.scored)
        {
            note.points =
                kNotePoints * note.weight * (note.end_s - note.start_s) / song.total_weight_time;
        }
    }
    const double share = kBonusPoints / static_cast<double>(song.phrases.size());
    for (ScoredPhrase &phrase : song.phrases)
    {
        phrase.bonus = share;
    }
    return song;
}

Scorer::Scorer(PreparedSong song) : song_(std::move(song))
{
    tolerance_ = song_.config.tolerance_for(song_.difficulty);
    const double frame_s = song_.config.frame_s > 0.0 ? song_.config.frame_s : 0.005;
    song_.config.frame_s = frame_s;

    state_.resize(song_.notes.size());
    std::size_t total_hits = 0;
    for (std::size_t i = 0; i < song_.notes.size(); ++i)
    {
        const ScoredNote &note = song_.notes[i];
        NoteState &state = state_[i];
        state.covered_until = note.counted_start_s;
        if (!note.scored)
        {
            state.finished = true;
            continue;
        }
        // A new stretch needs a miss before it, so a note of n frames holds at most n/2 + 1.
        const double frames = std::ceil(counted_length(note) / frame_s) + 2.0;
        const auto most = static_cast<std::size_t>(frames / 2.0) + 1;
        state.hit_begin = total_hits;
        state.hit_cap = std::max<std::size_t>(1, std::min(song_.config.max_hit_stretches, most));
        total_hits += state.hit_cap;
    }
    hits_.resize(total_hits);
    phrase_credit_.assign(song_.phrases.size(), 0.0);
    phrase_left_.resize(song_.phrases.size());
    for (std::size_t p = 0; p < song_.phrases.size(); ++p)
    {
        phrase_left_[p] = song_.phrases[p].note_count;
    }
    finished_.reserve(song_.phrases.size());
}

double Scorer::frame_credit(const ScoredNote &note, const PitchFrame &frame) const
{
    if (!note.pitched)
    {
        return frame.rms_db >= song_.config.rap_min_db ? 1.0 : 0.0;
    }
    if (!frame.voiced || frame.confidence < song_.config.min_confidence || !(frame.hz > 0.0f))
    {
        return 0.0;
    }
    const double sung = 69.0 + 12.0 * std::log2(static_cast<double>(frame.hz) / 440.0);
    return pitch_credit(folded_distance(sung, note.target_midi), tolerance_);
}

void Scorer::credit_note(std::size_t i, double from, double to, double credit)
{
    NoteState &state = state_[i];
    state.credited_s += (to - from) * credit;
    if (state.hit_count > 0)
    {
        HitStretch &last = hits_[state.hit_begin + state.hit_count - 1];
        // Touching the previous stretch (the usual case: consecutive frames), or out of room.
        if (from <= last.end_s + 1e-9 || state.hit_count == state.hit_cap)
        {
            last.end_s = to;
            return;
        }
    }
    hits_[state.hit_begin + state.hit_count] = {from, to};
    ++state.hit_count;
}

void Scorer::finish_note(std::size_t i)
{
    NoteState &state = state_[i];
    if (state.finished)
    {
        return;
    }
    state.finished = true;
    const ScoredNote &note = song_.notes[i];
    const double share = note_share(i);
    finished_points_ += note.points * share;

    const std::size_t p = note.phrase;
    phrase_credit_[p] += note.weight * (note.end_s - note.start_s) * share;
    if (--phrase_left_[p] == 0)
    {
        const ScoredPhrase &phrase = song_.phrases[p];
        PhraseResult result;
        result.phrase = p;
        result.line = phrase.line;
        result.accuracy = std::clamp(phrase_credit_[p] / phrase.weight_time, 0.0, 1.0);
        result.bonus = phrase.bonus * bonus_fraction(result.accuracy, song_.config);
        bonus_points_ += result.bonus;
        finished_.push_back(result); // capacity reserved for every phrase: no allocation
    }
}

void Scorer::advance(double song_s)
{
    while (cursor_ < song_.notes.size())
    {
        const ScoredNote &note = song_.notes[cursor_];
        if (note.scored && note.end_s > song_s)
        {
            break;
        }
        if (note.scored)
        {
            finish_note(cursor_);
        }
        ++cursor_;
    }
}

void Scorer::finish()
{
    advance(std::numeric_limits<double>::infinity());
}

void Scorer::update_live(const PitchFrame &frame, double song_s)
{
    live_.song_s = song_s;
    if (!frame.voiced || frame.confidence < song_.config.min_confidence || !(frame.hz > 0.0f))
    {
        live_.valid = false;
        return;
    }
    const double sung = 69.0 + 12.0 * std::log2(static_cast<double>(frame.hz) / 440.0);
    live_.valid = true;
    const std::size_t n = song_.notes.size();
    if (n == 0)
    {
        live_.chart_pitch = sung - 60.0;
        return;
    }
    // The latest note started at or before now; the next one if it is nearer in time.
    while (live_cursor_ + 1 < n && song_.notes[live_cursor_ + 1].start_s <= song_s)
    {
        ++live_cursor_;
    }
    std::size_t ref = live_cursor_;
    const ScoredNote &current = song_.notes[ref];
    if (song_s >= current.end_s && ref + 1 < n &&
        song_.notes[ref + 1].start_s - song_s < song_s - current.end_s)
    {
        ref += 1;
    }
    const double target = static_cast<double>(song_.notes[ref].chart_pitch);
    live_.chart_pitch = target + fold_signed(sung - 60.0 - target);
}

void Scorer::push(const PitchFrame &frame, double offset_s)
{
    const double song_s = frame.t_s + offset_s;
    if (!std::isfinite(song_s) || (any_frame_ && song_s <= last_song_s_))
    {
        return; // out of order (or garbage): ignored
    }
    any_frame_ = true;
    last_song_s_ = song_s;

    const double half = song_.config.frame_s / 2.0;
    const double from = song_s - half;
    const double to = song_s + half;
    advance(from);
    update_live(frame, song_s);

    for (std::size_t i = cursor_; i < song_.notes.size(); ++i)
    {
        const ScoredNote &note = song_.notes[i];
        if (note.start_s >= to)
        {
            break;
        }
        NoteState &state = state_[i];
        if (!note.scored || state.finished)
        {
            continue;
        }
        const double a = std::max(from, state.covered_until);
        const double b = std::min(to, note.end_s);
        if (!(b > a))
        {
            continue;
        }
        state.covered_until = b;
        const double credit = frame_credit(note, frame);
        if (credit > 0.0)
        {
            credit_note(i, a, b, credit);
        }
    }
}

double Scorer::note_share(std::size_t note) const
{
    if (note >= song_.notes.size() || !song_.notes[note].scored)
    {
        return 0.0;
    }
    const double length = counted_length(song_.notes[note]);
    return length > 0.0 ? std::min(1.0, state_[note].credited_s / length) : 0.0;
}

std::span<const HitStretch> Scorer::hits(std::size_t note) const
{
    if (note >= state_.size())
    {
        return {};
    }
    return {hits_.data() + state_[note].hit_begin, state_[note].hit_count};
}

double Scorer::running_exact() const
{
    if (!song_.scorable)
    {
        return 0.0;
    }
    double total = finished_points_ + bonus_points_;
    // Notes still open: what they have earned so far. Only the few around now can be partly
    // sung, so stop at the first note that starts after the last frame.
    const double horizon = last_song_s_ + song_.config.frame_s;
    for (std::size_t i = cursor_; i < song_.notes.size(); ++i)
    {
        const ScoredNote &note = song_.notes[i];
        if (!any_frame_ || note.start_s > horizon)
        {
            break;
        }
        if (note.scored && !state_[i].finished)
        {
            total += note.points * note_share(i);
        }
    }
    return std::clamp(total, 0.0, static_cast<double>(kMaxScore));
}

int Scorer::running_score() const
{
    // The epsilon keeps a perfect run from showing 9 999 because of float sums.
    return static_cast<int>(std::floor(running_exact() + 1e-6));
}

ScoreResult Scorer::result() const
{
    ScoreResult out;
    out.scorable = song_.scorable;
    if (!song_.scorable)
    {
        return out;
    }
    out.exact = running_exact();
    out.bonus_points = bonus_points_;
    out.note_points = out.exact - bonus_points_;
    out.score = static_cast<int>(std::lround(out.exact));
    return out;
}

ScoreResult score_all(const PreparedSong &song, std::span<const PitchFrame> frames, double offset_s)
{
    Scorer scorer(song);
    for (const PitchFrame &frame : frames)
    {
        scorer.push(frame, offset_s);
    }
    scorer.finish();
    return scorer.result();
}

} // namespace karaoke
