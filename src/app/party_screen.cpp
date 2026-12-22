// GoldenNote - Local karaoke parties and singer profiles.
// Copyright (C) 2026 GoldenNote contributors
// SPDX-License-Identifier: GPL-3.0-or-later
#include "app/game_art.hpp"
#include "app/screens.hpp"
#include "app/karaoke_layout.hpp"
#include "app/song_browser_model.hpp"
#include "app/song_library.hpp"
#include "app/search_edit.hpp"
#include "app/thumbs.hpp"
#include "ui/components.hpp"
#include "yt/qr.hpp"
#include <functional>
#include <cmath>
#include <map>
namespace hui::app
{
namespace party
{
using std::to_string;
using Fn = std::function<void(int)>;
struct Item
{
    string text;
    Fn action;
    Id person = 0;
    string song;
    Id entry = 0;
    bool adjustable = false;
};
string time_label(int seconds)
{
    return to_string(seconds / 60) + "m " + to_string(seconds % 60) + "s";
}
class PartyScreen final : public Screen
{
    Context &c;
    Controller &ctl;
    State &s;
    Page &page;
    Page parent = Page::profiles, previous = Page::dashboard;
    int focus = 0;
    Id person = 0, selected = 0, waiting = 0;
    Id dragFrom = -1;
    bool creating = false;
    string cover;
    vector<Item> items;
    string heading, subtitle, detail, link, edit, question;
    vector<string> info;
    yt::QrImage qr;
    Fn confirmed;
    ui::Keyboard keys;
    SearchEdit editor;
    bool typing = false, showQR = false, held = false;
    float remaining = 0, elapsed = 0, refreshIn = 0;
    std::array<ui::Hint, 2> prompts{};
    void go(int screen)
    {
        c.nav.go_to = true;
        c.nav.screen_index = screen;
    }
    void open(Page p)
    {
        page = p;
        focus = 0;
        typing = false;
        creating = false;
        dragFrom = -1;
        if (p == Page::results && !s.history.empty())
            for (auto slot : s.history.back().slots)
                focus += slot.id != 0;
        waiting = 0;
        elapsed = 0;
    }
    void ask(string q, Fn f)
    {
        question = std::move(q);
        confirmed = std::move(f);
        previous = page;
        open(Page::confirm);
    }
    void add(string label, Fn f = {}, Id who = 0, string song = {})
    {
        items.push_back({std::move(label), std::move(f), who, std::move(song)});
    }
    void adjust(string label, Fn fn, Id who = 0)
    {
        add(std::move(label), std::move(fn), who);
        items.back().adjustable = true;
    }
    void link_to(string label, Page p)
    {
        add(label, [this, p](int) { open(p); });
    }
    void notify(string message)
    {
        c.toasts.push(ui::StatusKind::success, message);
    }
    void server()
    {
        if (c.phone_config.page_root && c.voice->phones().state == net::ServerState::stopped)
            c.voice->start_phones(c.phone_config);
    }
    void mics()
    {
        c.mics_return = kPartyScreen;
        go(kMicrophonesScreen);
    }
    void games()
    {
        ctl.games.page = game::page_for(s.game);
        if (!s.game.active())
            ctl.games.page = game::Page::hub;
        go(kGamesScreen);
    }
    void championships()
    {
        if (!s.championship.active())
        {
            ctl.championships.page = champ::Page::hub;
            go(kChampionshipScreen);
            return;
        }
        if (s.championship.stage == champ::Stage::interrupted)
        {
            ctl.championships.page = champ::Page::recovery;
            go(kChampionshipScreen);
            return;
        }
        int mics = 0;
        for (std::size_t i = 0; i < kMaxSingers; ++i)
            if (c.mics.singer[i] != ui::MicState::none)
                ++mics;
        const auto lib = c.songs ? c.songs->library() : nullptr;
        const auto dec =
            ctl.championships.resume_session(s, ctl.games, std::max(1, mics), lib.get());
        if (dec.dirty)
            ctl.dirty = true;
        if (dec.target == champ::ResumeTarget::games_screen)
        {
            ctl.games.page = dec.games_page;
            go(kGamesScreen);
            return;
        }
        ctl.championships.page = dec.championship_page;
        go(kChampionshipScreen);
    }
    string playing() const
    {
        auto *r = s.game.round();
        return s.current.id ? s.current.title : r ? r->title : "";
    }
    string game_line() const
    {
        auto *r = s.game.round();
        return r ? "Round " + to_string(r->number) + "   /   " + game::challenge_name(r->kind) : "";
    }
    string title_for(const string &id) const
    {
        auto *t = c.songs->library()->find(id);
        return t ? t->title : id;
    }
    string singers(const Entry &e) const
    {
        string out;
        for (auto t : e.slots)
            if (t.id)
            {
                if (!out.empty())
                    out += " + ";
                out += s.name(t.id);
                if (e.duet)
                    out += t.part ? " B" : " A";
            }
        return out.empty() ? "Open mic" : out;
    }
    void begin_edit(string value)
    {
        edit = value;
        typing = true;
        editor.selected = true;
        keys.set_active(true);
        keys.set_length(-1);
        keys.style.reduced_motion = c.settings.reduced_motion;
        keys.enter();
        keys.update(0.2f);
    }
    void rename()
    {
        if (!valid_name(edit))
        {
            notify("Use 1 to 48 bytes for the name");
            return;
        }
        if (creating)
        {
            person = s.create(edit, parent == Page::people);
            if (!person)
            {
                notify("Profile limit reached");
                return;
            }
            creating = false;
        }
        else if (page == Page::profile)
        {
            if (auto *p = s.player(person))
                p->name = edit;
        }
        else
            s.options.name = edit;
        typing = false;
        ctl.dirty = true;
    }
    void profiles()
    {
        bool joining = page == Page::people;
        heading = joining ? "Party singers" : "Profiles";
        subtitle = joining ? "Add a local singer or scan the code"
                           : "Choose a singer for Sing and favourites";
        showQR = joining;
        if (!joining)
            add("Shared favourites",
                [this](int)
                {
                    ctl.select(c, 0);
                    notify("Shared library selected");
                });
        if (!joining || s.options.guests)
            add(joining ? "Add guest" : "New profile",
                [this, joining](int)
                {
                    parent = page;
                    open(Page::profile);
                    person = 0;
                    creating = true;
                    begin_edit(joining ? "Guest" : "Singer");
                });
        for (auto &p : s.people)
            if (!p.guest || (joining && p.here))
            {
                string presence = p.here ? "   ·   Here" : "   ·   Join";
                if (p.here)
                    for (auto &pair : ctl.phones)
                        if (pair.second.player == p.id)
                            presence = std::time(nullptr) - pair.second.seen > 15
                                           ? "   ·   Phone idle"
                                           : "   ·   Connected";
                add(
                    p.name + "   /   " + icons[p.icon] +
                        (joining                ? presence
                         : p.id == ctl.local[0] ? "   ·   Selected"
                                                : ""),
                    [this, id = p.id](int)
                    {
                        person = id;
                        parent = page;
                        open(Page::profile);
                    },
                    p.id);
            }
        if (!joining)
        {
            detail = "On this device";
            info = {"Shared keeps your original hearts,", "scores and play history.", "",
                    "Selected   /   " + (ctl.local[0] ? s.name(ctl.local[0]) : "Shared")};
        }
    }
    void profile(Player &p)
    {
        heading = p.name;
        subtitle = to_string(p.count) + (p.count == 1 ? " song   /   " : " songs   /   ") +
                   time_label(int(p.seconds)) + " singing";
        detail = string(icons[p.icon]) + "    /    " + levels[p.level];
        info = {"Personal bests"};
        for (auto &b : p.best)
            if (info.size() < 6)
                info.push_back(to_string(b.score) + "   " + title_for(b.song));
        info.push_back("Recently sung");
        for (auto &id : p.recent)
            if (info.size() < 10)
                info.push_back(title_for(id));
        if (parent == Page::people)
            add(p.here ? "Remove from party" : "Join party",
                [this, &p](int)
                {
                    if (p.here)
                        ask("Remove " + p.name + "?",
                            [this](int)
                            {
                                if (auto *target = s.player(person))
                                    target->here = false;
                                open(Page::people);
                            });
                    else
                    {
                        p.here = p.joined = true;
                        p.active = std::time(nullptr);
                        open(Page::people);
                    }
                });
        else
            add("Use for Sing",
                [this](int)
                {
                    ctl.select(c, person);
                    open(Page::profiles);
                });
        add("Rename", [this, &p](int) { begin_edit(p.name); });
        static constexpr const char *colors[] = {"Blue", "Red", "Green", "Purple"};
        adjust(
            string("Colour    /    ") + colors[p.color],
            [&p](int d) { p.color = (p.color + d + 4) % 4; }, p.id);
        adjust(
            string("Icon    /    ") + icons[p.icon], [&p](int d) { p.icon = (p.icon + d + 6) % 6; },
            p.id);
        adjust(string("Difficulty    /    ") + levels[p.level],
               [&p](int d) { p.level = (p.level + d + 3) % 3; });
        if (p.guest)
            add("Save as local profile", [&p](int) { p.guest = false; });
        else
        {
            add("Bests, recent songs & favourites",
                [this](int)
                {
                    ctl.select(c, person);
                    open(Page::stats);
                });
            if (!s.live || !p.joined)
                add("Delete profile",
                    [this](int)
                    {
                        ask("Delete profile and personal records?",
                            [this](int)
                            {
                                if (s.erase(person))
                                {
                                    if (ctl.local[0] == person)
                                        ctl.select(c, 0);
                                    for (auto &id : ctl.local)
                                        if (id == person)
                                            id = 0;
                                    c.songs->delete_favourites(person);
                                }
                                open(Page::profiles);
                            });
                    });
        }
    }
    void settings()
    {
        auto &o = s.options;
        heading = s.live ? "Party settings" : "Create a party";
        subtitle = "Use left and right to change an option";
        detail = o.name;
        info = {modes[o.rotation], "Up to four voices per song",
                to_string(o.countdown) + " seconds between songs",
                o.approval ? "Host approves requests" : "Open requests"};
        if (!s.live)
            add("Start party",
                [this](int)
                {
                    s.begin();
                    server();
                    open(Page::dashboard);
                });
        if (!s.live)
            add("Start with party games",
                [this](int)
                {
                    s.begin();
                    server();
                    games();
                });
        add("Party name    /    " + o.name, [this](int) { begin_edit(s.options.name); });
        auto toggle = [this](string label, bool &v)
        { adjust(label + (v ? "    /    On" : "    /    Off"), [&v](int) { v = !v; }); };
        toggle("Host approval", o.approval);
        adjust(string("Rotation    /    ") + modes[o.rotation],
               [&o](int d) { o.rotation = (o.rotation + d + 3) % 3; });
        toggle("Auto advance", o.automatic);
        adjust("Countdown    /    " + to_string(o.countdown) + " s",
               [&o](int d) { o.countdown = std::clamp(o.countdown + d * 5, 5, 120); });
        adjust("Requests each    /    " + to_string(o.limit),
               [&o](int d) { o.limit = std::clamp(o.limit + d, 1, 200); });
        toggle("Duplicates", o.duplicates);
        toggle("Guests", o.guests);
        toggle("Competitive scoring", o.scoring);
        toggle("Leaderboard", o.board);
        toggle("Audience voting", o.voting);
        adjust(string("Rank by    /    ") + ranks[o.ranking],
               [&o](int d) { o.ranking = (o.ranking + d + 3) % 3; });
        if (s.live)
        {
            toggle("Pause requests", o.closed);
            auto volume = [this](string label, int &v)
            {
                adjust(label + "    /    " + to_string(v),
                       [this, &v](int d)
                       {
                           v = std::clamp(v + d, 0, 10);
                           c.settings_changed = true;
                       });
            };
            volume("Video", c.settings.video_volume);
            volume("Music", c.settings.music_volume);
        }
        else if (s.session)
            link_to("Last party", Page::summary);
    }
    void assign(Slot &slot, Entry *e, int i)
    {
        string label =
            "Singer " + to_string(i + 1) + "   /   " + (slot.id ? s.name(slot.id) : "None");
        adjust(
            label,
            [this, e, i](int d)
            {
                vector<Id> choices{0};
                for (auto &p : s.people)
                    if (e ? p.here && !p.spectator : !p.guest)
                    {
                        if (e ? (!e->has(p.id) || e->slots[i].id == p.id)
                              : (std::find(ctl.local.begin(), ctl.local.end(), p.id) ==
                                     ctl.local.end() ||
                                 ctl.local[i] == p.id))
                            choices.push_back(p.id);
                    }
                auto old = e ? e->slots[i].id : ctl.local[i];
                int n = int(choices.size());
                int pos = int(std::find(choices.begin(), choices.end(), old) - choices.begin());
                auto id = choices[(pos + n + d) % n];
                if (e)
                    e->slots[i] = {id, id ? s.player(id)->level : 1, e->duet ? i % 2 : 0};
                else if (i)
                    ctl.local[i] = id;
                else
                    ctl.select(c, id);
            },
            slot.id);
        if (e && slot.id)
        {
            if (e->duet)
                adjust(string("    Part    /    ") + (slot.part ? "B" : "A"),
                       [&slot](int) { slot.part = 1 - slot.part; });
            adjust(string("    Level    /    ") + levels[slot.level],
                   [&slot](int d) { slot.level = (slot.level + 3 + d) % 3; });
        }
    }
    void choose()
    {
        heading = title_for(c.song_id);
        subtitle = "Choose how to sing";
        if (page == Page::setup)
        {
            for (int i = 0; i < 4; ++i)
            {
                Slot t{ctl.local[i]};
                assign(t, nullptr, i);
            }
            add("Return to setup", [this](int) { go(kSongSetupScreen); });
            detail = "Local profiles";
            info = {"Singer 1 chooses the favourites.", "Use left and right to change singers."};
        }
        if (!s.live || ctl.recover)
            return;
        auto enqueue = [this](bool priority, bool now)
        {
            auto *song = c.songs->library()->find(c.song_id);
            if (!song)
            {
                notify("Song unavailable");
                return;
            }
            std::array<Id, 4> ids{};
            for (int i = 0; i < 4; ++i)
                if (auto *p = s.player(ctl.local[i]); p && p->here)
                    ids[i] = p->id;
            if (std::all_of(ids.begin(), ids.end(), [](Id id) { return !id; }))
                for (auto &p : s.people)
                    if (p.here && !p.spectator)
                    {
                        ids[0] = p.id;
                        break;
                    }
            auto error = s.request(*song, 0, ids, priority);
            if (!error.empty())
            {
                notify(error);
                return;
            }
            selected = s.serial;
            notify("Added to queue");
            ctl.browsing = false;
            open(now ? Page::up : Page::edit);
        };
        add("Add to queue", [enqueue](int) { enqueue(false, false); });
        add("Play next", [enqueue](int) { enqueue(true, false); });
        add("Sing now", [enqueue](int) { enqueue(true, true); });
    }
    void manage(Entry &e)
    {
        heading = e.title;
        subtitle = e.artist + "   /   Requested by " + s.name(e.owner);
        detail = "Singer assignment";
        info = {singers(e), "Use left and right to change singers.",
                "Each number matches a microphone."};
        if (e.pending)
        {
            add("Approve",
                [this, &e](int)
                {
                    e.pending = false;
                    open(Page::pending);
                });
            add("Reject",
                [this](int)
                {
                    s.remove(selected);
                    open(Page::pending);
                });
        }
        else
        {
            link_to("Done", Page::queue);
            add("Play next",
                [this](int)
                {
                    s.move(selected, 0);
                    open(Page::queue);
                });
            adjust("Move up or down    /    Left / Right",
                   [this](int d)
                   {
                       auto pos = int(s.entry(selected) - s.queue.data());
                       s.move(selected, pos + d);
                   });
            add("Move to bottom",
                [this](int)
                {
                    s.move(selected, 200);
                    open(Page::queue);
                });
            add("Remove",
                [this](int)
                {
                    s.remove(selected);
                    open(Page::queue);
                });
        }
        for (int i = 0; i < 4; ++i)
            assign(e.slots[i], &e, i);
    }
    void queue(bool pending)
    {
        heading = pending ? "Requests" : "Song queue";
        subtitle = modes[s.options.rotation];
        auto next = s.next(c.songs->library().get());
        int n = 0, total = 0;
        if (ctl.performing())
        {
            detail = "Paused   /   " + playing();
            if (s.current.id)
                info = {singers(s.current)};
            link_to("Party controls", Page::dashboard);
        }
        else if (!pending)
        {
            link_to("Up next", Page::up);
            add("Add a song",
                [this](int)
                {
                    ctl.browsing = true;
                    open(Page::dashboard);
                    go(kSongBrowserScreen);
                });
        }
        for (auto &e : s.queue)
            if (e.pending == pending)
            {
                bool missing = !c.songs->library()->find(e.song);
                ++n;
                add((missing           ? "Unavailable  /  "
                     : !s.available(e) ? "Waiting  /  "
                     : next == e.id    ? "Next  /  "
                                       : to_string(n) + "   ") +
                        e.title + "  ·  " + e.artist,
                    [this, id = e.id](int)
                    {
                        selected = id;
                        open(Page::edit);
                    },
                    0, e.song);
                items.back().entry = e.id;
                if (focus == int(items.size()) - 1)
                {
                    detail = singers(e);
                    info = {"From  " + s.name(e.owner),
                            "About " + time_label(total) + " in list order",
                            to_string(e.votes.size()) + " votes"};
                }
                if (!missing)
                    total += e.duration + s.options.countdown;
            }
        subtitle += "    /    " + to_string(n) + " songs    /    " + time_label(total);
        if (!n)
            link_to("No songs here yet", Page::dashboard);
        if (!pending && n)
        {
            add("Shuffle",
                [this](int)
                {
                    std::mt19937 rng(unsigned(std::time(nullptr)));
                    std::shuffle(s.queue.begin(), s.queue.end(), rng);
                });
            add("Clear approved songs",
                [this](int)
                {
                    ask("Clear approved songs?",
                        [this](int)
                        {
                            std::erase_if(s.queue, [](auto &e) { return !e.pending; });
                            open(Page::queue);
                        });
                });
        }
    }
    string mic_help(const Entry &e) const
    {
        for (int i = 0; i < 4; ++i)
            if (e.slots[i].id && c.mics.singer[i] != ui::MicState::connected)
                return string(c.mics.singer[i] == ui::MicState::muted ? "Unmute mic "
                                                                      : "Connect mic ") +
                       to_string(i + 1) + " for " + s.name(e.slots[i].id);
        return {};
    }
    bool ready(const Entry &e) const
    {
        if (!s.options.scoring || e.unscored)
            return true;
        for (int i = 0; i < 4; ++i)
            if (e.slots[i].id && c.mics.singer[i] != ui::MicState::connected)
                return false;
        return true;
    }
    void start(bool casual)
    {
        auto *e = s.entry(waiting);
        if (!e)
            return;
        auto *song = c.songs->library()->find(e->song);
        if (!song || (!casual && !ready(*e)) || s.paused)
        {
            notify(s.paused ? "Resume party first" : "Check microphones or sing unscored");
            return;
        }
        e->unscored = casual;
        e->revision = song->fingerprint;
        c.parts = {};
        bool any = false;
        for (int i = 0; i < 4; ++i)
            if (e->slots[i].id)
            {
                auto &t = e->slots[i];
                if (!song->duet)
                    t.part = 0;
                c.parts[i] = {true, size_t(t.part), ::karaoke::Difficulty(t.level)};
                any = true;
            }
        if (!any)
        {
            c.parts[0].on = true;
            e->unscored = true;
        }
        // A6: Reserve & apply accepted audience challenge for ordinary party queue performance.
        std::uint32_t reserved_cmask = 0;
        bool has_reserved_challenge = false;
        if (s.audience.settings.enabled && s.audience.settings.challenges &&
            s.audience.pending_challenge_poll_id > 0 && s.audience.applied_challenge_mask == 0)
        {
            string clabel, creason;
            has_reserved_challenge = s.audience.reserve_pending_challenge(
                game::Mode::duel, 0, reserved_cmask, clabel, creason);
        }
        if (!s.start(waiting))
        {
            if (has_reserved_challenge)
                s.audience.release_pending_challenge();
            return;
        }
        if (has_reserved_challenge)
        {
            std::uint32_t applied = 0;
            for (int i = 0; i < mods::kModifierCount; ++i)
                if ((reserved_cmask & (1u << i)) && !s.modifiers.has(mods::ModifierId(i)) &&
                    mods::can_enable(s.modifiers, mods::ModifierId(i), game::Mode::duel, 0).ok)
                {
                    s.modifiers.set(mods::ModifierId(i), true);
                    applied |= (1u << i);
                }
            s.audience.commit_pending_challenge(applied);
            c.modifiers = s.modifiers;
        }
        c.song_id = s.current.song;
        ctl.dirty = true;
        ctl.browsing = false;
        go(kKaraokeScreen);
    }
    void transition(Entry *e)
    {
        heading = page == Page::results ? "Party results" : "Up next";
        subtitle = s.options.name;
        if (page == Page::results && !s.history.empty())
        {
            auto &h = s.history.back();
            subtitle = h.title;
            auto before = s.board(s.history.size() - 1);
            auto now = s.board();
            for (auto t : h.slots)
                if (t.id)
                {
                    string line = s.name(t.id) +
                                  (t.score >= 0 ? "   " + to_string(t.score) : "   Unscored") +
                                  (t.pb ? "   Personal best" : "");
                    if (s.options.board)
                        for (auto r : now)
                            if (r.id == t.id && r.level == t.level)
                            {
                                line += "   #" + to_string(r.rank);
                                for (auto b : before)
                                    if (b.id == r.id && b.level == r.level && b.rank > r.rank)
                                        line += "  +" + to_string(b.rank - r.rank);
                                if (r.best == t.score &&
                                    std::none_of(before.begin(), before.end(),
                                                 [t](auto b) {
                                                     return b.level == t.level && b.best >= t.score;
                                                 }))
                                    line += "   Record";
                            }
                    add(line, {}, t.id);
                }
        }
        if (e)
        {
            showQR = true;
            detail = e->title;
            cover = e->song;
            for (auto &later : s.queue)
                if (later.id != e->id && !later.pending)
                {
                    subtitle += "    /    Then " + later.title;
                    break;
                }
            info = {e->artist, singers(*e),
                    !ready(*e) ? mic_help(*e)
                    : s.paused || held || !s.options.automatic
                        ? "Ready when you are"
                        : "Starting in " + to_string(int(std::ceil(remaining))) + "s"};
            add("Start now", [this](int) { start(false); });
            add(held ? "Resume countdown" : "Pause countdown", [this](int) { held = !held; });
            add("Change singers",
                [this](int)
                {
                    selected = waiting;
                    open(Page::edit);
                });
            add("Sing without scoring", [this](int) { start(true); });
            add("Manage microphones", [this](int) { mics(); });
        }
        else
        {
            detail = "Queue a song";
            info = {"Request another from your phone."};
        }
        link_to("Manage queue", Page::queue);
        link_to("Party dashboard", Page::dashboard);
    }
    void board()
    {
        heading = "Leaderboard";
        subtitle = string(ranks[s.options.ranking]) + "    /    Separate ranks by difficulty";
        detail = "Session scores";
        info = {"Songs   /   Best   /   Average   /   Total", "PB counts new personal bests."};
        if (s.options.board)
            for (auto r : s.board())
            {
                auto *p = s.player(r.id);
                if (focus == int(items.size()))
                {
                    detail = p->name;
                    info = {string(levels[r.level]) + "    /    " + icons[p->icon],
                            "Songs completed    " + to_string(r.count),
                            "Best score    " + to_string(r.best),
                            "Average    " + to_string(r.average()),
                            "Total points    " + to_string(r.total),
                            "Personal bests    " + to_string(r.pbs)};
                }
                add(string(levels[r.level]) + "  #" + to_string(r.rank) + "    " + p->name +
                        "    /    " + to_string(r.value(s.options.ranking)),
                    {}, r.id);
            }
        if (items.empty())
            add(s.options.board ? "No scored turns yet" : "Leaderboard is off");
    }
    void build()
    {
        items.clear();
        info.clear();
        cover.clear();
        heading.clear();
        subtitle.clear();
        detail.clear();
        showQR = false;
        auto &o = s.options;
        auto *next = s.entry(s.next(c.songs->library().get()));
        int count = 0, here = 0, pending = 0;
        for (auto &p : s.people)
        {
            count += p.joined;
            here += p.here;
        }
        for (auto &e : s.queue)
            pending += e.pending;
        string totals =
            to_string(s.history.size()) +
            (s.history.size() == 1 ? " song    /    " : " songs    /    ") +
            to_string(s.live ? here : count) + " singers    /    " +
            time_label(
                int(std::max<int64_t>(0, (s.live ? std::time(nullptr) : s.ended) - s.started)));
        switch (page)
        {
        case Page::confirm:
            heading = question;
            link_to("Cancel", previous);
            add("Confirm", confirmed);
            break;
        case Page::profiles:
        case Page::people:
            profiles();
            break;
        case Page::profile:
            if (creating)
            {
                heading = parent == Page::people ? "New guest" : "New profile";
                subtitle = "Enter a display name";
            }
            else if (auto *p = s.player(person))
                profile(*p);
            else
                link_to("Back", parent);
            break;
        case Page::stats:
            if (auto *p = s.player(person))
            {
                heading = p->name;
                subtitle = to_string(p->count) + " songs";
                for (auto &b : p->best)
                    add(to_string(b.score) + "   /   " + levels[b.level] + "   /   " +
                        title_for(b.song));
                for (auto &id : p->recent)
                    add("Recent   /   " + title_for(id));
                for (auto &id : c.songs->favourites())
                    add("Favourite   /   " + title_for(id));
            }
            link_to("Back", Page::profile);
            break;
        case Page::create:
        case Page::settings:
            settings();
            break;
        case Page::dashboard:
        {
            heading = o.name;
            subtitle = totals;
            int connected = 0;
            for (auto &pair : ctl.phones)
                if (auto *p = s.player(pair.second.player);
                    p && p->here && std::time(nullptr) - pair.second.seen <= 15)
                    ++connected;
            subtitle += "    /    " + to_string(connected) + " phones";
            showQR = true;
            detail = next ? "Next   /   " + next->title : "Request a song";
            info = {next ? singers(*next) : "Scan to join from your phone", modes[o.rotation]};
            if (o.board)
                for (auto r : s.board())
                    if (r.rank == 1)
                    {
                        info.push_back(string(levels[r.level]) + "   /   " + s.name(r.id) + "   " +
                                       to_string(r.value(o.ranking)));
                        break;
                    }
            if (ctl.performing())
            {
                heading = "Party controls";
                subtitle = "Paused   /   " + playing();
                if (s.current.id)
                    subtitle += "   /   " + singers(s.current);
                add("Back to pause menu", [this](int) { go(kKaraokeScreen); });
                link_to("Queue", Page::queue);
                link_to("Requests    /    " + to_string(pending), Page::pending);
                link_to("Leaderboard", Page::board);
                link_to("Party settings", Page::settings);
                break;
            }
            if (s.paused)
                add("Resume party", [this](int) { s.paused = false; });
            else if (next)
                link_to("Up next", Page::up);
            if (!champ::Host::owns_game(s))
                add(s.game.active() ? string("Continue ") + s.game.def().title : "Party games",
                    [this](int) { games(); });
            add(s.championship.active() ? string("Resume ") + s.championship.config.name
                                        : "Championships",
                [this](int) { championships(); });
            if (!s.audience.pending_song_id.empty() && c.songs &&
                !s.modifiers.has(mods::ModifierId::mystery))
            {
                add("Queue audience pick   /   " + s.audience.pending_song_title,
                    [this](int)
                    {
                        const auto lib = c.songs->library();
                        if (!lib)
                            return;
                        string sid, reason;
                        if (!s.audience.reserve_pending_song(*lib, sid, reason))
                        {
                            notify(reason.empty() ? "Audience song unavailable" : reason);
                            s.audience.clear_pending_song(reason);
                            ctl.dirty = true;
                            build();
                            return;
                        }
                        const auto *si = lib->find(sid);
                        if (!si)
                        {
                            s.audience.release_pending_song();
                            s.audience.clear_pending_song("Winning song was removed.");
                            notify("Winning song was removed");
                            ctl.dirty = true;
                            build();
                            return;
                        }
                        // If already queued, don't duplicate unrelated entries; just promote once.
                        if (auto *existing = [&]() -> Entry *
                            {
                                for (auto &qe : s.queue)
                                    if (!qe.pending && qe.song == sid)
                                        return &qe;
                                return nullptr;
                            }())
                        {
                            s.move(existing->id, 0);
                            s.audience.commit_pending_song(sid);
                            ctl.dirty = true;
                            notify("Audience pick moved up next: " + si->title);
                            build();
                            return;
                        }
                        std::array<Id, 4> singers{};
                        int scount = 0;
                        for (const auto &pl : s.people)
                            if (pl.here && !pl.spectator && scount < 4)
                                singers[scount++] = pl.id;
                        const string err = s.request(*si, 0, singers, true);
                        if (err.empty())
                        {
                            s.audience.commit_pending_song(sid);
                            ctl.dirty = true;
                            notify("Audience pick queued next: " + si->title);
                        }
                        else
                        {
                            s.audience.release_pending_song();
                            notify("Could not queue audience pick: " + err);
                        }
                        build();
                    });
            }
            link_to(string("Audience    /    ") +
                        (!s.audience.settings.enabled
                             ? "Off"
                             : (s.audience.settings.quiet_mode ? "Quiet" : "On")),
                    Page::audience);
            add("Add songs",
                [this](int)
                {
                    ctl.browsing = true;
                    c.online_picking_song = false;
                    go(kSongBrowserScreen);
                });
            link_to("Queue    /    " + to_string(s.queue.size() - pending), Page::queue);
            link_to("Requests    /    " + to_string(pending), Page::pending);
            link_to("Singers    /    " + to_string(here), Page::people);
            add("Microphones", [this](int) { mics(); });
            link_to("Leaderboard", Page::board);
            link_to("Party settings", Page::settings);
            if (!s.paused)
                add("Pause party", [this](int) { s.paused = true; });
            add("End party",
                [this](int)
                {
                    ask("End this party?",
                        [this](int)
                        {
                            s.end();
                            open(Page::summary);
                        });
                });
            break;
        }
        case Page::queue:
        case Page::pending:
            queue(page == Page::pending);
            break;
        case Page::edit:
            if (auto *e = s.entry(selected))
                manage(*e);
            else
                link_to("Request withdrawn", Page::queue);
            break;
        case Page::choose:
        case Page::setup:
            choose();
            break;
        case Page::up:
        case Page::results:
            transition(next);
            break;
        case Page::board:
            board();
            break;
        case Page::recovery:
            heading = "Resume your party?";
            subtitle = o.name;
            detail = s.current.id ? "Interrupted song" : "Saved queue";
            info = {s.current.title, totals};
            // A championship can use a different game mode for each act. Restore the
            // event through its host, including when it was saved between rounds.
            if (s.championship.active() && (!s.game.active() || champ::Host::owns_game(s)))
            {
                detail = s.championship.config.name;
                info = {"Completed rounds: " + to_string(s.championship.completed_rounds.size()),
                        totals};
                add("Resume " + detail,
                    [this](int)
                    {
                        resume(true);
                        s.paused = false;
                        championships();
                    });
            }
            else if (s.game.active())
            {
                detail = s.game.def().title;
                info = {game_line(), s.game.trouble, totals};
                add(string("Resume ") + s.game.def().title,
                    [this](int)
                    {
                        resume(true);
                        s.paused = false;
                        games();
                    });
            }
            add(s.current.id ? "Resume with interrupted song" : "Resume party",
                [this](int) { resume(true); });
            if (s.current.id)
                add("Skip interrupted song", [this](int) { resume(false); });
            link_to("View session", Page::summary);
            add("Discard session",
                [this](int)
                {
                    ask("Discard unfinished party?",
                        [this](int)
                        {
                            s.end();
                            ctl.recover = false;
                            s.session = 0;
                            s.history.clear();
                            s.requests.clear();
                            open(Page::create);
                        });
                });
            break;
        case Page::summary:
        {
            heading = o.name;
            subtitle = totals;
            detail = "Party awards";
            info = s.awards();
            for (auto &t : s.trophies)
            {
                string who = t.note;
                if (who.empty())
                    for (Id id : t.winners)
                        who += (who.empty() ? "" : ", ") + s.name(id);
                info.push_back(string(game::definition(t.mode).title) + "  ·  " + who);
            }
            link_to("Final leaderboard", Page::board);
            link_to("Completed songs", Page::history);
            if (ctl.recover)
                link_to("Recovery options", Page::recovery);
            else
            {
                if (s.audience.settings.enabled && s.audience.settings.highlights)
                    link_to("Party highlights", Page::highlights);
                add("Save summary", [this](int) { save_summary(); });
                link_to("Another party", Page::create);
                add("Home", [this](int) { go(kHomeScreen); });
            }
            std::map<string, int> counts;
            for (auto &id : s.requests)
                ++counts[id];
            int top = 0;
            for (auto &[id, n] : counts)
                top = std::max(top, n);
            for (auto &[id, n] : counts)
                if (n == top)
                    add("Most requested   /   " + title_for(id) + "   ×" + to_string(n));
            for (auto r : s.board())
            {
                string song;
                for (auto &h : s.history)
                    for (auto t : h.slots)
                        if (t.id == r.id && t.level == r.level && t.score == r.best)
                            song = h.title;
                add(s.name(r.id) + "  /  " + levels[r.level] + "  /  Best " + to_string(r.best) +
                        "  /  " + to_string(r.pbs) + " PB  /  " + song,
                    {}, r.id);
            }
            for (auto &award : info)
                add(award);
            break;
        }
        case Page::history:
            heading = "Completed songs";
            subtitle = totals;
            for (auto &h : s.history)
            {
                auto line = h.title + "    /    " + singers(h);
                for (auto t : h.slots)
                    if (t.score >= 0)
                        line += "   " + to_string(t.score);
                add(line);
            }
            link_to("Back", Page::summary);
            break;
        case Page::audience:
        {
            auto &aud = s.audience;
            auto &cfg = aud.settings;
            heading = "Audience";
            subtitle = !cfg.enabled
                           ? "Off — existing party behaviour unchanged"
                           : (cfg.quiet_mode ? "Quiet mode — TV bursts and meter hidden"
                                             : "Live reactions, polls, predictions and awards");
            auto toggle_row = [&](const string &label, bool &flag)
            {
                add(label + "    /    " + (flag ? "On" : "Off"),
                    [this, &flag](int)
                    {
                        flag = !flag;
                        ctl.dirty = true;
                        build();
                    });
            };
            toggle_row("Audience participation", cfg.enabled);
            if (cfg.enabled)
            {
                toggle_row("Quiet mode (hide TV overlays)", cfg.quiet_mode);
                toggle_row("Live reactions", cfg.reactions);
                toggle_row("Audience voting", cfg.voting);
                toggle_row("Next-song ballot", cfg.song_choice);
                toggle_row("Audience challenges", cfg.challenges);
                toggle_row("Crowd energy meter", cfg.crowd_energy);
                toggle_row("Prediction game", cfg.predictions);
                toggle_row("Audience awards", cfg.awards);
                toggle_row("Party highlights recap", cfg.highlights);
                toggle_row("Automatic polls", cfg.auto_polls);
                add("Poll timer    /    " + to_string(cfg.poll_duration_s) + "s",
                    [this](int dir)
                    {
                        auto &d = s.audience.settings.poll_duration_s;
                        d = std::clamp(d + (dir < 0 ? -5 : 5), 10, 90);
                        ctl.dirty = true;
                        build();
                    });

                if (aud.active_poll.active())
                {
                    const int rem_s =
                        aud.active_poll.closes_ms > aud.clock_ms
                            ? int((aud.active_poll.closes_ms - aud.clock_ms + 999) / 1000)
                            : 0;
                    add("Live poll: " + aud.active_poll.question + "  (" +
                        to_string(aud.active_poll.total_votes()) + " votes · " + to_string(rem_s) +
                        "s)");
                    add("Close & settle poll",
                        [this](int)
                        {
                            const auto lib = c.songs ? c.songs->library() : nullptr;
                            if (s.audience.close_and_settle_poll(&s, lib.get()))
                            {
                                ctl.dirty = true;
                                notify(s.audience.last_settled_poll.explanation.empty()
                                           ? "Poll settled"
                                           : s.audience.last_settled_poll.explanation);
                            }
                            build();
                        });
                    add("Cancel / veto poll",
                        [this](int)
                        {
                            if (s.audience.cancel_poll("Cancelled by host"))
                            {
                                ctl.dirty = true;
                                notify("Poll cancelled");
                            }
                            build();
                        });
                }
                else
                {
                    if (cfg.voting)
                    {
                        add("Open favourite performance vote",
                            [this](int)
                            {
                                vector<audience::PollOption> opts;
                                const std::size_t n = std::min<std::size_t>(s.history.size(), 4);
                                if (n >= 2)
                                {
                                    for (std::size_t i = s.history.size() - n; i < s.history.size();
                                         ++i)
                                    {
                                        const auto &h = s.history[i];
                                        audience::PollOption o;
                                        o.label = h.title;
                                        o.detail = singers(h);
                                        o.subject_id = h.id;
                                        for (const auto &sl : h.slots)
                                            if (sl.id)
                                                o.blocked_voters.push_back(sl.id);
                                        opts.push_back(std::move(o));
                                    }
                                    if (s.audience.open_favourite_poll(
                                            s.session, audience::PollKind::favourite_performance,
                                            "Favourite performance so far?", std::move(opts)))
                                    {
                                        ctl.dirty = true;
                                        notify("Favourite performance vote opened");
                                    }
                                }
                                else
                                {
                                    notify("Need at least 2 completed performances to vote");
                                }
                                build();
                            });
                        add("Open favourite singer vote",
                            [this](int)
                            {
                                vector<audience::PollOption> opts;
                                for (const auto &p : s.people)
                                {
                                    if (!p.here || p.spectator || opts.size() >= 4)
                                        continue;
                                    audience::PollOption o;
                                    o.label = p.name;
                                    o.subject_id = p.id;
                                    o.blocked_voters.push_back(p.id);
                                    opts.push_back(std::move(o));
                                }
                                if (opts.size() >= 2 &&
                                    s.audience.open_favourite_poll(
                                        s.session, audience::PollKind::favourite_singer,
                                        "Favourite singer tonight?", std::move(opts)))
                                {
                                    ctl.dirty = true;
                                    notify("Singer vote opened");
                                }
                                else
                                {
                                    notify("Need at least 2 active singers to vote");
                                }
                                build();
                            });
                        // A4: Dedicated favourite-team ballot (never silently switches to singers).
                        {
                            vector<audience::PollOption> preview_teams;
                            string team_reason;
                            const bool team_ok = audience::State::build_team_poll_options(
                                s, preview_teams, team_reason);
                            add(team_ok ? string("Open favourite team vote")
                                        : ("Open favourite team vote  (" + team_reason + ")"),
                                [this](int)
                                {
                                    vector<audience::PollOption> opts;
                                    string reason;
                                    if (audience::State::build_team_poll_options(s, opts, reason) &&
                                        s.audience.open_favourite_poll(
                                            s.session, audience::PollKind::favourite_team,
                                            "Favourite team tonight?", std::move(opts)))
                                    {
                                        ctl.dirty = true;
                                        notify("Team vote opened");
                                    }
                                    else
                                    {
                                        notify(reason.empty() ? "No active team event with 2+ teams"
                                                              : reason);
                                    }
                                    build();
                                });
                        }
                    }
                    if (cfg.song_choice && c.songs)
                    {
                        add("Open next-song ballot",
                            [this](int)
                            {
                                const auto lib = c.songs->library();
                                int mics = 0;
                                for (std::size_t i = 0; i < kMaxSingers; ++i)
                                    if (c.mics.singer[i] != ui::MicState::none)
                                        ++mics;
                                const bool myst =
                                    s.modifiers.has(mods::ModifierId::mystery) ||
                                    (s.championship.active() && s.championship.config.song_policy ==
                                                                    champ::SongPolicy::mystery);
                                if (lib && s.audience.open_song_choice_poll(
                                               s.session, s, *lib, c.songs->favourites(),
                                               std::max(1, mics), myst))
                                {
                                    ctl.dirty = true;
                                    notify("Next-song ballot opened");
                                }
                                else
                                {
                                    notify(s.audience.recovery_note.empty()
                                               ? "Not enough eligible songs for a ballot"
                                               : s.audience.recovery_note);
                                }
                                build();
                            });
                    }
                    if (cfg.challenges)
                    {
                        string lock_reason;
                        const bool is_locked =
                            audience::State::is_event_locked_for_challenge(s, lock_reason);
                        add(is_locked ? ("Open challenge vote  (" + lock_reason + ")")
                                      : string("Open challenge vote"),
                            [this](int)
                            {
                                if (s.audience.open_challenge_poll_for_party(s, 0))
                                {
                                    ctl.dirty = true;
                                    notify("Challenge vote opened");
                                }
                                else
                                {
                                    notify(s.audience.recovery_note.empty()
                                               ? "No compatible challenges available"
                                               : s.audience.recovery_note);
                                }
                                build();
                            });
                    }
                }

                // Guest moderation: mute/unmute any active guest.
                for (const auto &p : s.people)
                {
                    if (!p.here)
                        continue;
                    const bool muted = aud.is_muted(p.id);
                    add(string(muted ? "Unmute guest: " : "Mute guest: ") + p.name +
                            (p.spectator ? " (Spectator)" : ""),
                        [this, pid = p.id, muted](int)
                        {
                            s.audience.set_muted(pid, !muted);
                            ctl.dirty = true;
                            notify(muted ? "Guest unmuted" : "Guest muted");
                            build();
                        });
                }
            }
            link_to("Back to party", Page::dashboard);
            break;
        }
        case Page::highlights:
        {
            const auto hl = s.audience.build_highlights(s, false);
            heading = "Party highlights";
            subtitle = hl.scope_name + "  ·  " + to_string(hl.songs_performed) + " songs  ·  " +
                       to_string(hl.distinct_singers) + " singers  ·  " +
                       to_string(hl.audience_participants) + " audience";
            if (hl.songs_performed == 0 && hl.total_reactions == 0 && hl.awards.empty())
            {
                add("No highlights recorded yet — sing a song or enable audience participation!");
            }
            else
            {
                add("Audience activity   /   " + to_string(hl.total_reactions) + " reactions · " +
                    to_string(hl.total_poll_votes) + " votes · " + to_string(hl.total_predictions) +
                    " predictions");
                for (const auto &cp : hl.top_celebrated)
                {
                    add("Most celebrated   /   " + cp.title + " (" + to_string(cp.reaction_count) +
                        " reactions, " + to_string(cp.favourite_votes) + " votes)");
                }
                for (const auto &aw : hl.awards)
                {
                    add("Audience Award: " + aw.title + "   /   " +
                        (aw.subject_label.empty() ? aw.detail
                                                  : (aw.subject_label + " — " + aw.detail)));
                }
                for (const auto &sc : hl.prediction_leaders)
                {
                    add("Prediction leader   /   " + s.name(sc.voter) + " — " +
                        to_string(sc.points) + " pts (" + to_string(sc.correct) + "/" +
                        to_string(sc.total_picks) + ")");
                }
            }
            link_to("Summary", Page::summary);
            link_to("Another party", Page::create);
            add("Home", [this](int) { go(kHomeScreen); });
            break;
        }
        }
        focus = std::clamp(focus, 0, std::max(0, int(items.size()) - 1));
    }
    void save_summary()
    {
        string text = s.options.name + "\n" + subtitle + "\n";
        for (auto &a : s.awards())
            text += a + "\n";
        for (auto r : s.board())
            text += string(levels[r.level]) + " #" + to_string(r.rank) + " " + s.name(r.id) +
                    "   Best " + to_string(r.best) + "   Total " + to_string(r.total) + "\n";
        std::map<string, int> counts;
        for (auto &id : s.requests)
            ++counts[id];
        for (auto &pair : counts)
            text += "Requests " + to_string(pair.second) + "  " + title_for(pair.first) + "\n";
        for (auto &h : s.history)
        {
            text += h.title + " / " + h.artist + " / " + singers(h);
            for (auto t : h.slots)
                if (t.id && t.score >= 0)
                    text += "  " + s.name(t.id) + " " + levels[t.level] + " " + to_string(t.score) +
                            (t.pb ? " PB" : "");
            text += "\n";
        }
        notify(ctl.fs && ctl.fs->write_file_atomic(ctl.path + "." + to_string(s.session) + ".txt",
                                                   text)
                   ? "Summary saved"
                   : "Could not save summary");
    }
    void resume(bool restart)
    {
        if (restart && s.current.id)
        {
            s.current.pinned = true;
            s.queue.insert(s.queue.begin(), s.current);
        }
        s.current = {};
        ctl.recover = false;
        s.paused = true;
        server();
        open(Page::dashboard);
    }
    void back()
    {
        switch (page)
        {
        case Page::recovery:
            // Keep an interrupted song out of normal Sing until the host chooses its fate.
            if (ctl.recover)
                break;
            [[fallthrough]];
        case Page::dashboard:
        case Page::profiles:
        case Page::create:
            go(kHomeScreen);
            break;
        case Page::setup:
            go(kSongSetupScreen);
            break;
        case Page::choose:
            page = Page::dashboard;
            go(kSongBrowserScreen);
            break;
        case Page::confirm:
            open(previous);
            break;
        case Page::profile:
            open(parent);
            break;
        case Page::stats:
            open(Page::profile);
            break;
        case Page::edit:
            open(Page::queue);
            break;
        case Page::history:
            open(Page::summary);
            break;
        case Page::summary:
            if (ctl.recover)
                open(Page::recovery);
            else
                go(kHomeScreen);
            break;
        case Page::board:
            open(s.live && !ctl.recover ? Page::dashboard : Page::summary);
            break;
        default:
            open(Page::dashboard);
            break;
        }
    }

