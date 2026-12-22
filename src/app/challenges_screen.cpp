// GoldenNote - Challenge selection, modifier configuration and presets screen.
// Copyright (C) 2026 GoldenNote contributors
// SPDX-License-Identifier: GPL-3.0-or-later

#include "app/screens.hpp"
#include "app/karaoke_layout.hpp"
#include "app/modifier_hud.hpp"
#include "app/theme.hpp"
#include "karaoke/file_system.hpp"
#include "ui/widgets.hpp"

#include <algorithm>
#include <array>
#include <optional>
#include <string>
#include <vector>

namespace hui::app
{
namespace
{
using gfx::Align;
using gfx::Color;
using gfx::DrawList;
using gfx::Rect;
using namespace mods;

std::string preset_path(const Context &c)
{
    if (c.data_root.empty())
        return {};
    return c.data_root + "/challenges.dat";
}

struct ModOption
{
    std::string label;
    std::string value;
};

class ChallengesScreen final : public Screen
{
    Context &c;
    ModifierConfig draft;
    int tab = 0;       // 0: Modifiers, 1: Presets
    int zone = 0;      // 0: main grid, 1: options strip (tab 0), 2: bottom bar
    int focus = 0;     // 0..8 modifier grid, or preset index
    int opt_focus = 0; // 0..N-1 option in options strip
    int bar_focus = 2; // 0: Clear all, 1: Cancel, 2: Apply, 3: Save/Restore
    int preset_scroll = 0;
    float anim_t = 0.0f;
    bool loaded = false;
    std::string status_msg;
    float status_timer = 0.0f;
    std::array<ui::Hint, 6> hint_items{};
    std::size_t hint_count = 0;

    std::optional<game::Mode> active_mode() const
    {
        if (c.challenges_return == int(kGamesScreen))
        {
            if (c.party.state.game.active())
                return c.party.state.game.mode;
            return c.party.games.draft.mode;
        }
        return std::nullopt;
    }

    int last_format() const
    {
        if (c.challenges_return == int(kGamesScreen))
        {
            if (c.party.state.game.active())
                return c.party.state.game.rules.format;
            return c.party.games.draft.rules[std::size_t(c.party.games.draft.mode)].format;
        }
        return 0;
    }

    void say(const std::string &msg)
    {
        status_msg = msg;
        status_timer = 3.2f;
    }

    void save_store()
    {
        const std::string p = preset_path(c);
        if (p.empty())
            return;
        ::karaoke::PosixFileSystem fs;
        c.challenge_presets.save(fs, p);
    }

    static std::string deciseconds_text(int ds)
    {
        return std::to_string(ds / 10) + "." + std::to_string(ds % 10) + "s";
    }

    std::vector<ModOption> options_for(ModifierId id) const
    {
        switch (id)
        {
        case ModifierId::blind:
            return {{"Level", diff_name(draft.blind.difficulty)}};
        case ModifierId::disappearing:
        {
            static constexpr const char *kFreq[] = {"Low", "Medium", "High"};
            return {{"Level", diff_name(draft.disappearing.difficulty)},
                    {"Duration", std::to_string(draft.disappearing.duration_s) + "s"},
                    {"Frequency", kFreq[std::clamp(draft.disappearing.frequency, 0, 2)]},
                    {"Live trail", draft.disappearing.show_live_trail ? "On" : "Off"},
                    {"Warning", std::to_string(draft.disappearing.warning_s) + "s"}};
        }
        case ModifierId::sudden_death:
            return {
                {"Lives", std::to_string(draft.sudden_death.lives)},
                {"Min acc", std::to_string(sudden_death_threshold_pct(draft.sudden_death)) + "%"},
                {"Recovery", draft.sudden_death.recovery ? "On" : "Off"},
                {"Streak", std::to_string(draft.sudden_death.recovery_streak) + " lines"}};
        case ModifierId::combo_rush:
            return {{"Mode", combo_diff_name(draft.combo_rush.difficulty)},
                    {"Note min", std::to_string(draft.combo_rush.note_threshold_pct) + "%"},
                    {"Grace", std::to_string(draft.combo_rush.casual_misses) + " misses"}};
        case ModifierId::mystery:
            return {{"Reveal", mystery_reveal_name(draft.mystery.reveal)},
                    {"Pool", mystery_pool_name(draft.mystery.pool)},
                    {"Rerolls", std::to_string(draft.mystery.rerolls)},
                    {"Countdown", std::to_string(draft.mystery.reveal_s) + "s"}};
        case ModifierId::golden_fever:
            return {{"Periods", std::to_string(draft.golden_fever.periods)},
                    {"Duration", std::to_string(draft.golden_fever.duration_s) + "s"},
                    {"Warning", std::to_string(draft.golden_fever.warning_s) + "s"}};
        case ModifierId::memory_lane:
            return {{"Level", diff_name(draft.memory_lane.difficulty)},
                    {"Preview", deciseconds_text(draft.memory_lane.min_preview_ds)}};
        case ModifierId::perfect:
            return {{"Threshold", std::to_string(perfect_threshold_pct(draft.perfect)) + "%"},
                    {"Min note", std::to_string(draft.perfect.min_note_ms) + "ms"}};
        case ModifierId::chaos:
            return {{"Intensity", chaos_intensity_name(draft.chaos.intensity)},
                    {"Final", draft.chaos.final_challenge ? "On" : "Off"}};
        }
        return {};
    }

