// GoldenNote - Party games: choosing one, the rounds between songs, and who won.
// Copyright (C) 2026 GoldenNote contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// Each page lists its items with their places; moving, clicking and drawing work on that list.
// What is true lives in party::State::game and game::Host, so leaving this screen loses nothing.
#include "app/cooperative_hud.hpp"
#include "app/game_art.hpp"
#include "app/karaoke_layout.hpp"
#include "app/modifier_hud.hpp"
#include "app/screens.hpp"
#include "app/search_edit.hpp"
#include "app/song_library.hpp"
#include "app/thumbs.hpp"
#include "app/song_browser_model.hpp"
#include "ui/components.hpp"
#include <cmath>
#include <functional>
namespace hui::app
{
namespace game
{
using gfx::Align;
using gfx::Color;
using gfx::DrawList;
using gfx::Rect;
using std::to_string;
using Fn = std::function<void(int)>;
class GamesScreen final : public Screen
{
    enum class Look
    {
        card,
        row,
        button,
        person,
        stage, // a singer on the introduction: only the frame, the picture is drawn behind
    };
    struct Item
    {
        Look look;
        Rect r;
        string text, value;
        Fn action;
        bool adjustable = false, scrolls = false, on = false;
        Mode mode = Mode::pass;
        Id person = 0;
    };
    static constexpr float kTop = 226, kBottom = 1010, kButtonY = 908, kAuto = 10;

    Context &c;
    party::Controller &ctl;
    party::State &s;
    Host &host;
    Page &page;
    Page before = Page::hub;
    vector<Item> items;
    int focus = 0;
    float scroll = 0;
    float clock = 0; // since the page opened
    float run = 0;   // of the moving pictures; stands still with reduced motion
    float wait = -1; // seconds until the next song starts by itself, -1 when it doesn't
    string heading, subtitle, notice, question;
    Fn confirmed;
    ui::Keyboard keys;
    SearchEdit editor;
    string edit;
    bool last_round = false; // the results shown are the last ones
    bool to_challenges = false;
    int hub_category = 0; // 0: All Games, 1: Competitive, 2: Cooperative
    int coop_preset_idx = 0;
    int naming = -1; // a team, or 2 for a guest
    vector<int> slots;
    std::array<ui::Hint, 2> prompts{};

    const Session &g() const
    {
        return s.game;
    }
    const party::Player *player(Id id) const
    {
        return const_cast<party::State &>(s).player(id);
    }
    void go(std::size_t screen)
    {
        c.nav.go_to = true;
        c.nav.screen_index = int(screen);
    }
    void open(Page p)
    {
        page = p;
        focus = 0;
        scroll = clock = 0;
        wait = -1;
        notice.clear();
        naming = -1;
        const bool again = g().number > 1 || (g().round() && g().round()->act_index() > 0);
        if (p == Page::intro && again && s.options.automatic)
            wait = kAuto;
        if (p == Page::setup)
            host.suggest(s);
        if (p == Page::song)
            host.reset_search();
        if (p == Page::results)
        {
            Session next = g();
            next.advance();
            last_round = next.stage == Stage::finished;
        }
        if (p == Page::intro && g().stage == Stage::intro)
        {
            // A song the game found itself comes here without knowing the microphones.
            slots = connected();
            s.game.deal(slots);
        }
        build();
        // The button that goes on is what most want next.
        for (int i = 0; i < int(items.size()); ++i)
            if ((p == Page::intro || p == Page::teams) &&
                items[std::size_t(i)].look == Look::button)
            {
                focus = i;
                break;
            }
    }
    void show_game()
    {
        ctl.dirty = true;
        host.award(s);
        open(page_for(g()));
    }
    void ask(string text, Fn yes)
    {
        before = page;
        question = std::move(text);
        confirmed = std::move(yes);
        open(Page::confirm);
    }
    void warn(const string &text)
    {
        notice = text;
        c.toasts.push(ui::StatusKind::warning, text);
    }
    int mic_count() const
    {
        return int(std::count(std::begin(c.mics.singer), std::end(c.mics.singer),
                              ui::MicState::connected));
    }
    vector<int> connected() const
    {
        vector<int> out;
        for (int i = 0; i < int(kMaxSingers); ++i)
            if (c.mics.singer[i] == ui::MicState::connected)
                out.push_back(i);
        return out;
    }
    Host::Read reader() const
    {
        return [this](const string &id, string &bytes) { return c.songs->read_chart(id, bytes); };
    }
    std::uint64_t dice() const
    {
        return std::uint64_t(std::time(nullptr)) * 2654435761u ^
               std::uint64_t(c.voice ? c.voice->now_us() : 1);
    }
    void microphones()
    {
        c.mics_return = kGamesScreen;
        go(kMicrophonesScreen);
    }
    void pick_song()
    {
        host.picking = true;
        ctl.browsing = false;
        c.online_picking_song = false;
        go(kSongBrowserScreen);
    }
    void end_game()
    {
        ask("End this game?",
            [this](int)
            {
                if (champ::Host::owns_game(s))
                {
                    ctl.championships.release_owned_game(s, host, true);
                    ctl.dirty = true;
                    go(kChampionshipScreen);
                    return;
                }
                // With something sung the standings count; otherwise there is nothing to show.
                if (s.game.counted)
                    s.game.finish();
                else
                    s.game.cancel();
                host.referee.reset();
                show_game();
            });
    }

    // ---- items ----
    Item &add(Look look, Rect r, string text, Fn action)
    {
        Item i;
        i.look = look;
        i.r = r;
        i.text = std::move(text);
        i.action = std::move(action);
        items.push_back(std::move(i));
        return items.back();
    }
    Item &row(string text, string value, Fn action, bool adjustable = false)
    {
        int n = 0;
        for (auto &i : items)
            n += i.scrolls;
        auto &i = add(Look::row, {96, kTop + 88.f * float(n), 973, 76}, std::move(text),
                      std::move(action));
        i.value = std::move(value);
        i.adjustable = adjustable;
        i.scrolls = true;
        return i;
    }
    void buttons(vector<std::pair<string, Fn>> list)
    {
        const float gap = 24, all = 1728;
        const float w = std::min(420.f, (all - gap * float(list.size() - 1)) / float(list.size()));
        float x = 960 - (w * float(list.size()) + gap * float(list.size() - 1)) / 2;
        for (auto &[text, action] : list)
        {
            add(Look::button, {x, kButtonY, w, 82}, text, action);
            x += w + gap;
        }
    }
    string names(const vector<Id> &ids) const
    {
        string out;
        for (Id id : ids)
            out += (out.empty() ? "" : ", ") + s.name(id);
        return out;
    }

