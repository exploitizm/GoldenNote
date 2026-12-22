// GoldenNote - Phase 3D Championships, Tournaments, Leagues & World Tour UI screen.
// Copyright (C) 2026 GoldenNote contributors
// SPDX-License-Identifier: GPL-3.0-or-later

#include "app/championship_bracket.hpp"
#include "app/championship_campaign.hpp"
#include "app/championship_host.hpp"
#include "app/championship_hud.hpp"
#include "app/championship_league.hpp"
#include "app/championship_planner.hpp"
#include "app/game_art.hpp"
#include "app/karaoke_layout.hpp"
#include "ui/components/toast.hpp"
#include "app/screens.hpp"
#include "app/song_library.hpp"
#include "app/theme.hpp"
#include "karaoke/file_system.hpp"
#include "ui/components.hpp"
#include "ui/widgets.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <ctime>
#include <functional>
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
using namespace champ;
using Fn = std::function<void(int)>;

Color argb(std::uint32_t c, float alpha = 1.0f)
{
    return Color::rgb(c & 0xFFFFFFu, alpha);
}

Color singer_color(int idx)
{
    static constexpr std::uint32_t kCols[4] = {0x3A9BFFu, 0xFF4DA6u, 0x2EE68Au, 0xB86BFFu};
    return Color::rgb(kCols[std::size_t(idx) % 4]);
}

string fmt_pts(int pts_x10)
{
    const int whole = pts_x10 / 10;
    const int frac = std::abs(pts_x10 % 10);
    return frac == 0 ? std::to_string(whole) : (std::to_string(whole) + "." + std::to_string(frac));
}

string fmt_duration(int secs)
{
    const int m = std::max(0, secs) / 60;
    const int s = std::max(0, secs) % 60;
    return std::to_string(m) + ":" + (s < 10 ? "0" : "") + std::to_string(s);
}

string clip_text(const string &str, std::size_t max_chars)
{
    if (str.size() <= max_chars)
        return str;
    return str.substr(0, max_chars > 3 ? max_chars - 3 : max_chars) + "...";
}

string preset_file_path(const Context &c)
{
    return c.data_root.empty() ? string{} : (c.data_root + "/championships.dat");
}

class ChampionshipScreen final : public Screen
{
    enum class Kind
    {
        card,
        row,
        button,
        venue,
    };

    struct Item
    {
        Kind kind = Kind::row;
        Rect r;
        string title;
        string value;
        string detail;
        string detail2;
        Fn action;
        bool adjustable = false;
        bool accent = false;
        bool selected = false;
        Format format = Format::decathlon;
        int venue_idx = -1;
    };

    Context &c;
    party::Controller &ctl;
    party::State &s;
    Host &host;
    Page &page;
    Page built_page = Page::saved_presets;
    int built_singers = -1;
    int built_round = -1;
    bool built_active = false;
    vector<Item> items;
    int focus = 0;
    int bracket_page = 0;
    int standings_page = 0;
    int custom_round_cursor = 0;
    int confirm_delete_preset = -1;
    float anim_t = 0.0f;
    float advance_in = 0;
    bool announce = false;
    string heading;
    string subtitle;
    string status_msg;
    float status_timer = 0.0f;
    std::array<ui::Hint, 4> hint_items{};
    std::size_t hint_count = 0;

    int connected_mics() const
    {
        int n = 0;
        for (std::size_t i = 0; i < kMaxSingers; ++i)
            if (c.mics.singer[i] != ui::MicState::none)
                ++n;
        return std::max(1, n);
    }

    int party_singers() const
    {
        int n = 0;
        for (const auto &p : s.people)
            if (p.here && !p.spectator)
                ++n;
        return n;
    }

    void go(std::size_t screen)
    {
        c.nav.go_to = true;
        c.nav.screen_index = int(screen);
    }

    void say(const string &msg)
    {
        status_msg = msg;
        status_timer = 3.2f;
    }

    void open(Page p)
    {
        page = p;
        focus = 0;
        confirm_delete_preset = -1;
        rebuild();
    }

    void save_presets()
    {
        const string p = preset_file_path(c);
        if (p.empty())
            return;
        ::karaoke::PosixFileSystem fs;
        (void)host.presets.save(fs, p);
    }

    void resume_active()
    {
        const auto lib = c.songs ? c.songs->library() : nullptr;
        const auto decision = host.resume_session(s, ctl.games, connected_mics(), lib.get());
        if (decision.dirty)
            ctl.dirty = true;
        if (!decision.message.empty())
            say(decision.message);
        if (decision.target == ResumeTarget::games_screen)
        {
            ctl.games.page = decision.games_page;
            go(kGamesScreen);
            return;
        }
        open(decision.championship_page);
    }

    void start_next_song()
    {
        if (Host::owns_game(s))
        {
            resume_active();
            return;
        }
        if (!host.launch_active_round(s, ctl.games, connected_mics()))
        {
            say("Cannot start round with current singers and microphones");
            return;
        }
        ctl.dirty = true;
        const auto policy = s.championship.config.song_policy;
        if (policy != SongPolicy::host_picks && policy != SongPolicy::turn_taking && c.songs)
        {
            const auto lib = c.songs->library();
            if (lib)
            {
                auto reader = [this](const string &id, string &bytes)
                { return c.songs->read_chart(id, bytes); };
                const auto error =
                    host.choose_for_policy(s, ctl.games, *lib, c.songs->favourites(), reader);
                if (!error.empty())
                    c.toasts.push(ui::StatusKind::warning, error);
            }
        }
        ctl.games.page = game::page_for(s.game);
        go(kGamesScreen);
    }

