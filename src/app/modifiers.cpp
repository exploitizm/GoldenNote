// GoldenNote - Gameplay modifiers: definitions, compatibility, presets and persistence.
// Copyright (C) 2026 GoldenNote contributors
// SPDX-License-Identifier: GPL-3.0-or-later

#include "app/modifiers.hpp"
#include "app/game.hpp"
#include "karaoke/file_system.hpp"

#include <algorithm>
#include <charconv>
#include <ctime>

namespace hui::app::mods
{
namespace
{
constexpr std::string_view kMagic = "GoldenNote challenges 1\n";
constexpr std::size_t kMaxFileBytes = 2 * 1024 * 1024;

// FNV-1a 64-bit hash for stable config buckets.
std::uint64_t fnv1a_step(std::uint64_t h, std::uint64_t v)
{
    for (int i = 0; i < 8; ++i)
    {
        h ^= (v >> (i * 8)) & 0xffu;
        h *= 1099511628211ULL;
    }
    return h;
}

unsigned checksum32(std::string_view data)
{
    unsigned n = 2166136261u;
    for (unsigned char b : data)
        n = (n ^ b) * 16777619u;
    return n;
}

struct Writer
{
    string data;
    template <class T> void field(const T &x)
    {
        if constexpr (std::is_enum_v<T>)
            data += std::to_string(int(x)) + "\n";
        else if constexpr (std::is_same_v<T, bool>)
            data += (x ? "1\n" : "0\n");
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
            const char *end = data.data() + data.size();
            auto r = std::from_chars(data.data(), end, x);
            if (r.ec != std::errc{} || r.ptr == end || *r.ptr != '\n')
            {
                ok = false;
                return;
            }
            data.remove_prefix(std::size_t(r.ptr - data.data()) + 1);
        }
        else if constexpr (std::is_same_v<T, string>)
        {
            std::size_t n = 0;
            field(n);
            if (!ok || n > 10000 || n > data.size())
            {
                ok = false;
                return;
            }
            x = data.substr(0, n);
            data.remove_prefix(n);
        }
        else if constexpr (requires { x.emplace_back(); })
        {
            std::size_t n = 0;
            field(n);
            if (!ok || n > 1000)
            {
                ok = false;
                return;
            }
            while (n-- && ok)
                field(x.emplace_back());
        }
        else
            x.fields(*this);
    }
    template <class... T> void operator()(T &...x)
    {
        (field(x), ...);
    }
};

string trim_name(string s)
{
    while (!s.empty() &&
           (s.front() == ' ' || s.front() == '\t' || s.front() == '\n' || s.front() == '\r'))
        s.erase(s.begin());
    while (!s.empty() &&
           (s.back() == ' ' || s.back() == '\t' || s.back() == '\n' || s.back() == '\r'))
        s.pop_back();
    if (s.size() > 40)
        s.resize(40);
    return s;
}

} // namespace

