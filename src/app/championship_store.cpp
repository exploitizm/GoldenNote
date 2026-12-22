// GoldenNote - Custom Championship preset store (atomic checksummed persistence).
// Copyright (C) 2026 GoldenNote contributors
// SPDX-License-Identifier: GPL-3.0-or-later

#include "app/championship_store.hpp"
#include "app/championship_planner.hpp"

#include <algorithm>
#include <charconv>
#include <ctime>

namespace hui::app::champ
{
namespace
{
constexpr std::string_view kHeader = "GoldenNote championships 1\n";
constexpr std::size_t kMaxBytes = 2 * 1024 * 1024;

struct Writer
{
    string data;
    template <class T> void field(const T &x)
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
            for (const auto &i : x)
                field(i);
        }
        else
            const_cast<T &>(x).fields(*this);
    }
    template <class... T> void operator()(const T &...x)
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
            int i = 0;
            field(i);
            x = T(i);
        }
        else if constexpr (std::is_same_v<T, bool>)
        {
            int i = 0;
            field(i);
            ok &= (i == 0 || i == 1);
            x = (i != 0);
        }
        else if constexpr (std::is_integral_v<T>)
        {
            auto *end = data.data() + data.size();
            auto r = std::from_chars(data.data(), end, x);
            if (r.ec != std::errc{} || r.ptr == end || *r.ptr != '\n')
            {
                ok = false;
                return;
            }
            data.remove_prefix(std::size_t(r.ptr - data.data()) + 1);
        }
        else if constexpr (requires { x.size(); })
        {
            std::size_t n = 0;
            field(n);
            if (!ok || n > 10000 || n > data.size())
            {
                ok = false;
                return;
            }
            if constexpr (std::is_same_v<T, string>)
            {
                x = string(data.substr(0, n));
                data.remove_prefix(n);
            }
            else if constexpr (requires { x.emplace_back(); })
            {
                while (n-- && ok)
                    field(x.emplace_back());
            }
            else if (n != x.size())
            {
                ok = false;
            }
            else
            {
                for (auto &i : x)
                    field(i);
            }
        }
        else
            x.fields(*this);
    }
    template <class... T> void operator()(T &...x)
    {
        (field(x), ...);
    }
};

unsigned fnv1a(std::string_view s)
{
    unsigned h = 2166136261u;
    for (unsigned char b : s)
        h = (h ^ b) * 16777619u;
    return h;
}

string make_preset_id(const vector<CustomPreset> &existing, const string &name)
{
    string slug = "custom_";
    for (unsigned char ch : name)
    {
        if (slug.size() >= 28)
            break;
        if ((ch >= 'a' && ch <= 'z') || (ch >= '0' && ch <= '9'))
            slug.push_back(char(ch));
        else if (ch >= 'A' && ch <= 'Z')
            slug.push_back(char(ch - 'A' + 'a'));
        else if (ch == ' ' || ch == '-' || ch == '_')
            slug.push_back('_');
    }
    if (slug == "custom_")
        slug = "custom_event";
    string cand = slug;
    int suffix = 2;
    while (std::any_of(existing.begin(), existing.end(),
                       [&](const CustomPreset &p) { return p.id == cand; }))
    {
        cand = slug + "_" + std::to_string(suffix++);
    }
    return cand;
}

} // namespace

string PresetStore::create_preset(const string &name, const Config &cfg)
{
    if (presets.size() >= std::size_t(kMaxCustomPresets) || name.empty() || name.size() > 64)
        return {};
    Config copy = cfg;
    copy.format = Format::custom;
    copy.name = name;
    if (copy.custom_rounds.empty() || copy.custom_rounds.size() > std::size_t(kMaxCustomRounds))
        return {};
    copy.round_count = int(copy.custom_rounds.size());
    if (!copy.valid())
        return {};

    CustomPreset p;
    p.id = make_preset_id(presets, name);
    p.name = name;
    p.config = std::move(copy);
    p.config.preset_id = p.id;
    p.created = std::time(nullptr);
    p.updated = p.created;
    presets.push_back(std::move(p));
    return presets.back().id;
}

CustomPreset *PresetStore::find(const string &id)
{
    for (auto &p : presets)
        if (p.id == id)
            return &p;
    return nullptr;
}

const CustomPreset *PresetStore::find(const string &id) const
{
    for (const auto &p : presets)
        if (p.id == id)
            return &p;
    return nullptr;
}

