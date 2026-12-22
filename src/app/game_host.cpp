// GoldenNote - Party games: what the host device does for a competition.
// Copyright (C) 2026 GoldenNote contributors
// SPDX-License-Identifier: GPL-3.0-or-later
#include "app/game_host.hpp"
#include "app/party.hpp"
#include <algorithm>
#include <cmath>
#include <ctime>
#include <set>
namespace hui::app::game
{
namespace k = ::karaoke;
using std::to_string;

Page page_for(const Session &game)
{
    switch (game.stage)
    {
    case Stage::song:
        return Page::song;
    case Stage::intro:
    case Stage::loading:
    case Stage::playing:
    case Stage::paused:
        return Page::intro;
    case Stage::interrupted:
        return Page::interrupted;
    case Stage::results:
        return Page::results;
    case Stage::finished:
        return Page::finished;
    case Stage::setup:
    case Stage::cancelled:
        break;
    }
    return Page::hub;
}

int Draft::team_of(Id id) const
{
    for (std::size_t i = 0; i < ids.size(); ++i)
        if (ids[i] == id && i < team.size())
            return team[i];
    return -1;
}
void Draft::toggle(Id id)
{
    team.resize(ids.size());
    for (std::size_t i = 0; i < ids.size(); ++i)
        if (ids[i] == id)
        {
            ids.erase(ids.begin() + long(i));
            team.erase(team.begin() + long(i));
            return;
        }
    if (ids.size() >= std::size_t(kMostSingers))
        return;
    const auto second = std::count(team.begin(), team.end(), 1);
    ids.push_back(id);
    team.push_back(second * 2 < long(team.size()));
}
void Draft::move(Id id)
{
    for (std::size_t i = 0; i < ids.size() && i < team.size(); ++i)
        if (ids[i] == id)
            team[i] = 1 - team[i];
}

bool Host::sync(party::State &s)
{
    bool changed = false;
    if (!s.live || !s.game.active() || s.game.mode == Mode::duel)
        // A duel without one of the two is decided by the host, not by a phone that went home.
        return false;
    for (auto &m : s.game.members)
    {
        auto *p = s.player(m.id);
        const bool here = p && p->here && !p->spectator;
        if (here == !m.away)
            continue;
        changed = true;
        if (here)
            s.game.rejoin(m.id);
        else
        {
            s.game.withdraw(m.id);
            break; // the round may have been drawn up anew
        }
    }
    if (changed)
        award(s);
    return changed;
}
void Host::suggest(party::State &s)
{
    const auto fits = [&](Id id)
    {
        auto *p = s.player(id);
        return p && p->here && !p->spectator;
    };
    for (std::size_t i = draft.ids.size(); i-- > 0;)
        if (!fits(draft.ids[i]))
            draft.toggle(draft.ids[i]);
    auto &d = definition(draft.mode);
    if (draft.ids.empty())
        for (auto &p : s.people)
            if (fits(p.id) && int(draft.ids.size()) < d.most)
                draft.toggle(p.id);
    while (int(draft.ids.size()) > d.most)
        draft.toggle(draft.ids.back());
    // Fewer than two on a side can't play; start from even teams.
    draft.team.resize(draft.ids.size());
    const auto second = std::count(draft.team.begin(), draft.team.end(), 1);
    if (second < 2 || long(draft.team.size()) - second < 2)
        draft.team = split_teams(draft.ids, {});
}
void Host::balance(party::State &s)
{
    // What somebody usually scores: the mean of their bests here, and of tonight's games.
    vector<int> skill;
    for (Id id : draft.ids)
    {
        long sum = 0, n = 0;
        if (auto *p = s.player(id))
            for (auto &b : p->best)
            {
                sum += b.score;
                ++n;
            }
        if (auto *m = s.game.member(id); m && m->turns)
        {
            sum += m->sum;
            n += m->turns;
        }
        skill.push_back(n ? int(sum / n) : 5000);
    }
    draft.team = split_teams(draft.ids, skill);
}
void Host::shuffle(party::State &s, std::uint64_t seed)
{
    (void)s;
    Session dice;
    dice.seed = seed;
    vector<Id> order = draft.ids;
    dice.shuffle(order);
    const auto team = split_teams(order, {});
    for (std::size_t i = 0; i < draft.ids.size(); ++i)
        for (std::size_t j = 0; j < order.size(); ++j)
            if (order[j] == draft.ids[i])
                draft.team[i] = team[j];
}
void Host::apply_coop_preset(party::State &s, const coop::Preset &preset)
{
    draft.mode = preset.mode;
    auto &r = draft.rule();
    r.format = preset.format;
    r.level = preset.level;
    r.songs = preset.songs;
    if (preset.mode == Mode::save_show)
    {
        r.lives = preset.extra;
        r.progressive = (preset.format == 2) ? 1 : 0;
    }
    else if (preset.mode == Mode::relay)
    {
        r.lives = preset.extra;
    }
    s.modifiers.clear();
    if (preset.modifier_mask != 0)
    {
        for (int i = 0; i < mods::kModifierCount; ++i)
            if (preset.modifier_mask & (1u << i))
                s.modifiers.set(mods::ModifierId(i), true);
    }
}

bool Host::begin(party::State &s, int mics, std::uint64_t seed)
{
    if (!s.live || s.game.active() ||
        !Session::trouble_with(draft.mode, draft.ids, draft.team, mics).empty() ||
        std::any_of(draft.ids.begin(), draft.ids.end(), [&](Id id) { return !s.player(id); }))
        return false;
    // Songs of the game before are not sung again at once.
    auto sung = std::move(s.game.sung);
    s.game = {};
    s.game.teams = draft.teams;
    if (!s.game.begin(draft.mode, draft.rule(), draft.ids, draft.team, seed))
        return false;
    s.game.sung = std::move(sung);
    for (std::size_t i = 0; i < 2; ++i)
        if (!s.game.teams[i].name.empty())
            draft.teams[i].name = s.game.teams[i].name;
    referee.reset();
    mod_session.reset();
    coop_session.reset();
    s.coop = {};
    s.coop_act_agg.reset();
    if (is_cooperative(draft.mode))
    {
        s.coop.active = true;
        s.coop.mode = draft.mode;
        s.coop.songs_target = coop::cooperative_song_count(draft.mode, draft.rule());
        s.coop.crowd_energy_pm = coop::initial_crowd_energy_pct(draft.rule().level) * 10;
        s.coop.peak_energy_pm = s.coop.crowd_energy_pm;
        s.coop.low_energy_pm = s.coop.crowd_energy_pm;
        s.coop.avg_energy_pm = s.coop.crowd_energy_pm;
        s.coop.encores_left = draft.rule().lives;
    }
    mystery_revealed = true;
    reset_search();
    return true;
}

string Host::choose(party::State &s, const k::Library &library, const string &id, const Read &read)
{
    auto *info = library.find(id);
    string bytes;
    if (!info || !read(id, bytes))
        return "This song is no longer there";
    const auto chart = k::parse_chart(bytes);
    const auto fit = suits(chart, s.game);
    if (!fit.problem.empty())
        return fit.problem;
    if (!s.game.choose_song(id, info->title, info->artist, chart.is_duet(), fit.fits))
        return "This round already has its song";
    const auto *r = s.game.round();
    mystery_revealed =
        !(s.modifiers.has(mods::ModifierId::mystery) || (r && r->kind == Challenge::mystery));
    // A3: Open prediction for eligible standalone duels and team contests before the first song
    // starts (championship manages its own scoped predictions in champ::Host).
    if (r && !s.championship.active() && s.audience.settings.enabled &&
        s.audience.settings.predictions && !s.audience.active_prediction.active())
    {
        if (s.game.mode == game::Mode::battle)
        {
            vector<audience::PredictionOption> popts;
            for (int side = 0; side < 2; ++side)
            {
                string label = side == 0 ? "Team Gold" : "Team Blue";
                int count = 0;
                for (const auto &m : s.game.members)
                    if (m.team == side && m.in())
                        ++count;
                if (count > 0)
                    popts.push_back({side + 1, label, 0, side, 0});
            }
            if (popts.size() == 2)
                s.audience.open_scoped_prediction(2, r->id, std::uint64_t(s.session),
                                                  "Who wins this Battle of the Bands?",
                                                  std::move(popts));
        }
        else if (s.game.mode == game::Mode::duel && r->cast.size() >= 2)
        {
            vector<audience::PredictionOption> popts;
            Id a = r->cast[0].id;
            Id b = r->cast[1].id;
            if (a > 0 && b > 0 && a != b)
            {
                popts.push_back({1, s.name(a), a, -1, 0});
                popts.push_back({2, s.name(b), b, -1, 0});
                s.audience.open_scoped_prediction(
                    2, r->id, std::uint64_t(s.session),
                    "Who wins: " + s.name(a) + " vs " + s.name(b) + "?", std::move(popts));
            }
        }
    }
    reset_search();
    return {};
}
bool Host::host_picks(const Session &game)
{
    auto *r = game.round();
    if (!r || r->kind == Challenge::mystery)
        return false;
    return r->kind == Challenge::captain || game.rules.source == 0;
}
Host::Found Host::search(party::State &s, const k::Library &library, const k::Favourites &hearts,
                         const Read &read)
{
    auto *r = s.game.round();
    if (s.game.stage != Stage::song || !r)
        return Found::none;
    auto &rules = s.game.rules;
    if (pool_of_ != &library || pool_round_ != r->id || tries_ == 0)
    {
        pool_of_ = &library;
        pool_round_ = r->id;
        tries_ = 0;
        pool_.clear();
        k::SongQuery q;
        q.language = rules.language;
        q.duration = rules.length;
        q.favourites = &hearts;
        q.favourites_only = rules.source == 2 && !hearts.empty();
        const bool mystery = r->kind == Challenge::mystery;
        if (rules.source == 3 && !mystery)
            for (auto &e : s.queue)
            {
                auto *song = library.find(e.song);
                if (!e.pending && song)
                    pool_.push_back(std::size_t(song - library.songs().data()));
            }
        if (pool_.empty())
        {
            // A duet battle is at its best with two parts.
            q.duets_only = r->kind == Challenge::duet;
            pool_ = library.query(q);
            if (pool_.empty() && q.duets_only)
            {
                q.duets_only = false;
                pool_ = library.query(q);
            }
        }
        const std::set<string> used(s.game.sung.begin(), s.game.sung.end());
        again_.clear();
        for (auto i : pool_)
            if (auto &id = library.songs()[i].id; used.count(id) && id != s.game.sung.back())
                again_.push_back(i);
        if (pool_.size() > 1)
            std::erase_if(pool_, [&](auto i) { return used.count(library.songs()[i].id) != 0; });
        // Songs without enough notes or seconds need no closer look.
        const double need = r->relay ? 5. * s.game.least_turns() : 0;
        for (auto *list : {&pool_, &again_})
            std::erase_if(*list,
                          [&](auto i) {
                              return library.songs()[i].note_count < 4 ||
                                     library.songs()[i].duration_s < need;
                          });
    }
    // A5: Prefer accepted audience song choice before random/library search for non-Mystery
    // standalone party games (commits only if choose() succeeds).
    if (!s.championship.active() && r->kind != Challenge::mystery &&
        !s.modifiers.has(mods::ModifierId::mystery) && s.audience.settings.enabled &&
        s.audience.settings.song_choice && !s.audience.pending_song_id.empty())
    {
        string picked_id, reason;
        if (s.audience.reserve_pending_song(library, picked_id, reason))
        {
            if (choose(s, library, picked_id, read).empty())
            {
                s.audience.commit_pending_song(picked_id);
                return Found::found;
            }
            s.audience.release_pending_song();
        }
    }
    const bool in_order = rules.source == 3 && r->kind != Challenge::mystery;
    for (int n = 0; n < 2 && tries_ < 60; ++n)
    {
        // Nothing new fits: what was sung longer ago may come back.
        if (pool_.empty())
            pool_.swap(again_);
        if (pool_.empty())
            break;
        ++tries_;
        const std::size_t at = in_order ? 0 : s.game.random(std::uint32_t(pool_.size()));
        const string id = library.songs()[pool_[at]].id;
        pool_.erase(pool_.begin() + long(at));
        if (choose(s, library, id, read).empty())
            return Found::found;
    }
    if ((pool_.empty() && again_.empty()) || tries_ >= 60)
    {
        reset_search();
        return Found::none;
    }
    return Found::looking;
}

bool Host::perform(party::State &s)
{
    auto *r = s.game.round();
    if (s.paused || s.current.id || !r || !r->act() || !s.game.go(Stage::loading))
        return false;
    // A6: Apply accepted audience challenge once at start of an eligible standalone party game
    // round (commit only after transitioning to Stage::loading; championship handles its own).
    if (!s.championship.active() && r->act_index() == 0 && s.audience.settings.enabled &&
        s.audience.settings.challenges && s.audience.pending_challenge_poll_id > 0 &&
        s.audience.applied_challenge_mask == 0)
    {
        std::uint32_t cmask = 0;
        string clabel, creason;
        if (s.audience.reserve_pending_challenge(s.game.mode, 0, cmask, clabel, creason))
        {
            std::uint32_t applied = 0;
            for (int i = 0; i < mods::kModifierCount; ++i)
                if ((cmask & (1u << i)) && !s.modifiers.has(mods::ModifierId(i)) &&
                    mods::can_enable(s.modifiers, mods::ModifierId(i), s.game.mode, 0).ok)
                {
                    s.modifiers.set(mods::ModifierId(i), true);
                    applied |= (1u << i);
                }
            s.audience.commit_pending_challenge(applied);
        }
    }
    // Lock any open prediction BEFORE the first performance starts (including sequential matches).
    s.audience.lock_prediction();
    // A8: Use monotonic party-wide perf UID scoped to (owner_kind=2, round.id) so sequential acts
    // share one performance while distinct games never collide.
    s.audience.begin_scoped_performance(2, r->id);
    referee.reset();
    return true;
}
string Host::referee_for(party::State &s, const k::Chart &chart)
{
    auto made = std::make_unique<Referee>(s.game, chart);
    if (!made->problem().empty())
        return made->problem();
    referee = std::move(made);
    if (s.modifiers.any())
    {
        std::vector<mods::ParticipantSpec> participants;
        participants.reserve(referee->cast().size());
        for (const auto &c : referee->cast())
            participants.push_back(
                {c.id, std::size_t(std::clamp(c.slot, 0, 3)), std::size_t(std::max(0, c.track))});
        std::vector<double> handovers;
        for (const auto &sec : referee->sections())
            handovers.push_back(sec.from);
        std::vector<int> note_owners;
        std::vector<double> note_open_times;
        if (referee->relay() && !participants.empty())
        {
            const std::size_t lead = participants.front().track;
            const auto *r = s.game.round();
            const auto prepared = k::prepare_song(chart, lead, k::Difficulty(r ? r->level : 1));
            note_owners.assign(prepared.notes.size(), -1);
            note_open_times.assign(prepared.notes.size(), 0.0);
            const auto &secs = referee->sections();
            for (std::size_t ni = 0; ni < prepared.notes.size(); ++ni)
            {
                note_owners[ni] = referee->owner(ni);
                for (const auto &sec : secs)
                {
                    if (prepared.notes[ni].phrase >= sec.first &&
                        prepared.notes[ni].phrase < sec.last)
                    {
                        note_open_times[ni] = sec.open;
                        break;
                    }
                }
            }
        }
        const auto *r = s.game.round();
        const std::string song_id = r ? r->song : "";
        const std::uint64_t seed = mods::derive_seed(s.modifiers, song_id, s.game.seed);
        mod_session = std::make_unique<mods::ModifierSession>();
        mod_session->prepare_participants(s.modifiers, chart, participants, seed, handovers,
                                          note_owners, note_open_times);
    }
    else
    {
        mod_session.reset();
    }
    if (is_cooperative(s.game.mode))
    {
        coop_session = std::make_unique<coop::RuntimeSession>();
        coop_session->prepare(s.game, *referee, chart, s.coop, s.modifiers);
    }
    else
    {
        coop_session.reset();
    }
    return {};
}
Parts Host::parts(const Session &game) const
{
    Parts out{};
    if (referee && game.round())
        for (auto &c : referee->cast())
            out[std::size_t(c.slot)] = {true, std::size_t(c.track),
                                        k::Difficulty(game.round()->level)};
    return out;
}

namespace
{
Referee::Scorers scorers(const SingSession &song)
{
    Referee::Scorers out{};
    for (std::size_t i = 0; i < out.size(); ++i)
        if (song.singers[i].scorer)
            out[i] = &*song.singers[i].scorer;
    return out;
}
// Without frames for this long a microphone is taken to be silent. Until then its notes wait,
// because it may just have gone away.
constexpr double kPatience = 3;
} // namespace

void Host::judge(const SingSession &song, const std::array<VoiceBatch, kMaxSingers> &voices)
{
    if (!referee)
        return;
    position = song.position;
    std::array<double, 4> heard{};
    std::array<bool, 4> live{};
    for (std::size_t i = 0; i < 4; ++i)
    {
        auto &one = song.singers[i];
        heard[i] = std::max(one.framed, one.advanced - kPatience);
        // Muting is the singer's own doing and counts as silence. A microphone that is gone
        // is nobody's fault.
        live[i] = voices[i].state != audio::VoiceState::none;
    }
    if (song.finished)
        referee->finish(scorers(song));
    else
        referee->update(scorers(song), heard, live, song.position);
    if (mod_session)
    {
        auto sc = scorers(song);
        for (std::size_t i = 0; i < mods::kMaxPlayers; ++i)
            mod_session->set_slot_protected(i, !live[i]);
        if (song.finished)
            mod_session->finish(sc);
        else
            mod_session->update(sc, song.position, heard, 1.0f / 60.0f);
    }
    if (coop_session)
    {
        auto sc = scorers(song);
        if (song.finished)
            coop_session->finish(sc, mod_session.get());
        else
            coop_session->update(sc, heard, live, song.position, 1.0f / 60.0f, mod_session.get());
    }
}

vector<Performance> Host::complete(party::State &s, const SingSession &song,
                                   const std::array<VoiceBatch, kMaxSingers> &voices, int seconds)
{
    vector<Performance> records;
    if (!referee)
        return records;
    judge(song, voices);
    std::array<bool, 4> heard{};
    for (std::size_t i = 0; i < 4; ++i)
        heard[i] = song.singers[i].heard;
    auto results = referee->results(scorers(song), heard);
    const auto curve = referee->curve();
    const int leads = referee->leads();
    const Id act = referee->act();
    auto *r = s.game.round();
    const string id = r ? r->song : "";
    const int level = r ? r->level : 1;
    const bool mods_active = s.modifiers.any();
    if (mod_session && mods_active)
    {
        mod_session->finish(scorers(song));
        const bool scoring_mod = s.modifiers.has(mods::ModifierId::combo_rush) ||
                                 s.modifiers.has(mods::ModifierId::perfect) ||
                                 s.modifiers.has(mods::ModifierId::golden_fever) ||
                                 s.modifiers.has(mods::ModifierId::chaos);
        const bool sd_mod = s.modifiers.has(mods::ModifierId::sudden_death);
        if (scoring_mod)
        {
            for (std::size_t i = 0; i < results.size() && i < mod_session->participant_count(); ++i)
            {
                const auto &mp = mod_session->player(i);
                if (!mp.active || !results[i].valid || mp.max_challenge_points <= 0)
                    continue;
                const int chal_pts = std::clamp(mp.challenge_accuracy(), 0, 10000);
                results[i].tally.got = std::int64_t(
                    std::llround(double(results[i].tally.out) * double(chal_pts) / 10000.0));
                results[i].points = results[i].tally.points();
            }
        }
        if (sd_mod)
        {
            bool any_alive = false;
            bool any_out = false;
            int min_alive_pts = 10000;
            for (std::size_t i = 0; i < results.size() && i < mod_session->participant_count(); ++i)
            {
                const auto &mp = mod_session->player(i);
                if (!mp.active || !results[i].valid)
                    continue;
                if (mp.eliminated)
                    any_out = true;
                else
                {
                    any_alive = true;
                    min_alive_pts = std::min(min_alive_pts, results[i].points);
                }
            }
            if (any_alive && any_out)
            {
                // Survivors always outrank Sudden Death eliminated participants.
                const int floor_alive = std::max(min_alive_pts, 100);
                const int cap_out = std::max(0, floor_alive - 100);
                for (std::size_t i = 0; i < results.size() && i < mod_session->participant_count();
                     ++i)
                {
                    const auto &mp = mod_session->player(i);
                    if (!mp.active || !results[i].valid)
                        continue;
                    int target_pts = results[i].points;
                    if (!mp.eliminated)
                        target_pts = std::max(target_pts, floor_alive);
                    else
                        target_pts = std::min(target_pts, cap_out);
                    results[i].tally.got = std::int64_t(
                        std::llround(double(results[i].tally.out) * double(target_pts) / 10000.0));
                    results[i].points = results[i].tally.points();
                }
            }
        }
    }
    if (coop_session && is_cooperative(s.game.mode))
    {
        coop_session->finish(scorers(song), mod_session.get());
        auto act_state = coop_session->export_state();
        const auto *cur_round = s.game.round();
        const bool multi_act = cur_round && cur_round->acts.size() > 1;
        if (multi_act)
        {
            if (cur_round->act_index() == 0)
                s.coop_act_agg.reset();
            s.coop_act_agg.add_heat(act, act_state, s.game.mode);
            s.coop = s.coop_act_agg.finalize();
        }
        else
        {
            s.coop_act_agg.reset();
            s.coop = std::move(act_state);
        }
        coop::CoopRecord crec;
        crec.mode = s.game.mode;
        crec.song_id = id;
        crec.level = s.game.rules.level;
        crec.team_score = s.game.mode == Mode::save_show ? s.coop.crowd_energy_pm * 10
                          : s.game.mode == Mode::harmony ? s.coop.harmony_score
                                                         : s.coop.relay_score;
        crec.rating = s.coop.rating;
        crec.participant_count = int(results.size());
        crec.modifier_mask = s.modifiers.enabled_mask;
        crec.when = std::time(nullptr);
        s.coop_records.push_back(std::move(crec));
        if (s.coop_records.size() > std::size_t(coop::kMaxCoopRecords))
            s.coop_records.erase(s.coop_records.begin());
    }
    referee.reset();
    coop_session.reset();
    mystery_revealed = true;
    if (!s.game.finish_act(act, results, curve, leads))
        return records;
    if (is_cooperative(s.game.mode) && s.coop.show_failed)
        s.game.shared = true;
    if (mod_session && mods_active)
    {
        for (std::size_t i = 0; i < results.size() && i < mod_session->participant_count(); ++i)
        {
            const auto &c = results[i];
            const auto &mp = mod_session->player(i);
            if (!mp.active)
                continue;
            mods::ChallengeRecord rec;
            rec.player_id = c.id;
            rec.song_id = id;
            rec.config_hash = s.modifiers.config_hash();
            rec.enabled_mask = s.modifiers.enabled_mask;
            rec.difficulty = level;
            rec.scoring_version = mods::kModifierScoringVersion;
            rec.challenge_score = int(std::min<std::int64_t>(mp.challenge_points, 1000000000LL));
            rec.standard_accuracy = mp.standard_accuracy();
            rec.best_combo = mp.best_combo;
            rec.perfect_notes = mp.perfect_notes;
            rec.survived = !mp.eliminated;
            rec.when = std::time(nullptr);
            s.challenge_records.push_back(std::move(rec));
            if (s.challenge_records.size() > mods::kMaxChallengeRecords)
                s.challenge_records.erase(s.challenge_records.begin());
        }
    }
    // Protect standard personal bests: only unmodified non-cooperative performances count.
    if (!mods_active && !is_cooperative(s.game.mode))
    {
        for (auto &c : results)
            if (c.standard >= 0 && s.game.stage != Stage::interrupted)
                if (auto *p = s.player(c.id))
                {
                    p->record({id, level, c.track, c.standard}, seconds);
                    records.push_back({c.id, c.slot, c.track, level, c.standard});
                }
    }
    if (s.game.stage == Stage::results && s.game.rules.source == 3)
        for (auto &e : s.queue)
            if (e.song == id && !e.pending)
            {
                s.remove(e.id);
                break;
            }
    if (const auto *settled_r = s.game.round(); settled_r && settled_r->settled)
    {
        vector<Id> cast_ids;
        for (const auto &c : settled_r->cast)
            cast_ids.push_back(c.id);
        s.audience.record_completed_scoped_performance(2, settled_r->id, settled_r->song,
                                                       settled_r->title, settled_r->artist,
                                                       settled_r->duet, cast_ids);
        // Settle standalone game prediction using scoped owner identity (championship settles its
        // own match/contest predictions in champ::Host::ingest_game_result).
        if (!s.championship.active() && s.audience.active_prediction.active() &&
            s.audience.active_prediction_owner_kind == 2 &&
            s.audience.active_prediction_owner_id == settled_r->id)
        {
            if (settled_r->off || settled_r->draw || settled_r->winner == 0)
            {
                s.audience.settle_scoped_prediction(
                    2, settled_r->id, std::uint64_t(s.session), {}, true,
                    settled_r->draw ? "Draw — prediction voided." : "Round cancelled.");
            }
            else
            {
                vector<int> win_opts;
                for (const auto &po : s.audience.active_prediction.options)
                {
                    if ((settled_r->kind == Challenge::solo || settled_r->kind == Challenge::duet ||
                         settled_r->kind == Challenge::relay ||
                         settled_r->kind == Challenge::finale ||
                         settled_r->kind == Challenge::captain || s.game.mode == Mode::battle) &&
                        po.team >= 0 && po.team + 1 == settled_r->winner)
                        win_opts.push_back(po.id);
                    else if (po.subject_id == settled_r->winner)
                        win_opts.push_back(po.id);
                }
                s.audience.settle_scoped_prediction(2, settled_r->id, std::uint64_t(s.session),
                                                    win_opts, win_opts.empty());
            }
        }
        // A6: Clear only the audience-applied modifier bits after standalone round completion.
        if (!s.championship.active() && s.audience.applied_challenge_mask != 0)
        {
            for (int i = 0; i < mods::kModifierCount; ++i)
                if (s.audience.applied_challenge_mask & (1u << i))
                    s.modifiers.set(mods::ModifierId(i), false);
            s.audience.applied_challenge_mask = 0;
        }
        s.audience.mark_auto_poll_opportunity();
    }
    return records;
}
void Host::stop(party::State &s, const string &why)
{
    if (mod_session)
        mod_session->handle_event(mods::LifecycleEvent::playback_failed);
    referee.reset();
    coop_session.reset();
    mystery_revealed = true;
    s.game.interrupt(why);
}

void Host::award(party::State &s)
{
    auto &g = s.game;
    if (g.stage != Stage::finished || g.awarded || !g.counted)
        return;
    g.awarded = true;
    Trophy t;
    t.mode = g.mode;
    t.when = std::time(nullptr);
    t.rounds = g.counted;
    const auto won = g.winners();
    if (g.mode == Mode::battle)
    {
        for (auto &m : g.members)
            if (std::find(won.begin(), won.end(), m.team + 1) != won.end())
                t.winners.push_back(m.id);
        t.note = won.size() == 1 ? g.teams[std::size_t(won.front() - 1)].name : "Shared";
    }
    else
        t.winners = won;
    t.game = g.seed;
    // King of the Stage can go on after its end: the later result replaces the earlier one.
    if (!s.trophies.empty() && s.trophies.back().game == g.seed && s.trophies.back().mode == g.mode)
        s.trophies.pop_back();
    s.trophies.push_back(std::move(t));
    if (s.trophies.size() > 200)
        s.trophies.erase(s.trophies.begin());
}

namespace
{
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
} // namespace

string Host::phone(const party::State &s, Id me, unsigned known) const
{
    auto &g = s.game;
    if (!g.exists() || g.stage == Stage::cancelled)
        return {};
    auto &d = g.def();
    auto *r = g.round();
    auto *mine = g.member(me);
    const bool on = referee && (g.stage == Stage::playing || g.stage == Stage::paused);
    const auto person = [&](Id id) -> const party::Player *
    {
        for (auto &p : s.people)
            if (p.id == id)
                return &p;
        return nullptr;
    };
    // Who sings now and who comes next.
    vector<Id> now, next;
    string role = "watch", text = "Watching";
    int mic = 0, eta = -1;
    if (r && !r->settled)
    {
        const int act = r->act_index();
        if (on && referee->relay())
        {
            const int at = referee->section_at(position);
            auto &parts = referee->sections();
            if (at >= 0)
                now.push_back(referee->cast()[std::size_t(parts[std::size_t(at)].cast)].id);
            if (auto change = referee->handover(position))
            {
                next.push_back(referee->cast()[std::size_t(change->cast)].id);
                eta = int(std::ceil(change->in));
                if (now.front() == next.front())
                    now.clear();
            }
            else if (g.rules.style != 2 && at + 1 < int(parts.size()))
                next.push_back(referee->cast()[std::size_t(parts[std::size_t(at) + 1].cast)].id);
        }
        else
            for (auto &c : r->cast)
                if (!c.done && (act < 0 || c.act == act))
                    (on ? now : next).push_back(c.id);
        for (auto &c : r->cast)
            if (c.id == me && !c.done)
                mic = c.slot + 1;
    }
    const auto has = [&](const vector<Id> &list)
    { return std::find(list.begin(), list.end(), me) != list.end(); };
    if (g.stage == Stage::finished)
    {
        const auto won = g.winners();
        const int key = g.mode == Mode::battle && mine ? mine->team + 1 : me;
        role = mine && std::find(won.begin(), won.end(), key) != won.end() ? "won" : "watch";
        text = role == "won" ? (won.size() > 1 ? "You share the win!" : "You won!")
                             : "That's the end. Thank you for singing!";
    }
    else if (g.stage == Stage::results)
    {
        role = "wait";
        text = "See the results on the TV";
        if (mine && r && std::find(r->left.begin(), r->left.end(), me) != r->left.end())
        {
            role = "out";
            text = "Great performance! You reached round " + to_string(mine->out);
        }
        else if (mine && mine->in() && g.mode == Mode::last)
            text = g.in() == 2 ? "Through to the final!" : "Still in the running!";
        else if (r && r->winner == me && g.mode != Mode::battle)
            text = "You won this round!";
    }
    else if (has(now))
    {
        role = "sing";
        text = "You're singing now";
    }
    else if (has(next))
    {
        role = "next";
        text = eta >= 0 ? "Your turn is coming" : "You're up next. Get ready!";
    }
    else if (mine && mine->out)
    {
        role = "out";
        text = "Watching from round " + to_string(mine->out) + ". Cheer for the others!";
    }
    else if (mine && mine->in())
    {
        role = "wait";
        auto it = std::find(g.queue.begin(), g.queue.end(), me);
        text = it == g.queue.end() ? "Waiting for your turn"
                                   : "Challenger #" + to_string(it - g.queue.begin() + 1);
    }
    const auto names = [&](const vector<Id> &list)
    {
        string out = "[";
        for (Id id : list)
            out += (out.size() > 1 ? "," : "") + quote(s.name(id));
        return out + "]";
    };
    string body = "\"mode\":" + quote(d.title) + ",\"id\":" + quote(d.id) +
                  ",\"rules\":" + quote(rule_line(g.mode, g.rules)) + ",\"how\":" + quote(d.win) +
                  ",\"stage\":" + quote(stage_name(g.stage)) + ",\"role\":" + quote(role) +
                  ",\"text\":" + quote(text) + ",\"mic\":" + to_string(mic) +
                  ",\"now\":" + names(now) + ",\"next\":" + names(next);
    if (r)
    {
        const int all = g.final_rounds();
        body += ",\"round\":" +
                quote("Round " + to_string(r->number) + (all ? " of " + to_string(all) : "")) +
                ",\"kind\":" + quote(challenge_name(r->kind));
        // Nobody sees a mystery song before the TV shows it.
        const bool hide_song = (s.modifiers.has(mods::ModifierId::mystery) && !mystery_revealed) ||
                               (r->kind == Challenge::mystery && !mystery_revealed);
        if (!r->song.empty() && !hide_song)
            body += ",\"song\":" + quote(r->title) + ",\"artist\":" + quote(r->artist);
        else if (hide_song)
            body += ",\"song\":\"Mystery Song\",\"artist\":\"???\"";
    }
    if (s.modifiers.any())
    {
        if (mod_session)
            body += ",\"modifiers\":" + mod_session->phone_json_for_id(me, mystery_revealed);
        else
        {
            body += ",\"modifiers\":{\"enabled\":[";
            bool first_mod = true;
            for (auto mid : s.modifiers.active_ids())
            {
                body += (first_mod ? "" : ",") + quote(mods::definition(mid).name);
                first_mod = false;
            }
            body += "],\"hideMystery\":" +
                    string((s.modifiers.has(mods::ModifierId::mystery) && !mystery_revealed)
                               ? "true"
                               : "false") +
                    "}";
        }
    }
    if (is_cooperative(g.mode))
    {
        if (coop_session)
            body += ",\"coop\":" + coop_session->phone_json(me);
        else if (s.coop.active)
            body += ",\"coop\":" + coop::phone_json(s.coop, me);
    }
    if (g.champion)
        body += ",\"champion\":" + quote(s.name(g.champion)) +
                ",\"streak\":" + to_string(g.member(g.champion)->streak);
    if (d.teams)
    {
        body += ",\"teams\":[";
        for (int i : {0, 1})
            body += string(i ? "," : "") + "[" + quote(g.teams[std::size_t(i)].name) + "," +
                    to_string(g.teams[std::size_t(i)].score) + "," +
                    to_string(g.teams[std::size_t(i)].color) + "]";
        body += "],\"team\":" + to_string(mine ? mine->team : -1);
    }
    body += ",\"table\":[";
    bool first = true;
    for (auto &row : g.standings())
    {
        auto *p = person(row.id);
        auto *m = g.member(row.id);
        if (!p || !m)
            continue;
        body += string(first ? "" : ",") + "[" + to_string(row.rank) + "," + quote(p->name) + "," +
                quote(standing_text(g, row.id)) + "," + to_string(p->color) + "," +
                quote(party::icons[p->icon]) + "," + to_string(m->in()) + "," +
                to_string(row.id == me) + "," + to_string(m->team) + "]";
        first = false;
    }
    body += "]";
    unsigned rev = 2166136261u;
    for (unsigned char b : body)
        rev = (rev ^ b) * 16777619u;
    rev &= 0x7fffffff; // a JSON number the phone gives back
    string out = "{\"rev\":" + to_string(rev) + ",\"eta\":" + to_string(eta);
    if (on && referee->sided())
        out +=
            ",\"live\":[" + to_string(referee->side(0)) + "," + to_string(referee->side(1)) + "]";
    if (rev != known)
        out += "," + body;
    return out + "}";
}
} // namespace hui::app::game