    void rebuild()
    {
        if (page != built_page || built_round != s.championship.current_round)
        {
            anim_t = 0;
            standings_page = 0;
            announce = true;
            advance_in =
                page == Page::round_results && s.championship.config.auto_advance ? 12.f : 0.f;
        }
        built_page = page;
        built_singers = party_singers();
        built_round = s.championship.current_round;
        built_active = s.championship.active();
        items.clear();
        hint_count = 0;
        const auto &ch = s.championship;
        const int mics = connected_mics();
        const int singers = party_singers();

        auto add_hint = [&](ui::Button b, const char *label)
        {
            if (hint_count < hint_items.size())
                hint_items[hint_count++] = ui::Hint{b, label};
        };

        switch (page)
        {
        case Page::hub:
        {
            heading = "Championships";
            subtitle = "Multi-round tournaments, leagues, and cooperative campaigns";
            const auto &defs = format_definitions();
            for (int i = 0; i < kFormats; ++i)
            {
                const auto &d = defs[std::size_t(i)];
                const int col = i % 3;
                const int row = i / 3;
                const Rect r{120.0f + float(col) * 570.0f, 214.0f + float(row) * 288.0f, 540.0f,
                             256.0f};
                const string err = trouble_with(d.format, singers, mics, false);
                Item it;
                it.kind = Kind::card;
                it.r = r;
                it.title = d.title;
                it.value = err.empty() ? d.category : err;
                it.detail = d.tagline;
                it.detail2 = string(d.players_text) + "  ·  " + d.duration_text;
                it.format = d.format;
                it.accent = err.empty();
                it.action = [this, fmt = d.format](int)
                {
                    host.draft.config = {};
                    host.draft.config.format = fmt;
                    host.draft.config.name = format_def(fmt).title;
                    host.draft.config.cooperative = (fmt == Format::world_tour);
                    host.suggest(s);
                    if (fmt == Format::custom)
                    {
                        if (host.draft.config.custom_rounds.empty())
                        {
                            PlannedRound r0;
                            r0.index = 0;
                            r0.type = RoundType::standard;
                            r0.label = "Opening Round";
                            PlannedRound r1;
                            r1.index = 1;
                            r1.type = RoundType::pass_mic;
                            r1.label = "Pass the Mic";
                            PlannedRound r2;
                            r2.index = 2;
                            r2.type = RoundType::standard;
                            r2.is_finale = true;
                            r2.weight_pct = 150;
                            r2.label = "Grand Finale";
                            host.draft.config.custom_rounds = {r0, r1, r2};
                        }
                        open(Page::custom_editor);
                    }
                    else
                    {
                        open(Page::setup);
                    }
                };
                items.push_back(std::move(it));
            }
            {
                const Rect r{120.0f + 2.0f * 570.0f, 214.0f + 288.0f, 540.0f, 256.0f};
                Item it;
                it.kind = Kind::card;
                it.r = r;
                if (ch.active())
                {
                    it.title = "Resume Championship";
                    it.value = ch.config.name;
                    it.detail = string("Stage: ") + stage_name(ch.stage);
                    it.detail2 = "Round " + std::to_string(ch.current_round + 1);
                    it.format = ch.config.format;
                    it.accent = true;
                    it.action = [this](int)
                    {
                        if (s.championship.stage == Stage::interrupted)
                            open(Page::recovery);
                        else
                            resume_active();
                    };
                }
                else
                {
                    it.title = "Saved Presets";
                    it.value = std::to_string(host.presets.presets.size()) + " saved";
                    it.detail = "Load, rename, duplicate, or manage custom formats.";
                    it.detail2 = "Up to 24 saved championships";
                    it.format = Format::custom;
                    it.accent = !host.presets.presets.empty();
                    it.action = [this](int) { open(Page::saved_presets); };
                }
                items.push_back(std::move(it));
            }
            items.push_back({Kind::button,
                             {120.0f, 840.0f, 300.0f, 64.0f},
                             "Saved Presets",
                             "",
                             "",
                             "",
                             [this](int) { open(Page::saved_presets); }});
            items.push_back({Kind::button,
                             {444.0f, 840.0f, 300.0f, 64.0f},
                             "Back to Party",
                             "",
                             "",
                             "",
                             [this](int) { go(kPartyScreen); }});
            add_hint(ui::Button::cross, "Select");
            add_hint(ui::Button::circle, "Party");
            break;
        }
        case Page::setup:
        {
            const auto &cfg = host.draft.config;
            heading = string("Setup  ·  ") + format_def(cfg.format).title;
            subtitle = "Adjust rules with Left/Right, then choose Singers or Start";

            float y = 224.0f;
            auto add_opt = [&](const string &label, const string &val, Fn fn)
            {
                items.push_back({Kind::row,
                                 {120.0f, y, 1120.0f, 62.0f},
                                 label,
                                 val,
                                 "",
                                 "",
                                 std::move(fn),
                                 true});
                y += 72.0f;
            };

            static constexpr const char *kDiffs[4] = {"Casual", "Normal", "Hard", "Expert"};
            add_opt("Difficulty", kDiffs[std::clamp(cfg.difficulty, 0, 3)],
                    [this](int dir)
                    {
                        host.draft.config.difficulty =
                            (host.draft.config.difficulty + (dir >= 0 ? 1 : 3)) % 4;
                        rebuild();
                    });

            if (cfg.format == Format::cup)
            {
                static constexpr const char *kCupFmts[4] = {"Single Song", "Best of 3", "Best of 5",
                                                            "Escalating (Bo1/Bo3/Bo5)"};
                add_opt("Match Format", kCupFmts[int(cfg.cup_format)],
                        [this](int dir)
                        {
                            host.draft.config.cup_format = CupMatchFormat(
                                (int(host.draft.config.cup_format) + (dir >= 0 ? 1 : 3)) % 4);
                            rebuild();
                        });
                add_opt("3rd Place Playoff", cfg.third_place_playoff ? "Enabled" : "Off",
                        [this](int)
                        {
                            host.draft.config.third_place_playoff =
                                !host.draft.config.third_place_playoff;
                            rebuild();
                        });
                add_opt(
                    "Seeding", cfg.shuffled_seeding ? "Shuffled (seeded)" : "Registration Order",
                    [this](int)
                    {
                        host.draft.config.shuffled_seeding = !host.draft.config.shuffled_seeding;
                        rebuild();
                    });
            }
            else if (cfg.format == Format::league)
            {
                add_opt("League Format",
                        cfg.league_variant == LeagueVariant::classic ? "Classic League"
                                                                     : "Challenge League",
                        [this](int)
                        {
                            host.draft.config.league_variant =
                                host.draft.config.league_variant == LeagueVariant::classic
                                    ? LeagueVariant::challenge
                                    : LeagueVariant::classic;
                            rebuild();
                        });
                add_opt("Scoring",
                        cfg.league_scoring == LeagueScoring::placement ? "Placement (12/10/8...)"
                                                                       : "Accuracy Points",
                        [this](int)
                        {
                            host.draft.config.league_scoring =
                                host.draft.config.league_scoring == LeagueScoring::placement
                                    ? LeagueScoring::accuracy
                                    : LeagueScoring::placement;
                            rebuild();
                        });
                add_opt("Rounds", std::to_string(cfg.round_count),
                        [this](int dir)
                        {
                            host.draft.config.round_count = std::clamp(
                                host.draft.config.round_count + (dir >= 0 ? 1 : -1), 2, 12);
                            rebuild();
                        });
                add_opt("Double-Points Finale", cfg.double_finale ? "Yes (2x)" : "Standard (1x)",
                        [this](int)
                        {
                            host.draft.config.double_finale = !host.draft.config.double_finale;
                            host.draft.config.finale_weight_pct =
                                host.draft.config.double_finale ? 200 : 100;
                            rebuild();
                        });
                add_opt("Mode", cfg.team_mode ? "Teams" : "Individual",
                        [this](int)
                        {
                            host.draft.config.team_mode = !host.draft.config.team_mode;
                            rebuild();
                        });
            }
            else if (cfg.format == Format::decathlon)
            {
                add_opt("Event Preset", decathlon_preset_name(cfg.decathlon_preset),
                        [this](int dir)
                        {
                            host.draft.config.decathlon_preset =
                                DecathlonPreset((int(host.draft.config.decathlon_preset) +
                                                 (dir >= 0 ? 1 : kDecathlonPresets - 1)) %
                                                kDecathlonPresets);
                            host.draft.config.round_count =
                                decathlon_preset_rounds(host.draft.config.decathlon_preset);
                            rebuild();
                        });
                add_opt("Finale Weight",
                        cfg.double_finale ? (std::to_string(cfg.finale_weight_pct) + "%")
                                          : "Standard (100%)",
                        [this](int)
                        {
                            host.draft.config.double_finale = !host.draft.config.double_finale;
                            host.draft.config.finale_weight_pct =
                                host.draft.config.double_finale ? 150 : 100;
                            rebuild();
                        });
                add_opt("Format", cfg.team_mode ? "Teams" : "Individual",
                        [this](int)
                        {
                            host.draft.config.team_mode = !host.draft.config.team_mode;
                            rebuild();
                        });
            }

            add_opt("Song Selection", song_policy_name(cfg.song_policy),
                    [this](int dir)
                    {
                        host.draft.config.song_policy =
                            SongPolicy((int(host.draft.config.song_policy) +
                                        (dir >= 0 ? 1 : kSongPolicies - 1)) %
                                       kSongPolicies);
                        rebuild();
                    });
            add_opt("Auto-continue results", cfg.auto_advance ? "On" : "Manual",
                    [this](int)
                    {
                        host.draft.config.auto_advance = !host.draft.config.auto_advance;
                        rebuild();
                    });

            const float by = 880.0f;
            items.push_back({Kind::button,
                             {120.0f, by, 300.0f, 64.0f},
                             "Singers (" + std::to_string(host.draft.ids.size()) + ")",
                             "",
                             "",
                             "",
                             [this](int) { open(Page::registration); }});
            if (cfg.team_mode)
            {
                items.push_back(
                    {Kind::button, {444.0f, by, 260.0f, 64.0f}, "Teams", "", "", "", [this](int) {
                         open(Page::teams);
                     }});
            }
            items.push_back(
                {Kind::button,
                 {1400.0f, by, 400.0f, 64.0f},
                 "Start Championship",
                 "",
                 "",
                 "",
                 [this](int)
                 {
                     const auto seed = std::uint64_t(std::time(nullptr)) ^ 0x517cc1b7ULL;
                     if (!host.begin(s, connected_mics(), seed))
                     {
                         say(trouble_with(host.draft.config.format, int(host.draft.ids.size()),
                                          connected_mics(), host.draft.config.team_mode));
                         return;
                     }
                     ctl.dirty = true;
                     open(Host::page_for(s.championship));
                 },
                 false,
                 true});
            add_hint(ui::Button::cross, "Change / Start");
            add_hint(ui::Button::circle, "Back");
            break;
        }
        case Page::registration:
        {
            heading = "Participants  (" + std::to_string(host.draft.ids.size()) + " / 16)";
            subtitle = "Select who will compete in this championship";
            int idx = 0;
            for (const auto &p : s.people)
            {
                if (!p.here || p.spectator)
                    continue;
                const int col = idx % 2;
                const int row = idx / 2;
                if (row >= 8)
                    break;
                const bool in = std::find(host.draft.ids.begin(), host.draft.ids.end(), p.id) !=
                                host.draft.ids.end();
                items.push_back(
                    {Kind::row,
                     {120.0f + float(col) * 860.0f, 218.0f + float(row) * 76.0f, 820.0f, 64.0f},
                     p.name,
                     in ? "IN" : "OUT",
                     "",
                     "",
                     [this, pid = p.id](int)
                     {
                         host.draft.toggle(pid);
                         rebuild();
                     },
                     false,
                     in,
                     in});
                ++idx;
            }
            items.push_back({Kind::button,
                             {120.0f, 880.0f, 280.0f, 64.0f},
                             "Add Guest",
                             "",
                             "",
                             "",
                             [this](int)
                             {
                                 const Id gid = s.create(
                                     "Singer " + std::to_string(s.people.size() + 1), true);
                                 if (gid)
                                     host.draft.toggle(gid);
                                 ctl.dirty = true;
                                 rebuild();
                             }});
            items.push_back({Kind::button,
                             {1460.0f, 880.0f, 340.0f, 64.0f},
                             "Done",
                             "",
                             "",
                             "",
                             [this](int) {
                                 open(host.draft.config.format == Format::custom
                                          ? Page::custom_editor
                                          : Page::setup);
                             },
                             false,
                             true});
            add_hint(ui::Button::cross, "Toggle");
            add_hint(ui::Button::circle, "Setup");
            break;
        }
        case Page::teams:
        {
            heading = "Team Assignment";
            subtitle = "Confirm a singer to switch between Electric Blue and Neon Pink";
            host.draft.teams.resize(host.draft.ids.size(), 0);
            for (std::size_t i = 0; i < host.draft.ids.size() && i < 16; ++i)
            {
                const int col = int(i % 2);
                const int row = int(i / 2);
                const int tm = host.draft.teams[i];
                items.push_back(
                    {Kind::row,
                     {120.0f + float(col) * 860.0f, 218.0f + float(row) * 76.0f, 820.0f, 64.0f},
                     s.name(host.draft.ids[i]),
                     tm == 0 ? "Electric Blue" : "Neon Pink",
                     "",
                     "",
                     [this, pid = host.draft.ids[i]](int)
                     {
                         host.draft.move_team(pid);
                         rebuild();
                     },
                     false,
                     tm == 0});
            }
            items.push_back({Kind::button,
                             {1460.0f, 880.0f, 340.0f, 64.0f},
                             "Done",
                             "",
                             "",
                             "",
                             [this](int) { open(Page::setup); },
                             false,
                             true});
            add_hint(ui::Button::cross, "Switch Team");
            add_hint(ui::Button::circle, "Setup");
            break;
        }
        case Page::preview:
        {
            heading = ch.config.name + "  ·  Event Schedule";
            subtitle = std::to_string(ch.plan.size()) + " rounds planned  ·  " +
                       std::to_string(ch.members.size()) + " participants";
            items.push_back({Kind::button,
                             {120.0f, 880.0f, 360.0f, 64.0f},
                             "View Standings",
                             "",
                             "",
                             "",
                             [this](int) { open(Page::standings); }});
            items.push_back({Kind::button,
                             {1380.0f, 880.0f, 420.0f, 64.0f},
                             "Start Round " + std::to_string(ch.current_round + 1),
                             "",
                             "",
                             "",
                             [this](int)
                             {
                                 s.championship.go(Stage::round_intro);
                                 open(Host::page_for(s.championship));
                             },
                             false,
                             true});
            add_hint(ui::Button::cross, "Continue");
            add_hint(ui::Button::circle, "Hub");
            break;
        }
        case Page::bracket:
        {
            heading = ch.config.name + "  ·  Tournament Bracket";
            const auto *m = ch.active_match();
            subtitle = m ? ("Next: " +
                            cup_round_label(m->round_index, ch.bracket_rounds, m->is_third_place) +
                            " — " + s.name(m->player_a) + " vs " + s.name(m->player_b))
                         : "Tournament complete!";
            if (ch.bracket_size >= 16)
            {
                items.push_back({Kind::button,
                                 {120.0f, 880.0f, 320.0f, 64.0f},
                                 bracket_page == 0 ? "Show Bottom Half" : "Show Top Half",
                                 "",
                                 "",
                                 "",
                                 [this](int)
                                 {
                                     bracket_page = 1 - bracket_page;
                                     rebuild();
                                 }});
            }
            if (m)
            {
                items.push_back({Kind::button,
                                 {1360.0f, 880.0f, 440.0f, 64.0f},
                                 "Play Next Match",
                                 "",
                                 "",
                                 "",
                                 [this](int) { start_next_song(); },
                                 false,
                                 true});
            }
            else if (ch.finished())
            {
                items.push_back({Kind::button,
                                 {1360.0f, 880.0f, 440.0f, 64.0f},
                                 "View Podium",
                                 "",
                                 "",
                                 "",
                                 [this](int) { open(Page::podium); },
                                 false,
                                 true});
            }
            add_hint(ui::Button::cross, "Play Match");
            add_hint(ui::Button::circle, "Hub");
            break;
        }
        case Page::standings:
        {
            heading = ch.config.name + "  ·  Standings";
            const int rem = remaining_points_available_x10(ch);
            subtitle = "Round " + std::to_string(ch.current_round) + " of " +
                       std::to_string(ch.plan.size()) + "  ·  Up to " + fmt_pts(rem) +
                       " pts remaining";
            if (ch.members.size() > 8)
            {
                items.push_back({Kind::button,
                                 {120.0f, 880.0f, 300.0f, 64.0f},
                                 standings_page == 0 ? "Show Places 9-16" : "Show Places 1-8",
                                 "",
                                 "",
                                 "",
                                 [this](int)
                                 {
                                     standings_page = 1 - standings_page;
                                     rebuild();
                                 }});
            }
            if (!ch.finished())
            {
                items.push_back({Kind::button,
                                 {1360.0f, 880.0f, 440.0f, 64.0f},
                                 "Next Round (" + std::to_string(ch.current_round + 1) + "/" +
                                     std::to_string(ch.plan.size()) + ")",
                                 "",
                                 "",
                                 "",
                                 [this](int)
                                 {
                                     s.championship.advance_stage();
                                     ctl.dirty = true;
                                     open(Host::page_for(s.championship));
                                 },
                                 false,
                                 true});
            }
            else
            {
                items.push_back({Kind::button,
                                 {1360.0f, 880.0f, 440.0f, 64.0f},
                                 "Final Podium",
                                 "",
                                 "",
                                 "",
                                 [this](int) { open(Page::podium); },
                                 false,
                                 true});
            }
            add_hint(ui::Button::cross, "Next Round");
            add_hint(ui::Button::circle, "Hub");
            break;
        }
        case Page::tour_map:
        {
            heading = "World Tour  ·  Venue Map";
            subtitle = string("Tour Rating: ") + coop::rating_name(ch.tour_rating) +
                       "  ·  Choose the next unlocked venue";
            for (int vi = 0; vi < kWorldTourVenues; ++vi)
            {
                const auto &vd = venue_def(vi);
                const bool unlocked =
                    vi < int(ch.venues.size()) && ch.venues[std::size_t(vi)].unlocked;
                const bool done =
                    vi < int(ch.venues.size()) && ch.venues[std::size_t(vi)].completed;
                const int stars = vi < int(ch.venues.size()) ? ch.venues[std::size_t(vi)].stars : 0;
                const Rect r{96.0f + float(vi) * 352.0f, 240.0f, 326.0f, 460.0f};
                items.push_back(
                    {Kind::venue, r, vd.name,
                     done ? (std::to_string(stars) + "/3 Stars") : (unlocked ? "OPEN" : "LOCKED"),
                     vd.subtitle, "",
                     [this, vi, unlocked](int)
                     {
                         if (!unlocked)
                         {
                             say("Complete the previous venue to unlock this stage");
                             return;
                         }
                         s.championship.active_venue = vi;
                         open(Page::venue_intro);
                     },
                     false, unlocked, vi == ch.active_venue, Format::world_tour, vi});
            }
            items.push_back({Kind::button,
                             {1360.0f, 880.0f, 440.0f, 64.0f},
                             "Enter " + string(venue_def(ch.active_venue).name),
                             "",
                             "",
                             "",
                             [this](int) { open(Page::venue_intro); },
                             false,
                             true});
            add_hint(ui::Button::cross, "Enter Venue");
            add_hint(ui::Button::circle, "Hub");
            break;
        }
        case Page::venue_intro:
        {
            const auto &vd = venue_def(ch.active_venue);
            heading = string("World Tour  ·  ") + vd.name;
            subtitle = string(vd.subtitle) + "  ·  " + vd.theme;
            items.push_back({Kind::button,
                             {120.0f, 880.0f, 280.0f, 64.0f},
                             "Tour Map",
                             "",
                             "",
                             "",
                             [this](int) { open(Page::tour_map); }});
            if (ch.active_venue < int(ch.venues.size()) &&
                (ch.venues[std::size_t(ch.active_venue)].retries > 0 ||
                 ch.venues[std::size_t(ch.active_venue)].songs_done > 0))
            {
                items.push_back({Kind::button,
                                 {830.0f, 880.0f, 300.0f, 64.0f},
                                 "Retry Venue",
                                 "",
                                 "",
                                 "",
                                 [this](int)
                                 {
                                     retry_world_tour_venue(s.championship);
                                     ctl.dirty = true;
                                     say("Venue reset — ready to retry from Set 1");
                                     rebuild();
                                 }});
            }
            if (ch.active_venue < int(ch.venues.size()) &&
                ch.venues[std::size_t(ch.active_venue)].retries > 0 && ch.config.difficulty <= 1)
            {
                items.push_back({Kind::button,
                                 {430.0f, 880.0f, 380.0f, 64.0f},
                                 "Assisted Advance (Casual)",
                                 "",
                                 "",
                                 "",
                                 [this](int)
                                 {
                                     assist_world_tour_venue(s.championship);
                                     ctl.dirty = true;
                                     open(Page::tour_map);
                                 }});
            }
            items.push_back({Kind::button,
                             {1360.0f, 880.0f, 440.0f, 64.0f},
                             "Take the Stage",
                             "",
                             "",
                             "",
                             [this](int) { start_next_song(); },
                             false,
                             true});
            add_hint(ui::Button::cross, "Start Performance");
            add_hint(ui::Button::circle, "Tour Map");
            break;
        }
        case Page::round_intro:
        case Page::finale_intro:
        {
            const auto *pr = ch.active_plan();
            heading =
                (page == Page::finale_intro) ? "GRAND FINALE!" : (ch.config.name + "  ·  Up Next");
            subtitle = pr ? preview_round_label(*pr) : "Get ready to sing!";
            if (ch.has_pending_heats())
            {
                subtitle += "  ·  Next Heat (" + std::to_string(ch.heat_remaining.size()) +
                            " singers remaining)";
            }
            else if (ch.config.song_policy == SongPolicy::turn_taking && !ch.members.empty())
            {
                const std::size_t pi =
                    std::size_t(std::clamp(ch.turn_picker, 0, int(ch.members.size()) - 1));
                subtitle += "  ·  " + s.name(ch.members[pi].id) + "'s turn to pick";
            }
            items.push_back({Kind::button,
                             {120.0f, 880.0f, 300.0f, 64.0f},
                             "Standings",
                             "",
                             "",
                             "",
                             [this](int) {
                                 open(s.championship.config.format == Format::cup
                                          ? Page::bracket
                                          : Page::standings);
                             }});
            items.push_back({Kind::button,
                             {1360.0f, 880.0f, 440.0f, 64.0f},
                             "Choose Song & Sing",
                             "",
                             "",
                             "",
                             [this](int) { start_next_song(); },
                             false,
                             true});
            add_hint(ui::Button::cross, "Start Round");
            add_hint(ui::Button::circle, "Hub");
            break;
        }
        case Page::round_results:
        {
            heading = "Round Results";
            subtitle = ch.completed_rounds.empty()
                           ? "Round complete"
                           : ("Song: " + ch.completed_rounds.back().song_title);
            items.push_back({Kind::button,
                             {1360.0f, 880.0f, 440.0f, 64.0f},
                             "Continue",
                             "",
                             "",
                             "",
                             [this](int)
                             {
                                 s.championship.advance_stage();
                                 ctl.dirty = true;
                                 open(Host::page_for(s.championship));
                             },
                             false,
                             true});
            add_hint(ui::Button::cross, "Continue");
            break;
        }
        case Page::tiebreak:
        {
            heading = "TIEBREAK!";
            subtitle = "Scores were within GoldenNote tie tolerance — sing off to decide!";
            items.push_back({Kind::button,
                             {1360.0f, 880.0f, 440.0f, 64.0f},
                             "Start Tiebreak Song",
                             "",
                             "",
                             "",
                             [this](int) { start_next_song(); },
                             false,
                             true});
            add_hint(ui::Button::cross, "Start Tiebreak");
            break;
        }
        case Page::podium:
        {
            heading = ch.config.cooperative ? "WORLD TOUR COMPLETE!" : "CHAMPION REVEAL!";
            subtitle = ch.winner_explanation.empty() ? ch.config.name : ch.winner_explanation;
            items.push_back({Kind::button,
                             {1360.0f, 880.0f, 440.0f, 64.0f},
                             "Event Summary",
                             "",
                             "",
                             "",
                             [this](int)
                             {
                                 s.championship.go(Stage::completed);
                                 host.record_history(s);
                                 ctl.dirty = true;
                                 open(Page::summary);
                             },
                             false,
                             true});
            add_hint(ui::Button::cross, "Summary");
            break;
        }
        case Page::summary:
        {
            heading = ch.config.name + "  ·  Event Summary";
            subtitle = ch.winner_explanation;
            items.push_back({Kind::button,
                             {120.0f, 880.0f, 340.0f, 64.0f},
                             "Rematch",
                             "",
                             "",
                             "",
                             [this](int)
                             {
                                 host.draft.config = s.championship.config;
                                 host.draft.ids.clear();
                                 host.draft.teams.clear();
                                 for (const auto &m : s.championship.members)
                                 {
                                     host.draft.ids.push_back(m.id);
                                     host.draft.teams.push_back(m.team);
                                 }
                                 const auto seed =
                                     std::uint64_t(std::time(nullptr)) ^ 0x9e3779b9ULL;
                                 if (host.begin(s, connected_mics(), seed))
                                 {
                                     ctl.dirty = true;
                                     open(Host::page_for(s.championship));
                                 }
                             },
                             false,
                             true});
            items.push_back({Kind::button,
                             {490.0f, 880.0f, 360.0f, 64.0f},
                             "New Championship",
                             "",
                             "",
                             "",
                             [this](int) { open(Page::hub); }});
            items.push_back({Kind::button,
                             {1420.0f, 880.0f, 380.0f, 64.0f},
                             "Return to Party",
                             "",
                             "",
                             "",
                             [this](int) { go(kPartyScreen); }});
            add_hint(ui::Button::cross, "Select");
            add_hint(ui::Button::circle, "Party");
            break;
        }
        case Page::recovery:
        {
            heading = "Interrupted Championship";
            subtitle = ch.interruption_reason.empty()
                           ? "Your previous championship was interrupted before completion."
                           : ch.interruption_reason;
            items.push_back({Kind::button,
                             {120.0f, 680.0f, 440.0f, 68.0f},
                             "Resume Championship",
                             "",
                             "",
                             "",
                             [this](int) { resume_active(); },
                             false,
                             true});
            items.push_back({Kind::button,
                             {590.0f, 680.0f, 400.0f, 68.0f},
                             "Abandon Championship",
                             "",
                             "",
                             "",
                             [this](int)
                             {
                                 host.release_owned_game(s, ctl.games, true);
                                 s.championship.abandon();
                                 ctl.dirty = true;
                                 open(Page::hub);
                             }});
            add_hint(ui::Button::cross, "Choose");
            add_hint(ui::Button::circle, "Party");
            break;
        }
        case Page::custom_editor:
        {
            auto &rounds = host.draft.config.custom_rounds;
            heading = "Custom Championship Editor  (" + std::to_string(rounds.size()) + "/20)";
            subtitle = "Use Left/Right on a round to cycle mode; add, reorder, duplicate, or save";
            const std::size_t start_i =
                rounds.size() > 7
                    ? std::min<std::size_t>(std::size_t(std::max(0, custom_round_cursor - 3)),
                                            rounds.size() - 7)
                    : 0;
            float y = 216.0f;
            for (std::size_t i = start_i; i < rounds.size() && i < start_i + 7; ++i)
            {
                const auto &r = rounds[i];
                items.push_back(
                    {Kind::row,
                     {120.0f, y, 1120.0f, 62.0f},
                     "Round " + std::to_string(i + 1) + "  ·  " + round_type_name(r.type),
                     r.is_finale ? ("Finale (" + std::to_string(r.weight_pct) + "%)") : "100% pts",
                     "",
                     "",
                     [this, i](int dir)
                     {
                         custom_round_cursor = int(i);
                         auto &rr = host.draft.config.custom_rounds[i];
                         rr.type = RoundType((int(rr.type) + (dir >= 0 ? 1 : kRoundTypes - 1)) %
                                             kRoundTypes);
                         rr.label = round_type_name(rr.type);
                         rebuild();
                     },
                     true,
                     int(i) == custom_round_cursor});
                y += 70.0f;
            }
            const float bx = 1320.0f;
            items.push_back({Kind::button,
                             {bx, 216.0f, 460.0f, 58.0f},
                             "Add Round",
                             "",
                             "",
                             "",
                             [this](int)
                             {
                                 if (host.draft.config.custom_rounds.size() >=
                                     std::size_t(kMaxCustomRounds))
                                 {
                                     say("Maximum 20 rounds reached");
                                     return;
                                 }
                                 PlannedRound nr;
                                 nr.index = int(host.draft.config.custom_rounds.size());
                                 nr.type = RoundType::standard;
                                 nr.label = "Round " + std::to_string(nr.index + 1);
                                 host.draft.config.custom_rounds.push_back(nr);
                                 custom_round_cursor = nr.index;
                                 rebuild();
                             }});
            items.push_back({Kind::button,
                             {bx, 286.0f, 460.0f, 58.0f},
                             "Duplicate Selected",
                             "",
                             "",
                             "",
                             [this](int)
                             {
                                 auto &rs = host.draft.config.custom_rounds;
                                 if (rs.empty() || rs.size() >= std::size_t(kMaxCustomRounds))
                                     return;
                                 const std::size_t idx = std::min<std::size_t>(
                                     std::size_t(std::max(0, custom_round_cursor)), rs.size() - 1);
                                 rs.insert(rs.begin() + long(idx) + 1, rs[idx]);
                                 custom_round_cursor = int(idx) + 1;
                                 rebuild();
                             }});
            items.push_back({Kind::button,
                             {bx, 356.0f, 460.0f, 58.0f},
                             "Remove Selected",
                             "",
                             "",
                             "",
                             [this](int)
                             {
                                 auto &rs = host.draft.config.custom_rounds;
                                 if (rs.size() <= 1)
                                 {
                                     say("At least 1 round is required");
                                     return;
                                 }
                                 const std::size_t idx = std::min<std::size_t>(
                                     std::size_t(std::max(0, custom_round_cursor)), rs.size() - 1);
                                 rs.erase(rs.begin() + long(idx));
                                 custom_round_cursor = std::max(0, custom_round_cursor - 1);
                                 rebuild();
                             }});
            items.push_back({Kind::button,
                             {bx, 426.0f, 460.0f, 58.0f},
                             "Move Selected Up",
                             "",
                             "",
                             "",
                             [this](int)
                             {
                                 auto &rs = host.draft.config.custom_rounds;
                                 if (custom_round_cursor > 0 &&
                                     std::size_t(custom_round_cursor) < rs.size())
                                 {
                                     std::swap(rs[std::size_t(custom_round_cursor)],
                                               rs[std::size_t(custom_round_cursor - 1)]);
                                     --custom_round_cursor;
                                     rebuild();
                                 }
                             }});
            items.push_back({Kind::button,
                             {bx, 516.0f, 460.0f, 58.0f},
                             "Save as Preset",
                             "",
                             "",
                             "",
                             [this](int)
                             {
                                 const string pid = host.presets.create_preset(
                                     "Custom #" + std::to_string(host.presets.presets.size() + 1),
                                     host.draft.config);
                                 if (pid.empty())
                                     say("Could not save preset (check limit 24)");
                                 else
                                 {
                                     save_presets();
                                     say("Saved custom championship preset");
                                 }
                             }});
            items.push_back({Kind::button,
                             {bx, 596.0f, 460.0f, 58.0f},
                             "Singers (" + std::to_string(host.draft.ids.size()) + ")",
                             "",
                             "",
                             "",
                             [this](int) { open(Page::registration); }});
            items.push_back({Kind::button,
                             {bx, 696.0f, 460.0f, 64.0f},
                             "Start Custom Event",
                             "",
                             "",
                             "",
                             [this](int)
                             {
                                 const auto lib = c.songs ? c.songs->library() : nullptr;
                                 const auto issues = PresetStore::validate_config(
                                     host.draft.config, int(host.draft.ids.size()),
                                     connected_mics(), lib.get());
                                 for (const auto &is : issues)
                                 {
                                     if (is.blocking)
                                     {
                                         say(is.message);
                                         return;
                                     }
                                 }
                                 const auto seed =
                                     std::uint64_t(std::time(nullptr)) ^ 0x3d3d3d3dULL;
                                 if (host.begin(s, connected_mics(), seed))
                                 {
                                     ctl.dirty = true;
                                     open(Host::page_for(s.championship));
                                 }
                             },
                             false,
                             true});
            add_hint(ui::Button::cross, "Edit / Run");
            add_hint(ui::Button::circle, "Hub");
            break;
        }
        case Page::saved_presets:
        {
            heading = "Saved Championship Presets";
            subtitle = host.presets.presets.empty()
                           ? "No custom presets saved yet — create one in Custom Championship"
                           : "Select a preset to load into the editor, duplicate, or delete";
            float y = 218.0f;
            for (std::size_t i = 0; i < host.presets.presets.size() && i < 8; ++i)
            {
                const auto &p = host.presets.presets[i];
                items.push_back({Kind::row,
                                 {120.0f, y, 1080.0f, 64.0f},
                                 p.name,
                                 std::to_string(p.config.custom_rounds.size()) + " rounds",
                                 "",
                                 "",
                                 [this, id = p.id](int)
                                 {
                                     if (const auto *found = host.presets.find(id))
                                     {
                                         host.draft.config = found->config;
                                         host.suggest(s);
                                         open(Page::custom_editor);
                                     }
                                 }});
                items.push_back({Kind::button,
                                 {1224.0f, y, 220.0f, 64.0f},
                                 "Duplicate",
                                 "",
                                 "",
                                 "",
                                 [this, id = p.id](int)
                                 {
                                     if (!host.presets.duplicate(id).empty())
                                     {
                                         save_presets();
                                         say("Duplicated preset");
                                         rebuild();
                                     }
                                 }});
                items.push_back({Kind::button,
                                 {1464.0f, y, 300.0f, 64.0f},
                                 confirm_delete_preset == int(i) ? "Confirm Delete?" : "Delete",
                                 "",
                                 "",
                                 "",
                                 [this, i, id = p.id](int)
                                 {
                                     if (confirm_delete_preset != int(i))
                                     {
                                         confirm_delete_preset = int(i);
                                         rebuild();
                                         return;
                                     }
                                     if (host.presets.erase(id))
                                     {
                                         save_presets();
                                         say("Preset deleted");
                                         confirm_delete_preset = -1;
                                         rebuild();
                                     }
                                 }});
                y += 76.0f;
            }
            items.push_back({Kind::button,
                             {120.0f, 880.0f, 340.0f, 64.0f},
                             "Back to Hub",
                             "",
                             "",
                             "",
                             [this](int) { open(Page::hub); }});
            add_hint(ui::Button::cross, "Load / Action");
            add_hint(ui::Button::circle, "Hub");
            break;
        }
        }

        if (focus >= int(items.size()))
            focus = std::max(0, int(items.size()) - 1);
    }

