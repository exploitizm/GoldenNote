// GoldenNote - Local karaoke parties and singer profiles.
// Copyright (C) 2026 GoldenNote contributors
// SPDX-License-Identifier: GPL-3.0-or-later
#include "app/party.hpp"
#include <map>
#include <tuple>
namespace hui::app::party
{
bool valid_name(const string &n)
{
    return n.size() <= 48 && n.find_first_not_of(' ') != string::npos &&
           std::none_of(n.begin(), n.end(), [](unsigned char c) { return c < 32 || c == 127; });
}
bool Player::record(Best b, int duration)
{
    active = std::time(nullptr);
    ++count;
    seconds += std::max(0, duration);
    std::erase(recent, b.song);
    recent.insert(recent.begin(), b.song);
    if (recent.size() > 20)
        recent.pop_back();
    if (b.score < 0)
        return false;
    for (auto &r : best)
        if (r.song == b.song && r.level == b.level && r.part == b.part)
        {
            if (r.score >= b.score)
                return false;
            r.score = b.score;
            return true;
        }
    best.push_back(b);
    return true;
}
bool Entry::has(Id p) const
{
    return p && std::any_of(slots.begin(), slots.end(), [p](auto s) { return s.id == p; });
}
bool Entry::vote(Id p, bool reaction)
{
    auto &v = reaction ? cheers : votes;
    if (!p || std::find(v.begin(), v.end(), p) != v.end())
        return false;
    v.push_back(p);
    return true;
}
Player *State::player(Id id)
{
    for (auto &p : people)
        if (p.id == id)
            return &p;
    return nullptr;
}
string State::name(Id id) const
{
    for (auto &p : people)
        if (p.id == id)
            return p.name;
    return id ? "Away" : "Host";
}
Id State::create(string n, bool guest)
{
    if (!valid_name(n) || people.size() >= 128 || (guest && (!live || !options.guests)))
        return 0;
    auto &p = people.emplace_back();
    p.id = ++serial;
    p.name = std::move(n);
    p.color = (p.id - 1) % 4;
    p.icon = (p.id - 1) % 6;
    p.guest = p.here = p.joined = guest;
    p.active = p.created = std::time(nullptr);
    return p.id;
}
bool State::erase(Id id)
{
    auto *p = player(id);
    if (!p || p->guest || (live && p->joined))
        return false;
    if (p->joined)
    {
        *p = Player{};
        p->id = id;
        p->name = "Former singer";
        p->guest = p->joined = true;
    }
    else
        std::erase_if(people, [id](auto &x) { return x.id == id; });
    return true;
}
void State::begin()
{
    if (live)
        return;
    std::erase_if(people, [](auto &p) { return p.guest; });
    for (auto &p : people)
        p.here = p.joined = false;
    if (audience.applied_challenge_mask != 0)
    {
        for (int i = 0; i < mods::kModifierCount; ++i)
            if (audience.applied_challenge_mask & (1u << i))
                modifiers.set(mods::ModifierId(i), false);
        audience.applied_challenge_mask = 0;
    }
    queue.clear();
    history.clear();
    requests.clear();
    current = {};
    game = {};
    trophies.clear();
    audience.reset_for_new_party();
    session = ++serial;
    started = std::time(nullptr);
    ended = 0;
    live = true;
    paused = false;
}
void State::end()
{
    live = false;
    ended = std::time(nullptr);
    current = {};
    if (game.active() && !game.cancel())
        game = {};
    if (audience.active_poll.active())
        audience.cancel_poll("Party ended.");
    if (audience.active_prediction.active())
        audience.settle_prediction(audience.active_prediction.contest_key, {}, true,
                                   "Party ended.");
    if (audience.settings.enabled && audience.settings.awards)
        audience.settled_awards = audience.compute_awards(*this);
    if (audience.applied_challenge_mask != 0)
    {
        for (int i = 0; i < mods::kModifierCount; ++i)
            if (audience.applied_challenge_mask & (1u << i))
                modifiers.set(mods::ModifierId(i), false);
        audience.applied_challenge_mask = 0;
    }
    queue.clear();
}
Entry *State::entry(Id id)
{
    for (auto &e : queue)
        if (e.id == id)
            return &e;
    return nullptr;
}
string State::request(const ::karaoke::SongInfo &s, Id owner, std::array<Id, 4> singers,
                      bool priority)
{
    if (!live || queue.size() + (current.id ? 1 : 0) >= 200 || requests.size() >= 5000)
        return "Queue closed or full";
    if (owner &&
        (options.closed || !player(owner) || !player(owner)->here || player(owner)->spectator))
        return "Requests closed";
    if (owner && std::count_if(queue.begin(), queue.end(),
                               [owner](auto &e) { return e.owner == owner; }) >= options.limit)
        return "Request limit reached";
    if (!options.duplicates &&
        (current.song == s.id ||
         std::any_of(queue.begin(), queue.end(), [&](auto &e) { return e.song == s.id; })))
        return "Already queued";
    Entry e;
    for (int i = 0; i < 4; ++i)
        if (auto id = singers[i])
        {
            auto *p = player(id);
            if (!p || !p->here || p->spectator || e.has(id))
                return "Choose available singers";
            e.slots[i] = {id, p->level, s.duet ? i % 2 : 0};
        }
    e.id = ++serial;
    e.owner = owner;
    e.song = s.id;
    e.revision = s.fingerprint;
    e.title = s.title;
    e.artist = s.artist;
    e.duration = int(std::clamp(s.duration_s, 0., 86400.));
    e.duet = s.duet;
    e.requested = std::time(nullptr);
    e.pending = owner && options.approval;
    e.pinned = priority;
    requests.push_back(s.id);
    if (priority)
        queue.insert(queue.begin(), e);
    else
        queue.push_back(e);
    return {};
}
bool State::move(Id id, int pos)
{
    auto *e = entry(id);
    if (!e)
        return false;
    Entry copy = *e;
    queue.erase(queue.begin() + (e - queue.data()));
    copy.pinned = true;
    queue.insert(queue.begin() + std::clamp(pos, 0, int(queue.size())), copy);
    return true;
}
bool State::remove(Id id, Id actor)
{
    return std::erase_if(queue, [=](auto &e)
                         { return e.id == id && (!actor || (actor == e.owner && e.pending)); }) !=
           0;
}
bool State::available(const Entry &e) const
{
    for (auto s : e.slots)
        if (s.id && std::none_of(people.begin(), people.end(),
                                 [s](auto &p) { return p.id == s.id && p.here && !p.spectator; }))
            return false;
    return true;
}
Id State::next(const ::karaoke::Library *lib) const
{
    std::map<Id, std::pair<int, int>> turns;
    int number = 0;
    if (options.rotation == 1)
        for (auto &h : history)
        {
            ++number;
            for (auto s : h.slots)
                if (s.id)
                {
                    auto &t = turns[s.id];
                    ++t.first;
                    t.second = number;
                }
        }
    Id pick = 0;
    std::pair<int, int> best{};
    for (auto &e : queue)
    {
        if (e.pending || !available(e) || (lib && !lib->find(e.song)))
            continue;
        if (!pick && (options.rotation != 1 || e.pinned))
            return e.id;
        std::pair<int, int> weight{};
        bool assigned = false;
        for (auto s : e.slots)
            if (s.id)
            {
                weight = std::max(weight, turns[s.id]);
                assigned = true;
            }
        if (!assigned)
            weight = {INT32_MAX, 0};
        if (!pick || weight < best)
        {
            best = weight;
            pick = e.id;
        }
    }
    return pick;
}
bool State::start(Id id)
{
    auto *e = entry(id);
    if (!live || paused || current.id || !e || e->pending || !available(*e))
        return false;
    current = *e;
    current.votes.clear();
    current.unscored |= !options.scoring;
    audience.begin_scoped_performance(1, current.id);
    remove(id);
    return true;
}
bool State::complete(Id id, std::array<int, 4> scores, int seconds)
{
    if (!live || !id || id != current.id)
        return false;
    vector<Id> perf_singers;
    for (int i = 0; i < 4; ++i)
    {
        auto &s = current.slots[i];
        if (auto *p = player(s.id))
        {
            perf_singers.push_back(s.id);
            s.score = current.unscored ? -1 : std::clamp(scores[i], -1, 10000);
            s.pb = p->record({current.song, s.level, s.part, s.score}, seconds);
        }
    }
    audience.record_completed_scoped_performance(1, current.id, current.song, current.title,
                                                 current.artist, current.duet, perf_singers);
    if (audience.applied_challenge_mask != 0)
    {
        for (int i = 0; i < mods::kModifierCount; ++i)
            if (audience.applied_challenge_mask & (1u << i))
                modifiers.set(mods::ModifierId(i), false);
        audience.applied_challenge_mask = 0;
    }
    audience.mark_auto_poll_opportunity();
    history.push_back(std::move(current));
    current = {};
    return true;
}
vector<Row> State::board(size_t limit) const
{
    vector<Row> rows;
    for (size_t i = 0; i < std::min(limit, history.size()); ++i)
        for (auto s : history[i].slots)
            if (s.id && s.score >= 0)
            {
                auto it = std::find_if(rows.begin(), rows.end(),
                                       [s](auto r) { return r.id == s.id && r.level == s.level; });
                auto &r = it == rows.end() ? rows.emplace_back(Row{s.id, s.level}) : *it;
                ++r.count;
                r.total += s.score;
                r.best = std::max(s.score, r.best);
                r.pbs += s.pb;
            }
    int mode = options.ranking;
    std::stable_sort(
        rows.begin(), rows.end(), [mode](auto a, auto b)
        { return a.level == b.level ? a.value(mode) > b.value(mode) : a.level < b.level; });
    int n = 0;
    for (size_t i = 0; i < rows.size(); ++i)
    {
        auto &r = rows[i];
        if (!i || r.level != rows[i - 1].level)
            n = 0;
        ++n;
        r.rank = n > 1 && r.value(mode) == rows[i - 1].value(mode) ? rows[i - 1].rank : n;
    }
    return rows;
}
vector<string> State::awards() const
{
    vector<string> result;
    std::map<Id, int> songs, records;
    int cheers = 0;
    for (auto &h : history)
    {
        cheers = std::max(cheers, int(h.cheers.size()));
        for (auto s : h.slots)
            if (s.id)
            {
                ++songs[s.id];
                records[s.id] += s.pb;
            }
    }
    auto award = [&](string title, const auto &counts)
    {
        int top = 0;
        for (auto [id, n] : counts)
            top = std::max(top, n);
        for (auto [id, n] : counts)
            if (top && n == top)
                result.push_back(title + "  ·  " + name(id));
    };
    award("Karaoke Marathon", songs);
    award("Record Breaker", records);
    for (auto r : board())
        if (std::none_of(history.begin(), history.end(),
                         [r](auto &h)
                         {
                             return std::any_of(h.slots.begin(), h.slots.end(), [r](auto s)
                                                { return s.level == r.level && s.score > r.best; });
                         }))
            result.push_back(string("Golden Voice / ") + levels[r.level] + "  ·  " + name(r.id));
    if (options.voting && cheers)
        for (auto &h : history)
            if (int(h.cheers.size()) == cheers)
                result.push_back("Crowd Favourite  ·  " + h.title);
    return result;
}
} // namespace hui::app::party