    static int wrap_step(int cur, int delta, int lo, int hi, int step = 1)
    {
        const int next = cur + delta * step;
        if (next > hi)
            return lo;
        if (next < lo)
            return hi;
        return next;
    }

    void adjust_option(ModifierId id, int opt_idx, int delta)
    {
        switch (id)
        {
        case ModifierId::blind:
            if (opt_idx == 0)
                draft.blind.difficulty = wrap_step(draft.blind.difficulty, delta, 0, 3);
            break;
        case ModifierId::disappearing:
            if (opt_idx == 0)
                draft.disappearing.difficulty =
                    wrap_step(draft.disappearing.difficulty, delta, 0, 3);
            else if (opt_idx == 1)
                draft.disappearing.duration_s =
                    wrap_step(draft.disappearing.duration_s, delta, 4, 20, 2);
            else if (opt_idx == 2)
                draft.disappearing.frequency = wrap_step(draft.disappearing.frequency, delta, 0, 2);
            else if (opt_idx == 3)
                draft.disappearing.show_live_trail = !draft.disappearing.show_live_trail;
            else if (opt_idx == 4)
                draft.disappearing.warning_s = wrap_step(draft.disappearing.warning_s, delta, 1, 5);
            break;
        case ModifierId::sudden_death:
            if (opt_idx == 0)
                draft.sudden_death.lives = wrap_step(draft.sudden_death.lives, delta, 1, 5);
            else if (opt_idx == 1)
                draft.sudden_death.difficulty =
                    wrap_step(draft.sudden_death.difficulty, delta, 0, 3);
            else if (opt_idx == 2)
                draft.sudden_death.recovery = !draft.sudden_death.recovery;
            else if (opt_idx == 3)
                draft.sudden_death.recovery_streak =
                    wrap_step(draft.sudden_death.recovery_streak, delta, 2, 5);
            break;
        case ModifierId::combo_rush:
            if (opt_idx == 0)
                draft.combo_rush.difficulty = wrap_step(draft.combo_rush.difficulty, delta, 0, 2);
            else if (opt_idx == 1)
                draft.combo_rush.note_threshold_pct =
                    wrap_step(draft.combo_rush.note_threshold_pct, delta, 40, 90, 5);
            else if (opt_idx == 2)
                draft.combo_rush.casual_misses =
                    wrap_step(draft.combo_rush.casual_misses, delta, 1, 4);
            break;
        case ModifierId::mystery:
            if (opt_idx == 0)
                draft.mystery.reveal = wrap_step(draft.mystery.reveal, delta, 0, 3);
            else if (opt_idx == 1)
                draft.mystery.pool = wrap_step(draft.mystery.pool, delta, 0, 9);
            else if (opt_idx == 2)
                draft.mystery.rerolls = wrap_step(draft.mystery.rerolls, delta, 0, 5);
            else if (opt_idx == 3)
                draft.mystery.reveal_s = wrap_step(draft.mystery.reveal_s, delta, 3, 10);
            break;
        case ModifierId::golden_fever:
            if (opt_idx == 0)
                draft.golden_fever.periods = wrap_step(draft.golden_fever.periods, delta, 1, 6);
            else if (opt_idx == 1)
                draft.golden_fever.duration_s =
                    wrap_step(draft.golden_fever.duration_s, delta, 8, 24, 2);
            else if (opt_idx == 2)
                draft.golden_fever.warning_s = wrap_step(draft.golden_fever.warning_s, delta, 2, 5);
            break;
        case ModifierId::memory_lane:
            if (opt_idx == 0)
                draft.memory_lane.difficulty = wrap_step(draft.memory_lane.difficulty, delta, 0, 3);
            else if (opt_idx == 1)
                draft.memory_lane.min_preview_ds =
                    wrap_step(draft.memory_lane.min_preview_ds, delta, 15, 60, 5);
            break;
        case ModifierId::perfect:
            if (opt_idx == 0)
                draft.perfect.difficulty = wrap_step(draft.perfect.difficulty, delta, 0, 3);
            else if (opt_idx == 1)
                draft.perfect.min_note_ms =
                    wrap_step(draft.perfect.min_note_ms, delta, 30, 200, 10);
            break;
        case ModifierId::chaos:
            if (opt_idx == 0)
                draft.chaos.intensity = wrap_step(draft.chaos.intensity, delta, 0, 2);
            else if (opt_idx == 1)
                draft.chaos.final_challenge = !draft.chaos.final_challenge;
            break;
        }
        draft.sanitize();
        const auto rep = validate(draft, active_mode(), last_format());
        if (!rep.ok())
            say(rep.errors.front());
    }