    void draw_bracket_body(const Context &ctx, DrawList &list) const
    {
        const auto &ch = s.championship;
        const int rounds = std::max(1, ch.bracket_rounds);
        const float left = 96.0f;
        const float area_w = 1728.0f;
        const float col_w = std::min(390.0f, (area_w - float(rounds - 1) * 32.0f) / float(rounds));
        const float top = 216.0f;
        const float area_h = 630.0f;

        for (int r = 0; r < rounds; ++r)
        {
            const float x = left + float(r) * (col_w + 32.0f);
            ui::text(list, ctx.fonts.semibold, cup_round_label(r, rounds, false), x + 4.0f, 200.0f,
                     19.0f, Color::rgb(0xFFD700u));
        }

        for (const auto &m : ch.matches)
        {
            if (m.is_third_place)
                continue;
            const int matches_in_round = std::max(1, (ch.bracket_size >> (m.round_index + 1)));
            int visible_slots = matches_in_round;
            int local_slot = m.slot_index;
            if (ch.bracket_size >= 16 && m.round_index <= 1)
            {
                const int half = std::max(1, matches_in_round / 2);
                const int start_slot = bracket_page * half;
                if (m.slot_index < start_slot || m.slot_index >= start_slot + half)
                    continue;
                visible_slots = half;
                local_slot = m.slot_index - start_slot;
            }

            const float cell_h = area_h / float(std::max(1, visible_slots));
            const float x = left + float(m.round_index) * (col_w + 32.0f);
            const float box_h = std::min(104.0f, cell_h - 14.0f);
            const float y = top + float(local_slot) * cell_h + (cell_h - box_h) * 0.5f;
            const Rect box{x, y, col_w, box_h};

            const bool is_cur = (m.id == ch.current_match_id);
            const Color border =
                is_cur ? Color::rgb(0xFFD700u)
                       : (m.completed ? Color::rgb(0x2EE68Au) : Color::rgb(0x9a82c8u, 0.45f));
            list.bordered_rect(box, 12.0f, Color::rgb(0x16122cu, 0.92f), is_cur ? 3.5f : 1.5f,
                               border);

            const string na =
                clip_text(m.player_a ? s.name(m.player_a) : (m.is_bye ? "BYE" : "TBD"), 20);
            const string nb =
                clip_text(m.player_b ? s.name(m.player_b) : (m.is_bye ? "BYE" : "TBD"), 20);
            const Color ca = (m.completed && m.winner == m.player_a) ? Color::rgb(0xFFD700u)
                                                                     : Color::rgb(0xFFFFFFu);
            const Color cb = (m.completed && m.winner == m.player_b) ? Color::rgb(0xFFD700u)
                                                                     : Color::rgb(0xD8D4ECu);

            ui::text(list, ctx.fonts.semibold, na, x + 14.0f, y + 32.0f, 20.0f, ca);
            ui::text(list, ctx.fonts.semibold, std::to_string(m.wins_a), x + col_w - 16.0f,
                     y + 32.0f, 20.0f, ca, Align::right);
            list.line(x + 12.0f, y + box_h * 0.5f, x + col_w - 12.0f, y + box_h * 0.5f, 1.0f,
                      Color::rgb(0xFFFFFFu, 0.14f));
            ui::text(list, ctx.fonts.regular, nb, x + 14.0f, y + box_h * 0.5f + 30.0f, 20.0f, cb);
            ui::text(list, ctx.fonts.regular, std::to_string(m.wins_b), x + col_w - 16.0f,
                     y + box_h * 0.5f + 30.0f, 20.0f, cb, Align::right);
        }
    }