    void build()
    {
        items.clear();
        heading.clear();
        subtitle.clear();
        switch (page)
        {
        case Page::hub:
            build_hub();
            break;
        case Page::setup:
            build_setup();
            break;
        case Page::people:
            build_people();
            break;
        case Page::teams:
            build_teams();
            break;
        case Page::song:
            build_song();
            break;
        case Page::intro:
            build_intro();
            break;
        case Page::results:
            build_results();
            break;
        case Page::standings:
            heading = "Standings";
            subtitle = string(g().def().title) + "   /   " + rule_line(g().mode, g().rules);
            buttons({{"Back", [this](int) { open(page_for(g())); }}});
            break;
        case Page::interrupted:
            build_interrupted();
            break;
        case Page::finished:
            build_finished();
            break;
        case Page::confirm:
            heading = question;
            add(Look::button, {540, 470, 400, 92}, "Cancel", [this](int) { open(before); });
            add(Look::button, {980, 470, 400, 92}, "Yes",
                [this](int)
                {
                    auto yes = confirmed;
                    yes(1);
                });
            break;
        }
        focus = std::clamp(focus, 0, std::max(0, int(items.size()) - 1));
    }
    void build_hub()
    {
        heading = "Party Games";
        subtitle.clear();
        // Category filter pills cleanly placed below the heading without overlapping subtitle.
        static constexpr const char *kCats[3] = {"All (8)", "Competitive", "Cooperative"};
        for (int ci = 0; ci < 3; ++ci)
        {
            const Rect tab{96.f + float(ci) * 292.f, 152.f, 274.f, 54.f};
            auto &it = add(Look::button, tab, kCats[ci],
                           [this, ci](int)
                           {
                               hub_category = ci;
                               build();
                           });
            it.on = (hub_category == ci);
        }

        vector<const Definition *> shown;
        for (auto &d : modes())
        {
            if (hub_category == 1 && d.cooperative)
                continue;
            if (hub_category == 2 && !d.cooperative)
                continue;
            shown.push_back(&d);
        }

        const int total = int(shown.size());
        for (int idx = 0; idx < total; ++idx)
        {
            const auto &d = *shown[std::size_t(idx)];
            Rect r;
            if (total > 5)
            {
                const int col = idx % 4;
                const int row = idx / 4;
                r = {96.f + float(col) * 438.f, 234.f + float(row) * 364.f, 414.f, 340.f};
            }
            else if (total == 3)
            {
                r = {96.f + float(idx) * 588.f, 270.f, 552.f, 420.f};
            }
            else
            {
                const bool second = idx > 2;
                r = {second ? 390.f + 588.f * float(idx - 3) : 96.f + 588.f * float(idx),
                     second ? 610.f : 234.f, 552.f, 350.f};
            }
            add(Look::card, r, d.title,
                [this, m = d.mode](int)
                {
                    const auto choose = [this, m](int)
                    {
                        host.draft.mode = m;
                        open(Page::setup);
                    };
                    if (g().active())
                        ask(string("Leave ") + g().def().title + " for another game?",
                            [this, choose](int)
                            {
                                s.game.cancel();
                                ctl.dirty = true;
                                choose(1);
                            });
                    else
                        choose(1);
                })
                .mode = d.mode;
        }
        if (g().active())
            add(Look::button, {1210, 76, 614, 88}, string("Continue ") + g().def().title,
                [this](int) { open(page_for(g())); });
        if (focus < 3 && total > 0 && clock == 0)
            focus = 3;
    }
    void build_setup()
    {
        auto &d = definition(host.draft.mode);
        auto &rules = host.draft.rule();
        heading = d.title;
        subtitle = d.line;
        row("Start", "",
            [this](int)
            {
                const auto why = Session::trouble_with(host.draft.mode, host.draft.ids,
                                                       host.draft.team, mic_count());
                if (!why.empty())
                {
                    warn(why);
                    return;
                }
                const auto rep =
                    mods::validate(s.modifiers, host.draft.mode, host.draft.rule().format);
                if (!rep.ok())
                {
                    warn(rep.errors.front());
                    return;
                }
                if (host.begin(s, mic_count(), dice()))
                    show_game();
            });
        row("Singers", to_string(host.draft.ids.size()) + "  ·  " + names(host.draft.ids),
            [this](int) { open(Page::people); });
        if (d.cooperative)
        {
            const auto &plist = coop::presets();
            const int pn = int(plist.size());
            const string pname = (coop_preset_idx >= 0 && coop_preset_idx < pn)
                                     ? plist[std::size_t(coop_preset_idx)].name
                                     : "Custom";
            row(
                "Co-op Preset", pname,
                [this, pn](int by)
                {
                    if (pn <= 0)
                        return;
                    coop_preset_idx = (coop_preset_idx + pn + by) % pn;
                    host.apply_coop_preset(s, coop::presets()[std::size_t(coop_preset_idx)]);
                    host.suggest(s);
                },
                true);
        }
        if (d.teams)
            row("Teams", host.draft.teams[0].name + " vs " + host.draft.teams[1].name,
                [this](int) { open(Page::teams); });
        row("Microphones ready", to_string(mic_count()) + " of 4", [this](int) { microphones(); });
        for (auto &o : options(host.draft.mode))
        {
            if (o.when && rules.*o.when != o.is)
                continue;
            string value = to_string(rules.*o.field);
            for (auto &[v, label] : o.values)
                if (v == rules.*o.field)
                    value = label;
            row(
                o.label, value,
                [&rules, &o](int by)
                {
                    const int n = std::max(1, int(o.values.size()));
                    int at = 0;
                    while (at < n && o.values[std::size_t(at)].first != rules.*o.field)
                        ++at;
                    rules.*o.field = o.values[std::size_t((at % n + n + by) % n)].first;
                },
                true);
        }
        row(
            "Language", rules.language.empty() ? "Any" : rules.language,
            [this, &rules](int by)
            {
                vector<string> all{""};
                for (auto &l : c.songs->library()->languages())
                    all.push_back(l.name);
                const int n = int(all.size());
                const int at = int(std::find(all.begin(), all.end(), rules.language) - all.begin());
                rules.language = all[std::size_t((at % n + n + by) % n)];
            },
            true);
        row("Challenges", s.modifiers.summary(),
            [this](int)
            {
                to_challenges = true;
                c.modifiers = s.modifiers;
                c.challenges_return = int(kGamesScreen);
                go(kChallengesScreen);
            });
    }
    void build_people()
    {
        auto &d = definition(host.draft.mode);
        heading = "Who sings?";
        subtitle = string(d.title) + "   /   " +
                   (d.least == d.most ? to_string(d.least)
                                      : to_string(d.least) + " to " + to_string(d.most)) +
                   " singers   /   " + to_string(host.draft.ids.size()) + " chosen";
        int n = 0;
        const auto tile = [&](string text, Fn f) -> Item &
        {
            auto &i =
                add(Look::person, {96 + 876.f * float(n % 2), kTop + 88.f * float(n / 2), 852, 76},
                    std::move(text), std::move(f));
            i.scrolls = true;
            ++n;
            return i;
        };
        tile("Done", [this](int) { open(Page::setup); });
        tile("Add a guest",
             [this](int)
             {
                 if (!s.options.guests)
                     warn("Guests are off in the party settings");
                 else
                     begin_edit("Guest", 2);
             });
        for (auto &p : s.people)
            if (p.here && !p.spectator)
            {
                const bool on = std::count(host.draft.ids.begin(), host.draft.ids.end(), p.id) != 0;
                auto &i = tile(p.name,
                               [this, id = p.id, on](int)
                               {
                                   auto &draft = host.draft;
                                   const int most = definition(draft.mode).most;
                                   // In a duel a third one takes the place of the first.
                                   if (!on && int(draft.ids.size()) >= most)
                                       draft.toggle(draft.ids.front());
                                   draft.toggle(id);
                               });
                i.person = p.id;
                i.on = on;
            }
    }
    void build_teams()
    {
        heading = "Teams";
        subtitle = "Choose a singer to change sides";
        auto &draft = host.draft;
        for (int side : {0, 1})
        {
            int n = 0;
            const auto size = std::count(draft.team.begin(), draft.team.end(), side);
            const float pitch = std::min(70.f, 500.f / float(std::max<long>(1, size)));
            const float x = side ? 984.f : 96.f;
            add(Look::row, {x + 24, 250, 560, 72}, draft.teams[std::size_t(side)].name,
                [this, side](int) { begin_edit(host.draft.teams[std::size_t(side)].name, side); });
            auto &color = add(Look::row, {x + 600, 250, 216, 72},
                              art::team_color_name(draft.teams[std::size_t(side)].color),
                              [this, side](int by)
                              {
                                  auto &mine = host.draft.teams[std::size_t(side)].color;
                                  const int other = host.draft.teams[std::size_t(1 - side)].color;
                                  // Two teams never look alike.
                                  do
                                      mine = (mine + by + art::kTeamColors) % art::kTeamColors;
                                  while (mine == other);
                              });
            (void)color;
            for (std::size_t i = 0; i < draft.ids.size(); ++i)
                if (draft.team[i] == side)
                {
                    auto &item =
                        add(Look::person, {x + 24, 372 + pitch * float(n++), 792, pitch - 8},
                            s.name(draft.ids[i]),
                            [this, id = draft.ids[i]](int) { host.draft.move(id); });
                    item.person = draft.ids[i];
                }
        }
        buttons({{"Done", [this](int) { open(Page::setup); }},
                 {"Shuffle", [this](int) { host.shuffle(s, dice()); }},
                 {"Balance", [this](int) { host.balance(s); }}});
    }
    string round_line() const
    {
        auto *r = g().round();
        const int all = g().final_rounds();
        if (r && all == 1)
            return "One song";
        return r ? "Round " + to_string(r->number) + (all ? " of " + to_string(all) : "") : "";
    }
    void build_song()
    {
        auto *r = g().round();
        if (!r)
            return;
        heading = challenge_name(r->kind);
        subtitle = round_line() + "   /   " + challenge_help(r->kind);
        const bool mystery_mod = s.modifiers.has(mods::ModifierId::mystery);
        const bool picks = !mystery_mod && (Host::host_picks(g()) || !notice.empty());
        if (r->captain && !mystery_mod)
            subtitle = round_line() + "   /   " + s.name(r->captain) + " chooses the song";
        if (picks)
        {
            row("Choose a song", "", [this](int) { pick_song(); });
            row("Surprise me", "",
                [this](int)
                {
                    const int source = s.game.rules.source;
                    s.game.rules.source = 1;
                    search(true);
                    s.game.rules.source = source;
                });
        }
        else
            row("Looking for a song…", "", [this](int) { pick_song(); });
        if (g().mode == Mode::battle && !r->relay)
            for (auto &x : r->cast)
                row("Instead of " + s.name(x.id), g().teams[std::size_t(x.side)].name,
                    [this, id = x.id](int)
                    {
                        if (!s.game.swap(id))
                            warn("Nobody else is free in this team");
                        ctl.dirty = true;
                    });
        row("Standings", "", [this](int) { open(Page::standings); });
        row("End the game", "", [this](int) { end_game(); });
    }
    void search(bool all)
    {
        auto found = Host::Found::looking;
        for (int i = 0; i < (all ? 30 : 1) && found == Host::Found::looking; ++i)
            found = host.search(s, *c.songs->library(), c.songs->favourites(), reader());
        if (found == Host::Found::found)
            show_game();
        else if (found == Host::Found::none)
        {
            notice = "No song fits these rules. Choose one yourself";
            build();
        }
    }
    vector<const Cast *> stage() const
    {
        vector<const Cast *> out;
        if (auto *r = g().round())
            for (auto &x : r->cast)
                if (!x.done && x.act == r->act_index())
                    out.push_back(&x);
        return out;
    }
    bool ready() const
    {
        const auto cast = stage();
        return !cast.empty() &&
               std::all_of(cast.begin(), cast.end(), [&](auto *x)
                           { return c.mics.singer[x->slot] == ui::MicState::connected; });
    }
    // Where the singers of the introduction stand.
    vector<Rect> places(const vector<const Cast *> &cast) const
    {
        vector<Rect> out;
        const int n = int(cast.size());
        const bool sided = std::any_of(cast.begin(), cast.end(), [](auto *x) { return x->side; }) &&
                           std::any_of(cast.begin(), cast.end(), [](auto *x) { return !x->side; });
        if (sided && n <= 4)
        {
            int at[2] = {0, 0}, count[2] = {0, 0};
            for (auto *x : cast)
                ++count[x->side];
            for (auto *x : cast)
            {
                const float w = count[x->side] > 1 ? 330.f : 420.f;
                const float middle = x->side ? 1440.f : 480.f;
                out.push_back({middle - w * float(count[x->side]) / 2 + w * float(at[x->side]++),
                               318, w - 12, 366});
            }
            return out;
        }
        const int rows = n > 8 ? 2 : 1, each = (n + rows - 1) / rows;
        const float w = std::min(270.f, 1728.f / float(std::max(1, each)));
        const float h = rows > 1 ? 196.f : 330.f;
        for (int i = 0; i < n; ++i)
        {
            const int line = i / each, in = std::min(each, n - line * each);
            out.push_back({960 - w * float(in) / 2 + w * float(i % each) + 4,
                           (rows > 1 ? 300.f : 330.f) + float(line) * (h + 8), w - 8, h});
        }
        return out;
    }
    void build_intro()
    {
        auto *r = g().round();
        if (!r)
            return;
        const auto cast = stage();
        const auto where = places(cast);
        for (std::size_t i = 0; i < cast.size(); ++i)
        {
            auto &item = add(Look::stage, where[i], "",
                             [this, id = cast[i]->id, slot = cast[i]->slot](int)
                             {
                                 // The next connected microphone.
                                 for (int k = 1; k <= 4; ++k)
                                 {
                                     const int next = (slot + k) % 4;
                                     if (c.mics.singer[next] == ui::MicState::connected)
                                     {
                                         s.game.assign(id, next);
                                         ctl.dirty = true;
                                         break;
                                     }
                                 }
                             });
            item.person = cast[i]->id;
        }
        const string sing =
            wait >= 0 && ready() ? "Sing in " + to_string(int(std::ceil(wait))) : "Sing";
        vector<std::pair<string, Fn>> list{
            {sing,
             [this](int)
             {
                 if (s.paused)
                     warn("Resume the party first");
                 else if (!ready())
                     warn("Connect the microphones of everybody on stage first");
                 else if (host.perform(s))
                 {
                     c.song_id = s.game.round()->song;
                     ctl.dirty = true;
                     go(kKaraokeScreen);
                 }
             }},
            {"Microphones", [this](int) { microphones(); }}};
        const bool fresh =
            std::none_of(r->acts.begin(), r->acts.end(), [](auto &a) { return a.done; });
        if (fresh)
            list.push_back({"Another song", [this](int)
                            {
                                s.game.change_song();
                                ctl.dirty = true;
                                notice.clear();
                                open(Page::song);
                                notice = "Choose another song";
                                build();
                            }});
        list.push_back({"Standings", [this](int) { open(Page::standings); }});
        list.push_back({"End the game", [this](int) { end_game(); }});
        buttons(std::move(list));
    }
    void build_results()
    {
        const auto *r = g().round();
        if (!r)
            return;
        buttons({{last_round ? "See who won" : "Next round",
                  [this](int)
                  {
                      s.game.advance();
                      show_game();
                  }},
                 {"Standings", [this](int) { open(Page::standings); }},
                 {"End the game", [this](int) { end_game(); }}});
    }
    void build_interrupted()
    {
        heading = "The song was interrupted";
        subtitle = round_line() + "   /   " + (g().round() ? g().round()->title : "");
        row("Sing it again", "",
            [this](int)
            {
                s.game.retry();
                show_game();
            });
        row("Another song", "",
            [this](int)
            {
                s.game.retry();
                if (!s.game.change_song())
                {
                    warn("Others have sung this one already. Everybody gets the same song");
                    show_game();
                    return;
                }
                show_game();
                notice = "Choose another song";
                build();
            });
        row("Microphones", to_string(mic_count()) + " of 4", [this](int) { microphones(); });
        row("Leave this round out", "",
            [this](int)
            {
                s.game.call_off();
                if (champ::Host::owns_game(s))
                {
                    ctl.championships.release_owned_game(s, host, true);
                    ctl.dirty = true;
                    go(kChampionshipScreen);
                    return;
                }
                show_game();
            });
        row("Standings", "", [this](int) { open(Page::standings); });
        row("End the game", "", [this](int) { end_game(); });
    }
    void build_finished()
    {
        vector<std::pair<string, Fn>> list;
        if (g().mode == Mode::king)
            list.push_back({"Keep going", [this](int)
                            {
                                if (s.game.extend())
                                    show_game();
                                else
                                    warn("King of the Stage needs two singers");
                            }});
        list.push_back({g().mode == Mode::duel ? "Rematch" : "Play again", [this](int)
                        {
                            take_over();
                            if (host.begin(s, kMaxSingers, dice()))
                                show_game();
                            else
                                open(Page::setup);
                        }});
        list.push_back({g().def().teams ? "New teams" : "Change singers", [this](int)
                        {
                            take_over();
                            const bool teams = g().def().teams;
                            if (teams)
                                host.shuffle(s, dice());
                            open(teams ? Page::teams : Page::people);
                        }});
        list.push_back({"Standings", [this](int) { open(Page::standings); }});
        list.push_back({"Other games", [this](int) { open(Page::hub); }});
        buttons(std::move(list));
    }
    // The same rules and people as the game that is over.
    void take_over()
    {
        auto &draft = host.draft;
        draft.mode = g().mode;
        draft.ids.clear();
        draft.team.clear();
        for (auto &m : g().members)
            if (auto *p = player(m.id); p && p->here && !p->spectator)
            {
                draft.ids.push_back(m.id);
                draft.team.push_back(m.team);
            }
    }

