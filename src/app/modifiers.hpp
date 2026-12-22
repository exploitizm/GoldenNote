// GoldenNote - Gameplay modifiers: definitions, configuration, compatibility and presets.
// Copyright (C) 2026 GoldenNote contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// Platform-neutral modifier framework shared by ordinary local karaoke, Phase 3A party games,
// persistence, phone companion and UI. Modifiers are optional and disabled by default: when
// ModifierConfig::any() is false, standard scoring and personal best rules are untouched.

#pragma once

#include <array>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace karaoke
{
class FileSystem;
}

namespace hui::app::game
{
enum class Mode;
}

namespace hui::app::mods
{
using std::string;
using std::vector;

inline constexpr int kModifierScoringVersion = 1;
inline constexpr std::size_t kMaxCustomPresets = 24;
inline constexpr std::size_t kMaxChallengeRecords = 200;

enum class ModifierId : int
{
    blind = 0,        // Blind Karaoke: progressive lyric hiding
    disappearing = 1, // Disappearing Notes: periodic pitch guidance hiding
    sudden_death = 2, // Sudden Death: limited lives lost on poor lines
    combo_rush = 3,   // Combo Rush: arcade multiplier on consecutive good notes
    mystery = 4,      // Mystery Song: hidden song identity with progressive clues
    golden_fever = 5, // Golden Fever: scheduled double-weight note windows
    memory_lane = 6,  // Memory Lane: preview upcoming phrase, then hide while singing
    perfect = 7,      // Perfect or Nothing: only high-accuracy notes score
    chaos = 8,        // Chaos Mode: deterministic dynamic modifier scheduler
};
inline constexpr int kModifierCount = 9;

enum class Category : int
{
    visual,
    scoring,
    survival,
    selection,
    director,
};

enum class Diff : int
{
    easy = 0,
    normal = 1,
    hard = 2,
    expert = 3,
};

enum class ComboDiff : int
{
    casual = 0,
    standard = 1,
    hardcore = 2,
};

enum class ChaosIntensity : int
{
    mild = 0,
    party = 1,
    extreme = 2,
};

enum class MysteryReveal : int
{
    classic = 0,
    instant = 1,
    gamble = 2,
    blind_start = 3,
};

enum class MysteryPool : int
{
    all = 0,
    favourites = 1,
    filtered = 2,
    language = 3,
    decade = 4,
    genre = 5,
    duration = 6,
    duets = 7,
    never_played = 8,
    party_queue = 9,
};

struct Definition
{
    ModifierId id;
    const char *key;
    const char *name;
    const char *short_name;
    const char *description;
    const char *scoring_note;
    Category category;
    std::uint32_t accent;
    std::uint32_t accent2;
    bool chaos_eligible; // May be scheduled dynamically mid-song by Chaos Director.
};

const std::array<Definition, kModifierCount> &definitions();
const Definition &definition(ModifierId id);
std::optional<ModifierId> find_by_key(std::string_view key);
const char *category_name(Category cat);
const char *diff_name(int d);
const char *combo_diff_name(int d);
const char *chaos_intensity_name(int i);
const char *mystery_reveal_name(int r);
const char *mystery_pool_name(int p);

// Per-modifier configuration structs. All integers for locale-free serialization.
struct BlindSettings
{
    int difficulty = int(Diff::normal); // 0 words, 1 phrases, 2 lines, 3 no lyrics
    template <class A> void fields(A &a)
    {
        a(difficulty);
    }
};

struct DisappearingSettings
{
    int difficulty = int(Diff::normal); // 0..3
    int duration_s = 12;                // 4..20 seconds hidden
    int frequency = 1;                  // 0 low, 1 medium, 2 high
    bool show_live_trail = true;
    int warning_s = 3; // 1..5 seconds advance warning
    template <class A> void fields(A &a)
    {
        a(difficulty, duration_s, frequency, show_live_trail, warning_s);
    }
};

struct SuddenDeathSettings
{
    int difficulty = int(Diff::normal); // 0:25%, 1:45%, 2:65%, 3:80%
    int lives = 3;                      // 1..5
    bool recovery = true;               // restore 1 life after recovery_streak excellent lines
    int recovery_streak = 3;            // 2..5
    template <class A> void fields(A &a)
    {
        a(difficulty, lives, recovery, recovery_streak);
    }
};

struct ComboRushSettings
{
    int difficulty = int(ComboDiff::standard); // 0 casual, 1 standard, 2 hardcore
    int note_threshold_pct = 60;               // 40..90
    int casual_misses = 2;                     // 1..4 mistakes before break in casual
    template <class A> void fields(A &a)
    {
        a(difficulty, note_threshold_pct, casual_misses);
    }
};

struct MysterySettings
{
    int reveal = int(MysteryReveal::classic); // 0..3
    int pool = int(MysteryPool::all);         // 0..9
    int rerolls = 2;                          // 0..5 (used in Gamble mode)
    int reveal_s = 5;                         // 3..10 seconds
    template <class A> void fields(A &a)
    {
        a(reveal, pool, rerolls, reveal_s);
    }
};

struct GoldenFeverSettings
{
    int periods = 3;     // 1..6 scheduled periods
    int duration_s = 14; // 8..25 seconds per period
    int warning_s = 3;   // 2..5 seconds advance warning
    template <class A> void fields(A &a)
    {
        a(periods, duration_s, warning_s);
    }
};

struct MemoryLaneSettings
{
    int difficulty = int(Diff::normal); // 0..3
    int min_preview_ds = 30;            // deciseconds: 15..60 (1.5s..6.0s)
    template <class A> void fields(A &a)
    {
        a(difficulty, min_preview_ds);
    }
};

struct PerfectSettings
{
    int difficulty = int(Diff::normal); // 0:70%, 1:80%, 2:90%, 3:95%
    int min_note_ms = 60;               // 30..200 ms minimum eligible note duration
    template <class A> void fields(A &a)
    {
        a(difficulty, min_note_ms);
    }
};

struct ChaosSettings
{
    int intensity = int(ChaosIntensity::party); // 0 mild, 1 party, 2 extreme
    bool final_challenge = true;
    template <class A> void fields(A &a)
    {
        a(intensity, final_challenge);
    }
};

// Threshold helpers tuned for the existing GoldenNote scorer.
int sudden_death_threshold_pct(const SuddenDeathSettings &s);
int perfect_threshold_pct(const PerfectSettings &s);
int combo_threshold_pct(const ComboRushSettings &s);

struct ModifierConfig
{
    std::uint32_t enabled_mask = 0;
    std::uint64_t seed = 0; // 0 = derive deterministically from song/session
    BlindSettings blind;
    DisappearingSettings disappearing;
    SuddenDeathSettings sudden_death;
    ComboRushSettings combo_rush;
    MysterySettings mystery;
    GoldenFeverSettings golden_fever;
    MemoryLaneSettings memory_lane;
    PerfectSettings perfect;
    ChaosSettings chaos;