const std::array<Definition, kModifierCount> &definitions()
{
    static const std::array<Definition, kModifierCount> kDefs = {{
        {ModifierId::blind, "blind", "Blind Karaoke", "Blind",
         "Lyrics progressively disappear. Pitch and timing still score normally — GoldenNote does "
         "not verify spoken words.",
         "Standard pitch & timing scoring. Lyrics visibility changes only.", Category::visual,
         0xa855f7ffu, 0x7e22ceffu, true},
        {ModifierId::disappearing, "disappearing", "Disappearing Notes", "No Notes",
         "Pitch guidance periodically fades out so you must remember the melody while lyrics "
         "remain visible.",
         "Hidden notes remain fully scoreable against their original pitch targets.",
         Category::visual, 0x22d3eeffu, 0x0891b2ffu, true},
        {ModifierId::sudden_death, "sudden_death", "Sudden Death", "Sudden",
         "Start with limited lives. Poorly performed eligible lyric lines cost a life. Survive to "
         "the end!",
         "Tracked per singer. Technical interruptions and breaks never cost lives.",
         Category::survival, 0xef4444ffu, 0xb91c1cffu, false},
        {ModifierId::combo_rush, "combo_rush", "Combo Rush", "Combo",
         "Consecutive accurate notes build a combo multiplier up to x5 for arcade challenge "
         "points.",
         "Separate challenge score based on eligible note accuracy x active multiplier.",
         Category::scoring, 0xf97316ffu, 0xea580cffu, true},
        {ModifierId::mystery, "mystery", "Mystery Song", "Mystery",
         "Choose a hidden song and reveal clues progressively before the performance starts.",
         "Song identity stays hidden on screen and on phones until reveal.", Category::selection,
         0x8b5cf6ffu, 0x6d28d9ffu, false},
        {ModifierId::golden_fever, "golden_fever", "Golden Fever", "Fever",
         "During highlighted vocal sections, all eligible notes turn golden for double weight.",
         "Ordinary notes become 2x; existing golden notes stay 2x (never 4x).", Category::scoring,
         0xfacc15ffu, 0xca8a04ffu, true},
        {ModifierId::memory_lane, "memory_lane", "Memory Lane", "Memory",
         "Preview upcoming phrases briefly, then sing them from memory when the text hides.",
         "Standard pitch & timing scoring. Does not verify spoken words.", Category::visual,
         0x3b82f6ffu, 0x1d4ed8ffu, true},
        {ModifierId::perfect, "perfect", "Perfect or Nothing", "Perfect",
         "Only highly accurate notes earn challenge points. Missed targets award zero.",
         "Duration-weighted precision score. Standard accuracy is preserved separately.",
         Category::scoring, 0xf472b6ffu, 0xffffffffu, true},
        {ModifierId::chaos, "chaos", "Chaos Mode", "Chaos",
         "A seeded director dynamically activates compatible challenges with warnings during the "
         "song.",
         "Deterministic schedule preserved across restarts for fair play.", Category::director,
         0xe879f9ffu, 0x22d3eeffu, false},
    }};
    return kDefs;
}

const Definition &definition(ModifierId id)
{
    const int idx = std::clamp(int(id), 0, kModifierCount - 1);
    return definitions()[std::size_t(idx)];
}

std::optional<ModifierId> find_by_key(std::string_view key)
{
    for (const auto &d : definitions())
        if (key == d.key)
            return d.id;
    return std::nullopt;
}

const char *category_name(Category cat)
{
    switch (cat)
    {
    case Category::visual:
        return "Visual";
    case Category::scoring:
        return "Scoring";
    case Category::survival:
        return "Survival";
    case Category::selection:
        return "Selection";
    case Category::director:
        return "Dynamic";
    }
    return "Other";
}

const char *diff_name(int d)
{
    static constexpr const char *kNames[] = {"Easy", "Normal", "Hard", "Expert"};
    return kNames[std::clamp(d, 0, 3)];
}

const char *combo_diff_name(int d)
{
    static constexpr const char *kNames[] = {"Casual", "Standard", "Hardcore"};
    return kNames[std::clamp(d, 0, 2)];
}

const char *chaos_intensity_name(int i)
{
    static constexpr const char *kNames[] = {"Mild Chaos", "Party Chaos", "Extreme Chaos"};
    return kNames[std::clamp(i, 0, 2)];
}

const char *mystery_reveal_name(int r)
{
    static constexpr const char *kNames[] = {"Classic Reveal", "Instant Surprise", "Gamble",
                                             "Blind Start"};
    return kNames[std::clamp(r, 0, 3)];
}

const char *mystery_pool_name(int p)
{
    static constexpr const char *kNames[] = {"All songs",    "Favourites", "Filtered", "Language",
                                             "Decade",       "Genre",      "Duration", "Duets",
                                             "Never played", "Party queue"};
    return kNames[std::clamp(p, 0, 9)];
}