    std::string setting_summary(ModifierId id) const
    {
        switch (id)
        {
        case ModifierId::blind:
            return std::string("Level: ") + diff_name(draft.blind.difficulty);
        case ModifierId::disappearing:
            return std::string("Level: ") + diff_name(draft.disappearing.difficulty) + " · " +
                   std::to_string(draft.disappearing.duration_s) + "s";
        case ModifierId::sudden_death:
            return std::to_string(draft.sudden_death.lives) + " lives · " +
                   std::to_string(sudden_death_threshold_pct(draft.sudden_death)) + "% min";
        case ModifierId::combo_rush:
            return std::string("Mode: ") + combo_diff_name(draft.combo_rush.difficulty);
        case ModifierId::mystery:
            return std::string("Reveal: ") + mystery_reveal_name(draft.mystery.reveal);
        case ModifierId::golden_fever:
            return std::to_string(draft.golden_fever.periods) + " periods · " +
                   std::to_string(draft.golden_fever.duration_s) + "s";
        case ModifierId::memory_lane:
            return std::string("Level: ") + diff_name(draft.memory_lane.difficulty);
        case ModifierId::perfect:
            return std::string("Level: ") + diff_name(draft.perfect.difficulty) + " (" +
                   std::to_string(perfect_threshold_pct(draft.perfect)) + "%)";
        case ModifierId::chaos:
            return chaos_intensity_name(draft.chaos.intensity);
        }
        return {};
    }

    void toggle_focused()
    {
        const auto id = ModifierId(std::clamp(focus, 0, kModifierCount - 1));
        if (draft.has(id))
        {
            draft.set(id, false);
            say(std::string(definition(id).name) + " disabled");
            return;
        }
        const auto compat = can_enable(draft, id, active_mode(), last_format());
        if (!compat.ok)
        {
            say(compat.reason);
            return;
        }
        draft.set(id, true);
        say(compat.conditional ? compat.reason : std::string(definition(id).name) + " enabled");
    }

    void cancel_and_exit()
    {
        c.nav.go_to = true;
        c.nav.screen_index = c.challenges_return;
    }

    void apply_and_exit()
    {
        const auto rep = validate(draft, active_mode(), last_format());
        if (!rep.ok())
        {
            say(rep.errors.front());
            return;
        }
        c.modifiers = draft;
        c.party.state.modifiers = draft;
        c.party.dirty = true;
        c.challenge_presets.last_config = draft;
        save_store();
        c.nav.go_to = true;
        c.nav.screen_index = c.challenges_return;
    }

    std::size_t total_presets() const
    {
        return builtin_presets().size() + c.challenge_presets.custom_presets.size();
    }

    const ChallengePreset *preset_at(std::size_t i) const
    {
        const auto &b = builtin_presets();
        if (i < b.size())
            return &b[i];
        i -= b.size();
        if (i < c.challenge_presets.custom_presets.size())
            return &c.challenge_presets.custom_presets[i];
        return nullptr;
    }

    void load_preset_at(int idx, ui::Feedback &feedback)
    {
        const auto *p = preset_at(std::size_t(std::max(0, idx)));
        if (!p)
            return;
        const auto rep = validate(p->config, active_mode(), last_format());
        if (!rep.ok())
        {
            say(rep.errors.front());
            feedback.play(audio::Cue::back);
            return;
        }
        draft = p->config;
        say("Loaded preset: " + p->name);
        feedback.play(audio::Cue::select);
    }

    void delete_custom_preset_at(int idx, ui::Feedback &feedback)
    {
        const auto *p = preset_at(std::size_t(std::max(0, idx)));
        if (!p || p->builtin)
        {
            say("Built-in presets cannot be deleted");
            feedback.play(audio::Cue::back);
            return;
        }
        const std::string name = p->name;
        if (c.challenge_presets.delete_preset(p->id))
        {
            save_store();
            const int count = int(total_presets());
            focus = std::clamp(focus, 0, std::max(0, count - 1));
            keep_preset_visible();
            say("Deleted preset: " + name);
            feedback.play(audio::Cue::select);
        }
    }

