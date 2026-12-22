// GoldenNote - A finished performance, independent of the live session.
// Copyright (C) 2026 GoldenNote contributors
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once
#include "app/modifiers.hpp"
#include "app/sing_session.hpp"
#include "app/theme.hpp"

namespace hui::app
{
struct Accuracy
{
    double accuracy = 0, weight = 0;
};
struct ResultLine : Accuracy
{
    std::string lyric;
};
enum class Record
{
    none,
    first,
    improved,
    held
};
std::string score_text(int score);
struct SingerResult
{
    int number = 0;
    gfx::Color color{};
    ::karaoke::ScoreResult points;
    std::string rating;
    bool heard = false;
    audio::VoiceState mic = audio::VoiceState::none;
    std::vector<ResultLine> lines;
    Part part{};
    Record record = Record::none;
    int best = 0;
    // Phase 3B challenge stats (populated only when modifiers are active).
    int challenge_score = 0;
    int challenge_accuracy = 0;
    int best_combo = 0;
    int perfect_notes = 0;
    int total_eligible_notes = 0;
    int fever_accuracy_pct = 0;
    int lives_left = 0;
    int max_lives = 0;
    bool survived = true;
    bool challenge_pb = false;
    int challenge_best = 0;
};
struct OnlineResultEntry
{
    int rank = 1;
    int seat = 0;
    int place = 0;
    int local_index = -1; // 0..3 for own singers, -1 for remote
    std::string name;
    int score = 0;
    bool done = true;
};
struct Results
{
    std::string id, title, artist, video;
    std::vector<SingerResult> singers;
    std::vector<OnlineResultEntry> online;
    std::string online_note; // e.g. "Stopped by host" or "Ended by time limit"
    bool finished = false;
    mods::ModifierConfig modifiers{};
    bool challenge_mode = false;
};
Results collect_results(const std::string &id, const SingSession &session,
                        const std::array<VoiceBatch, kMaxSingers> &voices);
std::vector<Accuracy> accuracy_bars(std::span<const ResultLine> lines);
std::string best_line(std::span<const ResultLine> lines);
std::string outcome(std::span<const SingerResult> singers);
// 1 for the best; who has as many points has the same place, and the next one is left out.
// 0: not heard, or nothing to score.
int place(std::span<const SingerResult> singers, size_t index);
std::string_view result_hint(const SingerResult &s);
inline constexpr float reveal_time = 3;
float reveal_progress(float seconds);
int count_up(int score, float seconds);
float bar_growth(size_t index, size_t count, float seconds);
} // namespace hui::app