int sudden_death_threshold_pct(const SuddenDeathSettings &s)
{
    static constexpr int kThresholds[] = {25, 45, 65, 80};
    return kThresholds[std::clamp(s.difficulty, 0, 3)];
}

int perfect_threshold_pct(const PerfectSettings &s)
{
    static constexpr int kThresholds[] = {70, 80, 90, 95};
    return kThresholds[std::clamp(s.difficulty, 0, 3)];
}

int combo_threshold_pct(const ComboRushSettings &s)
{
    int base = std::clamp(s.note_threshold_pct, 40, 90);
    if (s.difficulty == int(ComboDiff::hardcore))
        base = std::max(base, 75);
    return base;
}

int ModifierConfig::active_count() const
{
    int count = 0;
    for (int i = 0; i < kModifierCount; ++i)
        if (has(ModifierId(i)))
            ++count;
    return count;
}

vector<ModifierId> ModifierConfig::active_ids() const
{
    vector<ModifierId> out;
    for (int i = 0; i < kModifierCount; ++i)
        if (has(ModifierId(i)))
            out.push_back(ModifierId(i));
    return out;
}

std::uint64_t ModifierConfig::config_hash() const
{
    std::uint64_t h = 1469598103934665603ULL;
    h = fnv1a_step(h, enabled_mask);
    if (has(ModifierId::blind))
        h = fnv1a_step(h, std::uint64_t(blind.difficulty));
    if (has(ModifierId::disappearing))
    {
        h = fnv1a_step(h, std::uint64_t(disappearing.difficulty));
        h = fnv1a_step(h, std::uint64_t(disappearing.duration_s));
        h = fnv1a_step(h, std::uint64_t(disappearing.frequency));
        h = fnv1a_step(h, disappearing.show_live_trail ? 1u : 0u);
    }
    if (has(ModifierId::sudden_death))
    {
        h = fnv1a_step(h, std::uint64_t(sudden_death.difficulty));
        h = fnv1a_step(h, std::uint64_t(sudden_death.lives));
        h = fnv1a_step(h, sudden_death.recovery ? 1u : 0u);
    }
    if (has(ModifierId::combo_rush))
    {
        h = fnv1a_step(h, std::uint64_t(combo_rush.difficulty));
        h = fnv1a_step(h, std::uint64_t(combo_rush.note_threshold_pct));
    }
    if (has(ModifierId::mystery))
        h = fnv1a_step(h, std::uint64_t(mystery.reveal));
    if (has(ModifierId::golden_fever))
    {
        h = fnv1a_step(h, std::uint64_t(golden_fever.periods));
        h = fnv1a_step(h, std::uint64_t(golden_fever.duration_s));
    }
    if (has(ModifierId::memory_lane))
    {
        h = fnv1a_step(h, std::uint64_t(memory_lane.difficulty));
        h = fnv1a_step(h, std::uint64_t(memory_lane.min_preview_ds));
    }
    if (has(ModifierId::perfect))
        h = fnv1a_step(h, std::uint64_t(perfect.difficulty));
    if (has(ModifierId::chaos))
    {
        h = fnv1a_step(h, std::uint64_t(chaos.intensity));
        h = fnv1a_step(h, chaos.final_challenge ? 1u : 0u);
    }
    return h;
}

string ModifierConfig::summary() const
{
    if (!any())
        return "Classic (no challenges)";
    string out;
    for (int i = 0; i < kModifierCount; ++i)
    {
        if (!has(ModifierId(i)))
            continue;
        if (!out.empty())
            out += " · ";
        out += definition(ModifierId(i)).name;
    }
    return out;
}