    static constexpr std::uint32_t bit(ModifierId id)
    {
        return 1u << static_cast<unsigned>(id);
    }
    bool has(ModifierId id) const
    {
        return (enabled_mask & bit(id)) != 0;
    }
    void set(ModifierId id, bool on)
    {
        if (on)
            enabled_mask |= bit(id);
        else
            enabled_mask &= ~bit(id);
    }
    bool toggle(ModifierId id)
    {
        const bool next = !has(id);
        set(id, next);
        return next;
    }
    bool any() const
    {
        return (enabled_mask & ((1u << kModifierCount) - 1u)) != 0;
    }
    void clear()
    {
        enabled_mask = 0;
    }
    int active_count() const;
    vector<ModifierId> active_ids() const;
    // True when standard personal bests are protected (all gameplay modifiers except pure UI).
    bool excludes_standard_records() const
    {
        return any();
    }
    // Stable compact hash for distinguishing challenge record buckets.
    std::uint64_t config_hash() const;
    // Human-readable one-line summary (e.g. "Blind Karaoke · Combo Rush").
    string summary() const;
    // Clamp all numeric fields into valid ranges.
    void sanitize();
    bool is_valid_values() const;

    bool operator==(const ModifierConfig &other) const;
    bool operator!=(const ModifierConfig &other) const
    {
        return !(*this == other);
    }

