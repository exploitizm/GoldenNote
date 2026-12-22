// GoldenNote - Summarise a performance and time its reveal.
// Copyright (C) 2026 GoldenNote contributors
// SPDX-License-Identifier: GPL-3.0-or-later

#include "app/results_model.hpp"
#include <algorithm>

namespace hui::app
{
std::string score_text(int score)
{
    auto text = std::to_string(score);
    if (text.size() > 3)
        text.insert(text.size() - 3, 1, ' ');
    return text;
}

Results collect_results(const std::string &id, const SingSession &session,
                        const std::array<VoiceBatch, kMaxSingers> &voices)
{
    const auto &chart = session.chart;
    Results results{id, chart.title, chart.artist, chart.youtube_id, {}, {}, {}, false};
    results.finished = session.finished;
    for (size_t i = 0; i < session.singers.size(); ++i)
    {
        const auto &s = session.singers[i];
        if (!s.scorer)
            continue;
        auto &r = results.singers.emplace_back();
        r.number = int(i) + 1;
        r.part = session.parts[i];
        r.color = singer_color(r.number);
        r.heard = s.heard;
        r.mic = voices[i].state;
        const auto &song = s.scorer->song();
        r.points = s.scorer->result();
        if (r.heard && r.points.scorable)
            r.rating = ::karaoke::rating_word(r.points.score, song.config);
        // Completion order can differ from lyric order for overlapping notes.
        r.lines.resize(song.phrases.size());
        for (const auto &phrase : s.scorer->finished_phrases())
        {
            auto &line = r.lines[phrase.phrase];
            line.accuracy = phrase.accuracy;
            line.weight = song.phrases[phrase.phrase].weight_time;
            for (const auto &note : chart.tracks[session.parts[i].track].lines[phrase.line].notes)
            {
                std::string_view text = note.text;
                if (text.starts_with('~'))
                    text.remove_prefix(1);
                line.lyric += text;
            }
        }
    }
    return results;
}

std::vector<Accuracy> accuracy_bars(std::span<const ResultLine> lines)
{
    // Evenly distribute the remainder so the last bar isn't a tiny tail.
    const auto count = std::min<size_t>(40, lines.size());
    std::vector<Accuracy> bars(count);
    size_t next = 0;
    for (size_t i = 0; i < count; ++i)
    {
        auto &bar = bars[i];
        while (next < (i + 1) * lines.size() / count)
        {
            const auto &line = lines[next++];
            bar.weight += line.weight;
            bar.accuracy += line.weight * line.accuracy;
        }
        if (bar.weight > 0)
            bar.accuracy /= bar.weight;
    }
    return bars;
}

std::string best_line(std::span<const ResultLine> lines)
{
    const ResultLine *best = nullptr;
    for (const auto &line : lines)
        if (line.accuracy > 0 && !line.lyric.empty() &&
            (!best || line.accuracy > best->accuracy ||
             (line.accuracy == best->accuracy && line.weight > best->weight)))
            best = &line;
    return best ? best->lyric : "";
}

int place(std::span<const SingerResult> singers, size_t index)
{
    const auto competes = [](const SingerResult &s) { return s.heard && s.points.scorable; };
    const auto &own = singers[index];
    if (!competes(own))
        return 0;
    return 1 + int(std::count_if(singers.begin(), singers.end(), [&](const SingerResult &s)
                                 { return competes(s) && s.points.score > own.points.score; }));
}

std::string outcome(std::span<const SingerResult> singers)
{
    if (singers.size() < 2)
        return {};
    std::vector<int> first;
    for (size_t i = 0; i < singers.size(); ++i)
        if (place(singers, i) == 1)
            first.push_back(singers[i].number);
    if (first.empty())
        return {};
    if (first.size() == 1)
        return "Singer " + std::to_string(first.front()) + " wins";
    if (first.size() == singers.size())
        return first.size() == 2 ? "It's a draw" : "Everybody wins";
    std::string names;
    for (size_t i = 0; i < first.size(); ++i)
        names += (!i ? "" : i + 1 == first.size() ? " and " : ", ") + std::to_string(first[i]);
    return "Draw: Singers " + names;
}

std::string_view result_hint(const SingerResult &s)
{
    if (!s.points.scorable)
        return "No notes to score in this part";
    if (s.heard)
        return {};
    if (s.mic == audio::VoiceState::muted)
        return "Unmute your mic and try again";
    if (s.mic == audio::VoiceState::none)
        return "Connect a mic and try again";
    return "Try singing closer to the mic";
}

float reveal_progress(float seconds)
{
    return std::clamp(seconds / reveal_time, 0.f, 1.f);
}
int count_up(int score, float seconds)
{
    return int(score * reveal_progress(seconds));
}
float bar_growth(size_t index, size_t count, float seconds)
{
    return std::clamp(
        5 * reveal_progress(seconds) - 4 * index / float(std::max<size_t>(2, count) - 1), 0.f, 1.f);
}
} // namespace hui::app
