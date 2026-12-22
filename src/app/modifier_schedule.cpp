// GoldenNote - Deterministic modifier scheduling, lyric masking and Chaos Director.
// Copyright (C) 2026 GoldenNote contributors
// SPDX-License-Identifier: GPL-3.0-or-later

#include "app/modifier_schedule.hpp"

#include <algorithm>
#include <cmath>
#include <cctype>

namespace hui::app::mods
{
namespace
{
namespace k = ::karaoke;

// Deterministic splitmix64 PRNG so every platform generates the exact same schedule.
struct Rng
{
    std::uint64_t state;
    explicit Rng(std::uint64_t s) : state(s ? s : 0x9e3779b97f4a7c15ULL)
    {
    }
    std::uint64_t next()
    {
        std::uint64_t z = (state += 0x9e3779b97f4a7c15ULL);
        z = (z ^ (z >> 30)) * 0xbf58476d1ce4e5b9ULL;
        z = (z ^ (z >> 27)) * 0x94d049bb133111ebULL;
        return z ^ (z >> 31);
    }
    std::size_t range(std::size_t n)
    {
        return n ? std::size_t(next() % n) : 0;
    }
    int range_int(int lo, int hi)
    {
        if (hi <= lo)
            return lo;
        return lo + int(next() % std::uint64_t(hi - lo + 1));
    }
};

struct PhraseSpan
{
    std::size_t line = 0;
    double start_s = 0.0;
    double end_s = 0.0;
    double weight = 0.0;
    std::size_t note_count = 0;
};

std::vector<PhraseSpan> collect_phrases(const k::Chart &chart, std::size_t track)
{
    std::vector<PhraseSpan> out;
    if (track >= chart.tracks.size())
        return out;
    const auto song = k::prepare_song(chart, track, k::Difficulty::Normal);
    out.reserve(song.phrases.size());
    for (std::size_t i = 0; i < song.phrases.size(); ++i)
    {
        PhraseSpan sp;
        sp.line = song.phrases[i].line;
        sp.start_s = 1e18;
        sp.end_s = -1e18;
        out.push_back(sp);
    }
    for (const auto &n : song.notes)
    {
        if (!n.scored || n.phrase >= out.size())
            continue;
        auto &sp = out[n.phrase];
        sp.start_s = std::min(sp.start_s, n.start_s);
        sp.end_s = std::max(sp.end_s, n.end_s);
        sp.weight += n.weight * (n.end_s - n.start_s);
        ++sp.note_count;
    }
    std::erase_if(out,
                  [](const PhraseSpan &p) { return p.note_count == 0 || p.end_s <= p.start_s; });
    return out;
}

bool near_handover(double t, const std::vector<double> &handovers, double margin = 3.0)
{
    for (double h : handovers)
        if (std::abs(t - h) < margin)
            return true;
    return false;
}

bool is_ascii_punct_or_space(unsigned char c)
{
    return c <= 0x20 || std::ispunct(c) != 0;
}

// Decode length of one UTF-8 codepoint starting at s[i].
std::size_t utf8_char_len(std::string_view s, std::size_t i)
{
    const unsigned char c = static_cast<unsigned char>(s[i]);
    if (c < 0x80)
        return 1;
    if ((c & 0xe0) == 0xc0 && i + 1 < s.size())
        return 2;
    if ((c & 0xf0) == 0xe0 && i + 2 < s.size())
        return 3;
    if ((c & 0xf8) == 0xf0 && i + 3 < s.size())
        return 4;
    return 1;
}

// True if a UTF-8 syllable has at least one alphanumeric / non-ASCII letter character.
bool has_word_chars(std::string_view s)
{
    for (std::size_t i = 0; i < s.size();)
    {
        const unsigned char c = static_cast<unsigned char>(s[i]);
        if (c >= 0x80)
            return true; // Treat non-ASCII letters / CJK / accented glyphs as word content.
        if (std::isalnum(c))
            return true;
        ++i;
    }
    return false;
}

// True if a syllable starts a new word (UltraStar puts leading space or non-continuation).
bool starts_word(const k::Note &n, std::size_t idx)
{
    if (idx == 0)
        return true;
    if (!n.text.empty() && n.text.front() == ' ')
        return true;
    if (!n.text.empty() && n.text.front() == '~')
        return false;
    return false;
}

std::uint64_t hash_string(std::string_view s)
{
    std::uint64_t h = 1469598103934665603ULL;
    for (unsigned char c : s)
    {
        h ^= c;
        h *= 1099511628211ULL;
    }
    return h;
}

} // namespace

std::uint64_t derive_seed(const ModifierConfig &cfg, std::string_view song_id,
                          std::uint64_t session_seed)
{
    if (cfg.seed != 0)
        return cfg.seed ^ hash_string(song_id);
    std::uint64_t h = 0x9e3779b97f4a7c15ULL ^ session_seed;
    h ^= hash_string(song_id);
    h ^= cfg.config_hash() * 0xbf58476d1ce4e5b9ULL;
    return h ? h : 1ULL;
}

bool ModifierSchedule::is_active(ModifierId id, double t) const
{
    return active_window(id, t) != nullptr;
}

const ScheduleWindow *ModifierSchedule::active_window(ModifierId id, double t) const
{
    for (const auto &w : windows)
        if (w.id == id && t >= w.start_s && t <= w.end_s)
            return &w;
    return nullptr;
}

const ScheduleWindow *ModifierSchedule::warning_window(double t) const
{
    const ScheduleWindow *best = nullptr;
    for (const auto &w : windows)
    {
        if (t >= w.warn_s && t < w.start_s)
        {
            if (!best || w.start_s < best->start_s)
                best = &w;
        }
    }
    return best;
}

const ScheduleWindow *ModifierSchedule::any_active_window(double t) const
{
    for (const auto &w : windows)
        if (t >= w.start_s && t <= w.end_s)
            return &w;
    return nullptr;
}

bool ModifierSchedule::notes_hidden_at(double t) const
{
    if (config.has(ModifierId::disappearing) && config.disappearing.difficulty == int(Diff::expert))
        return t >= song_start_s - 0.5 && t <= song_end_s + 0.5;
    return active_window(ModifierId::disappearing, t) != nullptr;
}

bool ModifierSchedule::live_trail_visible(double t) const
{
    if (!notes_hidden_at(t))
        return true;
    if (const auto *w = active_window(ModifierId::disappearing, t))
        return w->show_live_trail;
    if (config.has(ModifierId::disappearing))
        return config.disappearing.show_live_trail;
    return true;
}

bool ModifierSchedule::golden_fever_at(double t) const
{
    return active_window(ModifierId::golden_fever, t) != nullptr;
}

bool ModifierSchedule::blind_active_at(double t) const
{
    if (config.has(ModifierId::blind))
        return true;
    return active_window(ModifierId::blind, t) != nullptr;
}

bool ModifierSchedule::memory_active_at(double t) const
{
    if (config.has(ModifierId::memory_lane))
        return true;
    return active_window(ModifierId::memory_lane, t) != nullptr;
}

bool ModifierSchedule::note_text_hidden(std::size_t track, std::size_t line, std::size_t note_idx,
                                        double t) const
{
    if (track >= lyric_masks.size() || line >= lyric_masks[track].size())
        return false;
    const auto &m = lyric_masks[track][line];

    // During Chaos Mode dynamic blind window, hide whole line when active.
    if (const auto *bw = active_window(ModifierId::blind, t); bw && !config.has(ModifierId::blind))
    {
        if (bw->intensity >= 2)
            return true;
        // Mild/Party dynamic blind hides alternating notes deterministically.
        return (note_idx % 2) == 1 || m.hide_line;
    }

    if (m.hide_start_s >= 0.0 && m.hide_end_s > m.hide_start_s)
    {
        if (t >= m.hide_start_s && t <= m.hide_end_s)
        {
            if (m.keep_first_word && note_idx < m.first_word_end)
                return false;
            return true;
        }
        return false;
    }

    if (m.hide_line)
        return true;
    if (note_idx < m.hide_note.size())
        return m.hide_note[note_idx];
    return false;
}

bool ModifierSchedule::next_line_hidden(std::size_t track, std::size_t line, double t) const
{
    if (track >= lyric_masks.size() || line >= lyric_masks[track].size())
        return false;
    if (memory_active_at(t))
        return true;
    const auto &m = lyric_masks[track][line];
    if (m.hide_next_preview)
        return true;
    if (line + 1 < lyric_masks[track].size() && lyric_masks[track][line + 1].hide_line)
        return true;
    if (m.hide_start_s >= 0.0 && t >= m.preview_end_s && t <= m.hide_end_s)
        return true;
    if (const auto *bw = active_window(ModifierId::blind, t);
        bw && !config.has(ModifierId::blind) && bw->intensity >= 2)
        return true;
    return false;
}

bool ModifierSchedule::line_in_memory_preview(std::size_t track, std::size_t line, double t) const
{
    if (track >= lyric_masks.size() || line >= lyric_masks[track].size())
        return false;
    const auto &m = lyric_masks[track][line];
    return m.preview_start_s >= 0.0 && t >= m.preview_start_s && t < m.preview_end_s;
}

double ModifierSchedule::memory_preview_progress(std::size_t track, std::size_t line,
                                                 double t) const
{
    if (!line_in_memory_preview(track, line, t))
        return 0.0;
    const auto &m = lyric_masks[track][line];
    const double span = std::max(0.05, m.preview_end_s - m.preview_start_s);
    return std::clamp((m.preview_end_s - t) / span, 0.0, 1.0);
}

string ModifierSchedule::mask_syllable(std::string_view utf8)
{
    string out;
    out.reserve(utf8.size());
    for (std::size_t i = 0; i < utf8.size();)
    {
        const std::size_t len = utf8_char_len(utf8, i);
        const unsigned char c = static_cast<unsigned char>(utf8[i]);
        if (len == 1 && is_ascii_punct_or_space(c))
        {
            out.push_back(char(c));
        }
        else if (c == 0xcc || c == 0xcd) // Combining diacritical marks: attach cleanly or skip
        {
            // Skip standalone combining marks when masking base characters.
        }
        else
        {
            out.push_back('_');
        }
        i += len;
    }
    return out;
}

string ModifierSchedule::display_syllable(std::size_t track, std::size_t line, std::size_t note_idx,
                                          std::string_view original, double t) const
{
    if (!note_text_hidden(track, line, note_idx, t) || !has_word_chars(original))
        return string(original);
    return mask_syllable(original);
}

ModifierSchedule build_schedule(const ModifierConfig &cfg, const k::Chart &chart,
                                std::uint64_t seed, const std::vector<double> &handover_times)
{
    ModifierSchedule sched;
    sched.config = cfg;
    sched.config.sanitize();
    sched.seed = seed ? seed : 1ULL;
    sched.built = true;

    if (!sched.config.any() || chart.tracks.empty())
        return sched;

    Rng rng(sched.seed);

    // Collect primary phrases for scheduling windows.
    const auto primary = collect_phrases(chart, 0);
    if (!primary.empty())
    {
        sched.song_start_s = primary.front().start_s;
        sched.song_end_s = primary.back().end_s;
    }

    // --- Blind Karaoke masks (all tracks) ---
    if (sched.config.has(ModifierId::blind))
    {
        const int diff = sched.config.blind.difficulty;
        for (std::size_t t = 0; t < std::min<std::size_t>(chart.tracks.size(), 9); ++t)
        {
            const auto &lines = chart.tracks[t].lines;
            sched.lyric_masks[t].resize(lines.size());
            for (std::size_t li = 0; li < lines.size(); ++li)
            {
                auto &m = sched.lyric_masks[t][li];
                const auto &notes = lines[li].notes;
                m.hide_note.assign(notes.size(), false);
                if (notes.empty())
                    continue;

                if (diff == int(Diff::expert))
                {
                    m.hide_line = true;
                    m.hide_next_preview = true;
                }
                else if (diff == int(Diff::hard))
                {
                    // Alternate visible and hidden complete lines deterministically.
                    const bool hide = (li % 2 == 1) || (rng.range(4) == 0 && li > 0);
                    m.hide_line = hide;
                    m.hide_next_preview = hide;
                }
                else if (diff == int(Diff::normal))
                {
                    // Hide phrases (2-4 consecutive syllables) while keeping context.
                    std::size_t idx = 0;
                    while (idx < notes.size())
                    {
                        if (has_word_chars(notes[idx].text) && rng.range(100) < 42)
                        {
                            const std::size_t span = std::min<std::size_t>(
                                notes.size() - idx, std::size_t(rng.range_int(2, 4)));
                            for (std::size_t s = 0; s < span; ++s)
                                if (has_word_chars(notes[idx + s].text))
                                    m.hide_note[idx + s] = true;
                            idx += span + 1;
                        }
                        else
                        {
                            ++idx;
                        }
                    }
                    // Ensure at least one word stays visible for context when line has >= 3 notes.
                    if (notes.size() >= 3 && std::all_of(m.hide_note.begin(), m.hide_note.end(),
                                                         [](bool b) { return b; }))
                        m.hide_note[0] = false;
                }
                else // Easy: missing occasional words
                {
                    std::size_t idx = 0;
                    while (idx < notes.size())
                    {
                        if (starts_word(notes[idx], idx) && has_word_chars(notes[idx].text) &&
                            rng.range(100) < 28)
                        {
                            // Hide the whole word up to next word boundary.
                            m.hide_note[idx] = true;
                            std::size_t j = idx + 1;
                            while (j < notes.size() && !starts_word(notes[j], j))
                            {
                                if (has_word_chars(notes[j].text))
                                    m.hide_note[j] = true;
                                ++j;
                            }
                            idx = j;
                        }
                        else
                        {
                            ++idx;
                        }
                    }
                }
            }
        }
    }

    // --- Memory Lane masks (all tracks) ---
    if (sched.config.has(ModifierId::memory_lane))
    {
        const int diff = sched.config.memory_lane.difficulty;
        const double min_preview = std::max(1.5, sched.config.memory_lane.min_preview_ds * 0.1);
        const double preview_len = diff == int(Diff::easy)     ? std::max(min_preview, 4.5)
                                   : diff == int(Diff::normal) ? std::max(min_preview, 3.0)
                                   : diff == int(Diff::hard)   ? std::max(min_preview, 2.2)
                                                               : std::max(min_preview, 2.0);
        for (std::size_t t = 0; t < std::min<std::size_t>(chart.tracks.size(), 9); ++t)
        {
            const auto &lines = chart.tracks[t].lines;
            sched.lyric_masks[t].resize(lines.size());
            const auto track_phrases = collect_phrases(chart, t);
            double prev_end = -10.0;
            for (std::size_t pi = 0; pi < track_phrases.size(); ++pi)
            {
                const auto &ph = track_phrases[pi];
                if (ph.line >= sched.lyric_masks[t].size())
                    continue;
                // Enforce practical reading gap so we never demand memorizing unseen text.
                const double avail = ph.start_s - prev_end;
                if (avail < min_preview * 0.6 && diff < int(Diff::hard))
                {
                    prev_end = ph.end_s;
                    continue;
                }
                auto &m = sched.lyric_masks[t][ph.line];
                m.preview_end_s = ph.start_s;
                m.preview_start_s = std::max(0.0, ph.start_s - preview_len);
                m.hide_start_s = ph.start_s;
                m.hide_end_s = ph.end_s;
                m.hide_next_preview = true;
                m.keep_first_word = (diff == int(Diff::easy));
                m.first_word_end = 1;
                if (ph.line < lines.size() && !lines[ph.line].notes.empty())
                {
                    const auto &lnotes = lines[ph.line].notes;
                    std::size_t end = 1;
                    while (end < lnotes.size() && !starts_word(lnotes[end], end))
                        ++end;
                    m.first_word_end = end;
                }
                prev_end = ph.end_s;
            }
        }
    }

    // --- Disappearing Notes windows ---
    if (sched.config.has(ModifierId::disappearing) && !primary.empty())
    {
        const auto &ds = sched.config.disappearing;
        const double dur = double(ds.duration_s);
        const double warn = double(ds.warning_s);
        const double gap = ds.frequency == 0 ? 22.0 : ds.frequency == 1 ? 14.0 : 8.0;
        if (ds.difficulty == int(Diff::expert))
        {
            ScheduleWindow w;
            w.id = ModifierId::disappearing;
            w.warn_s = std::max(0.0, sched.song_start_s - warn);
            w.start_s = sched.song_start_s;
            w.end_s = sched.song_end_s;
            w.intensity = 3;
            w.show_live_trail = ds.show_live_trail;
            sched.windows.push_back(w);
        }
        else
        {
            double cursor = sched.song_start_s + (ds.difficulty == int(Diff::easy) ? 10.0 : 6.0);
            while (cursor + 4.0 < sched.song_end_s)
            {
                // Snap to next phrase start when possible.
                auto it =
                    std::lower_bound(primary.begin(), primary.end(), cursor,
                                     [](const PhraseSpan &p, double t) { return p.start_s < t; });
                if (it == primary.end())
                    break;
                const double start = it->start_s;
                const double end = std::min(sched.song_end_s, start + dur);
                if (end - start >= 3.0 && !near_handover(start, handover_times, warn + 1.0))
                {
                    ScheduleWindow w;
                    w.id = ModifierId::disappearing;
                    w.warn_s = std::max(0.0, start - warn);
                    w.start_s = start;
                    w.end_s = end;
                    w.intensity = std::uint8_t(ds.difficulty);
                    w.show_live_trail = ds.show_live_trail;
                    sched.windows.push_back(w);
                    cursor = end + gap;
                }
                else
                {
                    cursor = it->end_s + 2.0;
                }
            }
        }
    }

    // --- Golden Fever windows ---
    if (sched.config.has(ModifierId::golden_fever) && !primary.empty())
    {
        const auto &gf = sched.config.golden_fever;
        const int want = std::max(1, gf.periods);
        const double dur = double(gf.duration_s);
        const double warn = double(gf.warning_s);
        const double total = std::max(1.0, sched.song_end_s - sched.song_start_s);
        // Avoid long intros/outros by sampling evenly inside [12%, 88%] of vocal span.
        const double step = total * 0.76 / double(want);
        double last_end = -100.0;
        for (int i = 0; i < want; ++i)
        {
            const double target = sched.song_start_s + total * 0.12 + step * double(i);
            auto it = std::lower_bound(primary.begin(), primary.end(), target,
                                       [](const PhraseSpan &p, double t) { return p.start_s < t; });
            if (it == primary.end())
                break;
            if (it->start_s < last_end + 4.0)
                continue;
            const double start = it->start_s;
            const double end = std::min(sched.song_end_s, start + dur);
            if (end - start < 4.0)
                continue;
            ScheduleWindow w;
            w.id = ModifierId::golden_fever;
            w.warn_s = std::max(0.0, start - warn);
            w.start_s = start;
            w.end_s = end;
            w.intensity = 2;
            sched.windows.push_back(w);
            last_end = end;
        }
    }

    // --- Chaos Director ---
    if (sched.config.has(ModifierId::chaos) && !primary.empty())
    {
        const int intensity = sched.config.chaos.intensity;
        const double warn = intensity == int(ChaosIntensity::mild)    ? 4.0
                            : intensity == int(ChaosIntensity::party) ? 3.0
                                                                      : 2.0;
        const double cooldown = intensity == int(ChaosIntensity::mild)    ? 18.0
                                : intensity == int(ChaosIntensity::party) ? 10.0
                                                                          : 6.0;
        const double base_dur = intensity == int(ChaosIntensity::mild)    ? 14.0
                                : intensity == int(ChaosIntensity::party) ? 15.0
                                                                          : 16.0;
        const std::vector<ModifierId> pool =
            intensity == int(ChaosIntensity::mild)
                ? std::vector<ModifierId>{ModifierId::blind, ModifierId::disappearing,
                                          ModifierId::golden_fever}
                : std::vector<ModifierId>{ModifierId::blind, ModifierId::disappearing,
                                          ModifierId::combo_rush, ModifierId::golden_fever,
                                          ModifierId::perfect};

        ModifierId prev_id = ModifierId::chaos;
        double cursor =
            sched.song_start_s + (intensity == int(ChaosIntensity::extreme) ? 6.0 : 12.0);
        const double reserve_final =
            sched.config.chaos.final_challenge && (sched.song_end_s - sched.song_start_s) > 45.0
                ? 22.0
                : 0.0;

        while (cursor + 8.0 < sched.song_end_s - reserve_final)
        {
            auto it = std::lower_bound(primary.begin(), primary.end(), cursor,
                                       [](const PhraseSpan &p, double t) { return p.start_s < t; });
            if (it == primary.end())
                break;
            if (near_handover(it->start_s, handover_times, warn + 1.5))
            {
                cursor = it->end_s + 2.0;
                continue;
            }
            // Pick a modifier different from the previous one when possible.
            ModifierId pick = pool[rng.range(pool.size())];
            if (pick == prev_id && pool.size() > 1)
                pick = pool[(rng.range(pool.size() - 1) + 1) % pool.size()];

            const double start = it->start_s;
            const double end = std::min(sched.song_end_s - reserve_final, start + base_dur);
            if (end - start >= 5.0)
            {
                ScheduleWindow w;
                w.id = pick;
                w.warn_s = std::max(0.0, start - warn);
                w.start_s = start;
                w.end_s = end;
                w.intensity = std::uint8_t(intensity + 1);
                w.show_live_trail = (intensity < int(ChaosIntensity::extreme));
                sched.windows.push_back(w);
                prev_id = pick;

                // Party/Extreme may occasionally pair a compatible scoring + visual modifier.
                if (intensity >= int(ChaosIntensity::party) &&
                    rng.range(100) < (intensity == 2 ? 45 : 22))
                {
                    ModifierId partner =
                        (pick == ModifierId::blind || pick == ModifierId::disappearing)
                            ? ModifierId::golden_fever
                            : ModifierId::blind;
                    if (check_pair(pick, partner, sched.config).ok)
                    {
                        ScheduleWindow pw = w;
                        pw.id = partner;
                        pw.start_s = std::min(end - 3.0, start + 3.0);
                        pw.warn_s = std::max(0.0, pw.start_s - warn);
                        if (pw.end_s - pw.start_s >= 4.0)
                            sched.windows.push_back(pw);
                    }
                }
                cursor = end + cooldown;
            }
            else
            {
                cursor = it->end_s + 3.0;
            }
        }

        // Distinctive final challenge near the climax.
        if (reserve_final > 0.0)
        {
            const double target = sched.song_end_s - reserve_final;
            auto it = std::lower_bound(primary.begin(), primary.end(), target,
                                       [](const PhraseSpan &p, double t) { return p.start_s < t; });
            if (it != primary.end() && sched.song_end_s - it->start_s >= 6.0)
            {
                ScheduleWindow fw;
                fw.id = ModifierId::golden_fever;
                fw.warn_s = std::max(0.0, it->start_s - warn);
                fw.start_s = it->start_s;
                fw.end_s = sched.song_end_s;
                fw.intensity = 3;
                fw.is_final = true;
                sched.windows.push_back(fw);
            }
        }
    }

    std::sort(sched.windows.begin(), sched.windows.end(),
              [](const ScheduleWindow &a, const ScheduleWindow &b)
              { return a.start_s < b.start_s; });
    return sched;
}

std::vector<MysteryClue> build_mystery_clues(const k::SongInfo &info)
{
    std::vector<MysteryClue> clues;
    if (!info.languages.empty() && !info.languages.front().empty())
        clues.push_back({"Language", info.languages.front()});
    if (info.year.has_value() && *info.year >= 1900 && *info.year <= 2100)
    {
        const int decade = (*info.year / 10) * 10;
        clues.push_back({"Decade", std::to_string(decade) + "s"});
    }
    if (!info.genre.empty())
        clues.push_back({"Genre", info.genre});
    if (info.duration_s > 0.0)
    {
        const int mins = int(info.duration_s / 60.0);
        if (mins < 2)
            clues.push_back({"Duration", "Under 2 minutes"});
        else if (mins < 3)
            clues.push_back({"Duration", "2–3 minutes"});
        else if (mins < 4)
            clues.push_back({"Duration", "3–4 minutes"});
        else if (mins < 5)
            clues.push_back({"Duration", "4–5 minutes"});
        else
            clues.push_back({"Duration", "Over 5 minutes"});
    }
    if (!info.artist.empty())
    {
        const std::size_t len = utf8_char_len(info.artist, 0);
        clues.push_back({"Artist", info.artist.substr(0, len) + "..."});
    }
    if (!info.title.empty())
    {
        int words = 0;
        bool in_word = false;
        for (unsigned char c : info.title)
        {
            if (c <= ' ')
                in_word = false;
            else if (!in_word)
            {
                in_word = true;
                ++words;
            }
        }
        if (words > 0)
            clues.push_back({"Title words", std::to_string(words)});
    }
    if (info.duet)
        clues.push_back({"Format", "Duet"});
    return clues;
}

const k::SongInfo *pick_mystery_song(const k::Library &library, const k::Favourites &favourites,
                                     const MysterySettings &settings, std::uint64_t seed,
                                     const std::vector<std::string> &exclude_ids,
                                     const std::vector<std::string> &party_queue_ids)
{
    const auto &songs = library.songs();
    if (songs.empty())
        return nullptr;

    auto is_excluded = [&](const std::string &id)
    { return std::find(exclude_ids.begin(), exclude_ids.end(), id) != exclude_ids.end(); };
    auto in_queue = [&](const std::string &id) {
        return std::find(party_queue_ids.begin(), party_queue_ids.end(), id) !=
               party_queue_ids.end();
    };
    auto base_ok = [](const k::SongInfo &s)
    { return !s.id.empty() && !s.video_id.empty() && s.note_count >= 4; };

    auto pool_matches = [&](const k::SongInfo &s) -> bool
    {
        if (!base_ok(s))
            return false;
        switch (MysteryPool(std::clamp(settings.pool, 0, 9)))
        {
        case MysteryPool::all:
        case MysteryPool::filtered:
        case MysteryPool::never_played:
            return true;
        case MysteryPool::favourites:
            return favourites.count(s.id) != 0;
        case MysteryPool::language:
            return !s.languages.empty();
        case MysteryPool::decade:
            return s.year.has_value();
        case MysteryPool::genre:
            return !s.genre.empty();
        case MysteryPool::duration:
            return s.duration_s >= 60.0;
        case MysteryPool::duets:
            return s.duet;
        case MysteryPool::party_queue:
            return in_queue(s.id);
        }
        return true;
    };

    std::vector<const k::SongInfo *> primary, fallback, any_base;
    for (const auto &s : songs)
    {
        if (!base_ok(s))
            continue;
        const bool excl = is_excluded(s.id);
        if (!excl)
            any_base.push_back(&s);
        if (pool_matches(s))
        {
            if (!excl)
                primary.push_back(&s);
            else
                fallback.push_back(&s);
        }
    }

    const auto &chosen = !primary.empty() ? primary : !any_base.empty() ? any_base : fallback;
    if (chosen.empty())
    {
        // Last resort: any song with an id (even if metadata is minimal).
        std::vector<const k::SongInfo *> last;
        for (const auto &s : songs)
            if (!s.id.empty() && !is_excluded(s.id))
                last.push_back(&s);
        if (last.empty())
            return &songs.front();
        Rng rng(seed ? seed : 0x517cc1b727220a95ULL);
        return last[rng.range(last.size())];
    }
    Rng rng(seed ? seed : 0x517cc1b727220a95ULL);
    return chosen[rng.range(chosen.size())];
}

} // namespace hui::app::mods