    void draw_standings_body(const Context &ctx, DrawList &list) const
    {
        const auto &ch = s.championship;
        vector<const Member *> sorted;
        sorted.reserve(ch.members.size());
        for (const auto &m : ch.members)
            sorted.push_back(&m);
        std::sort(sorted.begin(), sorted.end(),
                  [](const Member *a, const Member *b)
                  {
                      if (a->rank != b->rank)
                          return (a->rank > 0 ? a->rank : 99) < (b->rank > 0 ? b->rank : 99);
                      return a->points_x10 > b->points_x10;
                  });

        list.rounded_rect({120.0f, 206.0f, 1680.0f, 44.0f}, 10.0f, Color::rgb(0x241d44u, 0.85f));
        ui::text(list, ctx.fonts.semibold, "#", 144.0f, 234.0f, 18.0f, Color::rgb(0xB8B0D8u));
        ui::text(list, ctx.fonts.semibold, "MOVE", 214.0f, 234.0f, 18.0f, Color::rgb(0xB8B0D8u));
        ui::text(list, ctx.fonts.semibold, "SINGER", 320.0f, 234.0f, 18.0f, Color::rgb(0xB8B0D8u));
        ui::text(list, ctx.fonts.semibold, "PTS", 940.0f, 234.0f, 18.0f, Color::rgb(0xFFD700u));
        ui::text(list, ctx.fonts.semibold, "ROUNDS", 1140.0f, 234.0f, 18.0f, Color::rgb(0xB8B0D8u));
        ui::text(list, ctx.fonts.semibold, "WINS", 1340.0f, 234.0f, 18.0f, Color::rgb(0xB8B0D8u));
        ui::text(list, ctx.fonts.semibold, "AVG ACC", 1540.0f, 234.0f, 18.0f,
                 Color::rgb(0x00D4FFu));

        const std::size_t start = std::size_t(standings_page) * 8;
        float y = 262.0f;
        for (std::size_t i = start; i < sorted.size() && i < start + 8; ++i)
        {
            const auto *m = sorted[i];
            list.rounded_rect({120.0f, y, 1680.0f, 66.0f}, 12.0f,
                              i == 0 ? Color::rgb(0x3a2b16u, 0.92f) : Color::rgb(0x16122au, 0.88f));
            list.rounded_rect({120.0f, y + 8.0f, 6.0f, 50.0f}, 3.0f, singer_color(int(i)));
            ui::text(list, ctx.fonts.display, std::to_string(m->rank > 0 ? m->rank : int(i + 1)),
                     144.0f, y + 41.0f, 24.0f,
                     i == 0 ? Color::rgb(0xFFD700u) : Color::rgb(0xFFFFFFu));
            const int d = m->rank_delta();
            const string mv = d > 0 ? ("+" + std::to_string(d)) : (d < 0 ? std::to_string(d) : "-");
            const Color mvc = d > 0 ? Color::rgb(0x2EE68Au)
                                    : (d < 0 ? Color::rgb(0xFF406Cu) : Color::rgb(0x9A92B8u));
            ui::text(list, ctx.fonts.semibold, mv, 214.0f, y + 41.0f, 20.0f, mvc);
            ui::text(list, ctx.fonts.semibold, clip_text(s.name(m->id), 28), 320.0f, y + 41.0f,
                     24.0f, Color::rgb(0xFFFFFFu));
            ui::text(list, ctx.fonts.display, fmt_pts(m->points_x10), 940.0f, y + 41.0f, 24.0f,
                     Color::rgb(0xFFD700u));
            ui::text(list, ctx.fonts.regular, std::to_string(m->rounds_played), 1140.0f, y + 41.0f,
                     22.0f, Color::rgb(0xE0DCF4u));
            ui::text(list, ctx.fonts.regular, std::to_string(m->round_wins), 1340.0f, y + 41.0f,
                     22.0f, Color::rgb(0xE0DCF4u));
            ui::text(list, ctx.fonts.semibold, std::to_string(m->avg_accuracy() / 100) + "%",
                     1540.0f, y + 41.0f, 22.0f, Color::rgb(0x00D4FFu));
            y += 74.0f;
        }
    }

