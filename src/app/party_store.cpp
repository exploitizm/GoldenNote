// GoldenNote - Local karaoke parties and singer profiles.
// Copyright (C) 2026 GoldenNote contributors
// SPDX-License-Identifier: GPL-3.0-or-later
#include "app/party.hpp"
#include <charconv>
#include <set>
namespace hui::app::party
{
namespace
{
// Length-delimited UTF-8 and decimal integers keep the save independent of ABI and locale.
constexpr size_t maxBytes = 16 * 1024 * 1024;
constexpr std::string_view kFirst = "GoldenNote party 1\n";   // no party games
constexpr std::string_view kSecond = "GoldenNote party 2\n";  // Phase 3A party games
constexpr std::string_view kThird = "GoldenNote party 3\n";   // Phase 3B modifiers & records
constexpr std::string_view kFourth = "GoldenNote party 4\n";  // Phase 3C cooperative state
constexpr std::string_view kFifth = "GoldenNote party 5\n";   // Phase 3D championships
constexpr std::string_view kSixth = "GoldenNote party 6\n";   // Phase 3D.1 lifecycle & heats
constexpr std::string_view kSeventh = "GoldenNote party 7\n"; // Phase 3E coop heats & audience
constexpr std::string_view kEighth = "GoldenNote party 8\n";  // Phase 3E.1 audience identity v8
struct Writer
{
    string data;
    template <class T> void field(T &x)
    {
        if constexpr (std::is_enum_v<T>)
            data += std::to_string(int(x)) + "\n";
        else if constexpr (std::is_integral_v<T>)
            data += std::to_string(x) + "\n";
        else if constexpr (std::is_same_v<T, string>)
            data += std::to_string(x.size()) + "\n" + x;
        else if constexpr (requires { x.size(); })
        {
            data += std::to_string(x.size()) + "\n";
            for (auto &i : x)
                field(i);
        }
        else
            x.fields(*this);
    }
    template <class... T> void operator()(T &...x)
    {
        (field(x), ...);
    }
};
struct Reader
{
    std::string_view data;
    bool ok = true;
    template <class T> void field(T &x)
    {
        if (!ok)
            return;
        if constexpr (std::is_enum_v<T>)
        {
            // Checked against the last value by valid().
            int i = 0;
            field(i);
            x = T(i);
        }
        else if constexpr (std::is_same_v<T, bool>)
        {
            int i = 0;
            field(i);
            ok &= i == 0 || i == 1;
            x = i != 0;
        }
        else if constexpr (std::is_integral_v<T>)
        {
            auto end = data.data() + data.size();
            auto r = std::from_chars(data.data(), end, x);
            if (r.ec != std::errc{} || r.ptr == end || *r.ptr != '\n')
            {
                ok = false;
                return;
            }
            data.remove_prefix(size_t(r.ptr - data.data()) + 1);
        }
        else if constexpr (requires { x.size(); })
        {
            size_t n = 0;
            field(n);
            if (!ok || n > 100000 || n > data.size())
            {
                ok = false;
                return;
            }
            if constexpr (std::is_same_v<T, string>)
            {
                x = data.substr(0, n);
                data.remove_prefix(n);
            }
            else if constexpr (requires { x.emplace_back(); })
            {
                while (n-- && ok)
                    field(x.emplace_back());
            }
            else if (n != x.size())
                ok = false;
            else
                for (auto &i : x)
                    field(i);
        }
        else
            x.fields(*this);
    }
    template <class... T> void operator()(T &...x)
    {
        (field(x), ...);
    }
};
unsigned checksum(std::string_view data)
{
    unsigned n = 2166136261u;
    for (unsigned char b : data)
        n = (n ^ b) * 16777619u;
    return n;
}
bool valid(State &s)
{
    auto &o = s.options;
    if (!valid_name(o.name) || o.rotation < 0 || o.rotation > 2 || o.ranking < 0 || o.ranking > 2 ||
        o.countdown < 0 || o.countdown > 120 || o.limit < 1 || o.limit > 200 ||
        s.people.size() > 128 || s.queue.size() > 200 || s.history.size() > 5000 || s.serial < 0 ||
        s.serial > 1000000000)
        return false;
    std::set<Id> ids;
    auto unique = [&](Id id) { return id > 0 && id <= s.serial && ids.insert(id).second; };
    for (auto &p : s.people)
        if (!unique(p.id) || !valid_name(p.name) || p.level < 0 || p.level > 2 || p.icon < 0 ||
            p.icon >= 6 || p.color < 0 || p.color >= 4)
            return false;
    auto entry = [&](auto &e)
    {
        if (!unique(e.id) || e.song.empty())
            return false;
        for (auto t : e.slots)
            if (t.level < 0 || t.level > 2 || t.part < 0 || t.part > 1 || t.score < -1 ||
                t.score > 10000 || (t.id && !s.player(t.id)))
                return false;
        return true;
    };
    for (auto &e : s.queue)
        if (!entry(e))
            return false;
    for (auto &e : s.history)
        if (!entry(e))
            return false;
    if (s.current.id && !entry(s.current))
        return false;
    const auto known = [&](Id id) { return s.player(id) != nullptr; };
    if (s.trophies.size() > 200 || !s.game.valid() ||
        std::any_of(s.game.members.begin(), s.game.members.end(),
                    [&](auto &m) { return !known(m.id); }))
        return false;
    return std::all_of(s.trophies.begin(), s.trophies.end(),
                       [&](auto &t)
                       {
                           return int(t.mode) >= 0 && int(t.mode) < game::kModes &&
                                  std::all_of(t.winners.begin(), t.winners.end(), known);
                       });
}
} // namespace
bool State::save(::karaoke::FileSystem &fs, const string &path)
{
    Writer w;
    const bool write_v8 = audience.has_v8_data();
    const bool write_v7 =
        write_v8 || championship.heat_coop.active || coop_act_agg.active || has_audience();
    const bool write_champ = has_championship() || write_v7;
    const bool write_coop = has_cooperative() || write_champ;
    const bool write_mods = has_modifiers() || write_coop;
    const bool write_games = has_games() || write_mods;
    w.data =
        write_v8
            ? kEighth
            : (write_v7 ? kSeventh
                        : (write_champ
                               ? kSixth
                               : (write_coop
                                      ? kFourth
                                      : (write_mods ? kThird : (write_games ? kSecond : kFirst)))));
    fields(w);
    if (write_games)
        game_fields(w);
    if (write_mods)
        modifier_fields(w);
    if (write_coop)
        coop_fields(w);
    if (write_champ)
    {
        championship_fields(w);
        championship_v6_fields(w);
    }
    if (write_v7)
        championship_v7_fields(w);
    if (write_v8)
        audience.fields_v8(w);
    auto sum = checksum(w.data);
    w(sum);
    return w.data.size() <= maxBytes && fs.write_file_atomic(path, w.data);
}
bool State::load(::karaoke::FileSystem &fs, const string &path)
{
    string data;
    if (!fs.read_file(path, maxBytes, data) ||
        !(data.starts_with(kFirst) || data.starts_with(kSecond) || data.starts_with(kThird) ||
          data.starts_with(kFourth) || data.starts_with(kFifth) || data.starts_with(kSixth) ||
          data.starts_with(kSeventh) || data.starts_with(kEighth)))
        return false;
    const bool is_v8 = data.starts_with(kEighth);
    const bool is_v7 = data.starts_with(kSeventh);
    const bool is_v6 = data.starts_with(kSixth);
    const bool is_v5 = data.starts_with(kFifth);
    const bool is_v4 = data.starts_with(kFourth);
    const bool is_v3 = data.starts_with(kThird);
    const bool is_v2 = data.starts_with(kSecond);
    Reader r{std::string_view(data).substr(kFirst.size())};
    State candidate;
    candidate.fields(r);
    if (is_v2 || is_v3 || is_v4 || is_v5 || is_v6 || is_v7 || is_v8)
        candidate.game_fields(r);
    if (is_v3 || is_v4 || is_v5 || is_v6 || is_v7 || is_v8)
        candidate.modifier_fields(r);
    if (is_v4 || is_v5 || is_v6 || is_v7 || is_v8)
        candidate.coop_fields(r);
    if (is_v5 || is_v6 || is_v7 || is_v8)
        candidate.championship_fields(r);
    if (is_v6 || is_v7 || is_v8)
        candidate.championship_v6_fields(r);
    if (is_v7 || is_v8)
        candidate.championship_v7_fields(r);
    if (is_v8)
        candidate.audience.fields_v8(r);
    auto expected = checksum(std::string_view(data).substr(0, data.size() - r.data.size()));
    unsigned sum = 0;
    r(sum);
    if (!r.ok || !r.data.empty() || sum != expected || !valid(candidate))
        return false;
    if (is_v3 || is_v4 || is_v5 || is_v6 || is_v7 || is_v8)
    {
        if (!candidate.modifiers.is_valid_values() ||
            candidate.challenge_records.size() > mods::kMaxChallengeRecords)
            return false;
    }
    if (is_v4 || is_v5 || is_v6 || is_v7 || is_v8)
    {
        if (!candidate.coop.valid() ||
            candidate.coop_records.size() > std::size_t(coop::kMaxCoopRecords))
            return false;
    }
    if (is_v5 || is_v6 || is_v7 || is_v8)
    {
        if (is_v5)
        {
            int max_key = 0;
            for (int k : candidate.championship.applied_keys)
                max_key = std::max(max_key, k);
            candidate.championship.next_performance_id =
                (max_key > 0 && max_key < 2000000000) ? (max_key + 1) : 1;
        }
        if (!candidate.championship.valid() || !candidate.championship.heat_coop.valid() ||
            !candidate.coop_act_agg.valid() || !candidate.audience.valid() ||
            candidate.championship_history.size() > std::size_t(champ::kMaxHistory))
            return false;
        candidate.championship.recover();
        candidate.audience.recover();
    }
    candidate.game.recover();
    if (!candidate.live && candidate.game.active())
        candidate.game = {};
    *this = std::move(candidate);
    return true;
}
} // namespace hui::app::party