    void update_custom_preset_at(int idx, ui::Feedback &feedback)
    {
        const auto *p = preset_at(std::size_t(std::max(0, idx)));
        if (!p || p->builtin)
        {
            say("Built-in presets cannot be overwritten");
            feedback.play(audio::Cue::back);
            return;
        }
        const std::string name = p->name;
        if (c.challenge_presets.update_preset(p->id, draft))
        {
            save_store();
            say("Updated preset: " + name);
            feedback.play(audio::Cue::select);
        }
    }

    void keep_preset_visible()
    {
        const int row = focus / 2;
        if (row < preset_scroll)
            preset_scroll = row;
        if (row >= preset_scroll + 4)
            preset_scroll = row - 3;
        const int max_rows = (int(total_presets()) + 1) / 2;
        preset_scroll = std::clamp(preset_scroll, 0, std::max(0, max_rows - 4));
    }

    void activate_bar(int btn, ui::Feedback &feedback)
    {
        if (btn == 0)
        {
            draft.clear();
            say("All challenges cleared");
            feedback.play(audio::Cue::select);
        }
        else if (btn == 1)
        {
            feedback.play(audio::Cue::back);
            cancel_and_exit();
        }
        else if (btn == 2)
        {
            feedback.play(audio::Cue::select);
            apply_and_exit();
        }
        else if (btn == 3)
        {
            if (tab == 1)
            {
                c.challenge_presets.restore_defaults();
                draft.clear();
                preset_scroll = 0;
                focus = 0;
                save_store();
                say("Custom presets cleared");
                feedback.play(audio::Cue::select);
            }
            else
            {
                const int n = int(c.challenge_presets.custom_presets.size()) + 1;
                if (c.challenge_presets.save_preset("Custom Mix " + std::to_string(n),
                                                    draft.summary(), draft))
                {
                    save_store();
                    say("Saved preset: Custom Mix " + std::to_string(n));
                    feedback.play(audio::Cue::select);
                }
                else
                {
                    say("Preset limit reached");
                    feedback.play(audio::Cue::back);
                }
            }
        }
    }

    void update_hints()
    {
        hint_count = 0;
        const ui::Button ok_btn = karaoke::confirm_button(c.settings);
        const ui::Button back_btn = karaoke::back_button(c.settings);
        if (tab == 0)
        {
            if (zone == 0)
            {
                hint_items[hint_count++] = {ok_btn, "Toggle"};
                hint_items[hint_count++] = {ui::Button::square, "Options"};
            }
            else if (zone == 1)
            {
                hint_items[hint_count++] = {ok_btn, "Change"};
                hint_items[hint_count++] = {ui::Button::dpad, "Select option"};
            }
            else
            {
                hint_items[hint_count++] = {ok_btn, "Select"};
            }
            hint_items[hint_count++] = {ui::Button::r1, "Presets"};
        }
        else
        {
            hint_items[hint_count++] = {ok_btn, zone == 0 ? "Load preset" : "Select"};
            if (zone == 0)
            {
                const auto *p = preset_at(std::size_t(std::max(0, focus)));
                if (p && !p->builtin)
                {
                    hint_items[hint_count++] = {ui::Button::square, "Delete"};
                    hint_items[hint_count++] = {ui::Button::triangle, "Overwrite"};
                }
            }
            hint_items[hint_count++] = {ui::Button::l1, "Modifiers"};
        }
        hint_items[hint_count++] = {back_btn, "Cancel"};
    }

  public:
    explicit ChallengesScreen(Context &ctx) : c(ctx)
    {
    }

    const char *id() const override
    {
        return "challenges";
    }
    const char *title() const override
    {
        return "Challenges";
    }
    bool consumes_section_keys() const override
    {
        return true;
    }
    std::span<const ui::Hint> hints() const override
    {
        return {hint_items.data(), hint_count};
    }

    void enter() override
    {
        if (!loaded)
        {
            loaded = true;
            const std::string p = preset_path(c);
            if (!p.empty())
            {
                ::karaoke::PosixFileSystem fs;
                c.challenge_presets.load(fs, p);
            }
        }
        draft = (c.challenges_return == int(kGamesScreen)) ? c.party.state.modifiers : c.modifiers;
        zone = 0;
        focus = 0;
        opt_focus = 0;
        bar_focus = 2;
        tab = 0;
        preset_scroll = 0;
        status_msg.clear();
        status_timer = 0.0f;
        update_hints();
    }