    void draw_podium_body(const Context &ctx, DrawList &list) const
    {
        const auto &ch = s.championship;
        vector<const Member *> sorted;
        for (const auto &m : ch.members)
            sorted.push_back(&m);
        std::sort(sorted.begin(), sorted.end(), [](const Member *a, const Member *b)
                  { return (a->rank > 0 ? a->rank : 99) < (b->rank > 0 ? b->rank : 99); });

        struct Slot
        {
            std::size_t idx;
            float x, h;
            const char *place;
            Color col;
        };
        const std::array<Slot, 3> slots = {{
            {1, 340.0f, 210.0f, "2ND", Color::rgb(0xD8E0ECu)},
            {0, 740.0f, 290.0f, "1ST", Color::rgb(0xFFD700u)},
            {2, 1140.0f, 170.0f, "3RD", Color::rgb(0xD48B54u)},
        }};
        const float base_y = 640.0f;
        for (const auto &sl : slots)
        {
            if (sl.idx >= sorted.size())
                continue;
            const auto *m = sorted[sl.idx];
            const Rect ped{sl.x, base_y - sl.h, 360.0f, sl.h};
            list.bordered_rect(ped, 16.0f, sl.col.with_alpha(0.22f), 3.0f, sl.col);
            ui::text(list, ctx.fonts.display, sl.place, ped.cx(), ped.y + 46.0f, 32.0f, sl.col,
                     Align::center);
            ui::text(list, ctx.fonts.semibold, clip_text(s.name(m->id), 20), ped.cx(),
                     ped.y - 16.0f, 28.0f, Color::rgb(0xFFFFFFu), Align::center);
            ui::text(list, ctx.fonts.regular,
                     ch.config.format == Format::cup
                         ? ("Avg " + std::to_string(m->avg_accuracy() / 100) + "%")
                         : (fmt_pts(m->points_x10) + " pts"),
                     ped.cx(), ped.y + 92.0f, 22.0f, Color::rgb(0xE8E4FFu), Align::center);
        }

        float ax = 120.0f;
        for (std::size_t i = 0; i < ch.awards.size() && i < 4; ++i)
        {
            const auto &aw = ch.awards[i];
            const Rect card{ax, 684.0f, 405.0f, 146.0f};
            list.bordered_rect(card, 14.0f, Color::rgb(0x181430u, 0.92f), 2.0f,
                               Color::rgb(0xFFD700u, 0.75f));
            ui::text(list, ctx.fonts.semibold, clip_text(aw.title, 26), ax + 18.0f, 718.0f, 21.0f,
                     Color::rgb(0xFFD700u));
            ui::text(list, ctx.fonts.semibold,
                     clip_text(aw.recipient ? s.name(aw.recipient) : "Whole Party", 26), ax + 18.0f,
                     752.0f, 20.0f, Color::rgb(0xFFFFFFu));
            ui::text(list, ctx.fonts.regular, clip_text(aw.detail, 40), ax + 18.0f, 788.0f, 16.0f,
                     Color::rgb(0xC8C2E0u));
            ax += 425.0f;
        }
    }

