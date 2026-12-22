// GoldenNote - Local karaoke parties and singer profiles.
// Copyright (C) 2026 GoldenNote contributors
// SPDX-License-Identifier: GPL-3.0-or-later
#include "app/party_controller.hpp"
#include "app/song_browser_model.hpp"
#include "third_party/yyjson/yyjson.h"
namespace hui::app::party
{
namespace
{
using std::to_string;
using Library = std::shared_ptr<const ::karaoke::Library>;
struct Request
{
    std::unique_ptr<yyjson_doc, decltype(&yyjson_doc_free)> doc;
    yyjson_val *root;
    explicit Request(string &data)
        : doc(yyjson_read(data.data(), data.size(), 0), yyjson_doc_free),
          root(yyjson_doc_get_root(doc.get()))
    {
    }
    string text(const char *key)
    {
        auto *v = yyjson_obj_get(root, key);
        return yyjson_is_str(v) && yyjson_get_len(v) <= 512
                   ? string(yyjson_get_str(v), yyjson_get_len(v))
                   : "";
    }
    int number(const char *key)
    {
        auto *v = yyjson_obj_get(root, key);
        return yyjson_is_uint(v) && yyjson_get_uint(v) < INT32_MAX ? int(yyjson_get_uint(v)) : 0;
    }
};
string quote(const string &value)
{
    string out = "\"";
    for (unsigned char ch : value)
    {
        if (ch == '"' || ch == '\\')
            out += '\\';
        out += ch < 32 ? ' ' : char(ch);
    }
    return out + '"';
}
void append(string &list, string item)
{
    if (list.size() > 1)
        list += ',';
    list += item;
}
string catalogue(Library lib, ::karaoke::SongQuery query, int offset, bool random,
                 ::karaoke::Favourites hearts)
{
    SongBrowserModel model(1, 20);
    model.set_library(lib, nullptr, &hearts);
    query.favourites = &hearts;
    model.apply(query);
    if (random && model.surprise())
        offset = model.grid().focus();
    string rows = "[";
    for (int i = offset; i < int(model.shown()) && i - offset < (random ? 1 : 20); ++i)
    {
        auto &t = model.song_at(i);
        append(rows, "[" + quote(t.id) + "," + quote(t.title) + "," + quote(t.artist) + "," +
                         to_string(t.duet) + "," + to_string(t.year.value_or(0)) + "," +
                         to_string(int(std::clamp(t.duration_s, 0., 86400.))) + "," +
                         quote(t.languages.empty() ? "" : t.languages.front()) + "]");
    }
    return "{\"total\":" + to_string(model.shown()) + ",\"songs\":" + rows + "]}";
}
string line(const Entry &e, const State &s, bool hide_mystery = false)
{
    string people = "[";
    for (auto slot : e.slots)
        if (slot.id)
            append(people, quote(s.name(slot.id) + (e.duet ? (slot.part ? " B" : " A") : "")));
    return "{\"id\":" + to_string(e.id) +
           ",\"title\":" + quote(hide_mystery ? string("Mystery Song") : e.title) +
           ",\"artist\":" + quote(hide_mystery ? string("???") : e.artist) +
           ",\"duration\":" + to_string(e.duration) + ",\"singers\":" + people + "]}";
}
} // namespace
void Controller::pump(Library library)
{
    if (phoneSession != state.session)
    {
        phones.clear();
        phoneSession = state.session;
    }
    if (!recover)
    {
        dirty |= games.sync(state);
        dirty |= championships.sync_departures(state);
    }
    for (int i = 0; i < 4; ++i)
    {
        auto job = channel->take();
        if (!job)
            break;
        handle(*job, library);
        job->ready.store(true);
    }
}
void Controller::handle(net::PartyCall &job, Library library)
{
    Request r(job.input);
    auto &s = state;
    auto &o = s.options;
    job.output = R"({"error":"Unsupported party request"})";
    if (!r.root || r.number("v") != 1)
        return;
    string key = r.text("token"), op = r.text("op");
    if (key.size() != 32 || key.find_first_not_of("0123456789abcdef") != string::npos)
        return;
    if (recover || !s.session || (!s.live && !phones.count(key)))
    {
        job.output = "{}";
        return;
    }
    string prefix = "{\"session\":" + to_string(s.session) + ",\"name\":" + quote(o.name) +
                    ",\"live\":" + to_string(s.live) + ",\"guests\":" + to_string(o.guests);
    if (op != "poll" && (!s.live || r.number("session") != s.session))
    {
        job.output = R"({"error":"Party changed. Refresh to join."})";
        return;
    }
    if (op == "join" && !phones.count(key))
    {
        if (phones.size() >= 128)
        {
            job.output = R"({"error":"This party is full."})";
            return;
        }
        auto id = s.create(r.text("name"), true);
        if (!id)
        {
            job.output = R"({"error":"Check your name or ask the host to enable guests."})";
            return;
        }
        auto &p = *s.player(id);
        p.color = r.number("color") % 4;
        p.icon = r.number("icon") % 6;
        p.spectator = r.number("watch") != 0;
        phones[key].player = id;
        dirty = true;
    }
    if (!phones.count(key))
    {
        job.output = prefix + "}";
        return;
    }
    auto &phone = phones[key];
    auto id = phone.player;
    auto *p = s.player(id);
    if (!p || !p->here)
    {
        job.output = R"({"error":"You have left this party."})";
        return;
    }
    phone.seen = std::time(nullptr);
    if (op == "search")
    {
        ::karaoke::SongQuery q;
        q.text = r.text("q");
        q.language = r.text("lang");
        q.duets_only = r.number("duet");
        q.decade = std::min(2100, r.number("decade"));
        q.duration = r.number("length");
        if (r.number("recent"))
            q.added_since_ns = (phone.seen - 2592000) * 1000000000LL;
        q.favourites_only = r.number("hearts");
        ::karaoke::Favourites hearts;
        auto *list = yyjson_obj_get(r.root, "saved");
        for (size_t i = 0; i < std::min<size_t>(100, yyjson_arr_size(list)); ++i)
        {
            auto *v = yyjson_arr_get(list, i);
            if (yyjson_is_str(v))
                hearts.insert(yyjson_get_str(v));
        }
        job.search = [library, q, offset = r.number("offset"), random = r.number("random"),
                      hearts = std::move(hearts)]()
        { return catalogue(library, q, offset, random, hearts); };
        return;
    }
    auto seq = r.number("seq");
    if (op != "poll" && op != "join" && seq > phone.sequence)
    {
        phone.sequence = seq;
        auto target = r.number("id");
        auto *e = s.entry(target);
        phone.message = "Request no longer available";
        if (op == "request" && !p->spectator)
        {
            if (auto *t = library->find(r.text("song")))
            {
                auto other = r.number("other");
                bool duet = r.number("duet");
                if (duet && (!other || !t->duet))
                {
                    phone.message = "Choose a duet partner";
                }
                else
                {
                    auto error = s.request(*t, id,
                                           {r.number("suggest") ? 0
                                            : other && !duet    ? other
                                                                : id,
                                            duet ? other : 0});
                    phone.message =
                        error.empty() ? o.approval ? "Awaiting approval" : "Approved" : error;
                    if (error.empty())
                    {
                        phone.request = s.serial;
                        dirty = true;
                    }
                }
            }
        }
        else if (op == "leave")
        {
            p->here = false;
            dirty = true;
            job.output = R"({"left":1})";
            return;
        }
        else if (op == "withdraw" && s.remove(target, id))
        {
            phone.message = "Withdrawn";
            phone.request = 0;
            dirty = true;
        }
        else if (op == "back" && e && e->owner == id && e->has(id))
        {
            s.move(target, 200);
            phone.message = "Moved back";
            dirty = true;
        }
        else if (op == "skip" && e && e->has(id))
        {
            for (auto &slot : e->slots)
                if (slot.id == id)
                    slot = {};
            phone.message = "Turn declined";
            dirty = true;
        }
        else if (op == "vote" && o.voting && e && !e->pending && e->vote(id))
        {
            dirty = true;
            phone.message = "Vote counted";
        }
        else if (op == "cheer" && o.voting && !s.history.empty() && s.history.back().id == target &&
                 s.history.back().vote(id, true))
        {
            dirty = true;
            phone.message = "Applause sent";
        }
        else if (op == "react")
        {
            audience::ReactionKind rk = audience::ReactionKind::applause;
            if (!audience::parse_reaction_kind(r.text("kind"), rk))
            {
                phone.message = "Unknown reaction";
            }
            else
            {
                int aud_n = 0;
                for (const auto &pl : s.people)
                    if (pl.here)
                        ++aud_n;
                const string err = s.audience.submit_reaction(id, rk, std::max(1, aud_n));
                if (err.empty())
                    phone.message = string(audience::reaction_def(rk).label) + " sent";
                else
                    phone.message = err;
            }
        }
        else if (op == "poll_vote")
        {
            const string err = s.audience.submit_vote(id, r.number("poll"), r.number("option"), &s);
            if (err.empty())
            {
                dirty = true;
                phone.message = "Vote recorded";
            }
            else
            {
                phone.message = err;
            }
        }
        else if (op == "predict")
        {
            const string err =
                s.audience.submit_prediction(id, r.number("pred"), r.number("option"));
            if (err.empty())
            {
                dirty = true;
                phone.message = "Prediction saved";
            }
            else
            {
                phone.message = err;
            }
        }
        else if (op == "set_role")
        {
            const bool want_watch = r.number("watch") != 0;
            const bool in_current = s.current.id != 0 && s.current.has(id);
            const bool in_game = s.game.active() && s.game.member(id) && s.game.member(id)->in();
            const bool in_champ = s.championship.active() && s.championship.member(id) &&
                                  !s.championship.member(id)->away;
            if (want_watch && (in_current || in_game || in_champ))
            {
                phone.message = "Finish your current turn before switching to spectator.";
            }
            else if (p->spectator != want_watch)
            {
                p->spectator = want_watch;
                dirty = true;
                phone.message =
                    want_watch ? "Switched to spectator mode" : "Switched to singer mode";
            }
            else
            {
                phone.message = want_watch ? "Spectator mode active" : "Singer mode active";
            }
        }
    }
    string people = "[", queue = "[", board = "[";
    for (auto &a : s.people)
        if (a.here && !a.spectator)
            append(people, "[" + to_string(a.id) + "," + quote(a.name) + "]");
    if (o.board)
        for (auto row : s.board())
        {
            auto &a = *s.player(row.id);
            append(board, "[" + to_string(row.rank) + "," + quote(a.name) + "," +
                              quote(levels[row.level]) + "," + to_string(row.best) + "," +
                              to_string(row.average()) + "," + to_string(row.total) + "," +
                              to_string(row.count) + "," + to_string(row.pbs) + "," +
                              to_string(a.color) + "," + quote(icons[a.icon]) + "]");
        }
    auto next = s.next(library.get());
    int wait = s.current.id ? std::max(0, s.current.duration - position) : 0;
    auto add_entry = [&](auto &item)
    {
        auto text = line(item, s);
        text.pop_back();
        append(queue, text + ",\"mine\":" + to_string(item.owner == id) + ",\"sing\":" +
                          to_string(item.has(id)) + ",\"pending\":" + to_string(item.pending) +
                          ",\"wait\":" + to_string(wait) +
                          ",\"votes\":" + to_string(item.votes.size()) + ",\"available\":" +
                          to_string(s.available(item) && library->find(item.song)) + "}");
        if (!item.pending)
            wait += item.duration + o.countdown;
    };
    if (next)
        add_entry(*s.entry(next));
    for (auto &item : s.queue)
        if (item.id != next && (!item.pending || item.owner == id))
            add_entry(item);
    string message = phone.message;
    if (auto *requested = s.entry(phone.request);
        requested && !requested->pending && message == "Awaiting approval")
        message = "Approved";
    if (phone.request && !s.entry(phone.request) && s.current.id != phone.request &&
        std::none_of(s.history.begin(), s.history.end(),
                     [&](auto &h) { return h.id == phone.request; }))
        message = "Request removed or rejected";
    const bool hide_now_mystery =
        s.modifiers.has(mods::ModifierId::mystery) && !games.mystery_revealed;
    job.output =
        prefix + ",\"me\":" + to_string(id) + ",\"user\":" + quote(p->name) +
        ",\"seq\":" + to_string(phone.sequence) + ",\"message\":" + quote(message) +
        ",\"watch\":" + to_string(p->spectator) + ",\"people\":" + people + "],\"queue\":" + queue +
        "],\"board\":" + board + "],\"ranking\":" + quote(ranks[o.ranking]) +
        ",\"voting\":" + to_string(o.voting) + ",\"next\":" + to_string(next) +
        ",\"now\":" + line(s.current, s, hide_now_mystery) + ",\"pos\":" + to_string(position) +
        ",\"last\":" + line(s.history.empty() ? Entry{} : s.history.back(), s);
    if (auto game = games.phone(s, id, unsigned(r.number("rev"))); !game.empty())
        job.output += ",\"game\":" + game;
    if (auto ch = championships.phone_json(s, id); !ch.empty())
        job.output += ",\"championship\":" + ch;
    if (s.audience.settings.enabled || s.audience.has_persisted_data())
        job.output += ",\"audience\":" + s.audience.phone_json(s, id, hide_now_mystery);
    job.output += "}";
}
} // namespace hui::app::party