    void update(const InputFrame &in, float dt, ui::Feedback &feedback) override
    {
        anim_t += dt;
        status_timer = std::max(0.0f, status_timer - dt);

        if (in.is_pressed(Action::back))
        {
            feedback.play(audio::Cue::back);
            cancel_and_exit();
            return;
        }

        if (in.is_pressed(Action::page_prev) || in.is_pressed(Action::page_next))
        {
            tab = 1 - tab;
            focus = 0;
            opt_focus = 0;
            zone = 0;
            preset_scroll = 0;
            feedback.play(audio::Cue::tab);
            update_hints();
            return;
        }

        // Pointer hover/click routing
        if (in.pointer.click)
        {
            if (in.target == 200)
            {
                tab = 0;
                focus = 0;
                opt_focus = 0;
                zone = 0;
                feedback.play(audio::Cue::tab);
                update_hints();
                return;
            }
            if (in.target == 201)
            {
                tab = 1;
                focus = 0;
                zone = 0;
                preset_scroll = 0;
                feedback.play(audio::Cue::tab);
                update_hints();
                return;
            }
            if (in.target >= 100 && in.target < 109 && tab == 0)
            {
                zone = 0;
                focus = in.target - 100;
                opt_focus = 0;
                toggle_focused();
                feedback.play(audio::Cue::select);
                update_hints();
                return;
            }
            if (in.target >= 150 && in.target < 160 && tab == 0)
            {
                zone = 1;
                opt_focus = in.target - 150;
                adjust_option(ModifierId(std::clamp(focus, 0, kModifierCount - 1)), opt_focus, 1);
                feedback.play(audio::Cue::slider);
                update_hints();
                return;
            }
            if (in.target >= 300 && in.target <= 303)
            {
                zone = 2;
                bar_focus = in.target - 300;
                activate_bar(bar_focus, feedback);
                update_hints();
                return;
            }
            if (tab == 1 && in.target >= 400 && in.target < 464)
            {
                zone = 0;
                focus = in.target - 400;
                keep_preset_visible();
                load_preset_at(focus, feedback);
                update_hints();
                return;
            }
            if (tab == 1 && in.target >= 500 && in.target < 564)
            {
                zone = 0;
                focus = in.target - 500;
                delete_custom_preset_at(focus, feedback);
                update_hints();
                return;
            }
            if (tab == 1 && in.target >= 600 && in.target < 664)
            {
                zone = 0;
                focus = in.target - 600;
                update_custom_preset_at(focus, feedback);
                update_hints();
                return;
            }
        }
        else if (in.pointer.moved && in.target >= 0)
        {
            if (tab == 0 && in.target >= 100 && in.target < 109)
            {
                zone = 0;
                if (focus != in.target - 100)
                {
                    focus = in.target - 100;
                    opt_focus = 0;
                }
            }
            else if (tab == 0 && in.target >= 150 && in.target < 160)
            {
                zone = 1;
                opt_focus = in.target - 150;
            }
            else if (in.target >= 300 && in.target <= 303)
            {
                zone = 2;
                bar_focus = in.target - 300;
            }
            else if (tab == 1 && in.target >= 400 && in.target < 464)
            {
                zone = 0;
                focus = in.target - 400;
            }
        }

        const Direction d = in.nav;
        if (zone == 2)
        {
            if (d == Direction::up)
            {
                zone = (tab == 0) ? 1 : 0;
                feedback.play(audio::Cue::focus);
            }
            else if (d == Direction::left)
            {
                bar_focus = std::max(0, bar_focus - 1);
                feedback.play(audio::Cue::focus);
            }
            else if (d == Direction::right)
            {
                bar_focus = std::min(3, bar_focus + 1);
                feedback.play(audio::Cue::focus);
            }
            else if (in.is_pressed(Action::confirm))
            {
                activate_bar(bar_focus, feedback);
            }
            update_hints();
            return;
        }

        if (tab == 0 && zone == 1)
        {
            const auto id = ModifierId(std::clamp(focus, 0, kModifierCount - 1));
            const int opt_count = int(options_for(id).size());
            opt_focus = std::clamp(opt_focus, 0, std::max(0, opt_count - 1));
            if (d == Direction::up || in.is_pressed(Action::west))
            {
                zone = 0;
                feedback.play(audio::Cue::focus);
            }
            else if (d == Direction::down)
            {
                zone = 2;
                feedback.play(audio::Cue::focus);
            }
            else if (d == Direction::left)
            {
                if (opt_focus > 0)
                {
                    --opt_focus;
                    feedback.play(audio::Cue::focus);
                }
                else
                {
                    adjust_option(id, opt_focus, -1);
                    feedback.play(audio::Cue::slider);
                }
            }
            else if (d == Direction::right)
            {
                if (opt_focus + 1 < opt_count)
                {
                    ++opt_focus;
                    feedback.play(audio::Cue::focus);
                }
                else
                {
                    adjust_option(id, opt_focus, 1);
                    feedback.play(audio::Cue::slider);
                }
            }
            else if (in.is_pressed(Action::confirm))
            {
                adjust_option(id, opt_focus, 1);
                feedback.play(audio::Cue::slider);
            }
            update_hints();
            return;
        }

        if (tab == 0)
        {
            const int row = focus / 3;
            const int col = focus % 3;
            if (d == Direction::left && col > 0)
            {
                --focus;
                opt_focus = 0;
                feedback.play(audio::Cue::focus);
            }
            else if (d == Direction::right && col < 2)
            {
                ++focus;
                opt_focus = 0;
                feedback.play(audio::Cue::focus);
            }
            else if (d == Direction::up && row > 0)
            {
                focus -= 3;
                opt_focus = 0;
                feedback.play(audio::Cue::focus);
            }
            else if (d == Direction::down)
            {
                if (row < 2)
                {
                    focus += 3;
                    opt_focus = 0;
                }
                else
                {
                    zone = 1;
                    opt_focus = 0;
                }
                feedback.play(audio::Cue::focus);
            }
            else if (in.is_pressed(Action::west))
            {
                zone = 1;
                opt_focus = 0;
                feedback.play(audio::Cue::focus);
            }
            else if (in.is_pressed(Action::confirm))
            {
                toggle_focused();
                feedback.play(audio::Cue::select);
            }
        }
        else
        {
            const int count = int(total_presets());
            const int row = focus / 2;
            const int col = focus % 2;
            if (d == Direction::left && col > 0)
            {
                --focus;
                feedback.play(audio::Cue::focus);
            }
            else if (d == Direction::right && col < 1 && focus + 1 < count)
            {
                ++focus;
                feedback.play(audio::Cue::focus);
            }
            else if (d == Direction::up && row > 0)
            {
                focus -= 2;
                keep_preset_visible();
                feedback.play(audio::Cue::focus);
            }
            else if (d == Direction::down)
            {
                if (focus + 2 < count)
                {
                    focus += 2;
                    keep_preset_visible();
                }
                else
                {
                    zone = 2;
                }
                feedback.play(audio::Cue::focus);
            }
            else if (in.is_pressed(Action::confirm))
            {
                load_preset_at(focus, feedback);
            }
            else if (in.is_pressed(Action::west))
            {
                delete_custom_preset_at(focus, feedback);
            }
            else if (in.is_pressed(Action::north))
            {
                update_custom_preset_at(focus, feedback);
            }
        }
        update_hints();
    }