void ModifierConfig::sanitize()
{
    enabled_mask &= ((1u << kModifierCount) - 1u);
    blind.difficulty = std::clamp(blind.difficulty, 0, 3);
    disappearing.difficulty = std::clamp(disappearing.difficulty, 0, 3);
    disappearing.duration_s = std::clamp(disappearing.duration_s, 4, 20);
    disappearing.frequency = std::clamp(disappearing.frequency, 0, 2);
    disappearing.warning_s = std::clamp(disappearing.warning_s, 1, 5);
    sudden_death.difficulty = std::clamp(sudden_death.difficulty, 0, 3);
    sudden_death.lives = std::clamp(sudden_death.lives, 1, 5);
    sudden_death.recovery_streak = std::clamp(sudden_death.recovery_streak, 2, 5);
    combo_rush.difficulty = std::clamp(combo_rush.difficulty, 0, 2);
    combo_rush.note_threshold_pct = std::clamp(combo_rush.note_threshold_pct, 40, 90);
    combo_rush.casual_misses = std::clamp(combo_rush.casual_misses, 1, 4);
    mystery.reveal = std::clamp(mystery.reveal, 0, 3);
    mystery.pool = std::clamp(mystery.pool, 0, 9);
    mystery.rerolls = std::clamp(mystery.rerolls, 0, 5);
    mystery.reveal_s = std::clamp(mystery.reveal_s, 3, 10);
    golden_fever.periods = std::clamp(golden_fever.periods, 1, 6);
    golden_fever.duration_s = std::clamp(golden_fever.duration_s, 8, 25);
    golden_fever.warning_s = std::clamp(golden_fever.warning_s, 2, 5);
    memory_lane.difficulty = std::clamp(memory_lane.difficulty, 0, 3);
    memory_lane.min_preview_ds = std::clamp(memory_lane.min_preview_ds, 15, 60);
    perfect.difficulty = std::clamp(perfect.difficulty, 0, 3);
    perfect.min_note_ms = std::clamp(perfect.min_note_ms, 30, 200);
    chaos.intensity = std::clamp(chaos.intensity, 0, 2);
}

bool ModifierConfig::is_valid_values() const
{
    ModifierConfig copy = *this;
    copy.sanitize();
    return copy == *this;
}

bool ModifierConfig::operator==(const ModifierConfig &o) const
{
    return enabled_mask == o.enabled_mask && seed == o.seed &&
           blind.difficulty == o.blind.difficulty &&
           disappearing.difficulty == o.disappearing.difficulty &&
           disappearing.duration_s == o.disappearing.duration_s &&
           disappearing.frequency == o.disappearing.frequency &&
           disappearing.show_live_trail == o.disappearing.show_live_trail &&
           disappearing.warning_s == o.disappearing.warning_s &&
           sudden_death.difficulty == o.sudden_death.difficulty &&
           sudden_death.lives == o.sudden_death.lives &&
           sudden_death.recovery == o.sudden_death.recovery &&
           sudden_death.recovery_streak == o.sudden_death.recovery_streak &&
           combo_rush.difficulty == o.combo_rush.difficulty &&
           combo_rush.note_threshold_pct == o.combo_rush.note_threshold_pct &&
           combo_rush.casual_misses == o.combo_rush.casual_misses &&
           mystery.reveal == o.mystery.reveal && mystery.pool == o.mystery.pool &&
           mystery.rerolls == o.mystery.rerolls && mystery.reveal_s == o.mystery.reveal_s &&
           golden_fever.periods == o.golden_fever.periods &&
           golden_fever.duration_s == o.golden_fever.duration_s &&
           golden_fever.warning_s == o.golden_fever.warning_s &&
           memory_lane.difficulty == o.memory_lane.difficulty &&
           memory_lane.min_preview_ds == o.memory_lane.min_preview_ds &&
           perfect.difficulty == o.perfect.difficulty &&
           perfect.min_note_ms == o.perfect.min_note_ms && chaos.intensity == o.chaos.intensity &&
           chaos.final_challenge == o.chaos.final_challenge;
}