  public:
    explicit PartyScreen(Context &ctx) : c(ctx), ctl(c.party), s(ctl.state), page(ctl.page)
    {
        keys.style.theme = karaoke_theme();
        keys.style.bindings = ui::KeyboardBindings::standard();
        keys.on_text = [this](std::string_view t) { edit = editor.apply(edit, t); };
        keys.on_backspace = [this] { edit = editor.apply(edit, "\b"); };
        keys.set_bounds({360, 430, 1200, keys.preferred_height()});
    }
    const char *id() const override
    {
        return "party";
    }
    const char *title() const override
    {
        return "Party";
    }
    std::span<const ui::Hint> hints() const override
    {
        return prompts;
    }
    void enter() override
    {
        // Home can switch to this screen immediately before the first draw.
        prompts = {ui::Hint{karaoke::confirm_button(c.settings), "Choose"},
                   ui::Hint{karaoke::back_button(c.settings), "Back"}};
        open(page);
        held = false;
        build();
    }
    void update(const InputFrame &in, float dt, ui::Feedback &feedback) override
    {
        elapsed += dt;
        // Most dashboard text changes at most once a second. Rebuild before dispatching
        // input so callbacks never retain references across phone commands.
        refreshIn -= dt;
        bool idle = !in.pressed && in.nav == Direction::none && in.target < 0 && in.edits.empty();
        if (!typing && idle && page != Page::up && page != Page::results && refreshIn > 0 &&
            !ctl.dirty)
            return;
        refreshIn = .2f;
        if (typing)
        {
            keys.update(dt);
            if (!in.edits.empty())
                edit = editor.apply(edit, in.edits);
            if (in.is_pressed(Action::back))
            {
                typing = false;
                if (creating)
                    open(parent);
            }
            else if (in.desktop && in.target < 1000)
            {
                if (in.is_pressed(Action::confirm))
                    rename();
            }
            else
            {
                if (in.target >= 1000)
                    keys.set_focus((in.target - 1000) / 100, (in.target - 1000) % 100, false);
                auto ev = keys.handle(in, feedback);
                if (ev == ui::Event::activated)
                    rename();
                else if (ev == ui::Event::cancelled)
                    typing = false;
            }
            build();
            return;
        }
        if (page == Page::up || page == Page::results)
        {
            auto next = s.next(c.songs->library().get());
            if (next != waiting)
            {
                waiting = next;
                remaining = float(s.options.countdown);
            }
            if (!waiting && elapsed > 5)
                open(Page::dashboard);
            else if (waiting && !held && s.options.automatic && !s.paused &&
                     ready(*s.entry(waiting)))
            {
                if (in.focus_lost || in.nav != Direction::none)
                    held = true;
                const int before = int(std::ceil(remaining));
                if (!held)
                    remaining = std::max(0.f, remaining - dt);
                if (before > 1 && before <= 4 && int(std::ceil(remaining)) < before)
                    feedback.play(audio::Cue::tick, 1, 0, .45f);
                if (!held && !remaining && !in.pressed && !in.focus_lost)
                {
                    start(false);
                    return;
                }
            }
        }
        if (!idle)
            build();
        if (in.is_pressed(Action::back))
        {
            back();
            feedback.play(audio::Cue::back);
        }
        else if (!items.empty())
        {
            if (page == Page::queue && in.target >= 2000)
            {
                int index = in.target - 2000;
                if (index >= int(items.size()))
                    return;
                if (in.pointer.click)
                    dragFrom = items[index].entry;
                if (in.pointer.drag && dragFrom > 0)
                {
                    int first = std::clamp(focus - 6, 0, std::max(0, int(items.size()) - 8));
                    int dest = first + std::clamp(int((in.pointer.y - 227) / 92), 0, 7);
                    if (dest < int(items.size()) && items[dest].entry != dragFrom &&
                        s.entry(dragFrom))
                    {
                        if (auto *target = s.entry(items[dest].entry))
                        {
                            s.move(dragFrom, int(target - s.queue.data()));
                            focus = dest;
                            ctl.dirty = true;
                            build();
                        }
                    }
                }
                return;
            }
            if (in.target >= 0 && in.target < int(items.size()))
                focus = in.target;
            int n = int(items.size());
            if (in.nav == Direction::up || in.nav == Direction::down)
            {
                focus = (focus + n + (in.nav == Direction::up ? -1 : 1)) % n;
                feedback.play(audio::Cue::focus);
            }
            else if (in.is_pressed(Action::confirm) || in.nav == Direction::right ||
                     in.nav == Direction::left)
            {
                // Sideways navigation changes values only. It must never confirm a destructive
                // action.
                if (!in.is_pressed(Action::confirm) && !items[focus].adjustable)
                    return;
                auto fn = items[focus].action;
                if (fn)
                {
                    fn(in.nav == Direction::left ? -1 : 1);
                    ctl.dirty = true;
                    feedback.play(audio::Cue::select);
                }
            }
        }
        build();
        if (showQR && link != std::string(c.voice->phones().link) +
                                  (c.voice->phones().link[0] ? "#party" : ""))
        {
            link = c.voice->phones().link;
            if (!link.empty())
                link += "#party";
            qr = {};
            if (!link.empty())
                yt::make_qr(link, 1, &qr);
        }
    }
    void draw(const Context &, Frame &frame) const override
    {
        auto &list = frame.scene;
        auto &f = c.fonts;
        auto &p = karaoke_palette();
        auto label = [&](string text, float x, float y, float size, float w, gfx::Color ink,
                         bool big = false)
        {
            auto &font = big ? f.display : f.semibold;
            ui::text(list, font, font.font->fit(text, size, w), x, y, size, ink);
        };
        label(heading, 96, 126, 64, 1650, p.text, true);
        label(subtitle, 98, 185, 32, 1660, p.accent2);
        if (typing)
        {
            list.rounded_rect({360, 275, 1200, 106}, 32, p.panel_solid);
            label(edit + "|", 405, 345, 44, 1110, p.accent);
            ui::Canvas canvas{list, f, frame.glass_texture, 0};
            keys.draw(canvas);
            auto &rows = keys.layouts()[keys.layout()].rows;
            for (int r = 0; r < int(rows.size()); ++r)
                for (int i = 0; i < int(rows[r].size()); ++i)
                    targets.add(keys.key_rect(r, i), 1000 + 100 * r + i);
            return;
        }
        int first = std::clamp(focus - 6, 0, std::max(0, int(items.size()) - 8));
        for (int i = first; i < std::min(first + 8, int(items.size())); ++i)
        {
            auto &row = items[i];
            float y = 227 + 92.f * (i - first);
            auto r = targets.add({96, y, 973, 78}, i);
            bool lit = i == focus;
            if (page == Page::queue && row.entry)
                targets.add({950, y, 119, 78}, 2000 + i, Action::count, true);
            list.rounded_rect(r, 30, lit ? p.accent : p.panel);
            if (lit)
                ui::neon_outline(list, r, 30, p.gold,
                                 c.settings.reduced_motion ? .5f
                                                           : .55f + .13f * std::sin(elapsed * 3));
            float x = 130;
            if (auto *who = s.player(row.person))
            {
                auto ink = singer_color(who->color + 1);
                list.circle(140, y + 39, 25, p.background_top);
                game::art::icon(list, who->icon, 140, y + 39, 34, ink, p.background_top);
                x = 180;
            }
            if (!row.song.empty())
                if (auto *song = c.songs->library()->find(row.song))
                {
                    auto texture = c.load_covers ? c.thumbs.texture(cover_url(song->video_id)) : 0;
                    if (texture)
                        list.image(texture, {118, y + 11, 100, 56}, gfx::kFullUv, p.text);
                    else
                        list.rounded_rect({118, y + 11, 100, 56}, 15, p.coral);
                    x = 240;
                }
            bool handle = page == Page::queue && row.entry;
            label(row.text, x, y + 52, 32, (handle ? 937 : 1030) - x, lit ? p.on_accent : p.text);
            if (handle)
                for (int k = -1; k <= 1; ++k)
                    list.line(980, y + 39 + 10 * k, 1026, y + 39 + 10 * k, 4,
                              lit ? p.on_accent : p.accent2);
        }
        if (items.size() > 8)
            label(to_string(focus + 1) + " / " + to_string(items.size()), 100, 997, 26, 500,
                  p.text_muted);
        list.rounded_rect({1110, 228, 710, 720}, 44, p.panel);
        if (c.logo && !showQR && info.size() <= 5)
            list.image(c.logo, {1205, 654, 520, 173}, gfx::kFullUv, p.text);
        label(detail.empty() ? "GoldenNote" : detail, 1160, 320, 44, 610, p.gold, true);
        float y = 387;
        for (auto &t : info)
        {
            if (y > (showQR ? 498 : 890))
                break;
            label(t, 1160, y, 32, 605, p.text);
            y += 54;
        }
        if (showQR)
        {
            if (!cover.empty())
            {
                auto *song = c.songs->library()->find(cover);
                auto texture =
                    song && c.load_covers ? c.thumbs.texture(cover_url(song->video_id)) : 0;
                gfx::Rect tile{1150, 589, 315, 177};
                if (texture)
                    list.image(texture, tile, gfx::kFullUv, gfx::Color::rgb(0xffffff));
                else
                {
                    list.rounded_rect(tile, 25, p.coral);
                    list.circle(tile.cx(), tile.cy(), 61, p.background_top);
                    list.circle(tile.cx(), tile.cy(), 19, p.gold);
                    list.circle(tile.cx(), tile.cy(), 5, p.panel_solid);
                }
            }
            if ((page == Page::up || page == Page::results) && waiting && !held &&
                s.options.automatic && !s.paused && s.entry(waiting) && ready(*s.entry(waiting)))
            {
                list.rounded_rect({1150, 556, 315, 10}, 5, p.background_top);
                const float part =
                    std::clamp(remaining / float(std::max(1, s.options.countdown)), 0.f, 1.f);
                if (part > 0)
                    list.rounded_rect({1150, 556, 315 * part, 10}, 5,
                                      remaining <= 3 ? p.gold : p.accent2);
            }
            if (qr.valid() && !link.empty())
            {
                int size = std::max(1, (cover.empty() ? 350 : 285) / qr.width);
                float side = float(size * qr.width),
                      left = (cover.empty() ? 1465 : 1634) - side / 2;
                list.rounded_rect({left, 524, side, side}, 0, gfx::Color::rgb(0xffffff));
                for (int j = 0; j < qr.height; ++j)
                    for (int i = 0; i < qr.width; ++i)
                        if (!qr.rgba[(j * qr.width + i) * 4])
                            list.rounded_rect(
                                {left + i * size, 524.f + j * size, float(size), float(size)}, 0,
                                gfx::Color::rgb(0));
                label(link, 1150, 916, 26, 642, p.text_muted);
            }
            else
                label("Join locally or connect to Wi-Fi", 1160, 856, 32, 600, p.accent2);
        }
    }
};
} // namespace party
std::unique_ptr<Screen> make_party_screen(Context &c)
{
    return std::make_unique<party::PartyScreen>(c);
}
} // namespace hui::app