    void draw(const Context &ctx, Frame &frame) const override
    {
        DrawList &list = frame.scene;
        const auto &pal = karaoke_palette();
        const bool reduced = ctx.settings.reduced_motion;
        targets.items.clear();

        list.gradient_rect({0, 0, 1920, 1080}, 0, pal.background_top, pal.background_bottom);

        ui::text(list, ctx.fonts.display, "CHALLENGES", 96, 84, 50, pal.text, Align::left);
        ui::text(list, ctx.fonts.semibold,
                 "Challenge scores are recorded separately from standard karaoke records.", 96, 122,
                 22, pal.text_muted, Align::left);

        const Rect mod_tab{1360, 42, 210, 54};
        const Rect pre_tab{1590, 42, 210, 54};
        targets.add(mod_tab, 200);
        targets.add(pre_tab, 201);
        list.bordered_rect(mod_tab, 27, tab == 0 ? pal.accent : pal.panel_solid.with_alpha(0.65f),
                           2, tab == 0 ? pal.text : pal.text_muted.with_alpha(0.3f));
        ui::text(list, ctx.fonts.semibold, "Modifiers", mod_tab.cx(), mod_tab.cy() + 8, 24,
                 tab == 0 ? pal.on_accent : pal.text, Align::center);
        list.bordered_rect(pre_tab, 27, tab == 1 ? pal.accent : pal.panel_solid.with_alpha(0.65f),
                           2, tab == 1 ? pal.text : pal.text_muted.with_alpha(0.3f));
        ui::text(list, ctx.fonts.semibold, "Presets", pre_tab.cx(), pre_tab.cy() + 8, 24,
                 tab == 1 ? pal.on_accent : pal.text, Align::center);

        if (tab == 0)
        {
            constexpr float start_x = 96.0f, start_y = 148.0f;
            constexpr float card_w = 556.0f, card_h = 196.0f;
            constexpr float gap_x = 30.0f, gap_y = 18.0f;
            const auto &defs = definitions();
            for (int i = 0; i < kModifierCount; ++i)
            {
                const int r = i / 3;
                const int col = i % 3;
                const Rect card{start_x + float(col) * (card_w + gap_x),
                                start_y + float(r) * (card_h + gap_y), card_w, card_h};
                targets.add(card, 100 + i);
                const auto &d = defs[std::size_t(i)];
                const bool on = draft.has(d.id);
                const bool focused = (zone == 0 && focus == i);
                const bool selected_for_opts = (zone == 1 && focus == i);
                const Color acc = hud::accent_color(d.id);
                const auto compat =
                    on ? CompatResult{} : can_enable(draft, d.id, active_mode(), last_format());

                const Color fill =
                    on ? pal.panel_solid.with_alpha(0.95f) : pal.panel_solid.with_alpha(0.55f);
                const Color border = focused             ? Color::rgb(0xffffff)
                                     : selected_for_opts ? acc
                                     : on                ? acc
                                                         : pal.text_muted.with_alpha(0.28f);
                list.bordered_rect(card, 22, fill, focused ? 4.0f : 2.5f, border);

                hud::draw_icon(list, d.id, card.x + 54, card.y + 56, 62, acc, pal.background_bottom,
                               anim_t, reduced);

                ui::text(list, ctx.fonts.display, d.name, card.x + 104, card.y + 52, 28,
                         compat.ok || on ? pal.text : pal.text_muted, Align::left);
                ui::text(list, ctx.fonts.semibold, category_name(d.category), card.x + 104,
                         card.y + 78, 18, acc, Align::left);

                if (on)
                {
                    const Rect badge{card.x + card.w - 104, card.y + 20, 82, 32};
                    list.rounded_rect(badge, 16, acc);
                    ui::text(list, ctx.fonts.display, "ON", badge.cx(), badge.cy() + 7, 18,
                             pal.background_bottom, Align::center);
                }

                const std::string desc =
                    ctx.fonts.regular.font
                        ? ctx.fonts.regular.font->fit(d.description, 19, card.w - 52.0f)
                        : std::string(d.description);
                ui::text(list, ctx.fonts.regular, desc, card.x + 26, card.y + 124, 19,
                         pal.text_muted, Align::left);

                if (on)
                {
                    ui::text(list, ctx.fonts.semibold, setting_summary(d.id), card.x + 26,
                             card.y + card.h - 20, 20, acc, Align::left);
                }
                else if (!compat.ok)
                {
                    const std::string why =
                        ctx.fonts.semibold.font
                            ? ctx.fonts.semibold.font->fit(compat.reason, 18, card.w - 52.0f)
                            : compat.reason;
                    ui::text(list, ctx.fonts.semibold, why, card.x + 26, card.y + card.h - 20, 18,
                             pal.error, Align::left);
                }
                else
                {
                    ui::text(list, ctx.fonts.semibold, "Press Confirm to enable", card.x + 26,
                             card.y + card.h - 20, 18, pal.text_quiet, Align::left);
                }
            }

            // Focused modifier configuration strip
            const auto fid = ModifierId(std::clamp(focus, 0, kModifierCount - 1));
            const Color facc = hud::accent_color(fid);
            const Rect strip{96.0f, 790.0f, 1728.0f, 74.0f};
            list.bordered_rect(strip, 18.0f, pal.panel_solid.with_alpha(0.75f),
                               zone == 1 ? 3.0f : 1.5f,
                               zone == 1 ? facc : pal.text_muted.with_alpha(0.3f));
            ui::text(list, ctx.fonts.semibold,
                     std::string(definition(fid).short_name) + " options:", strip.x + 24.0f,
                     strip.cy() + 8.0f, 22.0f, facc, Align::left);

            const auto opts = options_for(fid);
            const float ox_start = strip.x + 240.0f;
            const float avail_w = strip.w - 264.0f;
            const int nopts = std::max(1, int(opts.size()));
            const float gap = 14.0f;
            const float pill_w =
                std::min(340.0f, (avail_w - gap * float(nopts - 1)) / float(nopts));
            for (int i = 0; i < int(opts.size()); ++i)
            {
                const Rect pill{ox_start + float(i) * (pill_w + gap), strip.y + 12.0f, pill_w,
                                50.0f};
                targets.add(pill, 150 + i);
                const bool lit = (zone == 1 && opt_focus == i);
                list.bordered_rect(
                    pill, 14.0f, lit ? facc.with_alpha(0.28f) : pal.background_top.with_alpha(0.6f),
                    lit ? 3.0f : 1.5f, lit ? Color::rgb(0xffffff) : facc.with_alpha(0.55f));
                ui::text(list, ctx.fonts.semibold, opts[std::size_t(i)].label + ": ",
                         pill.x + 14.0f, pill.cy() + 7.0f, 20.0f, pal.text_muted, Align::left);
                ui::text(list, ctx.fonts.display, opts[std::size_t(i)].value,
                         pill.x + pill.w - 14.0f, pill.cy() + 7.0f, 20.0f,
                         lit ? Color::rgb(0xffffff) : pal.text, Align::right);
            }
        }
        else
        {
            const int count = int(total_presets());
            constexpr float start_x = 96.0f, start_y = 156.0f;
            constexpr float card_w = 846.0f, card_h = 146.0f;
            constexpr float gap_x = 36.0f, gap_y = 20.0f;
            const int first_idx = preset_scroll * 2;
            const int end_idx = std::min(count, first_idx + 8);
            for (int i = first_idx; i < end_idx; ++i)
            {
                const auto *p = preset_at(std::size_t(i));
                if (!p)
                    continue;
                const int local = i - first_idx;
                const int r = local / 2;
                const int col = local % 2;
                const Rect card{start_x + float(col) * (card_w + gap_x),
                                start_y + float(r) * (card_h + gap_y), card_w, card_h};
                targets.add(card, 400 + i);
                const bool focused = (zone == 0 && focus == i);
                const bool active_match = (p->config == draft);
                list.bordered_rect(
                    card, 22, pal.panel_solid.with_alpha(active_match ? 0.92f : 0.6f),
                    focused ? 4.0f : 2.0f,
                    focused ? Color::rgb(0xffffff)
                            : (active_match ? pal.gold : pal.text_muted.with_alpha(0.3f)));
                ui::text(list, ctx.fonts.display, p->name, card.x + 28, card.y + 44, 28, pal.text,
                         Align::left);
                if (p->builtin)
                {
                    ui::text(list, ctx.fonts.semibold, "Built-in", card.x + card.w - 28,
                             card.y + 42, 20, pal.accent2, Align::right);
                }
                else
                {
                    const Rect upd{card.x + card.w - 224, card.y + 16, 98, 34};
                    const Rect del{card.x + card.w - 116, card.y + 16, 92, 34};
                    targets.add(upd, 600 + i);
                    targets.add(del, 500 + i);
                    list.bordered_rect(upd, 12, pal.background_top.with_alpha(0.7f), 1.5f,
                                       pal.gold);
                    ui::text(list, ctx.fonts.semibold, "Update", upd.cx(), upd.cy() + 6, 17,
                             pal.gold, Align::center);
                    list.bordered_rect(del, 12, pal.background_top.with_alpha(0.7f), 1.5f,
                                       pal.error);
                    ui::text(list, ctx.fonts.semibold, "Delete", del.cx(), del.cy() + 6, 17,
                             pal.error, Align::center);
                }
                ui::text(list, ctx.fonts.regular, p->description, card.x + 28, card.y + 82, 20,
                         pal.text_muted, Align::left);
                ui::text(list, ctx.fonts.semibold, p->config.summary(), card.x + 28, card.y + 120,
                         19, pal.accent, Align::left);
            }
            if (count > 8)
            {
                const int page = preset_scroll / 4 + 1;
                const int pages = (count + 7) / 8;
                ui::text(list, ctx.fonts.semibold,
                         "Showing " + std::to_string(first_idx + 1) + "-" +
                             std::to_string(end_idx) + " of " + std::to_string(count) + " (Page " +
                             std::to_string(page) + "/" + std::to_string(pages) + ")",
                         960, 844, 21, pal.text_muted, Align::center);
            }
        }

        if (!status_msg.empty() && status_timer > 0.0f)
            ui::text(list, ctx.fonts.semibold, status_msg, 960, 896, 23, pal.gold, Align::center);

        const Rect clear_btn{166, 916, 300, 64};
        const Rect cancel_btn{496, 916, 270, 64};
        const Rect apply_btn{796, 916, 520, 64};
        const Rect save_btn{1346, 916, 408, 64};
        targets.add(clear_btn, 300);
        targets.add(cancel_btn, 301);
        targets.add(apply_btn, 302);
        targets.add(save_btn, 303);

        auto draw_btn = [&](const Rect &r, const char *label, bool focused, Color fill)
        {
            list.bordered_rect(r, 32, focused ? fill : fill.with_alpha(0.45f),
                               focused ? 4.0f : 2.0f,
                               focused ? Color::rgb(0xffffff) : pal.text_muted.with_alpha(0.35f));
            ui::text(list, ctx.fonts.display, label, r.cx(), r.cy() + 9, 25,
                     focused ? pal.on_accent : pal.text, Align::center);
        };

        draw_btn(clear_btn, "Clear all", zone == 2 && bar_focus == 0, pal.text_muted);
        draw_btn(cancel_btn, "Cancel", zone == 2 && bar_focus == 1, pal.text_muted);
        draw_btn(apply_btn, draft.any() ? "Apply challenges" : "Continue classic",
                 zone == 2 && bar_focus == 2, pal.accent);
        draw_btn(save_btn, tab == 1 ? "Restore defaults" : "Save preset",
                 zone == 2 && bar_focus == 3, pal.gold);
    }
};

} // namespace

std::unique_ptr<Screen> make_challenges_screen(Context &context)
{
    return std::make_unique<ChallengesScreen>(context);
}

} // namespace hui::app
