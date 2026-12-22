// GoldenNote - Championship round planner (League, Party Decathlon, Custom, substitutions).
// Copyright (C) 2026 GoldenNote contributors
// SPDX-License-Identifier: GPL-3.0-or-later

#include "app/championship_planner.hpp"

#include <algorithm>
#include <array>

namespace hui::app::champ
{
namespace
{
std::uint32_t mod_bit(mods::ModifierId id)
{
    return 1u << int(id);
}

bool round_compatible(RoundType type, int participants, int mics, bool team_mode)
{
    switch (type)
    {
    case RoundType::standard:
    case RoundType::modifier_challenge:
    case RoundType::mystery_song:
    case RoundType::chaos_challenge:
        return participants >= 1 && mics >= 1;
    case RoundType::pass_mic:
    case RoundType::relay_karaoke:
        return participants >= 2 && mics >= 1;
    case RoundType::golden_duel:
        return participants >= 2 && mics >= 2;
    case RoundType::battle_bands:
        return participants >= 4 && mics >= 1 && team_mode;
    case RoundType::king_stage:
        return participants >= 3 && mics >= 2;
    case RoundType::last_standing:
        return participants >= 3 && mics >= 1;
    case RoundType::save_show:
        return participants >= 1 && mics >= 1;
    case RoundType::perfect_harmony:
        return participants >= 2 && participants <= 4 && mics >= 2 &&
               (mics >= participants || (participants == 4 && mics == 2));
    }
    return false;
}

std::uint32_t sanitize_modifier_mask(std::uint32_t mask, game::Mode mode)
{
    if (mask == 0)
        return 0;
    mods::ModifierConfig cfg;
    for (int i = 0; i < mods::kModifierCount; ++i)
    {
        if (mask & (1u << i))
        {
            const auto id = mods::ModifierId(i);
            if (mods::can_enable(cfg, id, mode, 0).ok)
                cfg.set(id, true);
        }
    }
    return cfg.enabled_mask;
}

string default_label_for(RoundType type, std::uint32_t mask, bool is_finale)
{
    if (is_finale)
        return "Grand Finale";
    if (type == RoundType::modifier_challenge && mask != 0)
    {
        for (int i = 0; i < mods::kModifierCount; ++i)
            if (mask & (1u << i))
                return string(mods::definition(mods::ModifierId(i)).name) + " Challenge";
    }
    return round_type_name(type);
}

} // namespace

game::Mode game_mode_for_round(RoundType type)
{
    switch (type)
    {
    case RoundType::standard:
    case RoundType::modifier_challenge:
    case RoundType::mystery_song:
    case RoundType::chaos_challenge:
    case RoundType::pass_mic:
        return game::Mode::pass;
    case RoundType::golden_duel:
        return game::Mode::duel;
    case RoundType::battle_bands:
        return game::Mode::battle;
    case RoundType::king_stage:
        return game::Mode::king;
    case RoundType::last_standing:
        return game::Mode::last;
    case RoundType::save_show:
        return game::Mode::save_show;
    case RoundType::perfect_harmony:
        return game::Mode::harmony;
    case RoundType::relay_karaoke:
        return game::Mode::relay;
    }
    return game::Mode::pass;
}

bool validate_or_substitute_round(PlannedRound &round, int participant_count, int available_mics,
                                  bool team_mode)
{
    if (round_compatible(round.type, participant_count, available_mics, team_mode))
    {
        round.game_mode = game_mode_for_round(round.type);
        round.modifier_mask = sanitize_modifier_mask(round.modifier_mask, round.game_mode);
        return false; // no substitution needed
    }

    const string orig = round_type_name(round.type);
    if (round.type == RoundType::perfect_harmony)
    {
        round.type = (participant_count >= 2) ? RoundType::relay_karaoke : RoundType::save_show;
        round.substitution_note = orig + " replaced with " + round_type_name(round.type) +
                                  (available_mics < 2 ? " (needs 2+ independent microphones)"
                                                      : " (supports 2-4 singers)");
    }
    else if (round.type == RoundType::golden_duel || round.type == RoundType::king_stage)
    {
        round.type = (participant_count >= 2) ? RoundType::pass_mic : RoundType::standard;
        round.substitution_note =
            orig + " replaced with " + round_type_name(round.type) + " (needs 2+ microphones)";
    }
    else if (round.type == RoundType::battle_bands)
    {
        round.type = (participant_count >= 2) ? RoundType::pass_mic : RoundType::standard;
        round.substitution_note = orig + " replaced with " + round_type_name(round.type) +
                                  " (requires 4+ singers in team mode)";
    }
    else if (round.type == RoundType::last_standing)
    {
        round.type = RoundType::pass_mic;
        round.substitution_note = orig + " replaced with Pass the Mic (requires 3+ singers)";
    }
    else
    {
        round.type = RoundType::standard;
        round.substitution_note = orig + " replaced with Standard Karaoke";
    }

    round.substituted = true;
    round.game_mode = game_mode_for_round(round.type);
    round.modifier_mask = sanitize_modifier_mask(round.modifier_mask, round.game_mode);
    if (round.label.empty() || round.label == orig)
        round.label = round_type_name(round.type);
    return true;
}

bool plan_championship_rounds(Session &s, int available_mics)
{
    const int n = int(s.members.size());
    if (n < 1 || n > kMaxParticipants)
        return false;

    s.plan.clear();
    const int base_diff = std::clamp(s.config.difficulty, 0, 3);
    const int finale_w =
        s.config.double_finale ? std::clamp(s.config.finale_weight_pct, 100, 200) : 100;

    if (s.config.format == Format::league)
    {
        const int rounds = std::clamp(s.config.round_count, 2, kMaxCustomRounds);
        static constexpr std::array<std::pair<RoundType, std::uint32_t>, 7> kChallengeCycle = {{
            {RoundType::standard, 0},
            {RoundType::modifier_challenge, 1u << int(mods::ModifierId::blind)},
            {RoundType::modifier_challenge, 1u << int(mods::ModifierId::disappearing)},
            {RoundType::mystery_song, 1u << int(mods::ModifierId::mystery)},
            {RoundType::modifier_challenge, 1u << int(mods::ModifierId::combo_rush)},
            {RoundType::modifier_challenge, 1u << int(mods::ModifierId::golden_fever)},
            {RoundType::chaos_challenge, 1u << int(mods::ModifierId::chaos)},
        }};

        for (int i = 0; i < rounds; ++i)
        {
            PlannedRound pr;
            pr.index = i;
            pr.difficulty = base_diff;
            pr.is_finale = (i == rounds - 1);
            pr.weight_pct = pr.is_finale ? finale_w : 100;

            if (s.config.league_variant == LeagueVariant::challenge)
            {
                const auto &[rt, mask] = kChallengeCycle[std::size_t(i) % kChallengeCycle.size()];
                pr.type = rt;
                pr.modifier_mask = mask;
            }
            else
            {
                pr.type = RoundType::standard;
                pr.modifier_mask = 0;
            }
            pr.game_mode = game_mode_for_round(pr.type);
            pr.modifier_mask = sanitize_modifier_mask(pr.modifier_mask, pr.game_mode);
            pr.label = default_label_for(pr.type, pr.modifier_mask, pr.is_finale);
            validate_or_substitute_round(pr, n, available_mics, s.config.team_mode);
            s.plan.push_back(std::move(pr));
        }
        return true;
    }

    if (s.config.format == Format::decathlon)
    {
        const int rounds = decathlon_preset_rounds(s.config.decathlon_preset);
        const bool chaos_heavy = (s.config.decathlon_preset == DecathlonPreset::chaos_championship);

        // Curated candidate pool tailored for variety and zero consecutive incompatible modes.
        struct Candidate
        {
            RoundType type;
            std::uint32_t mask;
            bool coop_bonus;
        };
        vector<Candidate> pool;
        if (chaos_heavy)
        {
            pool = {
                {RoundType::modifier_challenge, mod_bit(mods::ModifierId::blind), false},
                {RoundType::chaos_challenge, mod_bit(mods::ModifierId::chaos), false},
                {RoundType::mystery_song, mod_bit(mods::ModifierId::mystery), false},
                {RoundType::modifier_challenge, mod_bit(mods::ModifierId::disappearing), false},
                {RoundType::modifier_challenge, mod_bit(mods::ModifierId::combo_rush), false},
                {RoundType::modifier_challenge, mod_bit(mods::ModifierId::golden_fever), false},
                {RoundType::modifier_challenge, mod_bit(mods::ModifierId::perfect), false},
                {RoundType::save_show, mod_bit(mods::ModifierId::chaos), true},
            };
        }
        else
        {
            pool = {
                {RoundType::standard, 0, false},
                {RoundType::pass_mic, 0, false},
                {RoundType::modifier_challenge, mod_bit(mods::ModifierId::combo_rush), false},
                {RoundType::mystery_song, mod_bit(mods::ModifierId::mystery), false},
                {RoundType::last_standing, 0, false},
                {RoundType::save_show, 0, true},
                {RoundType::modifier_challenge, mod_bit(mods::ModifierId::blind), false},
                {RoundType::king_stage, 0, false},
                {RoundType::relay_karaoke, 0, true},
                {RoundType::chaos_challenge, mod_bit(mods::ModifierId::chaos), false},
                {RoundType::golden_duel, 0, false},
                {RoundType::battle_bands, 0, false},
                {RoundType::perfect_harmony, 0, true},
                {RoundType::modifier_challenge, mod_bit(mods::ModifierId::golden_fever), false},
            };
        }

        // Filter to compatible candidates for current singers & microphones.
        vector<Candidate> eligible;
        for (const auto &c : pool)
            if (round_compatible(c.type, n, available_mics, s.config.team_mode))
                eligible.push_back(c);
        if (eligible.empty())
            eligible.push_back({RoundType::standard, 0, false});

        // Deterministic seeded shuffle of middle rounds while keeping Round 1 welcoming and
        // placing at most one cooperative bonus round per 4 rounds.
        for (int i = 0; i < rounds; ++i)
        {
            PlannedRound pr;
            pr.index = i;
            pr.difficulty = base_diff;
            pr.is_finale = (i == rounds - 1);
            pr.weight_pct = pr.is_finale ? finale_w : 100;

            if (i == 0 && !chaos_heavy)
            {
                pr.type = RoundType::standard;
                pr.modifier_mask = 0;
            }
            else if (pr.is_finale)
            {
                // Finale is a fair, full-participation showcase (with Chaos in Chaos preset).
                pr.type = chaos_heavy ? RoundType::chaos_challenge : RoundType::standard;
                pr.modifier_mask = chaos_heavy ? mod_bit(mods::ModifierId::chaos)
                                               : mod_bit(mods::ModifierId::golden_fever);
            }
            else
            {
                // Pick an eligible round that avoids repeating the immediately previous round type.
                const bool has_prev = !s.plan.empty();
                const RoundType prev_type = has_prev ? s.plan.back().type : RoundType::standard;
                const bool prev_coop = has_prev && s.plan.back().is_coop_bonus;
                std::size_t pick = std::size_t(s.random(std::uint32_t(eligible.size())));
                if (has_prev)
                {
                    for (std::size_t tries = 0; tries < eligible.size(); ++tries)
                    {
                        const auto &cand = eligible[(pick + tries) % eligible.size()];
                        if (cand.type == prev_type)
                            continue;
                        if (cand.coop_bonus && prev_coop)
                            continue;
                        pick = (pick + tries) % eligible.size();
                        break;
                    }
                }
                const auto &chosen = eligible[pick];
                pr.type = chosen.type;
                pr.modifier_mask = chosen.mask;
                pr.is_coop_bonus = chosen.coop_bonus;
            }

            pr.game_mode = game_mode_for_round(pr.type);
            pr.modifier_mask = sanitize_modifier_mask(pr.modifier_mask, pr.game_mode);
            pr.label = default_label_for(pr.type, pr.modifier_mask, pr.is_finale);
            validate_or_substitute_round(pr, n, available_mics, s.config.team_mode);
            s.plan.push_back(std::move(pr));
        }
        return true;
    }

    if (s.config.format == Format::custom)
    {
        if (s.config.custom_rounds.empty())
            return false;
        const std::size_t count =
            std::min<std::size_t>(s.config.custom_rounds.size(), std::size_t(kMaxCustomRounds));
        for (std::size_t i = 0; i < count; ++i)
        {
            PlannedRound pr = s.config.custom_rounds[i];
            pr.index = int(i);
            pr.difficulty = std::clamp(pr.difficulty, 0, 3);
            pr.is_finale = (i + 1 == count);
            if (pr.is_finale && s.config.double_finale && pr.weight_pct <= 100)
                pr.weight_pct = finale_w;
            pr.weight_pct = std::clamp(pr.weight_pct, 50, 250);
            pr.game_mode = game_mode_for_round(pr.type);
            pr.modifier_mask = sanitize_modifier_mask(pr.modifier_mask, pr.game_mode);
            if (pr.label.empty())
                pr.label = default_label_for(pr.type, pr.modifier_mask, pr.is_finale);
            validate_or_substitute_round(pr, n, available_mics, s.config.team_mode);
            s.plan.push_back(std::move(pr));
        }
        return true;
    }

    return false;
}

string preview_round_label(const PlannedRound &round)
{
    string out = round.label.empty() ? string(round_type_name(round.type)) : round.label;
    if (round.type == RoundType::mystery_song ||
        (round.modifier_mask & (1u << int(mods::ModifierId::mystery))))
    {
        // Never leak Mystery Song title or artist in previews!
        if (out.find("Mystery") == string::npos)
            out += " (Mystery Song)";
    }
    if (round.is_finale && round.weight_pct > 100)
    {
        out += " · " + std::to_string(round.weight_pct / 100) + "." +
               std::to_string((round.weight_pct % 100) / 10) + "x pts";
    }
    return out;
}

} // namespace hui::app::champ
