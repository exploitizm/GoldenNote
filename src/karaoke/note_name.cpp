// GoldenNote - Pitch-class note names, target comparison and anti-flicker hold.
// Copyright (C) 2026 GoldenNote contributors
// SPDX-License-Identifier: GPL-3.0-or-later

#include "karaoke/note_name.hpp"

#include <algorithm>
#include <array>
#include <cmath>

namespace karaoke
{

namespace
{

constexpr std::array<std::string_view, 12> kAsciiNames = {
    "C", "C#", "D", "D#", "E", "F", "F#", "G", "G#", "A", "A#", "B",
};

constexpr std::array<std::string_view, 12> kUnicodeNames = {
    "C", "C\xE2\x99\xAF", "D", "D\xE2\x99\xAF", "E", "F", "F\xE2\x99\xAF",
    "G", "G\xE2\x99\xAF", "A", "A\xE2\x99\xAF", "B",
};

} // namespace

int pitch_class_from_midi(double midi)
{
    if (!std::isfinite(midi))
        return -1;
    // floor(x + 0.5) rounds halves toward +infinity, matching JS Math.round().
    const auto rounded = static_cast<long long>(std::floor(midi + 0.5));
    int pc = static_cast<int>(rounded % 12);
    if (pc < 0)
        pc += 12;
    return pc;
}

int pitch_class_from_hz(double hz)
{
    if (!(hz > 0.0) || !std::isfinite(hz))
        return -1;
    return pitch_class_from_midi(69.0 + 12.0 * std::log2(hz / 440.0));
}

int pitch_class_from_chart(double chart_pitch)
{
    return pitch_class_from_midi(60.0 + chart_pitch);
}

std::string_view note_name(int pitch_class, bool unicode_sharp)
{
    if (pitch_class < 0 || pitch_class >= 12)
        return {};
    return unicode_sharp ? kUnicodeNames[static_cast<std::size_t>(pitch_class)]
                         : kAsciiNames[static_cast<std::size_t>(pitch_class)];
}

std::string_view midi_note_name(double midi, bool unicode_sharp)
{
    return note_name(pitch_class_from_midi(midi), unicode_sharp);
}

std::string_view hz_note_name(double hz, bool unicode_sharp)
{
    return note_name(pitch_class_from_hz(hz), unicode_sharp);
}

double folded_signed_diff(double sung_midi, double target_midi)
{
    const double d = sung_midi - target_midi;
    return d - 12.0 * std::floor((d + 6.0) / 12.0);
}

PitchRelation compare_pitch(double sung_midi, double target_midi, const Tolerance &tolerance)
{
    if (!std::isfinite(sung_midi) || !std::isfinite(target_midi))
        return PitchRelation::none;
    const double d = folded_signed_diff(sung_midi, target_midi);
    if (std::fabs(d) <= tolerance.full_st)
        return PitchRelation::on_pitch;
    return d < 0.0 ? PitchRelation::sing_higher : PitchRelation::sing_lower;
}

const ScoredNote *note_at(std::span<const ScoredNote> notes, double song_s)
{
    if (notes.empty())
        return nullptr;
    const ScoredNote *unpitched = nullptr;
    auto it = std::upper_bound(notes.begin(), notes.end(), song_s,
                               [](double t, const ScoredNote &n) { return t < n.start_s; });
    while (it != notes.begin())
    {
        --it;
        if (song_s >= it->start_s && song_s < it->end_s)
        {
            if (it->pitched)
                return &(*it);
            if (unpitched == nullptr)
                unpitched = &(*it);
            // A non-pitched scored note (rap) cannot overlap a pitched note; stop looking.
            if (it->scored)
                return unpitched;
        }
        else if (it->scored && it->end_s <= song_s)
        {
            // Scored notes are non-overlapping and ordered by start_s, so nothing earlier can cover
            // song_s.
            break;
        }
    }
    return unpitched;
}

const ScoredNote *pitched_note_at(std::span<const ScoredNote> notes, double song_s)
{
    const ScoredNote *note = note_at(notes, song_s);
    return (note != nullptr && note->pitched) ? note : nullptr;
}

std::vector<PlacedNoteLabel> plan_note_labels(std::span<const ScoredNote> notes,
                                              const NoteLabelLayout &layout)
{
    std::vector<PlacedNoteLabel> labels;
    labels.reserve(notes.size());

    struct Box
    {
        float x0, y0, x1, y1;
    };
    std::vector<Box> placed;

    int prev_pc = -1;
    bool prev_run_labelled = false;
    double prev_end_s = -1e9;
    std::size_t prev_line = SIZE_MAX;

    for (const auto &note : notes)
    {
        if (!note.pitched)
        {
            prev_pc = -1;
            prev_run_labelled = false;
            labels.push_back({});
            continue;
        }
        const int pc = pitch_class_from_chart(note.chart_pitch);
        const bool same_bar_neighbour =
            pc == prev_pc && note.line == prev_line && (note.start_s - prev_end_s) <= 0.65;
        prev_line = note.line;
        prev_end_s = note.end_s;
        if (pc < 0)
        {
            prev_pc = -1;
            prev_run_labelled = false;
            labels.push_back({});
            continue;
        }
        if (same_bar_neighbour && prev_run_labelled)
        {
            labels.push_back({});
            continue;
        }
        if (!same_bar_neighbour)
        {
            prev_pc = pc;
            prev_run_labelled = false;
        }

        const std::string_view text = note_name(pc, layout.unicode_sharp);
        const float tw = layout.widths[static_cast<std::size_t>(pc)];
        const float width =
            std::max(4.0f, float((note.end_s - note.start_s) * layout.pixels_per_second) - 4.0f);
        double d = note.chart_pitch - layout.median_pitch;
        if (std::abs(d) > 8.0)
            d = std::remainder(d, 12.0);
        const float dy = -float(d) * layout.pitch_step;
        const bool inside = width >= tw + 14.0f;
        const float x_offset =
            inside ? (width > tw + 40.0f ? 14.0f + tw * 0.5f : width * 0.5f) : width * 0.5f;
        float baseline_dy = inside ? dy + layout.font_size * 0.34f : dy - 15.0f;
        if (!inside && baseline_dy - 18.0f < -layout.track_half + 2.0f)
            baseline_dy = dy + 31.0f;

        const float cx = float(note.start_s * layout.pixels_per_second) + x_offset;
        const Box box{cx - tw * 0.5f - 6.0f, baseline_dy - 20.0f, cx + tw * 0.5f + 6.0f,
                      baseline_dy + 6.0f};
        bool overlaps = false;
        for (std::size_t i = placed.size(); i > 0; --i)
        {
            const Box &other = placed[i - 1];
            if (other.x1 <= box.x0)
                break;
            if (other.x0 < box.x1 && other.y0 < box.y1 && other.y1 > box.y0)
            {
                overlaps = true;
                break;
            }
        }
        if (overlaps)
        {
            labels.push_back({});
            continue;
        }
        placed.push_back(box);
        prev_run_labelled = true;
        labels.push_back({text, x_offset, baseline_dy});
    }
    return labels;
}

void SungNoteTracker::reset()
{
    display_ = {};
    last_valid_s_ = 0.0;
    shown_since_s_ = 0.0;
    candidate_pc_ = -1;
    candidate_since_s_ = 0.0;
    rel_shown_since_s_ = 0.0;
    rel_candidate_ = PitchRelation::none;
    rel_candidate_since_s_ = 0.0;
    rel_gap_since_s_ = -1.0;
}

void SungNoteTracker::update(double now_s, double sung_chart_pitch, const ScoredNote *target,
                             const Tolerance &tolerance)
{
    const double sung_midi = 60.0 + sung_chart_pitch;
    const int pc = pitch_class_from_midi(sung_midi);
    if (pc < 0)
    {
        silence(now_s);
        return;
    }

    last_valid_s_ = now_s;
    display_.chart_pitch = sung_chart_pitch;

    if (display_.pitch_class < 0)
    {
        display_.pitch_class = pc;
        shown_since_s_ = now_s;
        candidate_pc_ = -1;
    }
    else
    {
        const double dist =
            std::fabs(folded_signed_diff(sung_midi, static_cast<double>(display_.pitch_class)));
        if (dist <= config_.switch_margin_st)
        {
            candidate_pc_ = -1;
        }
        else if (pc != candidate_pc_)
        {
            candidate_pc_ = pc;
            candidate_since_s_ = now_s;
        }
        else if ((now_s - candidate_since_s_) + 1e-9 >= config_.confirm_s &&
                 (now_s - shown_since_s_) + 1e-9 >= config_.min_hold_s)
        {
            display_.pitch_class = pc;
            shown_since_s_ = now_s;
            candidate_pc_ = -1;
        }
    }

    if (target != nullptr && !target->pitched)
    {
        // Rap or freestyle note: clear the comparison mark immediately.
        display_.relation = PitchRelation::none;
        rel_candidate_ = PitchRelation::none;
        rel_gap_since_s_ = -1.0;
    }
    else if (target == nullptr)
    {
        // Gap between notes or rest: hold briefly so short gaps do not flicker, then clear.
        rel_candidate_ = PitchRelation::none;
        if (display_.relation != PitchRelation::none)
        {
            if (rel_gap_since_s_ < 0.0)
                rel_gap_since_s_ = now_s;
            else if ((now_s - rel_gap_since_s_) + 1e-9 >= config_.rel_gap_s)
            {
                display_.relation = PitchRelation::none;
                rel_gap_since_s_ = -1.0;
            }
        }
    }
    else
    {
        rel_gap_since_s_ = -1.0;
        const PitchRelation raw_rel = compare_pitch(sung_midi, target->target_midi, tolerance);
        if (raw_rel == PitchRelation::none)
        {
            display_.relation = PitchRelation::none;
            rel_candidate_ = PitchRelation::none;
        }
        else if (display_.relation == PitchRelation::none)
        {
            display_.relation = raw_rel;
            rel_shown_since_s_ = now_s;
            rel_candidate_ = PitchRelation::none;
        }
        else if (raw_rel == display_.relation)
        {
            rel_candidate_ = PitchRelation::none;
        }
        else if (raw_rel != rel_candidate_)
        {
            rel_candidate_ = raw_rel;
            rel_candidate_since_s_ = now_s;
        }
        else if ((now_s - rel_candidate_since_s_) + 1e-9 >= config_.rel_confirm_s &&
                 (now_s - rel_shown_since_s_) + 1e-9 >= config_.rel_min_hold_s)
        {
            display_.relation = raw_rel;
            rel_shown_since_s_ = now_s;
            rel_candidate_ = PitchRelation::none;
        }
    }
}

void SungNoteTracker::silence(double now_s)
{
    candidate_pc_ = -1;
    rel_candidate_ = PitchRelation::none;
    if (display_.pitch_class >= 0 && (now_s - last_valid_s_) + 1e-9 >= config_.release_s)
    {
        display_.pitch_class = -1;
        display_.relation = PitchRelation::none;
        rel_gap_since_s_ = -1.0;
    }
}

} // namespace karaoke