CompatResult check_pair(ModifierId a, ModifierId b, const ModifierConfig &cfg)
{
    if (a == b)
        return {};
    // Normalize ordering.
    if (int(a) > int(b))
        std::swap(a, b);

    if (a == ModifierId::blind && b == ModifierId::memory_lane)
        return {false, false,
                "Blind Karaoke and Memory Lane both control lyric visibility. Enable only one."};

    if (a == ModifierId::blind && b == ModifierId::disappearing)
    {
        if (cfg.blind.difficulty == int(Diff::expert) &&
            cfg.disappearing.difficulty == int(Diff::expert))
            return {false, false,
                    "Expert Blind Karaoke with Expert Disappearing Notes removes all guidance."};
        return {true, true,
                "Allowed, but both lyrics and pitch guidance can be partially hidden together."};
    }

    if (a == ModifierId::combo_rush && b == ModifierId::perfect)
        return {true, true,
                "Perfect or Nothing gates note credit; Combo Rush multiplies qualifying notes."};

    if (b == ModifierId::chaos && definition(a).chaos_eligible)
        return {false, false,
                string("Chaos Mode schedules ") + definition(a).name +
                    " automatically. Disable one or the other."};

    return {};
}

CompatResult check_mode(ModifierId id, std::optional<game::Mode> mode, int last_format)
{
    if (!mode.has_value())
        return {}; // Ordinary local karaoke supports all 9 modifiers.

    switch (*mode)
    {
    case game::Mode::pass:
        if (id == ModifierId::sudden_death)
            return {true, true, "Lives are tracked per singer across their assigned turns."};
        return {};
    case game::Mode::duel:
        return {};
    case game::Mode::battle:
        if (id == ModifierId::sudden_death)
            return {true, true, "Lives are tracked per singer across their assigned sections."};
        return {};
    case game::Mode::king:
        return {};
    case game::Mode::last:
        if (id == ModifierId::sudden_death)
        {
            if (last_format == 1) // Lives format
                return {false, false,
                        "Last Singer Standing (Lives) already has a lives system. Choose Classic "
                        "or Knockout format to combine with Sudden Death."};
            return {true, true,
                    "In-song Sudden Death affects performance survival; round elimination still "
                    "decides survivors."};
        }
        if (id == ModifierId::combo_rush)
            return {true, true, "Combo scores are normalized over each singer's eligible notes."};
        if (id == ModifierId::chaos)
            return {true, true,
                    "Every singer in the round faces the same deterministic Chaos schedule."};
        return {};
    case game::Mode::save_show:
        if (id == ModifierId::sudden_death)
            return {true, true,
                    "Shared team lives apply alongside crowd energy; no individual singer is "
                    "silently eliminated."};
        if (id == ModifierId::golden_fever)
            return {true, true,
                    "Golden Fever boosts crowd energy without double-counting existing golden "
                    "notes."};
        return {};
    case game::Mode::harmony:
        if (id == ModifierId::sudden_death)
            return {true, true,
                    "Shared team lives apply across the ensemble without eliminating individual "
                    "singers."};
        if (id == ModifierId::mystery)
            return {true, true,
                    "Mystery Song selects only charts with eligible harmony vocal tracks."};
        return {};
    case game::Mode::relay:
        if (id == ModifierId::sudden_death)
            return {true, true,
                    "Shared team lives are tracked across relay turns so nobody is silently "
                    "removed."};
        if (id == ModifierId::combo_rush)
            return {
                true, true,
                "Combo Rush builds a continuous shared team combo across microphone handovers."};
        return {};
    }
    return {};
}

CompatResult can_enable(const ModifierConfig &cfg, ModifierId id, std::optional<game::Mode> mode,
                        int last_format)
{
    auto m = check_mode(id, mode, last_format);
    if (!m.ok)
        return m;
    for (int i = 0; i < kModifierCount; ++i)
    {
        if (i == int(id) || !cfg.has(ModifierId(i)))
            continue;
        auto p = check_pair(id, ModifierId(i), cfg);
        if (!p.ok)
            return p;
    }
    return m;
}