    // ---- names ----
    void begin_edit(string value, int what)
    {
        edit = std::move(value);
        naming = what;
        editor.selected = true;
        keys.set_active(true);
        keys.set_length(-1);
        keys.style.reduced_motion = c.settings.reduced_motion;
        keys.enter();
        keys.update(.2f);
    }
    void end_edit()
    {
        if (!party::valid_name(edit))
        {
            warn("Use 1 to 48 bytes for the name");
            return;
        }
        if (naming == 2)
        {
            const Id id = s.create(edit, true);
            if (!id)
                warn("No more guests fit in this party");
            else if (int(host.draft.ids.size()) < definition(host.draft.mode).most)
                host.draft.toggle(id);
            ctl.dirty = true;
        }
        else
            host.draft.teams[std::size_t(naming)].name = edit;
        naming = -1;
    }
    void update_edit(const InputFrame &in, float dt, ui::Feedback &feedback)
    {
        keys.update(dt);
        if (!in.edits.empty())
            edit = editor.apply(edit, in.edits);
        if (page == Page::setup && in.is_pressed(Action::page_prev))
        {
            to_challenges = true;
            c.modifiers = s.modifiers;
            c.challenges_return = int(kGamesScreen);
            feedback.play(audio::Cue::select);
            go(kChallengesScreen);
            return;
        }
        if (in.is_pressed(Action::back))
            naming = -1;
        else if (in.desktop && in.target < 1000)
        {
            if (in.is_pressed(Action::confirm))
                end_edit();
        }
        else
        {
            if (in.target >= 1000)
                keys.set_focus((in.target - 1000) / 100, (in.target - 1000) % 100, false);
            const auto ev = keys.handle(in, feedback);
            if (ev == ui::Event::activated)
                end_edit();
            else if (ev == ui::Event::cancelled)
                naming = -1;
        }
        build();
    }

    void back()
    {
        switch (page)
        {
        case Page::hub:
        case Page::song:
        case Page::intro:
        case Page::results:
        case Page::interrupted:
        case Page::finished:
            if (champ::Host::owns_game(s))
            {
                go(kChampionshipScreen);
                return;
            }
            // The game waits; the party's own list offers to go on with it.
            ctl.page = party::Page::dashboard;
            go(s.live ? kPartyScreen : kHomeScreen);
            break;
        case Page::setup:
            open(Page::hub);
            focus = int(host.draft.mode);
            break;
        case Page::people:
        case Page::teams:
            open(Page::setup);
            break;
        case Page::standings:
            open(page_for(g()));
            break;
        case Page::confirm:
            open(before);
            break;
        }
    }
    // The nearest item in that direction; up and down go round at the ends.
    void move(Direction dir, ui::Feedback &feedback)
    {
        if (items.empty())
            return;
        const Rect a = items[std::size_t(focus)].r;
        const bool vertical = dir == Direction::up || dir == Direction::down;
        const float sign = dir == Direction::down || dir == Direction::right ? 1.f : -1.f;
        int best = -1;
        float least = 1e9f;
        for (int wrap = 0; wrap < (vertical ? 2 : 1) && best < 0; ++wrap)
            for (int i = 0; i < int(items.size()); ++i)
            {
                const Rect b = items[std::size_t(i)].r;
                float along = sign * (vertical ? b.cy() - a.cy() : b.cx() - a.cx());
                if (wrap)
                    along += 4000;
                if (i == focus || along < 4)
                    continue;
                const float side = vertical
                                       ? std::max(0.f, std::abs(b.cx() - a.cx()) - (a.w + b.w) / 2)
                                       : std::max(0.f, std::abs(b.cy() - a.cy()) - (a.h + b.h) / 2);
                const float off = vertical ? std::abs(b.cx() - a.cx()) : std::abs(b.cy() - a.cy());
                // Sideways there must be something beside, not merely further on.
                if (!vertical && side > 0)
                    continue;
                const float cost = along + side * 3 + off * .15f;
                if (cost < least)
                {
                    least = cost;
                    best = i;
                }
            }
        if (best < 0)
            return;
        focus = best;
        feedback.play(audio::Cue::focus);
    }

  public:
    explicit GamesScreen(Context &ctx)
        : c(ctx), ctl(c.party), s(ctl.state), host(ctl.games), page(host.page)
    {
        keys.style.theme = karaoke_theme();
        keys.style.bindings = ui::KeyboardBindings::standard();
        keys.on_text = [this](std::string_view t) { edit = editor.apply(edit, t); };
        keys.on_backspace = [this] { edit = editor.apply(edit, "\b"); };
        keys.set_bounds({360, 430, 1200, keys.preferred_height()});
    }
    const char *id() const override
    {
        return "games";
    }
    const char *title() const override
    {
        return "Party games";
    }
    std::span<const ui::Hint> hints() const override
    {
        return prompts;
    }
    void enter() override
    {
        prompts = {ui::Hint{karaoke::confirm_button(c.settings), "Choose"},
                   ui::Hint{karaoke::back_button(c.settings), "Back"}};
        host.picking = false;
        // A page about a game that is no longer there.
        if (!g().exists() && int(page) >= int(Page::song))
            page = Page::hub;
        const bool from_challenges = to_challenges;
        to_challenges = false;
        const int kept = (page == Page::people || page == Page::teams ||
                          (page == Page::setup && from_challenges))
                             ? focus
                             : 0;
        open(page);
        focus = kept ? std::min(kept, int(items.size()) - 1) : focus;
        if (page == Page::finished)
            host.award(s);
    }
    void update(const InputFrame &in, float dt, ui::Feedback &feedback) override
    {
        const float was = clock;
        clock += dt;
        if (!c.settings.reduced_motion)
            run += dt;
        if (naming >= 0)
        {
            update_edit(in, dt, feedback);
            return;
        }
        // A phone that went home can change what there is to show.
        if (int(page) >= int(Page::song) && page != Page::standings && page != Page::confirm &&
            page != page_for(g()))
        {
            open(page_for(g()));
            return;
        }
        if (page == Page::song &&
            (!Host::host_picks(g()) || s.modifiers.has(mods::ModifierId::mystery)) &&
            notice.empty() && clock > .5f)
            search(false);
        if (page == Page::intro)
        {
            if (auto now = connected(); now != slots)
            {
                slots = std::move(now);
                s.game.deal(slots);
                ctl.dirty = true;
            }
            if (in.pressed || in.nav != Direction::none || in.pointer.click || in.focus_lost)
                wait = -1; // somebody is doing something: no surprise start
            else if (wait >= 0 && ready() && !s.paused && !in.focus_lost)
            {
                wait = std::max(0.f, wait - dt);
                if (wait <= 0)
                {
                    wait = -1;
                    for (auto &i : items)
                        if (i.look == Look::button)
                        {
                            i.action(1);
                            return;
                        }
                }
            }
        }
        sounds(was, feedback);
        build();
        if (page == Page::setup && in.is_pressed(Action::page_prev))
        {
            to_challenges = true;
            c.modifiers = s.modifiers;
            c.challenges_return = int(kGamesScreen);
            feedback.play(audio::Cue::select);
            go(kChallengesScreen);
            return;
        }
        if (in.is_pressed(Action::back))
        {
            back();
            feedback.play(audio::Cue::back);
            return;
        }
        if (in.target >= 0 && in.target < int(items.size()))
            focus = in.target;
        if (!items.empty())
        {
            const bool side = in.nav == Direction::left || in.nav == Direction::right;
            const bool confirm = in.is_pressed(Action::confirm);
            auto &item = items[std::size_t(focus)];
            if (confirm || (side && item.adjustable))
            {
                auto action = item.action;
                feedback.play(audio::Cue::select);
                if (action)
                    action(in.nav == Direction::left ? -1 : 1);
                build();
            }
            else if (in.nav != Direction::none)
                move(in.nav, feedback);
        }
        // Keep the focused row in view.
        if (!items.empty() && items[std::size_t(focus)].scrolls)
        {
            const Rect r = items[std::size_t(focus)].r;
            scroll = std::clamp(scroll, r.y + r.h + 90 - kBottom, r.y - kTop);
            scroll = std::max(0.f, scroll);
        }
    }
    void sounds(float was, ui::Feedback &feedback) const
    {
        const auto at = [&](float t) { return was < t && clock >= t; };
        if (page == Page::intro && at(.05f))
            feedback.play(audio::Cue::launch, 1, 0, .7f);
        if (page == Page::finished && at(.1f))
            feedback.play(audio::Cue::new_record);
        if (page != Page::results || !g().round())
            return;
        if (at(.1f))
            feedback.play(audio::Cue::reveal);
        if (g().mode == Mode::last && !g().round()->left.empty() && at(reveal(2)))
            feedback.play(audio::Cue::slide, .9f);
        else if (g().round()->winner && at(1.4f))
            feedback.play(audio::Cue::complete, 1, 0, .8f);
    }
    // The elimination comes in steps: who is through, who is in danger, who leaves.
    float reveal(int step) const
    {
        return c.settings.reduced_motion ? 0 : step == 0 ? .4f : step == 1 ? 1.6f : 3.2f;
    }
    void draw(const Context &, Frame &frame) const override;