  public:
    explicit ChampionshipScreen(Context &ctx)
        : c(ctx), ctl(ctx.party), s(ctx.party.state), host(ctx.party.championships),
          page(ctx.party.championships.page)
    {
    }

    const char *id() const override
    {
        return "championships";
    }
    const char *title() const override
    {
        return "Championships";
    }
    std::span<const ui::Hint> hints() const override
    {
        return {hint_items.data(), hint_count};
    }

    void enter() override
    {
        if (s.championship.stage == Stage::interrupted)
            page = Page::recovery;
        else if (s.championship.active() && page == Page::hub)
            page = Host::page_for(s.championship);
        host.suggest(s);
        rebuild();
    }

    void update(const InputFrame &input, float dt, ui::Feedback &feedback) override
    {
        anim_t += dt;
        if (status_timer > 0.0f)
            status_timer = std::max(0.0f, status_timer - dt);
        if (page != built_page || party_singers() != built_singers ||
            s.championship.current_round != built_round || s.championship.active() != built_active)
        {
            focus = 0;
            rebuild();
        }

        if (announce)
        {
            announce = false;
            if (page == Page::podium)
                feedback.play(audio::Cue::new_record);
            else if (page == Page::round_results)
                feedback.play(audio::Cue::reveal);
        }
        // Only leave completed results automatically. Never start live audio unattended.
        if (advance_in > 0)
        {
            if (input.pressed || input.nav != Direction::none || input.pointer.click ||
                input.focus_lost || s.paused || !s.championship.active())
                advance_in = 0;
            else if (!s.audience.active_poll.active() && (advance_in -= dt) <= 0)
            {
                s.championship.advance_stage();
                ctl.dirty = true;
                open(Host::page_for(s.championship));
                feedback.play(audio::Cue::slide);
                return;
            }
        }
        if (input.pressed & action_bit(Action::back))
        {
            feedback.play(audio::Cue::back);
            if (page == Page::hub)
                go(kPartyScreen);
            else if (page == Page::registration || page == Page::teams)
                open(host.draft.config.format == Format::custom ? Page::custom_editor
                                                                : Page::setup);
            else if (page == Page::venue_intro)
                open(Page::tour_map);
            else
                open(Page::hub);
            return;
        }

        const int count = int(items.size());
        if (count > 0)
        {
            // Actions may rebuild the rows. Keep the selected callback alive until it returns.
            if (input.target >= 0 && input.target < count)
                focus = input.target;
            const int dir = input.nav == Direction::left || input.nav == Direction::up ? -1 : 1;
            const bool change = (input.nav == Direction::left || input.nav == Direction::right) &&
                                items[std::size_t(focus)].adjustable;
            if (change || input.is_pressed(Action::confirm))
            {
                auto action = items[std::size_t(focus)].action;
                if (action)
                {
                    feedback.play(change ? audio::Cue::slider : audio::Cue::select);
                    action(change ? dir : 1);
                }
            }
            else if (input.nav != Direction::none)
            {
                focus = (focus + count + dir) % count;
                feedback.play(audio::Cue::focus);
            }
        }
    }