ValidationReport validate(const ModifierConfig &cfg, std::optional<game::Mode> mode,
                          int last_format)
{
    ValidationReport rep;
    if (!cfg.is_valid_values())
        rep.errors.push_back("One or more modifier settings are out of range.");
    const auto ids = cfg.active_ids();
    for (auto id : ids)
    {
        auto m = check_mode(id, mode, last_format);
        if (!m.ok)
            rep.errors.push_back(m.reason);
        else if (m.conditional && !m.reason.empty())
            rep.warnings.push_back(m.reason);
    }
    for (std::size_t i = 0; i < ids.size(); ++i)
    {
        for (std::size_t j = i + 1; j < ids.size(); ++j)
        {
            auto p = check_pair(ids[i], ids[j], cfg);
            if (!p.ok)
                rep.errors.push_back(p.reason);
            else if (p.conditional && !p.reason.empty())
                rep.warnings.push_back(p.reason);
        }
    }
    return rep;
}

const vector<ChallengePreset> &builtin_presets()
{
    static const vector<ChallengePreset> kPresets = []
    {
        vector<ChallengePreset> list;

        {
            ChallengePreset p{"classic", "Classic Karaoke", "All modifiers disabled.", true, {}};
            list.push_back(std::move(p));
        }
        {
            ModifierConfig c;
            c.set(ModifierId::blind, true);
            c.blind.difficulty = int(Diff::normal);
            list.push_back({"memory_test", "Memory Test",
                            "Blind Karaoke with missing phrases and normal pitch guidance.", true,
                            c});
        }
        {
            ModifierConfig c;
            c.set(ModifierId::disappearing, true);
            c.disappearing.difficulty = int(Diff::normal);
            c.disappearing.show_live_trail = false;
            list.push_back({"sing_by_ear", "Sing By Ear",
                            "Disappearing Notes with reduced pitch guidance and normal lyrics.",
                            true, c});
        }
        {
            ModifierConfig c;
            c.set(ModifierId::combo_rush, true);
            c.set(ModifierId::golden_fever, true);
            list.push_back({"arcade_night", "Arcade Night",
                            "Combo Rush multipliers paired with Golden Fever bonus sections.", true,
                            c});
        }
        {
            ModifierConfig c;
            c.set(ModifierId::sudden_death, true);
            c.sudden_death.lives = 3;
            c.sudden_death.difficulty = int(Diff::normal);
            list.push_back(
                {"survival", "Survival", "Sudden Death with 3 lives and line recovery.", true, c});
        }
        {
            ModifierConfig c;
            c.set(ModifierId::perfect, true);
            c.perfect.difficulty = int(Diff::hard);
            list.push_back({"perfectionist", "Perfectionist",
                            "Perfect or Nothing at strict 90% accuracy threshold.", true, c});
        }
        {
            ModifierConfig c;
            c.set(ModifierId::mystery, true);
            c.mystery.reveal = int(MysteryReveal::classic);
            c.mystery.pool = int(MysteryPool::all);
            list.push_back({"mystery_night", "Mystery Night",
                            "Mystery Song selection with progressive clue reveal.", true, c});
        }
        {
            ModifierConfig c;
            c.set(ModifierId::chaos, true);
            c.chaos.intensity = int(ChaosIntensity::extreme);
            c.chaos.final_challenge = true;
            c.set(ModifierId::mystery, true);
            c.mystery.reveal = int(MysteryReveal::classic);
            list.push_back({"absolute_chaos", "Absolute Chaos",
                            "Extreme Chaos Mode combined with Mystery Song.", true, c});
        }
        return list;
    }();
    return kPresets;
}