  private:
    void draw_item(DrawList &list, const Item &item, bool lit) const;
    void draw_card(DrawList &list, const Item &item, bool lit) const;
    void draw_side(DrawList &list) const;
    void draw_song(DrawList &list) const;
    void draw_intro(DrawList &list) const;
    void draw_results(DrawList &list) const;
    void draw_ranking(DrawList &list, const Round &r) const;
    void draw_scores(DrawList &list, float y) const;
    void draw_standings(DrawList &list) const;
    void draw_finished(DrawList &list) const;
    Color accent() const
    {
        return Color::rgb(
            definition(page == Page::setup || page == Page::people || page == Page::teams
                           ? host.draft.mode
                           : g().mode)
                .accent);
    }
    void text(DrawList &list, const string &value, float x, float y, float size, float w, Color ink,
              Align align = Align::left, bool big = false) const
    {
        art::label(list, big ? c.fonts.display : c.fonts.semibold, value, x, y, size, w, ink,
                   align);
    }
    void panel(DrawList &list, const Rect &r) const
    {
        list.rounded_rect(r, 40, karaoke_palette().panel);
    }
};

void GamesScreen::draw_card(DrawList &list, const Item &item, bool lit) const
{
    const auto &p = karaoke_palette();
    const auto &d = definition(item.mode);
    const auto a = Color::rgb(d.accent);
    const Rect r = item.r;
    if (lit && !c.settings.reduced_motion)
        list.push_transform(1.025f, r.cx(), r.cy(), 0, -4);
    list.rounded_rect(r, 40, p.panel_solid);
    list.gradient_rect({r.x, r.y, r.w, 190}, 40, gfx::mix(p.background_bottom, a, .42f),
                       gfx::mix(p.panel_solid, a, .06f));
    art::mode(list, item.mode, {r.x + 40, r.y + 22, r.w - 80, 146}, lit ? run : 0);
    list.bordered_rect(r, 40, Color{0, 0, 0, 0}, lit ? 5.f : 2.f,
                       lit ? p.gold : a.with_alpha(.65f));
    if (d.cooperative)
    {
        list.rounded_rect({r.x + 18, r.y + 18, 96, 36}, 18, a.with_alpha(.85f));
        ui::text(list, c.fonts.semibold, "CO-OP", r.x + 66, r.y + 43, 20, p.background_bottom,
                 Align::center);
    }
    text(list, ui::upper(d.title), r.x + 32, r.y + 226, r.w < 460 ? 32.f : 40.f, r.w - 64, p.text,
         Align::left, true);
    text(list, d.line, r.x + 32, r.y + 264, 25, r.w - 64, p.text_muted);
    const string people =
        d.least == d.most ? to_string(d.least) : to_string(d.least) + "–" + to_string(d.most);
    const string facts = people + " singers  ·  " + (d.mics > 1 ? "2 mics" : "1 mic") + "  ·  ~" +
                         to_string(estimate(d.mode, host.draft.rules[std::size_t(d.mode)],
                                            std::min(6, d.most), std::max(d.mics, mic_count()))) +
                         " min";
    text(list, facts, r.x + 32, r.y + 318, 26, r.w - 64, a);
    int here = 0;
    for (auto &who : s.people)
        here += who.here && !who.spectator;
    const string state = mic_count() < d.mics ? (d.mics > 1 ? "Needs 2 mics" : "Needs a mic")
                         : here < d.least     ? "Add singers"
                         : d.teams            ? "Teams"
                                              : "Ready";
    const bool ok = mic_count() >= d.mics && here >= d.least;
    const float w = c.fonts.semibold.measure(state, 24) + 34;
    list.rounded_rect({r.x + r.w - w - 18, r.y + 18, w, 42}, 21,
                      p.background_bottom.with_alpha(ok ? .55f : .92f));
    ui::text(list, c.fonts.semibold, state, r.x + r.w - w / 2 - 18, r.y + 47, 24,
             ok ? p.text : p.warning, Align::center);
    if (lit && !c.settings.reduced_motion)
        list.pop_transform();
}
void GamesScreen::draw_item(DrawList &list, const Item &item, bool lit) const
{
    const auto &p = karaoke_palette();
    const Rect r = item.r;
    const auto ink = lit ? p.on_accent : p.text;
    const float base = r.cy() + 12;
    switch (item.look)
    {
    case Look::card:
        draw_card(list, item, lit);
        return;
    case Look::button:
        draw_menu_button(list, c.fonts, r, item.text, lit ? 1.f : 0.f, r.h < 64.f ? 26.f : 36.f,
                         !c.settings.reduced_motion);
        return;
    case Look::stage:
        if (lit)
            list.bordered_rect(r, 36, p.gold.with_alpha(.08f), 4, p.gold);
        return;
    case Look::row:
    case Look::person:
        break;
    }
    list.rounded_rect(r, std::min(30.f, r.h / 2), lit ? p.accent : p.panel);
    float x = r.x + 34;
    if (item.person)
    {
        const auto *who = player(item.person);
        const auto own = who ? singer_color(who->color + 1) : p.text;
        art::avatar(list, who, r.x + 46, r.cy(), std::min(24.f, r.h * .34f), own);
        x = r.x + 92;
    }
    float room = r.x + r.w - 34 - x;
    if (!item.value.empty())
    {
        const float w = std::min(570.f, c.fonts.semibold.measure(item.value, 30));
        text(list, item.value, r.x + r.w - (item.adjustable ? 62.f : 34.f), base, 30, 570,
             lit ? p.on_accent : p.accent2, Align::right);
        if (item.adjustable)
        {
            const float right = r.x + r.w - 34, left = right - w - 56;
            const auto mark = lit ? p.on_accent : p.text_muted.with_alpha(.5f);
            list.triangle({right - 9, r.cy() - 9, 18, 18}, mark, 0, 1.5708f);
            list.triangle({left - 9, r.cy() - 9, 18, 18}, mark, 0, -1.5708f);
        }
        room -= w + 80;
    }
    text(list, item.text, x, base, std::min(33.f, r.h * .6f), room, ink);
    if (item.look == Look::person && item.person && page == Page::people)
    {
        const float cx = r.x + r.w - 46;
        list.ring(cx, r.cy(), 19, 3, lit ? p.on_accent : p.text_muted);
        if (item.on)
        {
            list.line(cx - 9, r.cy(), cx - 2, r.cy() + 8, 5, lit ? p.on_accent : p.gold);
            list.line(cx - 2, r.cy() + 8, cx + 11, r.cy() - 9, 5, lit ? p.on_accent : p.gold);
        }
    }
}

// The panel beside the options: the picture, how it goes, what is still missing.
void GamesScreen::draw_side(DrawList &list) const
{
    const auto &p = karaoke_palette();
    const auto &d = definition(host.draft.mode);
    const Rect r{1110, kTop, 714, 748};
    panel(list, r);
    list.gradient_rect({r.x, r.y, r.w, 190}, 40, gfx::mix(p.background_bottom, accent(), .42f),
                       p.panel_solid.with_alpha(0));
    art::mode(list, d.mode, {r.x + 60, r.y + 22, r.w - 120, 150}, run);
    float y = r.y + 232;
    text(list, "HOW TO PLAY", r.x + 44, y, 25, 600, accent());
    y += 42;
    for (auto *line : d.how)
    {
        text(list, line, r.x + 44, y, 28, r.w - 88, p.text);
        y += 39;
    }
    y += 14;
    text(list, d.cooperative ? "SHARED OBJECTIVE" : "TO WIN", r.x + 44, y, 25, 600, accent());
    y = ui::paragraph(list, c.fonts.semibold, d.win, r.x + 44, y + 40, 28, r.w - 88, 38, p.text, 2);
    // The focused option explains itself.
    string help;
    if (focus < int(items.size()))
        for (auto &o : options(host.draft.mode))
            if (items[std::size_t(focus)].text == o.label)
                help = o.help;
    const auto why =
        Session::trouble_with(host.draft.mode, host.draft.ids, host.draft.team, mic_count());
    const Rect box{r.x + 24, r.y + r.h - 206, r.w - 48, 124};
    if (!help.empty() || !why.empty())
    {
        const bool trouble = help.empty();
        list.rounded_rect(box, 26, p.background_bottom.with_alpha(.75f));
        ui::paragraph(list, c.fonts.semibold, trouble ? why : help, box.x + 28, box.y + 42, 27,
                      box.w - 56, 35, trouble ? p.warning : p.text_muted, 3);
    }
    text(list,
         "About " +
             to_string(estimate(d.mode, host.draft.rules[std::size_t(d.mode)],
                                int(host.draft.ids.size()), mic_count())) +
             " minutes   /   " + rule_line(d.mode, host.draft.rules[std::size_t(d.mode)]),
         r.x + 44, r.y + r.h - 34, 27, r.w - 88, p.accent2);
}

void GamesScreen::draw_song(DrawList &list) const
{
    const auto &p = karaoke_palette();
    auto *r = g().round();
    if (!r)
        return;
    const Rect box{1110, kTop, 714, 748};
    panel(list, box);
    art::mode(list, g().mode, {box.x + 60, box.y + 26, box.w - 120, 140}, run);
    text(list, page == Page::interrupted ? "WHAT HAPPENED" : "ON STAGE", box.x + 44, box.y + 222,
         25, 600, accent());
    if (page == Page::interrupted)
    {
        ui::paragraph(list, c.fonts.semibold,
                      g().trouble + ". Nothing of this song counts yet, and everything before it "
                                    "is kept. Nobody loses anything through this.",
                      box.x + 44, box.y + 268, 30, box.w - 88, 42, p.text, 6);
        return;
    }
    const int n = int(r->cast.size());
    const float pitch = std::min(68.f, 400.f / float(std::max(1, (n + 1) / (n > 7 ? 2 : 1))));
    vector<Id> all;
    for (auto &x : r->cast)
        all.push_back(x.id);
    for (int i = 0; i < n; ++i)
    {
        auto &x = r->cast[std::size_t(i)];
        const int col = n > 7 ? i % 2 : 0, line = n > 7 ? i / 2 : i;
        const float cx = box.x + 72 + 330 * float(col), cy = box.y + 274 + pitch * float(line);
        const auto ink = g().def().teams ? art::team_color(g().teams[std::size_t(x.side)].color)
                                         : art::tint(s, all, x.id);
        art::avatar(list, player(x.id), cx, cy, std::min(24.f, pitch * .38f), ink);
        if (g().champion == x.id)
            art::crown(list, cx, cy - 26, 34, p.gold);
        text(list, s.name(x.id), cx + 42, cy + 11, 31, n > 7 ? 230 : 520, p.text);
    }
    if (!notice.empty())
        ui::paragraph(list, c.fonts.semibold, notice, box.x + 44, box.y + box.h - 66, 28,
                      box.w - 88, 36, p.warning, 2);
}

void GamesScreen::draw_intro(DrawList &list) const
{
    const auto &p = karaoke_palette();
    auto *r = g().round();
    if (!r)
        return;
    const float in = c.settings.reduced_motion ? 1 : std::clamp(clock * 2.4f, 0.f, 1.f);
    const int act = r->act_index();
    string progress = round_line();
    if (act >= 0 && r->acts.size() > 1)
        progress += "   /   Turn " + to_string(act + 1) + " of " + to_string(r->acts.size());
    text(list, ui::upper(progress), 960, 92, 34, 1500, p.accent2, Align::center);
    text(list, ui::upper(challenge_name(r->kind)), 960, 176, 78, 1600, accent(), Align::center,
         true);
    string help = challenge_help(r->kind);
    if (r->prize)
        help += "   /   " + to_string(r->prize) + " points";
    if (g().mode == Mode::last && g().rules.progressive)
    {
        const auto now = g().round()->level;
        int old = now;
        if (g().rounds.size() > 1)
            old = g().rounds[g().rounds.size() - 2].level;
        help +=
            string("   /   ") + (old != now ? "Now harder: " : "Difficulty: ") + party::levels[now];
    }
    if (g().mode == Mode::king && g().champion)
        help = s.name(g().champion) + " has won " + to_string(g().member(g().champion)->streak) +
               " in a row";
    const auto cast = stage();
    if (act > 0 && cast.size() == 1)
        help = "Pass mic " + to_string(cast.front()->slot + 1) + " to " + s.name(cast.front()->id);
    text(list, help, 960, 230, 30, 1500, p.text_muted, Align::center);
    const auto where = places(cast);
    vector<Id> all;
    for (auto *x : cast)
        all.push_back(x->id);
    bool sides[2] = {false, false};
    for (auto *x : cast)
        sides[x->side] = true;
    const bool versus = sides[0] && sides[1] && cast.size() <= 4;
    if (versus)
    {
        if (g().def().teams)
            for (int side : {0, 1})
            {
                const auto &team = g().teams[std::size_t(side)];
                text(list, ui::upper(team.name), side ? 1440 : 480, 300, 34, 560,
                     art::team_color(team.color), Align::center);
            }
        const float k = 150 * in;
        list.rotated_rect({960 - k / 2, 480 - k / 2, k, k}, 22, 6.2831853f / 8, p.gold);
        ui::text(list, c.fonts.display, "VS", 960, 504, 66 * in, p.on_accent, Align::center);
    }
    for (std::size_t i = 0; i < cast.size(); ++i)
    {
        const auto &x = *cast[i];
        const Rect b = where[i];
        const float big = std::min({b.h * .29f, b.w * .36f, 104.f});
        const float slide = versus ? (1 - in) * (x.side ? 420.f : -420.f) : 0;
        const auto ink = g().def().teams ? art::team_color(g().teams[std::size_t(x.side)].color)
                                         : art::tint(s, all, x.id);
        const float cx = b.cx() + slide, cy = b.y + big + 20;
        if (g().champion == x.id)
        {
            art::rays(list, cx, cy, big * 1.7f, run, p.gold.with_alpha(.14f));
            art::crown(list, cx, cy - big - 6, big * .9f, p.gold);
        }
        art::avatar(list, player(x.id), cx, cy, big, ink);
        const float size = std::clamp(big * .48f, 26.f, 46.f);
        text(list, s.name(x.id), cx, cy + big + size + 10, size, b.w - 16, p.text, Align::center,
             true);
        const auto state = c.mics.singer[x.slot];
        const bool ok = state == ui::MicState::connected;
        const bool shared = r->acts[std::size_t(r->act_index())].relay && !g().rules.own_mics;
        // One microphone for everybody needs saying once.
        if (!shared || i == 0)
            text(list,
                 (ok                             ? "Mic "
                  : state == ui::MicState::muted ? "Muted: mic "
                                                 : "Connect mic ") +
                     to_string(x.slot + 1),
                 cx, cy + big + size + 46, 26, b.w - 16, ok ? p.accent2 : p.warning, Align::center);
        if (g().mode == Mode::last && g().rules.format == 1)
            art::lives(list, cx - 19 * float(g().rules.lives - 1), cy + big + size + 80,
                       g().member(x.id)->lives, g().rules.lives, p.coral);
    }
    const bool mod_secret = s.modifiers.has(mods::ModifierId::mystery) && !host.mystery_revealed;
    const bool secret =
        mod_secret || (r->kind == Challenge::mystery && clock < 1.6f && !c.settings.reduced_motion);
    text(list, secret ? "?   ?   ?" : r->title, 960, 758, 50, 1500, p.gold, Align::center, true);
    text(list,
         mod_secret ? "Mystery Song — clues reveal when you start"
         : secret   ? "Nobody chose this one"
                    : r->artist,
         960, 804, 31, 1400, p.text, Align::center);
    if (s.modifiers.any())
        mods::hud::draw_badge_strip(list, c.fonts, s.modifiers, 960.0f, 118.0f, 1200.0f,
                                    c.settings.reduced_motion);
    string later;
    for (auto &x : r->cast)
        if (!x.done && x.act != r->act_index())
            later += (later.empty() ? "Then  " : ", ") + s.name(x.id);
    if (later.empty() && g().mode == Mode::king && !g().queue.empty())
        later = "Next in line:  " + names(g().upcoming(4));
    text(list, later, 960, 856, 28, 1600, p.text_muted, Align::center);
}

// Rows of singers, best first. Last Singer Standing uncovers them in steps.
void GamesScreen::draw_ranking(DrawList &list, const Round &r) const
{
    const auto &p = karaoke_palette();
    vector<const Cast *> order;
    vector<Id> all;
    for (auto &x : r.cast)
    {
        order.push_back(&x);
        all.push_back(x.id);
    }
    std::stable_sort(order.begin(), order.end(), [](auto *a, auto *b)
                     { return a->valid != b->valid ? a->valid : a->points > b->points; });
    const int n = int(order.size()), cols = n > 8 ? 2 : 1, rows = (n + cols - 1) / cols;
    const float pitch = std::min(78.f, 600.f / float(std::max(1, rows)));
    const float w = cols > 1 ? 852.f : 1100.f;
    const bool last = g().mode == Mode::last;
    for (int i = 0; i < n; ++i)
    {
        const auto &x = *order[std::size_t(i)];
        const bool lost = std::count(r.lost.begin(), r.lost.end(), x.id) != 0;
        const bool left = std::count(r.left.begin(), r.left.end(), x.id) != 0;
        // In danger: whoever lost something, and the one just above them.
        const bool risk = last && i >= n - int(r.lost.size()) - 1 && !r.lost.empty() && n > 2;
        const float from = !last ? .15f * float(i) : reveal(risk ? 1 : 0);
        const bool told = !last || clock >= reveal(2);
        if (clock < from && !c.settings.reduced_motion)
            continue;
        const Rect b{cols > 1 ? 96 + 876.f * float(i / rows) : 410, 270 + pitch * float(i % rows),
                     w, pitch - 10};
        const bool out = left && told;
        list.rounded_rect(b, 26, p.panel);
        if (risk && !told)
            list.bordered_rect(b, 26, Color{0, 0, 0, 0}, 4, p.warning);
        ui::text(list, c.fonts.display, x.valid ? to_string(i + 1) : "–", b.x + 44, b.cy() + 13, 36,
                 i ? p.text_muted : p.gold, Align::center);
        art::avatar(list, player(x.id), b.x + 112, b.cy(), std::min(26.f, pitch * .36f),
                    art::tint(s, all, x.id), out);
        text(list, s.name(x.id), b.x + 156, b.cy() + 12, 34, w * .34f, out ? p.text_muted : p.text);
        string detail;
        Color ink = p.accent2;
        if (last && told && r.draw)
            detail = std::count(g().tied.begin(), g().tied.end(), x.id) ? "Sings off" : "Safe";
        else if (last && told)
        {
            detail = left            ? cols > 1 ? "Well sung!" : "Great performance!"
                     : lost          ? to_string(g().member(x.id)->lives) + " left"
                     : g().in() == 2 ? "Through to the final!"
                                     : "Still in!";
            ink = left ? p.text_muted : lost ? p.warning : p.accent2;
        }
        else if (last)
            detail = risk ? "Who stays?" : "Through!";
        else if (x.sections)
            detail = x.sections == 1 ? "1 part"
                                     : to_string(x.sections) + " parts  ·  best " +
                                           to_string(x.best / 100) + "%";
        text(list, detail, b.x + w * .55f, b.cy() + 11, 28, w * .29f, ink);
        const float count =
            c.settings.reduced_motion ? 1 : std::clamp((clock - from) / .8f, 0.f, 1.f);
        ui::text(list, c.fonts.display,
                 x.valid ? to_string(int(float(x.points) * count) / 100) + "%" : "–", b.x + w - 34,
                 b.cy() + 14, 40, out ? p.text_muted : p.text, Align::right);
    }
}
void GamesScreen::draw_scores(DrawList &list, float y) const
{
    const auto &p = karaoke_palette();
    const auto &r = *g().round();
    const float count = c.settings.reduced_motion ? 1 : std::clamp((clock - .8f) / 1.4f, 0.f, 1.f);
    int most = 1;
    for (auto &t : g().teams)
        most = std::max(most, t.score);
    for (int side : {0, 1})
    {
        const auto &t = g().teams[std::size_t(side)];
        const int old =
            r.settled && page == Page::results ? t.score - r.award[std::size_t(side)] : t.score;
        const int now = old + int(float(t.score - old) * count);
        const auto ink = art::team_color(t.color);
        const Rect b{side ? 972.f : 96.f, y, 852, 96};
        list.rounded_rect(b, 30, p.panel);
        list.rounded_rect({b.x, b.y, std::max(60.f, b.w * float(now) / float(most)), b.h}, 30,
                          ink.with_alpha(.34f));
        list.circle(b.x + 52, b.cy(), 31, ink);
        ui::text(list, c.fonts.display, side ? "B" : "A", b.x + 52, b.cy() + 13, 36,
                 p.background_bottom, Align::center);
        text(list, t.name, b.x + 102, b.cy() + 13, 37, 440, p.text);
        if (t.score > g().teams[std::size_t(1 - side)].score)
            art::crown(list, b.x + b.w - 250, b.cy(), 40, p.gold);
        ui::text(list, c.fonts.display, to_string(now), b.x + b.w - 34, b.cy() + 19, 54, p.text,
                 Align::right);
    }
}
void GamesScreen::draw_results(DrawList &list) const
{
    const auto &p = karaoke_palette();
    auto *now = g().round();
    if (!now)
        return;
    const auto &r = *now;
    string title = "Well sung!";
    const string winner = r.winner ? s.name(r.winner) : "";
    const bool coop_mode = is_cooperative(g().mode);
    if (coop_mode && s.coop.active)
    {
        const auto &cs = s.coop;
        const string headline = cs.show_failed      ? "Show Over!"
                                : cs.primary_passed ? "Team Objective Complete!"
                                                    : "Great Teamwork!";
        text(list, ui::upper(round_line()) + "   /   " + ui::upper(challenge_name(r.kind)), 960, 86,
             30, 1600, p.accent2, Align::center);
        text(list, headline, 960, 152, 62, 1720, p.gold, Align::center, true);
        coop::hud::draw_rating_badge(list, c.fonts, cs.rating, 960.f, 212.f, clock,
                                     c.settings.reduced_motion);

        // Left panel: Shared objectives + positive cooperative awards.
        const Rect left{96, 268, 840, 440};
        panel(list, left);
        float ly = left.y + 48;
        text(list, "SHARED OBJECTIVES", left.x + 36, ly, 26, 500, accent());
        ly += 42;
        for (const auto &obj : cs.objectives)
        {
            const string mark = obj.completed ? "[DONE] " : (obj.primary ? "[GOAL] " : "[OPT] ");
            const Color col = obj.completed ? p.gold : (obj.failed ? p.warning : p.text);
            text(list,
                 mark + obj.title + " (" + to_string(obj.progress) + "/" + to_string(obj.target) +
                     ")",
                 left.x + 36, ly, 26, left.w - 72, col);
            ly += 38;
        }
        if (!cs.awards.empty())
        {
            ly += 14;
            text(list, "COOPERATIVE AWARDS", left.x + 36, ly, 24, 500, p.accent2);
            ly += 36;
            for (std::size_t ai = 0; ai < cs.awards.size() && ai < 3; ++ai)
            {
                text(list, "+ " + cs.awards[ai].title + "  —  " + cs.awards[ai].detail, left.x + 36,
                     ly, 24, left.w - 72, p.gold);
                ly += 34;
            }
        }

        // Right panel: Mode stats + bounded performance graph.
        const Rect right{984, 268, 840, 440};
        panel(list, right);
        float ry = right.y + 48;
        const auto stat = [&](const string &k, const string &v)
        {
            text(list, k, right.x + 36, ry, 26, 400, p.text_muted);
            text(list, v, right.x + right.w - 36, ry, 28, 360, p.text, Align::right, true);
            ry += 38;
        };
        if (g().mode == Mode::save_show)
        {
            stat("Final Crowd Energy", to_string(cs.crowd_energy_pm / 10) + "%");
            stat("Peak / Avg / Low", to_string(cs.peak_energy_pm / 10) + "% / " +
                                         to_string(cs.avg_energy_pm / 10) + "% / " +
                                         to_string(cs.low_energy_pm / 10) + "%");
            stat("Comebacks / Standing Ovations",
                 to_string(cs.recoveries) + " / " + to_string(cs.standing_ovations));
            stat("Encores Used / Left",
                 to_string(cs.encores_used) + " / " + to_string(cs.encores_left));
        }
        else if (g().mode == Mode::harmony)
        {
            stat("Harmony Score", to_string((cs.harmony_score + 50) / 100) + "%");
            stat("Team Accuracy", to_string((cs.team_accuracy + 50) / 100) + "%");
            stat("Simultaneous Coverage", to_string((cs.vocal_coverage + 50) / 100) + "%");
            stat("Best Harmony Streak", to_string(cs.best_harmony_streak));
        }
        else
        {
            stat("Shared Relay Score",
                 to_string(cs.relay_score) + " / " + to_string(cs.relay_target));
            stat("Sections Completed",
                 to_string(cs.completed_sections) + " / " + to_string(cs.total_sections));
            stat("Best Relay Streak", to_string(cs.best_relay_streak));
            stat("Successful Handovers", to_string(cs.successful_handovers));
        }
        coop::hud::draw_performance_graph(
            list, c.fonts, cs.curve, {right.x + 24, right.y + 216, right.w - 48, 200}, accent(),
            g().mode == Mode::save_show ? "CROWD ENERGY"
            : g().mode == Mode::harmony ? "HARMONY CURVE"
                                        : "TEAM PROGRESS");

        // Bottom strip: Team contributions (positive, normalized, non-punitive).
        const Rect contrib_box{96, 732, 1728, 148};
        panel(list, contrib_box);
        const int cn = std::min<int>(int(cs.contributions.size()), 6);
        for (int ci = 0; ci < cn; ++ci)
        {
            const auto &co = cs.contributions[std::size_t(ci)];
            const float cw = contrib_box.w / float(std::max(1, cn));
            const float cx = contrib_box.x + cw * (float(ci) + 0.5f);
            const Color ink = singer_color((ci % 4) + 1);
            art::avatar(list, player(co.id), cx - 72.f, contrib_box.cy(), 34.f, ink);
            text(list, s.name(co.id), cx - 26.f, contrib_box.cy() - 4.f, 26, cw - 96.f, p.text,
                 Align::left, true);
            text(list, to_string((co.accuracy + 50) / 100) + "% contrib", cx - 26.f,
                 contrib_box.cy() + 28.f, 22, cw - 96.f, p.accent2);
        }
        if (cs.rating >= coop::Rating::gold)
            art::confetti(list, clock, accent(), c.settings.reduced_motion);
        return;
    }
    if (r.off)
        title = "This round is left out";
    else if (g().mode == Mode::duel || r.kind == Challenge::final)
        title = r.draw ? "A draw!" : winner + " wins!";
    else if (g().mode == Mode::king)
        title = r.retired ? winner + " steps down unbeaten!"
                : r.draw  ? "A draw!"
                : g().member(r.winner) && g().member(r.winner)->streak > 1
                    ? winner + " keeps the crown!"
                    : winner + " takes the crown!";
    else if (g().mode == Mode::battle)
        title = r.draw
                    ? "This round is level!"
                    : g().teams[std::size_t(std::max(1, r.winner) - 1)].name + " wins the round!";
    else if (g().mode == Mode::last)
        title = r.draw && !g().tied.empty()            ? "Level! There will be a sing-off"
                : r.draw                               ? "Level! Everybody stays"
                : !r.lost.empty() && clock < reveal(2) ? "Who goes on?"
                : r.left.empty()
                    ? "Everybody is still in!"
                    : "You reached round " + to_string(r.number) + ", " + names(r.left) + "!";
    text(list, ui::upper(round_line()) + "   /   " + ui::upper(challenge_name(r.kind)), 960, 92, 32,
         1600, p.accent2, Align::center);
    text(list, title, 960, 168, 68, 1720, p.gold, Align::center, true);
    text(list, r.title + (r.artist.empty() ? "" : "  ·  " + r.artist), 960, 222, 30, 1500,
         p.text_muted, Align::center);
    if (r.off)
    {
        text(list, "Nothing of it counts, and nobody loses anything.", 960, 480, 36, 1500, p.text,
             Align::center);
        if (g().mode == Mode::battle)
            draw_scores(list, 760);
        return;
    }
    bool sides[2] = {false, false};
    for (auto &x : r.cast)
        sides[x.side] = true;
    if (!sides[0] || !sides[1])
    {
        draw_ranking(list, r);
        return;
    }
    const float grow = c.settings.reduced_motion ? 1 : std::clamp(clock / 1.2f, 0.f, 1.f);
    const bool teams = g().def().teams;
    for (int side : {0, 1})
    {
        const Rect b{side ? 1284.f : 96.f, 270, 540, teams ? 420.f : 480.f};
        const bool won = teams ? r.winner == side + 1
                               : r.winner && r.of(r.winner) && r.of(r.winner)->side == side;
        const auto ink = art::side_tint(s, r.cast, side);
        panel(list, b);
        if (won)
            list.bordered_rect(b, 40, Color{0, 0, 0, 0}, 4, p.gold);
        vector<const Cast *> cast;
        Tally sum;
        for (auto &x : r.cast)
            if (x.side == side)
            {
                cast.push_back(&x);
                sum.add(x.tally);
            }
        const int shown = std::min(5, int(cast.size()));
        const float radius = cast.size() > 2 ? 34.f : cast.size() > 1 ? 50.f : 66.f;
        for (int i = 0; i < shown; ++i)
            art::avatar(list, player(cast[std::size_t(i)]->id),
                        b.cx() + (float(i) - float(shown - 1) / 2) * radius * 2.35f, b.y + 92,
                        radius, ink);
        if (won && cast.size() == 1)
            art::crown(list, b.cx(), b.y + 20, 66, p.gold);
        text(list, teams ? g().teams[std::size_t(side)].name : s.name(cast.front()->id), b.cx(),
             b.y + 212, 42, b.w - 50, p.text, Align::center, true);
        if (teams)
        {
            vector<Id> ids;
            for (auto *x : cast)
                ids.push_back(x->id);
            text(list, names(ids), b.cx(), b.y + 250, 26, b.w - 50, p.text_muted, Align::center);
        }
        ui::text(list, c.fonts.display, to_string(int(float(r.side_points(side)) * grow)), b.cx(),
                 b.y + (teams ? 332.f : 310.f), 78, ink, Align::center);
        if (teams)
            text(list, "+" + to_string(r.award[std::size_t(side)]) + " points", b.cx(), b.y + 388,
                 34, b.w - 50, p.gold, Align::center);
        else
        {
            text(list,
                 sum.gold_out > 0
                     ? "Golden notes   " + to_string(int(sum.gold * 100 / sum.gold_out)) + "%"
                     : "Accuracy   " + to_string(sum.points() / 100) + "%",
                 b.cx(), b.y + 366, 29, b.w - 50, p.text, Align::center);
            auto *m = g().member(cast.front()->id);
            const int standard = cast.front()->standard;
            text(list, standard >= 0 ? "Song score   " + to_string(standard) : "Interrupted song",
                 b.cx(), b.y + 406, 29, b.w - 50, p.text_muted, Align::center);
            text(list,
                 g().mode == Mode::king
                     ? "Streak   " + to_string(m->streak) + "   /   Best   " + to_string(m->record)
                 : g().mode == Mode::duel ? standing_text(g(), m->id)
                                          : "",
                 b.cx(), b.y + 446, 29, b.w - 50, p.accent2, Align::center);
        }
    }
    const Act *with = nullptr;
    for (auto &a : r.acts)
        if (a.curve.size() > 1)
            with = &a;
    const Rect mid{672, 270, 576, teams ? 420.f : 480.f};
    panel(list, mid);
    if (with)
    {
        text(list, "THE DUEL", mid.cx(), mid.y + 52, 27, 500, p.accent2, Align::center);
        art::curve(list, {mid.x + 30, mid.y + 80, mid.w - 60, mid.h - 170}, with->curve,
                   art::side_tint(s, r.cast, 0), art::side_tint(s, r.cast, 1), clock / 2);
        text(list,
             "+" + to_string(std::abs(r.side_points(0) - r.side_points(1))) + "   /   " +
                 to_string(with->leads) + (with->leads == 1 ? " lead change" : " lead changes"),
             mid.cx(), mid.y + mid.h - 36, 30, 520, p.text, Align::center);
    }
    else
    {
        art::mode(list, g().mode, {mid.x + 40, mid.y + 60, mid.w - 80, 180}, run);
        text(list, "Ahead by " + to_string(std::abs(r.side_points(0) - r.side_points(1))), mid.cx(),
             mid.y + mid.h - 100, 38, 520, p.text, Align::center, true);
        text(list, "The same song for both", mid.cx(), mid.y + mid.h - 52, 28, 520, p.text_muted,
             Align::center);
    }
    if (teams)
    {
        draw_scores(list, 718);
        const string next = g().plan.empty()
                                ? "That was the last one"
                                : "Next:  " + string(challenge_name(Challenge(g().plan.front()))) +
                                      "   /   " + to_string(g().plan.size()) + " to go";
        text(list, next, 960, 866, 30, 1500, p.text_muted, Align::center);
    }
    else if (g().mode == Mode::king)
        text(list, "In line:  " + names(g().upcoming(6)), 960, 822, 32, 1600, p.text_muted,
             Align::center);
    else if (g().mode == Mode::duel && g().rules.best_of > 1)
        text(list,
             s.name(g().members[0].id) + "   " + to_string(g().members[0].wins) + "  :  " +
                 to_string(g().members[1].wins) + "   " + s.name(g().members[1].id),
             960, 830, 46, 1600, p.text, Align::center, true);
}

void GamesScreen::draw_standings(DrawList &list) const
{
    const auto &p = karaoke_palette();
    const auto table = g().standings();
    const int n = int(table.size()), cols = n > 8 ? 2 : 1, rows = (n + cols - 1) / cols;
    const bool battle = g().mode == Mode::battle;
    if (is_cooperative(g().mode) && s.coop.active)
    {
        const auto &cs = s.coop;
        const string headline = cs.show_failed                    ? "The Concert Has Ended"
                                : cs.rating >= coop::Rating::gold ? "Unforgettable Concert!"
                                                                  : "Cooperative Show Complete!";
        text(list, ui::upper(g().def().title), 960, 86, 32, 1600, p.accent2, Align::center);
        text(list, headline, 960, 160, 74, 1720, p.gold, Align::center, true);
        coop::hud::draw_rating_badge(list, c.fonts, cs.rating, 960.f, 232.f, clock,
                                     c.settings.reduced_motion);
        const Rect box{240, 290, 1440, 560};
        panel(list, box);
        float y = box.y + 56;
        text(list, "SONGS COMPLETED: " + to_string(cs.songs_completed), box.cx(), y, 32, 1200,
             p.text, Align::center, true);
        y += 56;
        for (const auto &aw : cs.awards)
        {
            text(list, "+ " + aw.title + "  —  " + aw.detail, box.cx(), y, 28, 1300, p.gold,
                 Align::center);
            y += 42;
        }
        coop::hud::draw_performance_graph(list, c.fonts, cs.curve,
                                          {box.x + 60, box.y + 280, box.w - 120, 240}, accent(),
                                          "SESSION PERFORMANCE");
        if (cs.rating >= coop::Rating::gold)
            art::confetti(list, clock, accent(), c.settings.reduced_motion);
        return;
    }
    if (battle)
        draw_scores(list, 226);
    const float top = battle ? 344.f : 240.f;
    const float pitch = std::min(76.f, (battle ? 530.f : 640.f) / float(std::max(1, rows)));
    const float w = cols > 1 ? 852.f : 1200.f;
    for (int i = 0; i < n; ++i)
    {
        const auto &row = table[std::size_t(i)];
        const auto &m = *g().member(row.id);
        const auto *who = player(row.id);
        const Rect b{cols > 1 ? 96 + 876.f * float(i / rows) : 360, top + pitch * float(i % rows),
                     w, pitch - 9};
        list.rounded_rect(b, 24, p.panel);
        const auto ink = battle ? art::team_color(g().teams[std::size_t(m.team)].color)
                                : singer_color(who ? who->color + 1 : 1);
        ui::text(list, c.fonts.display, row.rank ? to_string(row.rank) : "–", b.x + 44, b.cy() + 12,
                 34, row.rank == 1 ? p.gold : p.text_muted, Align::center);
        art::avatar(list, who, b.x + 108, b.cy(), std::min(24.f, pitch * .35f), ink, !m.in());
        if (g().champion == m.id)
            art::crown(list, b.x + 108, b.y + 10, 34, p.gold);
        text(list, s.name(m.id), b.x + 150, b.cy() + 11, 32, w * .33f,
             m.in() ? p.text : p.text_muted);
        if (g().mode == Mode::last && g().rules.format == 1 && m.in())
            art::lives(list, b.x + w - 60 - 38 * float(g().rules.lives - 1), b.cy(), m.lives,
                       g().rules.lives, p.coral);
        else
            text(list, standing_text(g(), m.id), b.x + w - 30, b.cy() + 11, 31, w * .4f, p.text,
                 Align::right);
    }
    if (g().mode == Mode::king && !g().queue.empty())
        text(list, "In line:  " + names(g().upcoming(8)), 960, 884, 28, 1650, p.text_muted,
             Align::center);
}

void GamesScreen::draw_finished(DrawList &list) const
{
    const auto &p = karaoke_palette();
    const auto won = g().winners();
    const bool battle = g().mode == Mode::battle;
    if (is_cooperative(g().mode) && s.coop.active)
    {
        const auto &cs = s.coop;
        const string headline = cs.show_failed                    ? "The Concert Has Ended"
                                : cs.rating >= coop::Rating::gold ? "Unforgettable Concert!"
                                                                  : "Cooperative Show Complete!";
        text(list, ui::upper(g().def().title), 960, 86, 32, 1600, p.accent2, Align::center);
        text(list, headline, 960, 160, 74, 1720, p.gold, Align::center, true);
        coop::hud::draw_rating_badge(list, c.fonts, cs.rating, 960.f, 232.f, clock,
                                     c.settings.reduced_motion);
        const Rect box{240, 290, 1440, 560};
        panel(list, box);
        float y = box.y + 56;
        text(list, "SONGS COMPLETED: " + to_string(cs.songs_completed), box.cx(), y, 32, 1200,
             p.text, Align::center, true);
        y += 56;
        for (const auto &aw : cs.awards)
        {
            text(list, "+ " + aw.title + "  —  " + aw.detail, box.cx(), y, 28, 1300, p.gold,
                 Align::center);
            y += 42;
        }
        coop::hud::draw_performance_graph(list, c.fonts, cs.curve,
                                          {box.x + 60, box.y + 280, box.w - 120, 240}, accent(),
                                          "SESSION PERFORMANCE");
        if (cs.rating >= coop::Rating::gold)
            art::confetti(list, clock, accent(), c.settings.reduced_motion);
        return;
    }
    text(list, ui::upper(g().def().title), 960, 92, 34, 1500, p.accent2, Align::center);
    string title;
    if (battle)
        title = won.size() == 1 ? g().teams[std::size_t(won.front() - 1)].name + " wins!"
                                : "Both teams share it!";
    else
        title = !g().counted                    ? "The game is over"
                : won.empty() || won.size() > 4 ? "Everybody shares it!"
                : won.size() == 1               ? s.name(won.front()) + " wins!"
                                                : names(won) + " share it!";
    text(list, title, 960, 184, 88, 1720, p.gold, Align::center, true);
    const auto accent2 = Color::rgb(g().def().accent2);
    if (battle)
    {
        draw_scores(list, 250);
        const auto award = [&](float x, const string &what, Id id, const string &why)
        {
            const Rect b{x, 380, 560, 220};
            panel(list, b);
            text(list, what, b.cx(), b.y + 48, 27, 500, p.accent2, Align::center);
            if (!id)
            {
                text(list, "–", b.cx(), b.y + 130, 40, 500, p.text_muted, Align::center);
                return;
            }
            const auto ink = art::team_color(g().teams[std::size_t(g().member(id)->team)].color);
            art::avatar(list, player(id), b.x + 92, b.y + 132, 46, ink);
            text(list, s.name(id), b.x + 160, b.y + 128, 40, 370, p.text, Align::left, true);
            text(list, why, b.x + 160, b.y + 170, 28, 370, p.text_muted);
        };
        const auto average = [&](Id id)
        { return id ? "Average " + to_string(g().member(id)->average() / 100) + "%" : ""; };
        award(96, "MVP  ·  " + g().teams[0].name, g().mvp(0), average(g().mvp(0)));
        award(680, "MVP  ·  " + g().teams[1].name, g().mvp(1), average(g().mvp(1)));
        award(1264, "MOST CONSISTENT", g().steadiest(), average(g().steadiest()));
        // Round by round.
        const int n = int(g().rounds.size());
        const float w = 1728.f / float(std::max(1, n));
        for (int i = 0; i < n; ++i)
        {
            auto &r = g().rounds[std::size_t(i)];
            const Rect b{96 + w * float(i), 630, w - 12, 230};
            panel(list, b);
            text(list, to_string(r.number), b.cx(), b.y + 46, 32, w - 30, p.text_muted,
                 Align::center);
            text(list, challenge_name(r.kind), b.cx(), b.y + 84, 25, w - 30, p.text, Align::center);
            if (r.winner)
            {
                const auto ink = art::team_color(g().teams[std::size_t(r.winner - 1)].color);
                list.circle(b.cx(), b.y + 136, 27, ink);
                ui::text(list, c.fonts.display, r.winner == 1 ? "A" : "B", b.cx(), b.y + 147, 31,
                         p.background_bottom, Align::center);
            }
            else
                text(list, r.off ? "Left out" : "Level", b.cx(), b.y + 145, 27, w - 30,
                     p.text_muted, Align::center);
            text(list, to_string(r.award[0]) + " : " + to_string(r.award[1]), b.cx(), b.y + 204, 29,
                 w - 24, p.text, Align::center);
        }
        art::confetti(list, clock, accent2, c.settings.reduced_motion);
        return;
    }
    // The podium: the first three, and what they did.
    const auto table = g().standings();
    const float rise = c.settings.reduced_motion ? 1 : std::clamp(clock / .9f, 0.f, 1.f);
    const float ease = 1 - (1 - rise) * (1 - rise);
    constexpr float xs[] = {600, 300, 900}, heights[] = {250, 180, 130};
    if (!won.empty())
        art::rays(list, 600, 440, 330, run, p.gold.with_alpha(.1f));
    vector<Id> all;
    for (auto &row : table)
        all.push_back(row.id);
    for (int i = std::min(3, int(table.size())) - 1; i >= 0; --i)
    {
        const auto &row = table[std::size_t(i)];
        const bool first = std::count(won.begin(), won.end(), row.id) != 0;
        const float h = (first ? heights[0] : heights[i]) * ease, y = 860 - h;
        const auto ink = art::tint(s, all, row.id);
        list.gradient_rect({xs[i] - 140, y, 280, h}, 22, gfx::mix(p.panel_solid, ink, .5f),
                           p.panel_solid);
        ui::text(list, c.fonts.display, row.rank ? to_string(row.rank) : "–", xs[i], y + 76, 64,
                 first ? p.gold : p.text, Align::center);
        art::avatar(list, player(row.id), xs[i], y - 118, first ? 78.f : 62.f, ink);
        if (first)
            art::crown(list, xs[i], y - 212, 92, p.gold);
        text(list, s.name(row.id), xs[i], y - 14, 36, 276, p.text, Align::center, true);
    }
    const Rect box{1110, 250, 714, 610};
    panel(list, box);
    float y = box.y + 62;
    const auto fact = [&](const string &what, const string &value)
    {
        text(list, what, box.x + 44, y, 30, 330, p.text_muted);
        text(list, value, box.x + box.w - 44, y, 31, 380, p.text, Align::right);
        y += 58;
    };
    const Member *w = won.empty() ? nullptr : g().member(won.front());
    fact("Rounds", to_string(g().counted));
    if (w)
    {
        fact("Accuracy", to_string(w->tally.points() / 100) + "%");
        if (w->tally.gold_out)
            fact("Golden notes", to_string(int(w->tally.gold * 100 / w->tally.gold_out)) + "%");
        fact(g().mode == Mode::pass ? "Best part" : "Best song", to_string(w->best / 100) + "%");
        if (g().mode == Mode::king)
        {
            fact("Longest streak", to_string(w->record));
            fact("Victories", to_string(w->wins));
            fact("Challengers faced", to_string(w->met));
            if (g().champion)
                fact("Crown now", s.name(g().champion));
        }
        if (g().mode == Mode::duel)
            fact("Match", to_string(g().members[0].wins) + " : " + to_string(g().members[1].wins));
        if (g().mode == Mode::pass)
            fact("Parts sung", to_string(w->sections));
        if (g().mode == Mode::last)
            fact("Outlasted", to_string(std::count_if(g().members.begin(), g().members.end(),
                                                      [](auto &m) { return m.out > 0; })) +
                                  " singers");
    }
    if (const Id steady = g().steadiest(); steady && g().mode != Mode::duel)
        fact("Most consistent", s.name(steady));
    if (table.size() > 3 && y < box.y + box.h - 90)
        text(list, "Thank you all for singing!", box.cx(), box.y + box.h - 40, 30, 620, p.accent2,
             Align::center);
    art::confetti(list, clock, accent(), c.settings.reduced_motion);
}

void GamesScreen::draw(const Context &, Frame &frame) const
{
    auto &list = frame.scene;
    const auto &p = karaoke_palette();
    if (naming >= 0)
    {
        text(list, naming == 2 ? "New guest" : "Team name", 96, 126, 64, 1650, p.text, Align::left,
             true);
        list.rounded_rect({360, 275, 1200, 106}, 32, p.panel_solid);
        text(list, edit + "|", 405, 345, 44, 1110, p.accent);
        ui::Canvas canvas{list, c.fonts, frame.glass_texture, 0};
        keys.draw(canvas);
        auto &rows = keys.layouts()[keys.layout()].rows;
        for (int r = 0; r < int(rows.size()); ++r)
            for (int i = 0; i < int(rows[std::size_t(r)].size()); ++i)
                targets.add(keys.key_rect(r, i), 1000 + 100 * r + i);
        return;
    }
    if (page == Page::confirm)
        text(list, heading, 960, 380, 60, 1700, p.text, Align::center, true);
    else
    {
        text(list, heading, 96, 126, 64, page == Page::hub && g().active() ? 1060 : 1728, p.text,
             Align::left, true);
        text(list, subtitle, 98, 185, 32, 1720, p.accent2);
    }
    switch (page)
    {
    case Page::setup:
        draw_side(list);
        break;
    case Page::teams:
        for (int side : {0, 1})
        {
            const auto ink = art::team_color(host.draft.teams[std::size_t(side)].color);
            const Rect r{side ? 984.f : 96.f, kTop, 840, 664};
            panel(list, r);
            list.bordered_rect(r, 40, ink.with_alpha(.1f), 3, ink);
            const auto n = std::count(host.draft.team.begin(), host.draft.team.end(), side);
            text(list, to_string(n) + (n == 1 ? " singer" : " singers"), r.x + 36, 360, 25, 500,
                 ink);
        }
        break;
    case Page::song:
    case Page::interrupted:
        draw_song(list);
        break;
    case Page::intro:
        draw_intro(list);
        break;
    case Page::results:
        draw_results(list);
        break;
    case Page::standings:
        draw_standings(list);
        break;
    case Page::finished:
        draw_finished(list);
        break;
    case Page::hub:
        if (!s.trophies.empty())
        {
            string line = "Tonight:  ";
            for (std::size_t i = s.trophies.size(), n = 0; i-- > 0 && n < 4; ++n)
            {
                auto &t = s.trophies[i];
                line += (n ? "   ·   " : "") + string(definition(t.mode).title) + ", " +
                        (t.note.empty() ? names(t.winners) : t.note);
            }
            text(list, line, 96, karaoke::kStatusY, 26, 1250, p.text_muted);
        }
        break;
    case Page::people:
    case Page::confirm:
        break;
    }
    bool clipped = false;
    for (int pass = 0; pass < 2; ++pass)
        for (int i = 0; i < int(items.size()); ++i)
        {
            auto item = items[std::size_t(i)];
            // The focused card last: it grows over its neighbours.
            if ((i == focus && item.look == Look::card) != (pass == 1))
                continue;
            if (item.scrolls)
            {
                item.r.y -= scroll;
                if (item.r.y + item.r.h < kTop || item.r.y > kBottom)
                    continue;
                if (!clipped)
                    list.push_clip({0, kTop - 10, 1920, kBottom - kTop + 10});
                clipped = true;
            }
            else if (clipped)
            {
                list.pop_clip();
                clipped = false;
            }
            targets.add(item.r, i);
            draw_item(list, item, i == focus);
        }
    if (clipped)
        list.pop_clip();
}
} // namespace game
std::unique_ptr<Screen> make_games_screen(Context &context)
{
    return std::make_unique<game::GamesScreen>(context);
}
} // namespace hui::app