    void draw(const Context &ctx, Frame &frame) const override
    {
        targets.items.clear();
        auto &list = frame.scene;
        const auto &pal = karaoke_palette();
        const bool reduced = ctx.settings.reduced_motion;

        list.gradient_rect({0.0f, 0.0f, 1920.0f, 1080.0f}, 0.0f, pal.background_top,
                           pal.background_bottom);

        game::art::label(list, ctx.fonts.display, heading, 120, 103, 50, 1650, pal.text);
        game::art::label(list, ctx.fonts.semibold, subtitle, 120, 148, 29, 1650, pal.text_muted);
        list.line(120, 168, 1800, 168, 3, pal.accent2.with_alpha(.55f));

        if (page == Page::bracket)
            draw_bracket_body(ctx, list);
        else if (page == Page::standings)
            draw_standings_body(ctx, list);
        else if (page == Page::podium)
        {
            game::art::confetti(list, anim_t, pal.gold, reduced);
            draw_podium_body(ctx, list);
        }
        else if (page == Page::preview)
        {
            float y = 214.0f;
            for (std::size_t i = 0; i < s.championship.plan.size() && i < 8; ++i)
            {
                const auto &pr = s.championship.plan[i];
                list.rounded_rect({120.0f, y, 1680.0f, 66.0f}, 12.0f, Color::rgb(0x16122cu, 0.90f));
                ui::text(list, ctx.fonts.display, "Round " + std::to_string(i + 1), 146.0f,
                         y + 41.0f, 22.0f, Color::rgb(0xFFD700u));
                ui::text(list, ctx.fonts.semibold, clip_text(preview_round_label(pr), 54), 340.0f,
                         y + 41.0f, 22.0f, Color::rgb(0xFFFFFFu));
                if (pr.substituted && !pr.substitution_note.empty())
                {
                    ui::text(list, ctx.fonts.regular, clip_text(pr.substitution_note, 48), 1780.0f,
                             y + 41.0f, 16.0f, Color::rgb(0x00D4FFu), Align::right);
                }
                y += 76.0f;
            }
        }
        else if (page == Page::venue_intro)
        {
            const auto &vd = venue_def(s.championship.active_venue);
            hud::draw_venue_art(list, vd.index, {120.0f, 210.0f, 620.0f, 400.0f}, true, false,
                                anim_t, reduced);
            list.rounded_rect({780.0f, 210.0f, 1020.0f, 400.0f}, 16.0f,
                              Color::rgb(0x16122cu, 0.92f));
            ui::text(list, ctx.fonts.semibold, clip_text(vd.intro_text, 66), 816.0f, 268.0f, 22.0f,
                     Color::rgb(0xFFFFFFu));
            ui::text(list, ctx.fonts.semibold, "Primary Objective:", 816.0f, 368.0f, 20.0f,
                     Color::rgb(0x2EE68Au));
            ui::text(list, ctx.fonts.regular, clip_text(vd.primary_objective, 70), 816.0f, 402.0f,
                     20.0f, Color::rgb(0xE8E4FFu));
            ui::text(list, ctx.fonts.semibold, "Bonus Objective:", 816.0f, 476.0f, 20.0f,
                     Color::rgb(0xFFD700u));
            ui::text(list, ctx.fonts.regular, clip_text(vd.bonus_objective, 70), 816.0f, 510.0f,
                     20.0f, Color::rgb(0xE8E4FFu));
        }
        else if (page == Page::round_intro || page == Page::finale_intro || page == Page::tiebreak)
        {
            const Rect card{260.0f, 240.0f, 1400.0f, 480.0f};
            const Color border = (page == Page::finale_intro || page == Page::tiebreak)
                                     ? Color::rgb(0xFFD700u)
                                     : Color::rgb(0x00D4FFu);
            list.bordered_rect(card, 20.0f, Color::rgb(0x16122cu, 0.95f), 3.0f, border);
            hud::draw_format_emblem(list, s.championship.config.format, 960.0f, 354.0f, 64.0f,
                                    border, Color::rgb(0xFF2E93u), anim_t, reduced);
            ui::text(list, ctx.fonts.display, clip_text(subtitle, 60), 960.0f, 484.0f, 34.0f,
                     Color::rgb(0xFFFFFFu), Align::center);
            const string info_line =
                page == Page::finale_intro
                    ? "Title contenders take the stage with elevated championship points!"
                    : ("Singers: " + std::to_string(s.championship.members.size()) +
                       "  ·  Song policy: " + song_policy_name(s.championship.config.song_policy));
            ui::text(list, ctx.fonts.regular, info_line, 960.0f, 548.0f, 23.0f,
                     Color::rgb(0xC6C0E4u), Align::center);
        }
        else if (page == Page::round_results && !s.championship.completed_rounds.empty())
        {
            const auto &rr = s.championship.completed_rounds.back();
            const bool cup = s.championship.config.format == Format::cup;
            const bool tour = s.championship.config.format == Format::world_tour;
            const bool two = rr.performances.size() > 8;
            const float width = two ? 826.f : 1680.f;
            for (std::size_t i = 0; i < rr.performances.size() && i < 16; ++i)
            {
                const auto &p = rr.performances[i];
                const float x = i < 8 ? 120.f : 974.f;
                const float y = 210 + 76 * float(i % 8);
                list.rounded_rect({x, y, width, 66}, 16, pal.panel);
                const string rank = p.placement > 0 ? "#" + std::to_string(p.placement) : "—";
                if (!cup && !tour)
                    ui::text(list, ctx.fonts.display, rank, x + 20, y + 43, 28, pal.gold);
                game::art::label(list, ctx.fonts.semibold, s.name(p.id), x + 96, y + 43, 29,
                                 width - 420, pal.text);
                ui::text(list, ctx.fonts.semibold,
                         p.valid ? std::to_string(p.raw_accuracy / 100) + "%" : "No score",
                         x + width - 212, y + 43, 24, pal.accent2, Align::right);
                if (cup && rr.winner == p.id)
                    ui::text(list, ctx.fonts.display, "Match winner", x + width - 22, y + 43, 25,
                             pal.gold, Align::right);
                else if (!cup && !tour)
                    ui::text(list, ctx.fonts.display, "+" + fmt_pts(p.points_awarded_x10) + " pts",
                             x + width - 22, y + 43, 26, pal.text, Align::right);
            }
            if (tour)
            {
                const string team = string("Team result  ·  ") + coop::rating_name(rr.coop_rating) +
                                    "  ·  " + std::to_string(rr.coop_score) + " / 10,000";
                ui::text(list, ctx.fonts.display, team, 120, 855, 28, pal.gold);
            }
            if (advance_in > 0)
            {
                const string hint = s.audience.active_poll.active()
                                        ? "Waiting for the vote"
                                        : "Continuing in " +
                                              std::to_string(int(std::ceil(advance_in))) +
                                              "s     ·     Move to pause";
                ui::text(list, ctx.fonts.semibold, hint, 120, 917, 28, pal.text_muted);
                list.rounded_rect({120, 933, 950 * advance_in / 12, 6}, 3, pal.accent2);
            }
        }
        else if (page == Page::summary)
        {
            const auto sum = s.championship.build_summary();
            list.rounded_rect({120.0f, 210.0f, 1680.0f, 620.0f}, 18.0f,
                              Color::rgb(0x16122cu, 0.92f));
            ui::text(list, ctx.fonts.display, sum.event_name, 160.0f, 268.0f, 34.0f,
                     Color::rgb(0xFFD700u));
            ui::text(list, ctx.fonts.semibold,
                     "Songs: " + std::to_string(sum.total_songs) +
                         "  ·  Rounds: " + std::to_string(sum.total_rounds) +
                         "  ·  Duration: " + fmt_duration(sum.total_duration_s),
                     160.0f, 314.0f, 22.0f, Color::rgb(0x00D4FFu));
            float hy = 376.0f;
            for (const auto &h : sum.highlights)
            {
                ui::text(list, ctx.fonts.regular, "• " + h, 160.0f, hy, 22.0f,
                         Color::rgb(0xFFFFFFu));
                hy += 38.0f;
            }
            hy += 14.0f;
            for (std::size_t i = 0; i < sum.awards.size() && i < 6; ++i)
            {
                const auto &aw = sum.awards[i];
                ui::text(list, ctx.fonts.semibold,
                         "★ " + aw.title + " — " + (aw.recipient ? s.name(aw.recipient) : "Team") +
                             " (" + aw.detail + ")",
                         160.0f, hy, 20.0f, Color::rgb(0xFFD700u));
                hy += 34.0f;
            }
        }
        else if (page == Page::recovery)
        {
            list.bordered_rect({120.0f, 230.0f, 1680.0f, 380.0f}, 18.0f,
                               Color::rgb(0x221430u, 0.92f), 2.5f, Color::rgb(0xFFB830u));
            ui::text(list, ctx.fonts.display, s.championship.config.name, 160.0f, 300.0f, 32.0f,
                     Color::rgb(0xFFFFFFu));
            ui::text(list, ctx.fonts.regular,
                     "Completed rounds preserved: " +
                         std::to_string(s.championship.completed_rounds.size()) +
                         "  ·  Your bracket, scores, and planned schedule are intact.",
                     160.0f, 364.0f, 24.0f, Color::rgb(0xE8E4FFu));
            ui::text(list, ctx.fonts.regular,
                     "Interrupted performances are never automatically counted as completed.",
                     160.0f, 420.0f, 22.0f, Color::rgb(0xFFB830u));
        }

        // Interactive items
        for (int i = 0; i < int(items.size()); ++i)
        {
            const auto &it = items[std::size_t(i)];
            targets.add(it.r, i);
            const bool focused = (i == focus);
            const Color border =
                focused ? Color::rgb(0xFFD700u)
                        : (it.accent ? Color::rgb(0x00D4FFu, 0.65f) : Color::rgb(0xFFFFFFu, 0.16f));

            if (it.kind == Kind::card)
            {
                const auto &fd = format_def(it.format);
                const Color acc = argb(fd.accent);
                const Color acc2 = argb(fd.accent2);
                list.bordered_rect(it.r, 18.0f,
                                   focused ? Color::rgb(0x221a42u, 0.96f)
                                           : Color::rgb(0x141028u, 0.90f),
                                   focused ? 3.5f : 1.5f, focused ? acc : border);
                hud::draw_format_emblem(list, it.format, it.r.x + 58.0f, it.r.y + 62.0f, 34.0f, acc,
                                        acc2, anim_t, reduced);
                ui::text(list, ctx.fonts.display, it.title, it.r.x + 112.0f, it.r.y + 54.0f, 25.0f,
                         Color::rgb(0xFFFFFFu));
                ui::text(list, ctx.fonts.semibold, clip_text(it.value, 32), it.r.x + 112.0f,
                         it.r.y + 84.0f, 18.0f, it.accent ? acc : Color::rgb(0xFF6B6Bu));
                ui::text(list, ctx.fonts.regular, clip_text(it.detail, 54), it.r.x + 28.0f,
                         it.r.y + 150.0f, 17.0f, Color::rgb(0xCFC9E8u));
                if (!it.detail2.empty())
                {
                    ui::text(list, ctx.fonts.semibold, clip_text(it.detail2, 50), it.r.x + 28.0f,
                             it.r.y + 216.0f, 17.0f, acc.with_alpha(0.92f));
                }
            }
            else if (it.kind == Kind::venue)
            {
                const bool unlocked = it.accent;
                const bool done = it.value.find("Stars") != string::npos;
                list.bordered_rect(it.r, 18.0f,
                                   focused ? Color::rgb(0x241b44u, 0.96f)
                                           : Color::rgb(0x141028u, 0.90f),
                                   focused ? 3.5f : 1.5f, border);
                hud::draw_venue_art(list, it.venue_idx,
                                    {it.r.x + 18.0f, it.r.y + 18.0f, it.r.w - 36.0f, 196.0f},
                                    unlocked, done, anim_t, reduced);
                ui::text(list, ctx.fonts.display, it.title, it.r.x + 20.0f, it.r.y + 262.0f, 23.0f,
                         unlocked ? Color::rgb(0xFFFFFFu) : Color::rgb(0x88829Eu));
                ui::text(list, ctx.fonts.regular, it.detail, it.r.x + 20.0f, it.r.y + 300.0f, 18.0f,
                         Color::rgb(0xC6C0E4u));
                ui::text(list, ctx.fonts.display, it.value, it.r.x + 20.0f, it.r.y + 420.0f, 22.0f,
                         done ? Color::rgb(0xFFD700u)
                              : (unlocked ? Color::rgb(0x2EE68Au) : Color::rgb(0x88829Eu)));
            }
            else if (it.kind == Kind::row)
            {
                list.bordered_rect(it.r, 12.0f,
                                   focused ? Color::rgb(0x261e48u, 0.96f)
                                           : Color::rgb(0x15112au, 0.88f),
                                   focused ? 3.0f : 1.5f, border);
                ui::text(list, ctx.fonts.semibold, clip_text(it.title, 44), it.r.x + 22.0f,
                         it.r.y + 40.0f, 22.0f, Color::rgb(0xFFFFFFu));
                ui::text(list, ctx.fonts.semibold, clip_text(it.value, 32), it.r.x + it.r.w - 22.0f,
                         it.r.y + 40.0f, 22.0f,
                         it.accent ? Color::rgb(0x2EE68Au) : Color::rgb(0x00D4FFu), Align::right);
            }
            else
            {
                const Color fill =
                    it.accent
                        ? (focused ? Color::rgb(0xFF4DA6u) : Color::rgb(0xD83086u))
                        : (focused ? Color::rgb(0x2b2252u, 0.96f) : Color::rgb(0x181430u, 0.90f));
                list.bordered_rect(it.r, 14.0f, fill, focused ? 3.0f : 1.5f, border);
                ui::text(list, ctx.fonts.display, it.title, it.r.cx(), it.r.cy() + 8.0f, 22.0f,
                         Color::rgb(0xFFFFFFu), Align::center);
            }
        }

        if (!status_msg.empty() && status_timer > 0.0f)
        {
            const Rect sb{520.0f, 954.0f, 880.0f, 44.0f};
            list.bordered_rect(sb, 12.0f, Color::rgb(0x2e1638u, 0.95f), 2.0f,
                               Color::rgb(0xFFD700u));
            ui::text(list, ctx.fonts.semibold, clip_text(status_msg, 64), sb.cx(), sb.y + 29.0f,
                     19.0f, Color::rgb(0xFFFFFFu), Align::center);
        }
    }
};
} // namespace

std::unique_ptr<Screen> make_championship_screen(Context &context)
{
    return std::make_unique<ChampionshipScreen>(context);
}

} // namespace hui::app