bool PresetStore::rename(const string &id, const string &new_name)
{
    if (new_name.empty() || new_name.size() > 64)
        return false;
    auto *p = find(id);
    if (!p)
        return false;
    p->name = new_name;
    p->config.name = new_name;
    p->updated = std::time(nullptr);
    return true;
}

string PresetStore::duplicate(const string &id)
{
    if (presets.size() >= std::size_t(kMaxCustomPresets))
        return {};
    const auto *src = find(id);
    if (!src)
        return {};
    string copy_name = src->name + " (Copy)";
    if (copy_name.size() > 64)
        copy_name.resize(64);
    return create_preset(copy_name, src->config);
}

bool PresetStore::erase(const string &id)
{
    const auto before = presets.size();
    std::erase_if(presets, [&](const CustomPreset &p) { return p.id == id; });
    return presets.size() < before;
}

vector<ValidationIssue> PresetStore::validate_config(const Config &cfg, int participant_count,
                                                     int available_mics,
                                                     const ::karaoke::Library *library)
{
    vector<ValidationIssue> issues;
    if (cfg.name.empty() || cfg.name.size() > 64)
        issues.push_back({-1, true, "Championship name must be 1-64 characters"});
    if (cfg.custom_rounds.empty())
        issues.push_back({-1, true, "Add at least 1 round to start"});
    if (cfg.custom_rounds.size() > std::size_t(kMaxCustomRounds))
        issues.push_back(
            {-1, true, "Maximum " + std::to_string(kMaxCustomRounds) + " rounds allowed"});
    const string base_err =
        trouble_with(Format::custom, participant_count, available_mics, cfg.team_mode);
    if (!base_err.empty())
        issues.push_back({-1, true, base_err});

    for (std::size_t i = 0; i < cfg.custom_rounds.size(); ++i)
    {
        const auto &r = cfg.custom_rounds[i];
        if (int(r.type) < 0 || int(r.type) >= kRoundTypes)
        {
            issues.push_back(
                {int(i), true, "Unsupported game mode in round " + std::to_string(i + 1)});
            continue;
        }
        PlannedRound probe = r;
        if (validate_or_substitute_round(probe, participant_count, available_mics, cfg.team_mode))
        {
            issues.push_back(
                {int(i), false, "Round " + std::to_string(i + 1) + ": " + probe.substitution_note});
        }
        if (r.modifier_mask != 0)
        {
            mods::ModifierConfig mcfg;
            const auto gm = game_mode_for_round(r.type);
            for (int mi = 0; mi < mods::kModifierCount; ++mi)
            {
                if (r.modifier_mask & (1u << mi))
                {
                    const auto res = mods::can_enable(mcfg, mods::ModifierId(mi), gm, 0);
                    if (!res.ok)
                        issues.push_back({int(i), false,
                                          "Round " + std::to_string(i + 1) +
                                              " modifier skipped: " + res.reason});
                    else
                        mcfg.set(mods::ModifierId(mi), true);
                }
            }
        }
        if (library && !r.song_id.empty() && !library->find(r.song_id))
        {
            issues.push_back({int(i), false,
                              "Round " + std::to_string(i + 1) +
                                  " pinned song is missing (will select another song)"});
        }
    }
    return issues;
}

bool PresetStore::save(::karaoke::FileSystem &fs, const string &path) const
{
    Writer w;
    w.data = string(kHeader);
    w(presets);
    const unsigned sum = fnv1a(w.data);
    w(sum);
    return w.data.size() <= kMaxBytes && fs.write_file_atomic(path, w.data);
}

bool PresetStore::load(::karaoke::FileSystem &fs, const string &path)
{
    string data;
    if (!fs.read_file(path, kMaxBytes, data) || !data.starts_with(kHeader))
        return false;
    Reader r{std::string_view(data).substr(kHeader.size())};
    vector<CustomPreset> candidate;
    r(candidate);
    const unsigned expected = fnv1a(std::string_view(data).substr(0, data.size() - r.data.size()));
    unsigned sum = 0;
    r(sum);
    if (!r.ok || !r.data.empty() || sum != expected ||
        candidate.size() > std::size_t(kMaxCustomPresets))
        return false;
    for (const auto &p : candidate)
        if (!p.valid())
            return false;
    presets = std::move(candidate);
    return true;
}

} // namespace hui::app::champ
