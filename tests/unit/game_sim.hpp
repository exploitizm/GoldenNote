// GoldenNote - Made-up songs and singers, to play party games without a microphone or a video.
// Copyright (C) 2026 GoldenNote contributors
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once
#include "app/game_host.hpp"
#include "app/party_controller.hpp"
#include "karaoke/note_name.hpp"
#include "karaoke/timing.hpp"
#include <atomic>
#include <cmath>
#include <functional>
#include <optional>

namespace hui::app::game
{
struct Tune
{
    int lines = 12, notes = 6;
    int rest = 4;               // beats between lines: 8 beats are a second
    int gap_after = 0, gap = 0; // a break of so many beats after that line
    int golden = 0;             // every nth note
    bool duet = false, tempo = false;
    int length = 4; // beats of a note
};
// At #BPM:120 a beat is an eighth of a second.
inline string chart_text(const string &name, const Tune &t)
{
    string out = "#TITLE:" + name +
                 "\n#ARTIST:Paper Harbor\n#LANGUAGE:English\n#BPM:120\n#GAP:1000\n"
                 "#VIDEO:v=PKfake10000\n#ALLKARAOKE_ID:" +
                 name + "\n";
    if (t.duet)
        out += "#P1:Luna\n#P2:Sol\n";
    for (int part = 0; part < (t.duet ? 2 : 1); ++part)
    {
        if (t.duet)
            out += "P" + std::to_string(part + 1) + "\n";
        int beat = 0, count = 0;
        for (int l = 0; l < t.lines; ++l)
        {
            if (t.tempo && part == 0 && l == t.lines / 2)
                out += "B " + std::to_string(beat) + " 240\n";
            for (int n = 0; n < t.notes; ++n)
            {
                const bool gold = t.golden && ++count % t.golden == 0;
                out += string(gold ? "* " : ": ") + std::to_string(beat) + " " +
                       std::to_string(t.length) + " " + std::to_string((l + n) % 8 + 3 * part) +
                       " la\n";
                beat += t.length;
            }
            out += "- " + std::to_string(beat) + "\n";
            beat += t.rest + (t.gap_after && l + 1 == t.gap_after ? t.gap : 0);
        }
    }
    return out + "E\n";
}

// How a singer takes a moment of the song: semitones beside the note, or nothing for silence.
using Voice = std::function<std::optional<double>(double song_s)>;
inline Voice good()
{
    return [](double) { return 0.; };
}
inline Voice silent()
{
    return [](double) { return std::nullopt; };
}
// Sings the first `share` of every half second right, the rest not at all.
inline Voice partly(double share)
{
    return [share](double t) -> std::optional<double>
    { return t * 2 - std::floor(t * 2) < share ? std::optional(0.) : std::nullopt; };
}

struct Evening
{
    ::karaoke::MemoryFileSystem files;
    std::shared_ptr<const ::karaoke::Library> library;
    party::Controller host;
    std::array<int, 4> delay_ms{280, 280, 280, 280};
    std::array<int, 4> late_ms{0, 0, 0, 0}; // how far behind a microphone's frames come in
    double step = .016;                     // of the picture
    std::function<void(double now, std::array<audio::VoiceState, 4> &mics)> trouble;
    std::function<void(double now)> watch;
    std::int64_t clock = 1000000;
    int mics = 2;

