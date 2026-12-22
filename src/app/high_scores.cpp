// GoldenNote - Compare a completed performance and persist only improvements.
// Copyright (C) 2026 GoldenNote contributors
// SPDX-License-Identifier: GPL-3.0-or-later

#include "app/high_scores.hpp"
#include "yt/log.hpp"
#include <charconv>

namespace hui::app
{
namespace
{
// First number is the file format. Bump the scoring number whenever docs/SCORING.md
// changes how points are awarded. Never combine scores across rulesets.
// Saved-file header keeps the original PS5Karoke prefix so existing scores.txt files
// remain readable and compatible across versions (D-041).
constexpr std::string_view header = "PS5Karoke scores 1 scoring 1\n";
constexpr size_t maxBytes = 16u << 20;
constexpr std::string_view hex = "0123456789abcdef";
using Difficulty = ::karaoke::Difficulty;

bool field(std::string_view &line, auto &value)
{
    auto end = line.find(' ');
    if (end == line.npos || end == 0 || line.front() == '-')
        return false;
    auto stop = line.data() + end;
    auto parsed = std::from_chars(line.data(), stop, value);
    line.remove_prefix(end + 1);
    return parsed.ec == std::errc{} && parsed.ptr == stop;
}
} // namespace

void HighScores::load(::karaoke::FileSystem &fs, const std::string &root)
{
    scores_.clear();
    path_ = ::karaoke::join_path(root, "scores.txt");
    fs_ = &fs;
    std::string bytes;
    ::karaoke::FileInfo info;
    if (!fs.read_file(path_, maxBytes, bytes) && !fs.stat(path_, info))
        return;
    std::string_view data(bytes);
    if (!data.starts_with(header))
    {
        fs_ = nullptr;
        yt::log::line("scores: unknown or unreadable file, keeping scores for this run only");
        return;
    }
    data.remove_prefix(header.size());
    // Only complete lines count. Hex keeps arbitrary song ids on one line.
    for (size_t end; (end = data.find('\n')) != data.npos;)
    {
        auto line = data.substr(0, end);
        data.remove_prefix(end + 1);
        HighScore best{};
        size_t track;
        int difficulty;
        if (!field(line, best.seconds) || !field(line, best.score) || best.score > 10000 ||
            !field(line, track) || !field(line, difficulty) || difficulty > int(Difficulty::Hard) ||
            line.empty() || line.size() % 2 || line.find_first_not_of(hex) != line.npos)
            continue;
        std::string id;
        id.reserve(line.size() / 2);
        for (size_t i = 0; i < line.size(); i += 2)
            id += char(hex.find(line[i]) * 16 + hex.find(line[i + 1]));
        auto [it, added] =
            scores_.try_emplace(Key{std::move(id), track, Difficulty(difficulty)}, best);
        if (!added && best.score > it->second.score)
            it->second = best;
    }
}

void HighScores::save() const
{
    std::string bytes(header);
    for (const auto &[key, best] : scores_)
    {
        const auto &[id, track, difficulty] = key;
        bytes += std::to_string(best.seconds) + " " + std::to_string(best.score) + " " +
                 std::to_string(track) + " " + std::to_string(int(difficulty)) + " ";
        for (unsigned char c : id)
        {
            bytes += hex[c >> 4];
            bytes += hex[c & 15];
        }
        bytes += '\n';
    }
    if (bytes.size() > maxBytes || !fs_->write_file_atomic(path_, bytes))
        yt::log::line("scores: failed to save, keeping improvements in memory");
}

const HighScore *HighScores::find(const std::string &id, const Part &part) const
{
    auto it = scores_.find({id, part.track, part.difficulty});
    return it == scores_.end() ? nullptr : &it->second;
}

void HighScores::record(Results &results, std::int64_t seconds)
{
    if (!results.finished || results.id.empty())
        return;
    // Choose one winner per part before comparing with the previous run.
    // Stable singer order breaks ties for a newly established record.
    std::map<Key, SingerResult *> winners;
    for (auto &s : results.singers)
    {
        if (!s.heard || !s.points.scorable || s.points.score < 0 || s.points.score > 10000)
            continue;
        auto &winner = winners[{results.id, s.part.track, s.part.difficulty}];
        if (!winner || s.points.score > winner->points.score)
            winner = &s;
    }
    bool changed = false;
    for (auto &[key, winner] : winners)
    {
        HighScore next{winner->points.score, seconds};
        auto [it, first] = scores_.try_emplace(key, next);
        if (first || next.score > it->second.score)
        {
            winner->record = first ? Record::first : Record::improved;
            if (!first)
                winner->best = it->second.score;
            it->second = next;
            changed = true;
        }
    }
    for (auto &s : results.singers)
        if (s.heard && s.points.scorable && s.record == Record::none)
            if (auto best = find(results.id, s.part))
            {
                s.record = Record::held;
                s.best = best->score;
            }
    if (changed && fs_)
        save();
}
} // namespace hui::app