    template <class A> void fields(A &a)
    {
        a(enabled_mask, seed, blind, disappearing, sudden_death, combo_rush, mystery, golden_fever,
          memory_lane, perfect, chaos);
    }
};

struct CompatResult
{
    bool ok = true;           // false = blocked / incompatible
    bool conditional = false; // true = allowed with explicit interaction rule
    string reason;
};

// Check compatibility between two modifiers.
CompatResult check_pair(ModifierId a, ModifierId b, const ModifierConfig &cfg = {});
// Check compatibility of a modifier with ordinary karaoke (nullopt) or a Phase 3A game mode.
CompatResult check_mode(ModifierId id, std::optional<game::Mode> mode, int last_format = 0);
// Full validation of a configuration against a mode (empty issues => ok to play).
struct ValidationReport
{
    vector<string> errors;
    vector<string> warnings;
    bool ok() const
    {
        return errors.empty();
    }
};
ValidationReport validate(const ModifierConfig &cfg, std::optional<game::Mode> mode = std::nullopt,
                          int last_format = 0);

// Returns true if toggling `id` on is allowed with the current config and mode.
CompatResult can_enable(const ModifierConfig &cfg, ModifierId id,
                        std::optional<game::Mode> mode = std::nullopt, int last_format = 0);

// Built-in and custom challenge presets.
struct ChallengePreset
{
    string id;
    string name;
    string description;
    bool builtin = false;
    ModifierConfig config;

    template <class A> void fields(A &a)
    {
        a(id, name, description, builtin, config);
    }
};

const vector<ChallengePreset> &builtin_presets();

// Challenge personal best record stored separately from standard high scores.
struct ChallengeRecord
{
    int player_id = 0; // 0 for default/shared local player
    string song_id;
    std::uint64_t config_hash = 0;
    std::uint32_t enabled_mask = 0;
    int difficulty = 1;
    int scoring_version = kModifierScoringVersion;
    int challenge_score = 0;
    int standard_accuracy = 0;
    int best_combo = 0;
    int perfect_notes = 0;
    bool survived = true;
    std::int64_t when = 0;

    template <class A> void fields(A &a)
    {
        a(player_id, song_id, config_hash, enabled_mask, difficulty, scoring_version,
          challenge_score, standard_accuracy, best_combo, perfect_notes, survived, when);
    }
};

// Versioned local store for custom presets and challenge records.
class PresetStore
{
  public:
    vector<ChallengePreset> custom_presets;
    vector<ChallengeRecord> records;
    ModifierConfig last_config;

    bool save_preset(const string &name, const string &description, const ModifierConfig &cfg);
    bool rename_preset(const string &id, const string &new_name);
    bool update_preset(const string &id, const ModifierConfig &cfg);
    bool delete_preset(const string &id);
    void restore_defaults();

    // Returns true if a new challenge personal best was set.
    bool record_result(const ChallengeRecord &rec);
    const ChallengeRecord *best_for(int player_id, const string &song_id, const ModifierConfig &cfg,
                                    int difficulty) const;

    bool save(::karaoke::FileSystem &fs, const string &path) const;
    bool load(::karaoke::FileSystem &fs, const string &path);

  private:
    std::uint32_t next_id_ = 1;
};

} // namespace hui::app::mods
