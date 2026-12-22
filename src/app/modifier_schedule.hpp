// GoldenNote - Deterministic modifier scheduling, lyric masking and Chaos Director.
// Copyright (C) 2026 GoldenNote contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// Precomputed once when a song is prepared. Queries during gameplay are allocation-free and
// depend only on song time, so pausing, buffering, frame rate and restarts produce identical
// schedules and visibility masks.

#pragma once

#include "app/modifiers.hpp"
#include "karaoke/chart.hpp"
#include "karaoke/library.hpp"
#include "karaoke/scoring.hpp"

#include <array>
#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

namespace hui::app::mods
{
struct ScheduleWindow
{
    ModifierId id = ModifierId::blind;
    double warn_s = 0.0;
    double start_s = 0.0;
    double end_s = 0.0;
    std::uint8_t intensity = 1; // 0..3 difficulty / intensity level
    bool is_final = false;
    bool show_live_trail = true; // Used by Disappearing Notes
};

struct LyricLineMask
{
    bool hide_line = false;
    bool hide_next_preview = false;
    bool keep_first_word = false;
    std::size_t first_word_end = 1;
    double preview_start_s = -1.0; // Memory Lane: -1 if no preview
    double preview_end_s = -1.0;
    double hide_start_s = -1.0; // When dynamic hiding begins (Chaos / Memory Lane)
    double hide_end_s = -1.0;
    std::vector<bool> hide_note; // Per note index in Track::lines[line].notes
};

struct MysteryClue
{
    string label;
    string value;
};

struct ModifierSchedule
{
    std::uint64_t seed = 0;
    bool built = false;
    ModifierConfig config;
    std::vector<ScheduleWindow> windows;
    std::array<std::vector<LyricLineMask>, 9> lyric_masks;
    double song_start_s = 0.0;
    double song_end_s = 0.0;

    // Runtime queries (no allocations).
    bool is_active(ModifierId id, double t) const;
    const ScheduleWindow *active_window(ModifierId id, double t) const;
    // Returns the soonest window currently in its advance-warning phase, if any.
    const ScheduleWindow *warning_window(double t) const;
    // Any dynamic window active right now (for Chaos Mode HUD).
    const ScheduleWindow *any_active_window(double t) const;

    bool notes_hidden_at(double t) const;
    bool live_trail_visible(double t) const;
    bool golden_fever_at(double t) const;
    bool blind_active_at(double t) const;
    bool memory_active_at(double t) const;

    // Lyric visibility query for a specific track/line/note at song time `t`.
    bool note_text_hidden(std::size_t track, std::size_t line, std::size_t note_idx,
                          double t) const;
    bool next_line_hidden(std::size_t track, std::size_t line, double t) const;
    bool line_in_memory_preview(std::size_t track, std::size_t line, double t) const;
    double memory_preview_progress(std::size_t track, std::size_t line, double t) const;

    // Returns masked placeholder text of approximate visual width without splitting UTF-8 or
    // hiding punctuation/whitespace. Safe to call when note_text_hidden() is true.
    static string mask_syllable(std::string_view utf8);

    // Convenience: returns original or masked text depending on schedule at time `t`.
    string display_syllable(std::size_t track, std::size_t line, std::size_t note_idx,
                            std::string_view original, double t) const;
};

// Build a deterministic schedule once during song preparation.
// `handover_times` lets Chaos Director avoid stacking warnings with singer changes.
ModifierSchedule build_schedule(const ModifierConfig &cfg, const ::karaoke::Chart &chart,
                                std::uint64_t seed, const std::vector<double> &handover_times = {});

// Derive a stable non-zero seed from config, song id and session seed.
std::uint64_t derive_seed(const ModifierConfig &cfg, std::string_view song_id,
                          std::uint64_t session_seed = 0);

// Build metadata-backed Mystery Song clues. Never invents missing metadata.
std::vector<MysteryClue> build_mystery_clues(const ::karaoke::SongInfo &info);

// Deterministically pick an eligible Mystery Song matching the pool while avoiding excluded IDs.
const ::karaoke::SongInfo *pick_mystery_song(const ::karaoke::Library &library,
                                             const ::karaoke::Favourites &favourites,
                                             const MysterySettings &settings, std::uint64_t seed,
                                             const std::vector<std::string> &exclude_ids = {},
                                             const std::vector<std::string> &party_queue_ids = {});

} // namespace hui::app::mods