bool PresetStore::save_preset(const string &name, const string &description,
                              const ModifierConfig &cfg)
{
    const string clean = trim_name(name);
    if (clean.empty() || custom_presets.size() >= kMaxCustomPresets)
        return false;
    ChallengePreset p;
    p.id = "custom_" + std::to_string(next_id_++);
    p.name = clean;
    p.description = description.empty() ? cfg.summary() : description;
    p.builtin = false;
    p.config = cfg;
    p.config.sanitize();
    custom_presets.push_back(std::move(p));
    return true;
}

bool PresetStore::rename_preset(const string &id, const string &new_name)
{
    const string clean = trim_name(new_name);
    if (clean.empty())
        return false;
    for (auto &p : custom_presets)
        if (p.id == id && !p.builtin)
        {
            p.name = clean;
            return true;
        }
    return false;
}

bool PresetStore::update_preset(const string &id, const ModifierConfig &cfg)
{
    for (auto &p : custom_presets)
        if (p.id == id && !p.builtin)
        {
            p.config = cfg;
            p.config.sanitize();
            p.description = p.config.summary();
            return true;
        }
    return false;
}

bool PresetStore::delete_preset(const string &id)
{
    const auto it =
        std::find_if(custom_presets.begin(), custom_presets.end(),
                     [&](const ChallengePreset &p) { return p.id == id && !p.builtin; });
    if (it == custom_presets.end())
        return false;
    custom_presets.erase(it);
    return true;
}

void PresetStore::restore_defaults()
{
    custom_presets.clear();
    last_config.clear();
}

bool PresetStore::record_result(const ChallengeRecord &rec)
{
    if (rec.song_id.empty())
        return false;
    for (auto &existing : records)
    {
        if (existing.player_id == rec.player_id && existing.song_id == rec.song_id &&
            existing.config_hash == rec.config_hash && existing.difficulty == rec.difficulty &&
            existing.scoring_version == rec.scoring_version)
        {
            if (rec.challenge_score > existing.challenge_score)
            {
                existing = rec;
                return true;
            }
            return false;
        }
    }
    records.push_back(rec);
    if (records.size() > kMaxChallengeRecords)
        records.erase(records.begin());
    return true;
}

const ChallengeRecord *PresetStore::best_for(int player_id, const string &song_id,
                                             const ModifierConfig &cfg, int difficulty) const
{
    const std::uint64_t h = cfg.config_hash();
    for (const auto &r : records)
        if (r.player_id == player_id && r.song_id == song_id && r.config_hash == h &&
            r.difficulty == difficulty && r.scoring_version == kModifierScoringVersion)
            return &r;
    return nullptr;
}

bool PresetStore::save(::karaoke::FileSystem &fs, const string &path) const
{
    Writer w;
    w.data = string(kMagic);
    w(next_id_, last_config, custom_presets, records);
    const unsigned sum = checksum32(w.data);
    w(sum);
    return w.data.size() <= kMaxFileBytes && fs.write_file_atomic(path, w.data);
}

bool PresetStore::load(::karaoke::FileSystem &fs, const string &path)
{
    string data;
    if (!fs.read_file(path, kMaxFileBytes, data) || !data.starts_with(kMagic))
        return false;
    Reader r{std::string_view(data).substr(kMagic.size())};
    std::uint32_t next_id = 1;
    ModifierConfig last;
    vector<ChallengePreset> presets;
    vector<ChallengeRecord> recs;
    r(next_id, last, presets, recs);
    const unsigned expected =
        checksum32(std::string_view(data).substr(0, data.size() - r.data.size()));
    unsigned sum = 0;
    r(sum);
    if (!r.ok || !r.data.empty() || sum != expected)
        return false;
    if (presets.size() > kMaxCustomPresets || recs.size() > kMaxChallengeRecords)
        return false;
    last.sanitize();
    for (auto &p : presets)
        p.config.sanitize();
    next_id_ = std::max<std::uint32_t>(1, next_id);
    last_config = std::move(last);
    custom_presets = std::move(presets);
    records = std::move(recs);
    return true;
}

} // namespace hui::app::mods
