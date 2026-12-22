// GoldenNote - Party games: cuts a song into turns and judges what the singers earn.
// Copyright (C) 2026 GoldenNote contributors
// SPDX-License-Identifier: GPL-3.0-or-later
#include "app/game_referee.hpp"
#include "karaoke/timing.hpp"
#include <algorithm>
#include <cmath>
#include <limits>
#include <numeric>
namespace hui::app::game
{
namespace k = ::karaoke;
namespace
{
constexpr double kBreak = 8; // a gap the game already calls an instrumental break
constexpr std::size_t kLeastNotes = 3;
constexpr double kLeastWeight = .9; // weighted seconds that count in one turn
// Shares below this are what a random pitch or a noisy room hits by chance. They count as a
// miss for everybody, so noise on one microphone is no advantage.
constexpr double kNoise = .2;
// Points the lead must be clear by before it counts as changed.
constexpr int kLead = 40;
// An advantage of a quarter of the whole song pins the meter.
constexpr float kPinned = 2500;

std::int64_t worth(const k::ScoredNote &n)
{
    return std::int64_t(std::llround(n.weight * (n.end_s - n.start_s) * 1e6));
}
bool is_golden(k::NoteType t)
{
    return t == k::NoteType::Golden || t == k::NoteType::RapGolden;
}
} // namespace

vector<Phrase> phrases(const k::Chart &chart, std::size_t track, const k::PreparedSong &song)
{
    vector<Phrase> lines(song.phrases.size());
    for (auto &l : lines)
        l.from = std::numeric_limits<double>::max();
    for (auto &n : song.notes)
        if (n.scored)
        {
            auto &l = lines[n.phrase];
            l.from = std::min(l.from, n.start_s);
            l.to = std::max(l.to, n.end_s);
            l.weight += n.weight * (n.end_s - n.start_s);
            ++l.notes;
        }
    for (std::size_t i = 0; i < lines.size(); ++i)
    {
        // '~' carries the syllable before it on, also over the end of a line.
        auto &notes = chart.tracks[track].lines[song.phrases[i].line].notes;
        lines[i].joined = !notes.empty() && notes.front().text.starts_with('~');
        // Lines that overlap or are out of order can't change hands between them.
        if (i)
            lines[i].joined |= lines[i].from < lines[i - 1].to - 1e-6;
    }
    return lines;
}
std::size_t lead_track(const k::Chart &chart)
{
    std::size_t best = 0;
    double most = -1;
    for (std::size_t t = 0; t < std::min<std::size_t>(chart.tracks.size(), 9); ++t)
    {
        const double weight = k::prepare_song(chart, t, k::Difficulty::Normal).total_weight_time;
        if (weight > most + 1e-9)
        {
            most = weight;
            best = t;
        }
    }
    return best;
}

SectionRules section_rules(const Rules &r)
{
    return {double(r.section_s), r.style == 1, r.grace_ms * .001};
}

vector<Section> cut(const vector<Phrase> &lines, int turns, const SectionRules &rules)
{
    const std::size_t n = lines.size();
    if (turns < 1 || n < std::size_t(turns))
        return {};
    vector<double> weight(n + 1);
    vector<std::size_t> notes(n + 1);
    for (std::size_t i = 0; i < n; ++i)
    {
        weight[i + 1] = weight[i] + lines[i].weight;
        notes[i + 1] = notes[i] + lines[i].notes;
    }
    const double fair = weight[n] / turns;
    if (fair <= 0)
        return {};
    // Passing a microphone takes time, and a turn shorter than this is no turn.
    const double least = rules.chaos ? 2.5 : std::min(5., rules.length * .5);
    const double never = 1e18;
    vector<double> cost(n + 1, never), next;
    vector<vector<std::size_t>> from(std::size_t(turns), vector<std::size_t>(n + 1, 0));
    cost[0] = 0;
    for (int k = 0; k < turns; ++k)
    {
        next.assign(n + 1, never);
        for (std::size_t a = 0; a < n; ++a)
        {
            if (cost[a] >= never || (a && lines[a].joined))
                continue;
            const double gap = a ? lines[a].from - lines[a - 1].to : kBreak;
            // A change in a breath is hard to follow; one in a break costs nothing.
            const double handover = gap >= 2 ? 0 : .12 * (2 - std::max(0., gap));
            double inside = 0;
            for (std::size_t b = a + 1; b <= n; ++b)
            {
                if (b - a > 1 && lines[b - 1].from - lines[b - 2].to >= kBreak)
                    inside += .35; // a break that could have been a change
                const double w = weight[b] - weight[a];
                if (w > fair * 4 && b - a > 1)
                    break;
                if (lines[b - 1].to - lines[a].from < least || notes[b] - notes[a] < kLeastNotes ||
                    w < kLeastWeight)
                    continue;
                const double off = (w - fair) / fair;
                double c = cost[a] + off * off + handover + inside;
                if (rules.chaos && b - a > 5)
                    c += .5 * double(b - a - 5);
                if (c < next[b])
                {
                    next[b] = c;
                    from[std::size_t(k)][b] = a;
                }
            }
        }
        cost.swap(next);
    }
    if (cost[n] >= never)
        return {};
    vector<Section> out(static_cast<std::size_t>(turns));
    for (std::size_t b = n, k = std::size_t(turns); k-- > 0;)
    {
        auto &s = out[k];
        s.last = b;
        s.first = b = from[k][b];
        s.from = lines[s.first].from;
        s.to = lines[s.last - 1].to;
    }
    for (std::size_t i = 0; i < out.size(); ++i)
        out[i].open = i ? std::max(out[i].from, out[i - 1].to + rules.grace) : out[i].from;
    return out;
}

namespace
{
// Every turn must still have something to score after its grace.
bool fair_turns(const vector<Phrase> &lines, const vector<Section> &parts)
{
    if (parts.empty())
        return false;
    double low = 1e18, high = 0;
    for (auto &s : parts)
    {
        double w = 0;
        for (std::size_t i = s.first; i < s.last; ++i)
        {
            auto &l = lines[i];
            const double span = std::max(1e-6, l.to - l.from);
            w += l.weight * std::clamp((l.to - std::max(l.from, s.open)) / span, 0., 1.);
        }
        low = std::min(low, w);
        high = std::max(high, w);
    }
    return low >= kLeastWeight * .6 && high <= low * 6;
}
} // namespace

vector<Section> turns_for(const vector<Phrase> &lines, int singers, const SectionRules &rules)
{
    if (lines.empty() || singers < 1)
        return {};
    double sung = 0;
    for (auto &l : lines)
        sung += l.to - l.from;
    const double wish = rules.chaos ? double(lines.size()) / 3 : sung / std::max(4., rules.length);
    int rounds = std::clamp(int(std::lround(wish / singers)), 1, std::max(1, 64 / singers));
    for (; rounds > 0; --rounds)
    {
        auto parts = cut(lines, rounds * singers, rules);
        if (fair_turns(lines, parts))
            return parts;
    }
    return {};
}
int room_for(const vector<Phrase> &lines, int most, const SectionRules &rules)
{
    for (int n = std::min(most, int(lines.size())); n > 1; --n)
        if (fair_turns(lines, cut(lines, n, rules)))
            return n;
    return lines.empty() ? 0 : 1;
}

vector<int> turn_order(const vector<Cast> &cast, std::size_t sections, bool random, Session &dice)
{
    vector<int> out;
    const int n = int(cast.size());
    if (!n)
        return out;
    vector<int> sides[2];
    for (int i = 0; i < n; ++i)
        sides[cast[std::size_t(i)].side & 1].push_back(i);
    if (!sides[0].empty() && !sides[1].empty())
    {
        for (std::size_t i = 0; i < sections; ++i)
        {
            auto &team = sides[i % 2];
            out.push_back(team[(i / 2) % team.size()]);
        }
        return out;
    }
    vector<int> bag(static_cast<std::size_t>(n));
    std::iota(bag.begin(), bag.end(), 0);
    while (out.size() < sections)
    {
        if (random)
        {
            dice.shuffle(bag);
            if (!out.empty() && n > 1 && bag.front() == out.back())
                std::swap(bag.front(), bag[1 + dice.random(std::uint32_t(n - 1))]);
        }
        for (int i : bag)
            if (out.size() < sections)
                out.push_back(i);
    }
    return out;
}

Suit suits(const k::Chart &chart, const Session &game)
{
    Suit s;
    auto *r = game.round();
    if (chart.has_fatal() || chart.tracks.empty() || !r)
    {
        s.problem = "This song file can't be read";
        return s;
    }
    if (chart.youtube_id.empty())
    {
        s.problem = "This song has no video";
        return s;
    }
    s.track = lead_track(chart);
    const auto song = k::prepare_song(chart, s.track, k::Difficulty(r->level));
    const auto least = double(kLeastSong) * 1e-6;
    if (!song.scorable || song.total_weight_time < least)
    {
        s.problem = "This song has too few notes to score";
        return s;
    }
    if (r->kind == Challenge::duet && chart.is_duet())
        for (std::size_t t : {0u, 1u})
            if (k::prepare_song(chart, t, k::Difficulty(r->level)).total_weight_time < least)
            {
                s.problem = "One part of this duet has too few notes";
                return s;
            }
    if (!r->relay)
        return s;
    const auto lines = phrases(chart, s.track, song);
    // Teams alternate, so a side of five needs ten turns, whatever the other side has.
    int want = int(r->cast.size());
    if (game.mode == Mode::battle)
    {
        int sides[2] = {0, 0};
        for (auto &m : game.members)
            if (m.in())
                ++sides[m.team];
        want = 2 * std::max(sides[0], sides[1]);
    }
    else if (game.mode == Mode::pass || game.mode == Mode::relay)
        want = game.in();
    auto sr = section_rules(game.rules);
    if (game.mode == Mode::relay && game.rules.format == 1)
        sr.chaos = true; // Rapid Relay switches every few lyric lines.
    s.fits = room_for(lines, std::max(2, want), sr);
    if (s.fits < game.least_turns())
        s.problem = game.mode == Mode::last
                        ? "This song has room for " + std::to_string(s.fits) + " of " +
                              std::to_string(want) + " singers. Choose a longer one"
                        : "This song is too short to pass the microphone on";
    return s;
}

Referee::Referee(Session &game, const k::Chart &chart)
{
    auto *r = game.round();
    const int now = r ? r->act_index() : -1;
    if (now < 0)
    {
        problem_ = "This round is already over";
        return;
    }
    auto &act = r->acts[std::size_t(now)];
    act_ = act.id;
    relay_ = act.relay;
    const bool parts =
        (r->kind == Challenge::duet || (r->kind == Challenge::harmony && game.rules.format == 1)) &&
        r->duet && chart.is_duet() && !relay_;
    const auto lead = lead_track(chart);
    for (auto &c : r->cast)
        if (c.act == now && !c.done)
        {
            c.track = parts ? std::min(c.track, 1) : int(lead);
            cast_.push_back(c);
        }
    bool side[2] = {};
    for (auto &c : cast_)
        side[c.side & 1] = true;
    sided_ = side[0] && side[1];
    warning_ = game.rules.warning_s;
    hidden_ = game.rules.style == 2 && game.mode == Mode::pass;
    voices_.resize(cast_.size());
    start_ = std::numeric_limits<double>::max();
    end_ = 0;
    for (auto &c : cast_)
    {
        auto &list = notes_[std::size_t(c.track)];
        if (!list.empty())
            continue;
        const auto song = k::prepare_song(chart, std::size_t(c.track), k::Difficulty(r->level));
        for (std::size_t i = 0; i < song.notes.size(); ++i)
            if (song.notes[i].scored)
            {
                auto &n = song.notes[i];
                list.push_back({i, n.start_s, n.end_s, worth(n), is_golden(n.type), false, -1});
                start_ = std::min(start_, n.start_s);
                end_ = std::max(end_, n.end_s);
            }
        if (relay_)
        {
            const auto lines = phrases(chart, std::size_t(c.track), song);
            auto sr = section_rules(game.rules);
            if (game.mode == Mode::relay && game.rules.format == 1)
                sr.chaos = true;
            sections_ = turns_for(lines, int(cast_.size()), sr);
            // A relay alternates sides; each singer of the longer one needs a turn.
            if (sided_)
            {
                int n[2] = {0, 0};
                for (auto &x : cast_)
                    ++n[x.side & 1];
                sections_ = turns_for(lines, 2 * std::max(n[0], n[1]), sr);
            }
            const bool random = (game.mode == Mode::pass || game.mode == Mode::relay) &&
                                (game.rules.shuffle || hidden_);
            const auto order = turn_order(cast_, sections_.size(), random, game);
            for (std::size_t s = 0; s < sections_.size(); ++s)
                sections_[s].cast = order[s];
            std::size_t note = 0;
            owner_.assign(song.notes.size(), -1);
            for (std::size_t i = 0; i < song.notes.size(); ++i)
                if (song.notes[i].scored)
                {
                    for (std::size_t s = 0; s < sections_.size(); ++s)
                        if (song.notes[i].phrase >= sections_[s].first &&
                            song.notes[i].phrase < sections_[s].last)
                        {
                            list[note].section = int(s);
                            owner_[i] = sections_[s].cast;
                        }
                    ++note;
                }
        }
    }
    if (end_ <= start_)
        problem_ = "This song has too few notes to score";
    else if (relay_ && sections_.empty())
        problem_ = "This song is too short for so many singers";
    restart();
}

void Referee::restart()
{
    done_ = false;
    next_.fill(0);
    live_.fill(true);
    gone_.fill(0);
    curve_.fill(0);
    sampled_ = leads_ = 0;
    leader_ = turn_ = -1;
    news_count_ = 0;
    for (auto &v : voices_)
        v = {};
    for (auto &list : notes_)
        for (auto &n : list)
            n.lost = false;
    for (std::size_t c = 0; c < cast_.size(); ++c)
        for (auto &n : notes_[std::size_t(cast_[c].track)])
            if (!relay_ || (n.section >= 0 && sections_[std::size_t(n.section)].cast == int(c) &&
                            n.start >= sections_[std::size_t(n.section)].open - 1e-9))
                voices_[c].whole += n.worth;
}

void Referee::tell(Event event, int cast, int points)
{
    if (news_count_ < news_.size())
        news_[news_count_++] = {event, cast, points};
}

bool Referee::sings(int slot) const
{
    return std::any_of(cast_.begin(), cast_.end(), [slot](auto &c) { return c.slot == slot; });
}
int Referee::section_at(double now) const
{
    for (std::size_t i = 0; i < sections_.size(); ++i)
        if (now < sections_[i].to)
            return int(i);
    return int(sections_.size()) - 1;
}
int Referee::singer_of(int slot, double now) const
{
    if (relay_)
    {
        const int s = section_at(now);
        const int c = s < 0 ? -1 : sections_[std::size_t(s)].cast;
        return c >= 0 && cast_[std::size_t(c)].slot == slot ? c : -1;
    }
    for (std::size_t i = 0; i < cast_.size(); ++i)
        if (cast_[i].slot == slot)
            return int(i);
    return -1;
}
std::optional<Referee::Handover> Referee::handover(double now) const
{
    for (std::size_t i = 0; i < sections_.size(); ++i)
    {
        auto &s = sections_[i];
        if (s.from <= now)
            continue;
        if (s.from - now > warning_)
            return {};
        if (i && sections_[i - 1].cast == s.cast)
            return {};
        const bool same =
            i && cast_[std::size_t(sections_[i - 1].cast)].slot == cast_[std::size_t(s.cast)].slot;
        return Handover{s.cast, s.from - now, same};
    }
    return {};
}

void Referee::close_section(Voice &v)
{
    if (v.section.out <= 0)
        return;
    ++v.sections;
    v.best = std::max(v.best, v.section.points());
    v.section = {};
}

void Referee::judge(std::size_t track, Note &n, const Scorers &scorers)
{
    std::array<double, kMostSingers> share{};
    bool counts = false;
    for (std::size_t i = 0; i < cast_.size(); ++i)
    {
        auto &c = cast_[i];
        if (std::size_t(c.track) != track)
            continue;
        auto &v = voices_[i];
        if (relay_)
        {
            if (n.section < 0 || sections_[std::size_t(n.section)].cast != int(i) ||
                n.start < sections_[std::size_t(n.section)].open - 1e-9)
                continue;
        }
        if (n.lost)
        {
            v.whole -= n.worth;
            continue;
        }
        auto *s = scorers[std::size_t(c.slot)];
        share[i] = s ? s->note_share(n.index) : 0;
        if (share[i] < kNoise)
            share[i] = 0;
        Tally t;
        t.out = n.worth;
        t.got = std::int64_t(std::llround(double(n.worth) * share[i]));
        if (n.golden)
        {
            t.gold_out = t.out;
            t.gold = t.got;
        }
        v.tally.add(t);
        v.section.add(t);
        ++v.notes;
        counts = true;
        if (n.golden && share[i] >= .6)
            tell(Event::golden, int(i), int(t.got * 10000 / std::max<std::int64_t>(1, v.whole)));
    }
    if (counts && sided_)
    {
        const int lead = advantage();
        const int ahead = lead > kLead ? 0 : lead < -kLead ? 1 : leader_;
        if (ahead != leader_)
        {
            if (leader_ >= 0)
            {
                ++leads_;
                tell(Event::lead, ahead, std::abs(lead));
            }
            leader_ = ahead;
        }
    }
}

void Referee::update(const Scorers &scorers, const std::array<double, 4> &heard,
                     const std::array<bool, 4> &live, double now)
{
    news_count_ = 0;
    if (done_ || cast_.empty())
        return;
    for (std::size_t i = 0; i < 4; ++i)
        if (sings(int(i)) && live[i] != live_[i])
        {
            live_[i] = live[i];
            for (std::size_t c = 0; c < cast_.size(); ++c)
                if (cast_[c].slot == int(i))
                {
                    tell(live[i] ? Event::back : Event::lost, int(c));
                    break;
                }
            if (!live[i])
                gone_[i] = heard[i];
        }
    // Whatever was to be sung while a microphone was away counts for nobody on that part: two
    // singers are always compared over the same notes.
    for (std::size_t i = 0; i < 4; ++i)
    {
        if (!sings(int(i)) || live[i])
            continue;
        for (std::size_t c = 0; c < cast_.size(); ++c)
        {
            if (cast_[c].slot != int(i))
                continue;
            for (auto &n : notes_[std::size_t(cast_[c].track)])
            {
                if (n.start >= now)
                    break;
                if (n.end <= gone_[i] || n.lost)
                    continue;
                if (relay_ && (n.section < 0 || sections_[std::size_t(n.section)].cast != int(c)))
                    continue;
                n.lost = true;
            }
            voices_[c].disturbed = true;
        }
    }
    double settled = std::numeric_limits<double>::max();
    for (auto &c : cast_)
        settled = std::min(settled, heard[std::size_t(c.slot)]);
    for (std::size_t t = 0; t < notes_.size(); ++t)
        while (next_[t] < notes_[t].size() && notes_[t][next_[t]].end <= settled)
            judge(t, notes_[t][next_[t]++], scorers);
    if (relay_)
    {
        const int turn = section_at(settled);
        if (turn != turn_)
        {
            if (turn_ >= 0)
                close_section(voices_[std::size_t(sections_[std::size_t(turn_)].cast)]);
            turn_ = turn;
        }
    }
    if (sided_)
    {
        const double at = std::clamp((settled - start_) / (end_ - start_), 0., 1.);
        const int to = int(at * kCurve);
        for (; sampled_ < to; ++sampled_)
            curve_[std::size_t(sampled_)] = advantage();
    }
}
void Referee::finish(const Scorers &scorers)
{
    if (done_)
        return;
    for (std::size_t t = 0; t < notes_.size(); ++t)
        while (next_[t] < notes_[t].size())
            judge(t, notes_[t][next_[t]++], scorers);
    for (auto &v : voices_)
        close_section(v);
    for (; sided_ && sampled_ < kCurve; ++sampled_)
        curve_[std::size_t(sampled_)] = advantage();
    done_ = true;
}

int Referee::points(int cast) const
{
    auto &v = voices_[std::size_t(cast)];
    if (relay_)
        return v.tally.points();
    return v.whole > 0 ? int((v.tally.got * 10000 + v.whole / 2) / v.whole) : 0;
}
int Referee::side(int side) const
{
    Tally all;
    int sum = 0, n = 0;
    for (std::size_t i = 0; i < cast_.size(); ++i)
        if (cast_[i].side == side)
        {
            all.add(voices_[i].tally);
            sum += points(int(i));
            ++n;
        }
    return relay_ ? all.points() : n ? (sum + n / 2) / n : 0;
}
int Referee::advantage() const
{
    bool sung[2] = {false, false};
    for (std::size_t i = 0; i < cast_.size(); ++i)
        sung[cast_[i].side & 1] |= has_sung(int(i));
    return sung[0] && sung[1] ? side(0) - side(1) : 0;
}
float Referee::meter() const
{
    return std::clamp(float(advantage()) / kPinned, -1.f, 1.f);
}
vector<int> Referee::curve() const
{
    return sided_ ? vector<int>(curve_.begin(), curve_.begin() + sampled_) : vector<int>{};
}
vector<int> Referee::order() const
{
    vector<int> out(cast_.size());
    std::iota(out.begin(), out.end(), 0);
    std::stable_sort(out.begin(), out.end(),
                     [this](int a, int b) { return points(a) > points(b); });
    return out;
}
bool Referee::undisturbed(int cast) const
{
    return !relay_ && done_ && !voices_[std::size_t(cast)].disturbed;
}
vector<Cast> Referee::results(const Scorers &scorers, const std::array<bool, 4> &heard) const
{
    vector<Cast> out = cast_;
    for (std::size_t i = 0; i < out.size(); ++i)
    {
        auto &c = out[i];
        auto &v = voices_[i];
        c.tally = v.tally;
        c.points = v.tally.points();
        c.sections = relay_ ? v.sections : 0;
        c.best = v.best;
        c.notes = v.notes;
        c.heard = heard[std::size_t(c.slot)];
        std::int64_t whole = 0;
        for (auto &n : notes_[std::size_t(c.track)])
            if (!relay_ || (n.section >= 0 && sections_[std::size_t(n.section)].cast == int(i) &&
                            n.start >= sections_[std::size_t(n.section)].open - 1e-9))
                whole += n.worth;
        // At least a quarter must be left after what a lost microphone took away.
        c.valid = v.tally.out * 4 >= whole && v.tally.out > 0 &&
                  (relay_ || v.tally.out >= kLeastSong / 2);
        auto *s = scorers[std::size_t(c.slot)];
        if (undisturbed(int(i)) && c.heard && s && s->song().scorable)
            c.standard = s->result().score;
    }
    return out;
}
} // namespace hui::app::game