    void song(const string &name, const Tune &tune)
    {
        files.add_file("/songs/" + name + ".txt", chart_text(name, tune));
    }
    void scan()
    {
        std::atomic<bool> stop = false;
        library = std::make_shared<const ::karaoke::Library>(
            std::move(*::karaoke::scan(files, {"/songs"}, {}, nullptr, {}, stop)));
    }
    party::State &state()
    {
        return host.state;
    }
    Session &game()
    {
        return host.state.game;
    }
    Host &games()
    {
        return host.games;
    }
    Host::Read read()
    {
        return [this](const string &id, string &bytes)
        {
            auto *s = library->find(id);
            return s && files.read_file(library->full_path(*s), 1 << 20, bytes);
        };
    }
    vector<Id> people(int n)
    {
        vector<Id> ids;
        if (!state().live)
            state().begin();
        static constexpr const char *names[] = {
            "Alex", "Jamie", "Sam",    "Robin", "Kim",    "Noa", "Charlie", "Toni",
            "Luca", "Mika",  "Andrea", "Jo",    "Sascha", "Eli", "Remy",    "Quinn"};
        for (int i = 0; i < n; ++i)
            ids.push_back(state().create(names[i % 16], true));
        return ids;
    }
    bool begin(Mode mode, const vector<Id> &ids, const Rules &rules = {}, std::uint64_t seed = 7)
    {
        auto &d = games().draft;
        d.mode = mode;
        d.rule() = rules;
        d.ids = ids;
        d.team = split_teams(ids, {});
        return games().begin(state(), mics, seed);
    }
    vector<int> slots() const
    {
        vector<int> out;
        for (int i = 0; i < mics; ++i)
            out.push_back(i);
        return out;
    }
    bool pick(const string &id)
    {
        return games().choose(state(), *library, id, read()).empty();
    }
    // Sings the act that is on from its introduction to its end; false when it broke off.
    // `until` stops the song there, as closing the game would.
    bool sing(const std::function<Voice(Id)> &voices, double until = 1e9, int restart_at = 0)
    {
        auto &g = game();
        g.deal(slots());
        if (!games().perform(state()))
            return false;
        string bytes;
        if (!read()(g.round()->song, bytes))
            return false;
        auto chart = ::karaoke::parse_chart(bytes);
        if (!games().referee_for(state(), chart).empty())
            return false;
        SingSession song(chart, games().parts(g), 280000);
        g.go(Stage::playing);
        auto who = games().referee->cast();
        std::array<vector<Voice>, 4> at_slot;
        std::array<audio::VoiceState, 4> mic;
        mic.fill(audio::VoiceState::connected);
        double media = song.seek_s();
        const double start = media;
        std::array<std::int64_t, 4> sent;
        sent.fill(clock);
        bool restarted = !restart_at;
        while (!song.finished)
        {
            clock += std::int64_t(step * 1e6);
            if (!song.draining)
                media += step;
            if (media > until)
                return false;
            if (!restarted && media > start + restart_at)
            {
                restarted = true;
                media = start;
                song.restart();
                games().referee->restart();
            }
            if (trouble)
                trouble(song.position, mic);
            std::array<vector<audio::VoiceFrame>, 4> frames;
            std::array<VoiceBatch, 4> batches;
            for (std::size_t i = 0; i < 4; ++i)
            {
                batches[i].state = mic[i];
                batches[i].delay_ms = delay_ms[i];
                batches[i].source = int(i); // a phone's notes may come later than a cable's
                if (!song.parts[i].on)
                    continue;
                for (; sent[i] + 5000 <= clock - late_ms[i] * 1000; sent[i] += 5000)
                {
                    const std::int64_t at = sent[i] + 5000;
                    if (mic[i] != audio::VoiceState::connected)
                        continue;
                    // What the singer hears at that moment.
                    const double t =
                        song.position + step - double(clock - at) * 1e-6 - delay_ms[i] * .001;
                    const int c = games().referee->singer_of(int(i), t);
                    const auto off =
                        c >= 0 ? voices(who[std::size_t(c)].id)(t) : std::optional<double>{};
                    audio::VoiceFrame f;
                    f.time_us = at;
                    f.rms_db = off ? -18.f : -70.f;
                    auto *note = off ? note_near(song.singers[i].scorer->song(), t) : nullptr;
                    if (note)
                    {
                        f.voiced = true;
                        f.confidence = .95f;
                        f.hz = float(440 * std::pow(2., (note->target_midi + *off - 69) / 12));
                    }
                    frames[i].push_back(f);
                }
                batches[i].frames = frames[i];
            }
            song.update(clock, media, true, false, batches);
            if (!song.finished)
                games().judge(song, batches);
            if (watch)
                watch(song.position);
            if (song.finished)
                records = games().complete(state(), song, batches, int(song.position));
        }
        return g.stage != Stage::interrupted;
    }
    // All acts of the round.
    bool round(const std::function<Voice(Id)> &voices)
    {
        while (game().stage == Stage::intro)
            if (!sing(voices))
                return false;
        return game().stage == Stage::results;
    }
    vector<Performance> records;

  private:
    static const ::karaoke::ScoredNote *note_near(const ::karaoke::PreparedSong &song, double t)
    {
        auto it = std::upper_bound(song.notes.begin(), song.notes.end(), t,
                                   [](double x, auto &n) { return x < n.start_s; });
        return it == song.notes.begin() ? &song.notes.front() : &*std::prev(it);
    }
};
} // namespace hui::app::game
