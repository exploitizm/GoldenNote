// GoldenNote - Party games: the modes, their rules and the state of one competition.
// Copyright (C) 2026 GoldenNote contributors
// SPDX-License-Identifier: GPL-3.0-or-later
#include "app/game.hpp"
#include <algorithm>
#include <set>
#include <utility>
namespace hui::app::game
{
namespace
{
bool has(const vector<Id> &v, Id id)
{
    return std::find(v.begin(), v.end(), id) != v.end();
}
bool tied_points(int a, int b)
{
    return std::abs(a - b) <= kTieMargin;
}
} // namespace

const char *stage_name(Stage stage)
{
    static constexpr const char *names[] = {"setup",    "song",     "intro",       "loading",
                                            "playing",  "paused",   "interrupted", "results",
                                            "finished", "cancelled"};
    return names[int(stage)];
}
bool may_go(Stage from, Stage to)
{
    const auto one_of = [to](std::initializer_list<Stage> list)
    { return std::find(list.begin(), list.end(), to) != list.end(); };
    using S = Stage;
    switch (from)
    {
    case S::setup:
        return one_of({S::song});
    case S::song:
        return one_of({S::intro, S::finished, S::cancelled});
    case S::intro:
        return one_of({S::loading, S::song, S::results, S::finished, S::cancelled});
    case S::loading:
        return one_of({S::playing, S::interrupted, S::cancelled});
    case S::playing:
        return one_of({S::paused, S::interrupted, S::intro, S::results, S::cancelled});
    case S::paused:
        return one_of({S::playing, S::interrupted, S::cancelled});
    case S::interrupted:
        return one_of({S::intro, S::results, S::finished, S::cancelled});
    case S::results:
        return one_of({S::song, S::finished, S::cancelled});
    case S::finished:
        return one_of({S::song, S::setup});
    case S::cancelled:
        return one_of({S::setup});
    }
    return false;
}

const char *challenge_name(Challenge kind)
{
    static constexpr const char *names[] = {
        "Pass the Mic",      "Golden Duel",   "For the crown",    "Everybody sings",
        "Sing-off",          "The final",     "Solo Showdown",    "Team Relay",
        "Mystery Selection", "Duet Battle",   "Captain's Choice", "Grand Finale",
        "Tiebreaker",        "Save the Show", "Perfect Harmony",  "Relay Karaoke"};
    return names[int(kind)];
}
const char *challenge_help(Challenge kind)
{
    static constexpr const char *lines[] = {
        "One song, everybody takes a part",
        "The same notes for both. Accuracy pulls the meter",
        "The winner holds the stage",
        "The same song for everybody still in",
        "Only those who tied sing again",
        "Two singers left, one song",
        "One singer from each team, the same song",
        "Both teams take turns in one song",
        "One singer each, and nobody chose the song",
        "Two singers from each team",
        "The captain picks the song",
        "Everybody sings, for double points",
        "One more song decides",
        "Sing together to keep the concert crowd energized",
        "Sing in sync with your partner's timing and vocal part",
        "Take turns building one shared cooperative score"};
    return lines[int(kind)];
}

const std::array<Definition, kModes> &modes()
{
    static const std::array<Definition, kModes> table{{
        {Mode::pass,
         "pass",
         "Pass the Mic",
         "One song that goes from singer to singer",
         {"Everybody sings a part of the same song.", "Your name and a countdown show before it.",
          "Pass the microphone on, or use your own.", "Only your own part is scored."},
         "The highest accuracy wins, however long the parts were.",
         0x18d1c9,
         0x3d8bff,
         2,
         kMostSingers,
         1,
         false},
        {Mode::duel,
         "duel",
         "Golden Duel",
         "Two voices pull on one golden meter",
         {"Both sing the same notes at the same time.", "The better voice pulls the meter over.",
          "Golden notes pull twice as hard.", "Breaks and silence move nothing."},
         "Whoever is ahead at the last note takes the song.",
         0x3d8bff,
         0xff5fa8,
         2,
         2,
         1,
         false},
        {Mode::battle,
         "battle",
         "Battle of the Bands",
         "Two teams, a new challenge each round",
         {"Solos, relays, duets and surprises.", "Everybody gets on stage in turn.",
          "Half of a round's points go to its winner,", "the other half by accuracy."},
         "The team with the most points after the finale.",
         0xff8512,
         0xb07bff,
         4,
         kMostSingers,
         1,
         true},
        {Mode::king,
         "king",
         "King of the Stage",
         "Win, and the stage stays yours",
         {"Two singers duel for the stage.", "The winner stays and wears the crown.",
          "The next challenger is already waiting.", "The loser joins the end of the line."},
         "The longest winning streak.",
         0xffd00a,
         0xff8512,
         3,
         kMostSingers,
         2,
         false},
        {Mode::last,
         "last",
         "Last Singer Standing",
         "Round by round, until one singer is left",
         {"Everybody sings the same song.", "The lowest accuracy is in danger.",
          "Equal scores sing off.", "The last two meet in the final."},
         "Be the last one still in.",
         0xff3d5a,
         0xff5fd0,
         3,
         kMostSingers,
         1,
         false,
         false},
        {Mode::save_show,
         "save_show",
         "Save the Show",
         "Keep the virtual concert crowd energized together",
         {"Accurate singing boosts the shared crowd energy.",
          "Missed notes drain energy; breaks protect it.",
          "Comebacks and encores give your team a second chance.",
          "Survive the setlist together for a GoldenNote rating."},
         "Reach the end of the concert before crowd energy hits 0%.",
         0xff4da6,
         0xffd00a,
         1,
         kMostSingers,
         1,
         false,
         true},
        {Mode::harmony,
         "harmony",
         "Perfect Harmony",
         "Synchronize your voices across unison or duet parts",
         {"2 to 4 singers perform with independent microphones.",
          "Each voice is judged against its own vocal track.",
          "Singing right together builds harmony streaks.",
          "Intentional rests and solo parts never break sync."},
         "Meet the shared cooperative harmony target together.",
         0x18d1c9,
         0xb07bff,
         2,
         4,
         2,
         false,
         true},
        {Mode::relay,
         "relay",
         "Relay Karaoke",
         "Pass the mic to build one shared team score",
         {"Every singer performs fair chart-aware sections.",
          "Keep the shared team streak alive across handovers.",
          "Everyone contributes towards the same cooperative goal.",
          "Works with one shared mic or individual microphones."},
         "Hit the shared team score target and complete every section.",
         0x3ddc84,
         0xffd00a,
         2,
         kMostSingers,
         1,
         false,
         true},
    }};
    return table;
}
const Definition &definition(Mode mode)
{
    return modes()[std::size_t(std::clamp(int(mode), 0, kModes - 1))];
}

const vector<Option> &options(Mode mode)
{
    static const vector<Option> common = {
        {"Songs",
         &Rules::source,
         {{0, "Host picks"}, {1, "Surprise me"}, {2, "Random favourite"}, {3, "Party queue"}},
         "Where each round's song comes from.",
         nullptr,
         0},
        {"Song length",
         &Rules::length,
         {{0, "Any"}, {1, "Under 3 min"}, {2, "3 to 4 min"}, {3, "4 to 5 min"}, {4, "Over 5 min"}},
         "For songs the game chooses.",
         nullptr,
         0},
        {"Difficulty",
         &Rules::level,
         {{0, "Easy"}, {1, "Normal"}, {2, "Hard"}},
         "The same for everybody, so that scores compare.",
         nullptr,
         0},
    };
    const auto with = [](vector<Option> own)
    {
        own.insert(own.end(), common.begin(), common.end());
        return own;
    };
    const vector<std::pair<int, const char *>> deciders = {
        {0, "Deciding song"}, {1, "Keep the draw"}, {2, "Share the point"}};
    static const std::array<vector<Option>, kModes> table{{
        with({{"Style",
               &Rules::style,
               {{0, "Classic"}, {1, "Chaos"}, {2, "Surprise"}},
               "Classic: verses and choruses. Chaos: a few lines each. Surprise: nobody knows "
               "who is next.",
               nullptr,
               0},
              {"Microphones",
               &Rules::own_mics,
               {{0, "Pass one on"}, {1, "Own microphones"}},
               "With fewer microphones than singers, some are shared.",
               nullptr,
               0},
              {"Part length",
               &Rules::section_s,
               {{15, "15 s"}, {18, "18 s"}, {22, "22 s"}, {26, "26 s"}, {30, "30 s"}},
               "About how long one part is. Lyric lines are never cut.",
               nullptr,
               0},
              {"Warning",
               &Rules::warning_s,
               {{3, "3 s"}, {5, "5 s"}, {8, "8 s"}},
               "How early the next singer is shown.",
               nullptr,
               0},
              {"Grace",
               &Rules::grace_ms,
               {{0, "Off"}, {500, "0.5 s"}, {800, "0.8 s"}, {1500, "1.5 s"}},
               "Notes right after a change don't count, while the microphone moves.",
               nullptr,
               0},
              {"Order",
               &Rules::shuffle,
               {{0, "As listed"}, {1, "Random"}},
               "Surprise is always random.",
               nullptr,
               0},
              {"Rounds",
               &Rules::songs,
               {{1, "1 song"}, {2, "2 songs"}, {3, "3 songs"}, {5, "5 songs"}},
               "More songs are added until everybody has had a fair turn.",
               nullptr,
               0}}),
        with(
            {{"Match",
              &Rules::best_of,
              {{1, "One song"}, {3, "Best of three"}, {5, "Best of five"}},
              "Two or three songs to win the longer ones.",
              nullptr,
              0},
             {"Draws", &Rules::tie, deciders, "What happens when a song ends level.", nullptr, 0}}),
        with({{"Format",
               &Rules::battle,
               {{0, "Quick, 3 rounds"},
                {1, "Classic, 5 rounds"},
                {2, "Championship, 7 rounds"},
                {3, "Custom"}},
               "The Grand Finale always comes last and counts double.",
               nullptr,
               0},
              {"Custom rounds",
               &Rules::custom,
               {{2, "2"}, {3, "3"}, {4, "4"}, {5, "5"}, {6, "6"}, {7, "7"}, {9, "9"}, {11, "11"}},
               "The finale included.",
               &Rules::battle,
               3},
              {"Challenges",
               &Rules::kinds,
               {{0x1f, "All"},
                {0x0f, "Without captains"},
                {0x07, "Solos and relays"},
                {0x01, "Solos only"},
                {0x02, "Relays only"},
                {0x08, "Duets only"}},
               "Which challenges a custom battle has.",
               &Rules::battle,
               3},
              {"Microphones",
               &Rules::own_mics,
               {{0, "Relays pass one on"}, {1, "Own microphones"}},
               "In relays. Solos and duets use as many as there are.",
               nullptr,
               0},
              {"Final draw",
               &Rules::tie,
               {{0, "Tiebreaker"}, {2, "Share the win"}},
               "When both teams have the same points at the end.",
               nullptr,
               0}}),
        with({{"Ends after",
               &Rules::ending,
               {{0, "A number of songs"},
                {1, "A winning streak"},
                {2, "A time"},
                {3, "When you say so"}},
               "A song that is on is always finished.",
               nullptr,
               0},
              {"Songs to sing",
               &Rules::rounds,
               {{4, "4"}, {6, "6"}, {8, "8"}, {10, "10"}, {15, "15"}, {20, "20"}},
               "",
               &Rules::ending,
               0},
              {"Streak to win",
               &Rules::target,
               {{2, "2"}, {3, "3"}, {4, "4"}, {5, "5"}, {7, "7"}},
               "",
               &Rules::ending,
               1},
              {"Time",
               &Rules::minutes,
               {{15, "15 min"}, {30, "30 min"}, {45, "45 min"}, {60, "1 hour"}, {90, "1.5 hours"}},
               "",
               &Rules::ending,
               2},
              {"Champion steps down",
               &Rules::limit,
               {{0, "Never"},
                {3, "After 3 wins"},
                {4, "After 4 wins"},
                {5, "After 5 wins"},
                {7, "After 7 wins"}},
               "With honours: it is no defeat.",
               nullptr,
               0},
              {"First pair",
               &Rules::opening,
               {{0, "Random"}, {1, "First two listed"}},
               "Who opens, and the order of the line.",
               nullptr,
               0},
              {"Draws",
               &Rules::tie,
               {{1, "Crown stays"}, {0, "Deciding song"}, {2, "Both step down"}},
               "A draw never adds to a streak.",
               nullptr,
               0}}),
        with({{"Format",
               &Rules::format,
               {{0, "Classic"}, {1, "Lives"}, {2, "Quick Knockout"}},
               "Classic: the lowest leaves. Lives: the lowest loses one. Knockout: several leave.",
               nullptr,
               0},
              {"Lives",
               &Rules::lives,
               {{2, "2"}, {3, "3"}, {4, "4"}, {5, "5"}},
               "",
               &Rules::format,
               1},
              {"Knocked out",
               &Rules::percent,
               {{25, "A quarter"}, {33, "A third"}, {50, "Half"}},
               "Of those still in, each round. Two always reach the final.",
               &Rules::format,
               2},
              {"Performance",
               &Rules::sections,
               {{0, "Full song"}, {1, "A part each"}},
               "Parts are equally long and scored by accuracy.",
               nullptr,
               0},
              {"Gets harder",
               &Rules::progressive,
               {{0, "No"}, {1, "Yes"}},
               "Easy while many are in, Hard in the final. Everybody sings the same level.",
               nullptr,
               0},
              {"Equal scores",
               &Rules::tie,
               {{0, "Sing-off"}, {1, "Nobody leaves"}},
               "",
               nullptr,
               0}}),
        // Save the Show
        {{"Format",
          &Rules::format,
          {{0, "Single Song"}, {1, "Mini Concert (3)"}, {2, "World Tour (5)"}, {3, "Endless Show"}},
          "Survive one song, a 3-song set, a 5-song tour, or an endless concert.",
          nullptr,
          0},
         {"Difficulty",
          &Rules::level,
          {{0, "Casual"}, {1, "Normal"}, {2, "Hard"}, {3, "Superstar"}},
          "Controls starting crowd energy (75/60/50/40%) and drain rate.",
          nullptr,
          0},
         {"Encore",
          &Rules::lives,
          {{0, "Off"}, {1, "1 Encore"}},
          "One final team recovery chance if crowd energy reaches 0%.",
          nullptr,
          0},
         {"Tour escalation",
          &Rules::progressive,
          {{0, "Steady"}, {1, "Gets harder"}},
          "World Tour raises crowd pressure as the concert progresses.",
          &Rules::format,
          2},
         {"Songs",
          &Rules::source,
          {{0, "Host picks"}, {1, "Surprise me"}, {2, "Random favourite"}, {3, "Party queue"}},
          "Where each concert song comes from.",
          nullptr,
          0},
         {"Song length",
          &Rules::length,
          {{0, "Any"}, {1, "Under 3 min"}, {2, "3 to 4 min"}, {3, "4 to 5 min"}, {4, "Over 5 min"}},
          "For songs the game chooses.",
          nullptr,
          0}},
        // Perfect Harmony
        {{"Variation",
          &Rules::format,
          {{0, "Sing Together"},
           {1, "Duet Harmony"},
           {2, "Harmony Challenge"},
           {3, "Harmony Streak"}},
          "Unison singing, independent duet parts, target sync, or longest streak.",
          nullptr,
          0},
         {"Difficulty",
          &Rules::level,
          {{0, "Casual (40%)"}, {1, "Normal (60%)"}, {2, "Hard (75%)"}, {3, "Superstar (90%)"}},
          "Target cooperative harmony accuracy required to succeed.",
          nullptr,
          0},
         {"Songs",
          &Rules::songs,
          {{1, "1 song"}, {3, "3 songs"}, {5, "5 songs"}},
          "How many songs in this cooperative session.",
          nullptr,
          0},
         {"Song source",
          &Rules::source,
          {{0, "Host picks"}, {1, "Surprise me"}, {2, "Random favourite"}, {3, "Party queue"}},
          "Where each song comes from.",
          nullptr,
          0},
         {"Song length",
          &Rules::length,
          {{0, "Any"}, {1, "Under 3 min"}, {2, "3 to 4 min"}, {3, "4 to 5 min"}, {4, "Over 5 min"}},
          "For songs the game chooses.",
          nullptr,
          0}},
        // Relay Karaoke
        {{"Variation",
          &Rules::format,
          {{0, "Classic Relay"}, {1, "Rapid Relay"}, {2, "Team Relay"}, {3, "Endless Relay"}},
          "Classic verses, rapid switches, small groups, or continuous queue relay.",
          nullptr,
          0},
         {"Microphones",
          &Rules::own_mics,
          {{0, "Shared mic"}, {1, "Own microphones"}},
          "Pass one microphone or use individual mics/phones.",
          nullptr,
          0},
         {"Turn length",
          &Rules::section_s,
          {{15, "Short (15 s)"}, {22, "Medium (22 s)"}, {30, "Long (30 s)"}},
          "Target length for Classic Relay sections.",
          &Rules::format,
          0},
         {"Handover grace",
          &Rules::grace_ms,
          {{400, "0.4 s"}, {800, "0.8 s"}, {1200, "1.2 s"}, {1500, "1.5 s"}},
          "Grace period after each handover excluded from scoring.",
          nullptr,
          0},
         {"Team recovery",
          &Rules::lives,
          {{0, "Off"}, {1, "On"}},
          "Next singer can recover part of a missed section's team bonus.",
          nullptr,
          0},
         {"Songs",
          &Rules::songs,
          {{1, "1 song"}, {2, "2 songs"}, {3, "3 songs"}, {5, "5 songs"}},
          "Number of songs in the relay.",
          nullptr,
          0},
         {"Difficulty",
          &Rules::level,
          {{0, "Easy"}, {1, "Normal"}, {2, "Hard"}},
          "Pitch tolerance and target team accuracy.",
          nullptr,
          0},
         {"Song source",
          &Rules::source,
          {{0, "Host picks"}, {1, "Surprise me"}, {2, "Random favourite"}, {3, "Party queue"}},
          "Where each song comes from.",
          nullptr,
          0}},
    }};
    return table[std::size_t(std::clamp(int(mode), 0, kModes - 1))];
}

string rule_line(Mode mode, const Rules &r)
{
    static constexpr const char *levels[] = {"Easy", "Normal", "Hard"};
    string text;
    const auto choice = [&](int Rules::*field)
    {
        for (auto &o : options(mode))
            if (o.field == field)
                for (auto &[v, name] : o.values)
                    if (v == r.*field)
                        return string(name);
        return std::to_string(r.*field);
    };
    switch (mode)
    {
    case Mode::pass:
        text = choice(&Rules::style) + " / " + choice(&Rules::songs);
        break;
    case Mode::duel:
        text = choice(&Rules::best_of);
        break;
    case Mode::battle:
        text = r.battle == 3 ? "Custom, " + std::to_string(r.custom) + " rounds"
                             : choice(&Rules::battle);
        break;
    case Mode::king:
        text = r.ending == 0   ? std::to_string(r.rounds) + " songs"
               : r.ending == 1 ? "First to " + std::to_string(r.target) + " in a row"
               : r.ending == 2 ? std::to_string(r.minutes) + " minutes"
                               : "Open end";
        break;
    case Mode::last:
        text = r.format == 1 ? std::to_string(r.lives) + " lives" : choice(&Rules::format);
        break;
    case Mode::save_show:
        text = choice(&Rules::format);
        break;
    case Mode::harmony:
        text = choice(&Rules::format) + " / " + std::to_string(r.songs) +
               (r.songs == 1 ? " song" : " songs");
        break;
    case Mode::relay:
        text = choice(&Rules::format) + " / " + choice(&Rules::own_mics);
        break;
    }
    static constexpr const char *coop_levels[] = {"Casual", "Normal", "Hard", "Superstar"};
    const char *lvl = (mode == Mode::save_show || mode == Mode::harmony)
                          ? coop_levels[std::clamp(r.level, 0, 3)]
                          : levels[std::clamp(r.level, 0, 2)];
    return text + " / " + (r.progressive && mode == Mode::last ? "Gets harder" : lvl);
}

int estimate(Mode mode, const Rules &r, int singers, int mics)
{
    const int n = std::max(singers, definition(mode).least), m = std::max(1, mics);
    int songs = 1;
    switch (mode)
    {
    case Mode::pass:
        songs = r.songs;
        break;
    case Mode::duel:
        songs = r.best_of == 1 ? 1 : r.best_of == 3 ? 3 : 4;
        break;
    case Mode::battle:
        songs = r.battle == 3 ? r.custom : 3 + 2 * r.battle;
        break;
    case Mode::king:
        if (r.ending == 2)
            return r.minutes;
        songs = r.ending == 1 ? r.target * 2 : r.rounds;
        break;
    case Mode::last:
    {
        songs = 0;
        for (int left = n; left > 1;)
        {
            const int acts = r.sections && left > 2 ? 1 : (left + m - 1) / m;
            songs += acts * (r.format == 1 ? r.lives : 1);
            left -= r.format == 2 && left > 2
                        ? std::min(left - 2, std::max(1, left * r.percent / 100))
                        : 1;
        }
        break;
    }
    case Mode::save_show:
        songs = r.format == 0 ? 1 : r.format == 1 ? 3 : r.format == 2 ? 5 : 4;
        break;
    case Mode::harmony:
        songs = std::max(1, r.songs);
        break;
    case Mode::relay:
        songs = r.format == 3 ? 4 : std::max(1, r.songs);
        break;
    }
    return (songs * 7 + 1) / 2;
}

string standing_text(const Session &g, Id id)
{
    using std::to_string;
    auto *m = g.member(id);
    if (!m)
        return {};
    const auto wins = to_string(m->wins) + (m->wins == 1 ? " win" : " wins");
    switch (g.mode)
    {
    case Mode::pass:
        return m->turns ? to_string(m->tally.points() / 100) + "%" : "–";
    case Mode::battle:
        return m->turns ? to_string(m->average() / 100) + "%" : "–";
    case Mode::duel:
        return wins;
    case Mode::king:
        return "Streak " + to_string(m->record) + " / " + wins;
    case Mode::save_show:
    case Mode::harmony:
    case Mode::relay:
        return m->turns ? to_string(m->tally.points() / 100) + "%" : "–";
    case Mode::last:
        break;
    }
    if (m->out)
        return "Reached round " + to_string(m->out);
    if (m->away)
        return "Left";
    if (g.rules.format == 1)
        return to_string(m->lives) + (m->lives == 1 ? " life" : " lives");
    return "Still in";
}

vector<int> split_teams(const vector<Id> &ids, const vector<int> &skill)
{
    vector<int> team(ids.size()), order(ids.size());
    for (std::size_t i = 0; i < ids.size(); ++i)
        order[i] = int(i);
    if (skill.size() == ids.size())
        std::stable_sort(order.begin(), order.end(),
                         [&](int a, int b) { return skill[a] > skill[b]; });
    for (std::size_t i = 0; i < order.size(); ++i)
        team[order[i]] = i % 4 == 1 || i % 4 == 2; // A B B A
    return team;
}

const Cast *Round::of(Id id) const
{
    for (auto &c : cast)
        if (c.id == id)
            return &c;
    return nullptr;
}
int Round::side_points(int side) const
{
    Tally all;
    int sum = 0, n = 0;
    bool turns = false;
    for (auto &a : acts)
        turns |= a.relay;
    for (auto &c : cast)
        if (c.side == side && c.valid)
        {
            all.add(c.tally);
            sum += c.points;
            ++n;
        }
    // In a relay the parts add up to one performance. Singers side by side each gave a whole
    // one, so a team's is their mean: a bigger team has no advantage either way.
    return turns ? all.points() : n ? (sum + n / 2) / n : 0;
}
int Round::act_index() const
{
    for (std::size_t i = 0; i < acts.size(); ++i)
        if (!acts[i].done)
            return int(i);
    return -1;
}
const Act *Round::act() const
{
    const int i = act_index();
    return i < 0 ? nullptr : &acts[std::size_t(i)];
}

const Member *Session::member(Id id) const
{
    for (auto &m : members)
        if (m.id == id)
            return &m;
    return nullptr;
}
Member *Session::member(Id id)
{
    return const_cast<Member *>(std::as_const(*this).member(id));
}
int Session::in() const
{
    return int(std::count_if(members.begin(), members.end(), [](auto &m) { return m.in(); }));
}
std::uint32_t Session::random(std::uint32_t n)
{
    // splitmix64 over a counter: saving `drawn` is enough to go on with the same series.
    std::uint64_t z = seed + ++drawn * 0x9e3779b97f4a7c15ull;
    z = (z ^ (z >> 30)) * 0xbf58476d1ce4e5b9ull;
    z = (z ^ (z >> 27)) * 0x94d049bb133111ebull;
    return n ? std::uint32_t((z ^ (z >> 31)) % n) : 0;
}
void Session::shuffle(vector<Id> &ids)
{
    for (std::size_t i = ids.size(); i > 1; --i)
        std::swap(ids[i - 1], ids[random(std::uint32_t(i))]);
}

string Session::trouble_with(Mode mode, const vector<Id> &ids, const vector<int> &team, int mics)
{
    auto &d = definition(mode);
    const int n = int(ids.size());
    const auto people = [](int k) { return std::to_string(k) + (k == 1 ? " singer" : " singers"); };
    if (std::set<Id>(ids.begin(), ids.end()).size() != ids.size() || has(ids, 0))
        return "A singer is listed twice";
    if (n < d.least)
        return string(d.title) + " needs " + people(d.least) + ". Add " + people(d.least - n);
    if (n > d.most)
        return string(d.title) + " is for " + people(d.most) +
               (d.most == 2 ? ". Choose two" : " at most");
    if (d.teams)
    {
        const auto second = team.size() == ids.size() ? std::count(team.begin(), team.end(), 1) : 0;
        if (second < 2 || n - second < 2)
            return "Each team needs at least two singers";
    }
    if (mics < d.mics)
        return d.mics == 1
                   ? "Connect a microphone or a phone to sing"
                   : string(d.title) +
                         " needs two active microphones. Connect another one, or use a phone";
    return {};
}

bool Session::go(Stage to)
{
    if (!may_go(stage, to))
        return false;
    stage = to;
    return true;
}

bool Session::begin(Mode m, const Rules &r, const vector<Id> &ids, const vector<int> &team,
                    std::uint64_t s)
{
    if (active() || !trouble_with(m, ids, team, kMostSingers).empty())
        return false;
    auto names = teams;
    *this = {};
    mode = m;
    rules = r;
    seed = s;
    for (std::size_t i = 0; i < ids.size(); ++i)
    {
        auto &one = members.emplace_back();
        one.id = ids[i];
        one.team = def().teams ? team[i] : 0;
        one.lives = m == Mode::last && r.format == 1 ? r.lives : 1;
    }
    for (int i = 0; i < 2; ++i)
    {
        teams[i].name = names[i].name.empty() ? (i ? "Neon Pink" : "Electric Blue") : names[i].name;
        teams[i].color = names[i].color == names[1 - i].color ? i : names[i].color;
    }
    if (m == Mode::king)
    {
        queue = ids;
        if (!r.opening)
            shuffle(queue);
    }
    if (m == Mode::battle)
    {
        using C = Challenge;
        vector<C> list;
        if (r.battle == 3)
        {
            vector<C> kinds;
            constexpr C all[] = {C::solo, C::relay, C::mystery, C::duet, C::captain};
            for (int i = 0; i < 5; ++i)
                if (r.kinds & 1 << i)
                    kinds.push_back(all[i]);
            if (kinds.empty())
                kinds = {C::solo};
            for (int i = 0; i + 1 < r.custom; ++i)
                list.push_back(kinds[std::size_t(i) % kinds.size()]);
        }
        else if (r.battle == 0)
            list = {C::solo, C::duet};
        else if (r.battle == 1)
            list = {C::solo, C::relay, C::mystery, C::duet};
        else
            list = {C::solo, C::relay, C::captain, C::duet, C::mystery, C::solo};
        list.push_back(C::finale);
        for (auto c : list)
            plan.push_back(int(c));
        planned = int(plan.size());
    }
    go(Stage::song);
    draw_up();
    return true;
}

vector<Id> Session::representatives(int team, int count) const
{
    vector<const Member *> list;
    for (auto &m : members)
        if (m.team == team && m.in())
            list.push_back(&m);
    // Fewest performances first, then the longest wait. How well anybody sings plays no part.
    std::stable_sort(list.begin(), list.end(), [](auto *a, auto *b)
                     { return a->turns != b->turns ? a->turns < b->turns : a->last < b->last; });
    vector<Id> out;
    for (auto *m : list)
        if (int(out.size()) < count)
            out.push_back(m->id);
    return out;
}
void Session::enqueue(Id id, bool first)
{
    // The line holds everybody once: not who left, and not who wears the crown.
    auto *m = member(id);
    if (!m || !m->in() || id == champion || has(queue, id))
        return;
    queue.insert(first ? queue.begin() : queue.end(), id);
}

// Who sings this round. `fits`: how many turns the song has room for (0: not known yet).
void Session::field(Round &r, int fits)
{
    r.cast.clear();
    r.acts.clear();
    const auto add = [&](Id id, int side)
    {
        auto &c = r.cast.emplace_back();
        c.id = id;
        c.side = side;
    };
    switch (mode)
    {
    case Mode::pass:
    {
        vector<const Member *> list;
        for (auto &m : members)
            if (m.in())
                list.push_back(&m);
        std::stable_sort(list.begin(), list.end(),
                         [](auto *a, auto *b) { return a->turns < b->turns; });
        if (fits && int(list.size()) > fits)
            list.resize(std::size_t(fits));
        for (auto *m : list)
            add(m->id, 0);
        break;
    }
    case Mode::duel:
        for (auto &m : members)
            add(m.id, int(r.cast.size()));
        break;
    case Mode::king:
        // Drawn from the line in draw_up(), which must happen once only.
        break;
    case Mode::last:
        for (auto &m : members)
            if (m.in() && (r.kind != Challenge::singoff || has(tied, m.id)))
                add(m.id, r.kind == Challenge::final ? int(r.cast.size()) : 0);
        break;
    case Mode::battle:
    {
        int each = r.kind == Challenge::duet ? 2 : 1;
        if (r.relay)
        {
            each = kMostSingers;
            if (fits)
                each = std::max(1, fits / 2);
        }
        for (int side : {0, 1})
            for (Id id : representatives(side, each))
                add(id, side);
        break;
    }
    case Mode::save_show:
    case Mode::harmony:
    {
        vector<const Member *> list;
        for (auto &m : members)
            if (m.in())
                list.push_back(&m);
        std::stable_sort(list.begin(), list.end(),
                         [](auto *a, auto *b) { return a->turns < b->turns; });
        if (int(list.size()) > 4)
            list.resize(4);
        for (auto *m : list)
            add(m->id, 0);
        break;
    }
    case Mode::relay:
    {
        vector<const Member *> list;
        for (auto &m : members)
            if (m.in())
                list.push_back(&m);
        std::stable_sort(list.begin(), list.end(),
                         [](auto *a, auto *b) { return a->turns < b->turns; });
        if (fits && int(list.size()) > fits)
            list.resize(std::size_t(fits));
        for (std::size_t i = 0; i < list.size(); ++i)
            add(list[i]->id, rules.format == 2 ? int(i % 2) : 0);
        break;
    }
    }
}

void Session::draw_up()
{
    Round r;
    r.id = ++serial;
    r.number = ++number;
    r.level = std::clamp(rules.level, 0, 2);
    if (mode == Mode::save_show)
    {
        r.kind = Challenge::save_show;
        r.relay = false;
    }
    if (mode == Mode::harmony)
    {
        r.kind = Challenge::harmony;
        r.relay = false;
    }
    if (mode == Mode::relay)
    {
        r.kind = Challenge::coop_relay;
        r.relay = true;
    }
    if (mode == Mode::last)
    {
        const int left = in();
        std::erase_if(tied, [this](Id id) { return !member(id)->in(); });
        if (tied.size() < 2)
            tied.clear();
        r.kind = !tied.empty() && left > 2 ? Challenge::singoff
                 : left == 2               ? Challenge::final
                                           : Challenge::all;
        r.relay = rules.sections && r.kind != Challenge::final;
        if (rules.progressive)
            r.level = left <= 2 ? 2 : left * 2 > int(members.size()) ? 0 : 1;
    }
    if (mode == Mode::pass)
        r.relay = true;
    if (mode == Mode::duel)
        r.kind = Challenge::duel;
    if (mode == Mode::king)
    {
        r.kind = Challenge::crown;
        vector<Id> pair;
        if (champion)
            pair.push_back(champion);
        while (pair.size() < 2 && !queue.empty())
        {
            auto it = queue.begin();
            // No rematch at once while somebody else waits.
            if (*it == previous && queue.size() > 1 && champion)
                ++it;
            pair.push_back(*it);
            queue.erase(it);
        }
        for (Id id : pair)
        {
            auto &c = r.cast.emplace_back();
            c.id = id;
            c.side = int(r.cast.size()) - 1;
        }
    }
    if (mode == Mode::battle)
    {
        r.kind = plan.empty() ? Challenge::tiebreak : Challenge(plan.front());
        if (!plan.empty())
            plan.erase(plan.begin());
        r.relay = r.kind == Challenge::relay || r.kind == Challenge::finale;
        r.prize = r.kind == Challenge::finale ? 2000 : 1000;
        if (r.kind == Challenge::captain)
        {
            // The side that is behind chooses; level, the dice do.
            const int side =
                teams[0].score == teams[1].score ? int(random(2)) : teams[0].score > teams[1].score;
            vector<Id> list;
            for (auto &m : members)
                if (m.team == side && m.in())
                    list.push_back(m.id);
            if (!list.empty())
                r.captain = list[random(std::uint32_t(list.size()))];
        }
    }
    if (mode != Mode::king)
        field(r, 0);
    rounds.push_back(std::move(r));
    if (rounds.size() > kKeptRounds)
        rounds.erase(rounds.begin());
    if (rounds.size() > 8)
        for (auto &a : rounds[rounds.size() - 9].acts)
            a.curve.clear();
}

int Session::least_turns() const
{
    auto *r = round();
    if (!r || !r->relay)
        return 0;
    return mode == Mode::last ? int(r->cast.size()) : 2;
}

bool Session::choose_song(const string &id, const string &title, const string &artist, bool duet,
                          int fits)
{
    auto *r = round();
    if (stage != Stage::song || !r || id.empty() || (r->relay && fits < least_turns()))
        return false;
    r->song = id;
    r->title = title;
    r->artist = artist;
    r->duet = duet;
    if (r->relay)
        field(*r, fits);
    std::erase(sung, id);
    sung.push_back(id);
    if (sung.size() > 200)
        sung.erase(sung.begin());
    deal({});
    return go(Stage::intro);
}
bool Session::change_song()
{
    auto *r = round();
    if (stage != Stage::intro || !r ||
        std::any_of(r->acts.begin(), r->acts.end(), [](auto &a) { return a.done; }))
        return false;
    r->song.clear();
    r->title.clear();
    r->artist.clear();
    r->acts.clear();
    return go(Stage::song);
}

void Session::deal(const vector<int> &slots)
{
    auto *r = round();
    if (!r || r->settled)
        return;
    vector<int> mics = slots.empty() ? vector<int>{0} : slots;
    vector<Cast *> left;
    for (auto &c : r->cast)
        if (!c.done)
            left.push_back(&c);
    std::erase_if(r->acts, [](auto &a) { return !a.done; });
    const auto act = [&](const vector<Cast *> &who, bool relay)
    {
        if (who.empty())
            return;
        auto &a = r->acts.emplace_back();
        a.id = ++serial;
        a.relay = relay;
        vector<int> free = mics;
        // Who sang with a microphone before gets it again.
        const auto take = [&](Cast &c, bool known)
        {
            const int want = member(c.id) ? member(c.id)->slot : -1;
            auto it = known ? std::find(free.begin(), free.end(), want) : free.begin();
            if (it == free.end())
                return false;
            c.slot = *it;
            free.erase(it);
            return true;
        };
        vector<Cast *> rest;
        const bool one = relay && !rules.own_mics;
        for (auto *c : who)
        {
            c->act = int(r->acts.size()) - 1;
            const bool split_duet = (r->kind == Challenge::duet ||
                                     (r->kind == Challenge::harmony && rules.format == 1)) &&
                                    r->duet && !relay;
            c->track = split_duet ? -1 : 0;
            if (one)
                c->slot = mics.front();
            else if (!take(*c, true))
                rest.push_back(c);
        }
        for (auto *c : rest)
            if (!take(*c, false))
            {
                // More singers than microphones, which only a relay has: go round again.
                free = mics;
                take(*c, false);
            }
        int part[2] = {0, 0};
        for (auto *c : who)
            if (c->track < 0)
                c->track = part[c->side]++ % 2;
    };
    const std::size_t m = mics.size();
    if (r->relay)
        act(left, true);
    else if (r->sided())
    {
        if (left.size() <= m)
            act(left, false);
        else
            for (int side : {0, 1})
            {
                vector<Cast *> team;
                for (auto *c : left)
                    if (c->side == side)
                        team.push_back(c);
                // Two with one microphone share the song between them.
                act(team, team.size() > m);
            }
    }
    else
        for (std::size_t i = 0; i < left.size(); i += m)
            act({left.begin() + long(i), left.begin() + long(std::min(i + m, left.size()))}, false);
}
bool Session::assign(Id id, int slot)
{
    auto *r = round();
    const int now = r ? r->act_index() : -1;
    if ((stage != Stage::intro && stage != Stage::interrupted) || now < 0 || slot < 0 || slot > 3)
        return false;
    Cast *mine = nullptr;
    for (auto &c : r->cast)
        if (c.id == id && c.act == now && !c.done)
            mine = &c;
    if (!mine)
        return false;
    const int old = mine->slot;
    const bool relay = r->acts[std::size_t(now)].relay;
    for (auto &c : r->cast)
        if (c.act == now && !c.done && c.slot == (relay && !rules.own_mics ? c.slot : slot) &&
            (!relay || !rules.own_mics))
            c.slot = relay ? slot : old; // swapped, or the one microphone for everybody
    mine->slot = slot;
    if (auto *m = member(id))
        m->slot = slot;
    return true;
}
bool Session::swap(Id id)
{
    auto *r = round();
    if (mode != Mode::battle || (stage != Stage::song && stage != Stage::intro) || !r || r->relay)
        return false;
    for (auto &c : r->cast)
        if (c.id == id && !c.done)
        {
            std::size_t at = 0, n = members.size();
            while (at < n && members[at].id != id)
                ++at;
            for (std::size_t k = 1; k < n; ++k)
            {
                auto &m = members[(at + k) % n];
                if (m.team == c.side && m.in() && !r->of(m.id))
                {
                    c.id = m.id;
                    return true;
                }
            }
        }
    return false;
}

bool Session::finish_act(Id id, const vector<Cast> &results, const vector<int> &curve, int leads)
{
    auto *r = round();
    const int now = r ? r->act_index() : -1;
    if (stage != Stage::playing || now < 0 || r->acts[std::size_t(now)].id != id)
        return false;
    auto &a = r->acts[std::size_t(now)];
    vector<std::pair<Cast *, const Cast *>> pairs;
    bool fair = true;
    for (auto &c : r->cast)
        if (c.act == now && !c.done)
        {
            auto it =
                std::find_if(results.begin(), results.end(), [&](auto &x) { return x.id == c.id; });
            if (it == results.end())
                return false;
            pairs.emplace_back(&c, &*it);
            fair &= it->valid;
        }
    // Comparing needs everybody's notes. Pass the Mic just gives who got too few another turn.
    if (!fair && mode != Mode::pass)
        return interrupt("Too few notes could be scored");
    for (auto [c, x] : pairs)
    {
        c->done = true;
        c->valid = x->valid;
        c->heard = x->heard;
        c->tally = x->tally;
        c->points = x->tally.points();
        c->standard = x->standard;
        c->sections = x->sections;
        c->best = x->best;
        c->notes = x->notes;
    }
    a.done = true;
    a.leads = leads;
    a.curve = curve;
    if (a.curve.size() > std::size_t(kCurve))
        a.curve.resize(kCurve);
    if (r->act_index() >= 0)
    {
        go(Stage::intro);
        clear_stage();
        return true;
    }
    go(Stage::results);
    settle();
    return true;
}
void Session::clear_stage()
{
    // Whoever went home during the song is only now taken off the stage.
    vector<Id> gone;
    for (auto &c : round()->cast)
        if (!c.done && member(c.id)->away)
            gone.push_back(c.id);
    for (Id id : gone)
        if (active())
        {
            member(id)->away = false;
            withdraw(id);
        }
}
bool Session::interrupt(const string &why)
{
    if (!go(Stage::interrupted))
        return false;
    trouble = why;
    return true;
}
bool Session::retry()
{
    if (stage != Stage::interrupted || !go(Stage::intro))
        return false;
    trouble.clear();
    clear_stage();
    return true;
}
bool Session::call_off()
{
    auto *r = round();
    if (stage != Stage::interrupted || !r || !go(Stage::results))
        return false;
    trouble.clear();
    r->settled = r->off = true;
    tied.clear();
    if (mode == Mode::king)
        for (auto &c : r->cast)
            enqueue(c.id);
    return true;
}

void Session::settle()
{
    auto &r = *round();
    if (r.settled)
        return;
    r.settled = true;
    ++counted;
    for (auto &c : r.cast)
        if (auto *m = member(c.id); m && c.valid)
        {
            m->tally.add(c.tally);
            ++m->turns;
            m->last = r.number;
            m->sum += c.points;
            m->low = std::min(m->low, c.points);
            m->high = std::max(m->high, c.points);
            m->sections += c.sections;
            m->best = std::max(m->best, r.relay ? c.best : c.points);
        }
    switch (mode)
    {
    case Mode::pass:
        for (auto &c : r.cast)
            if (c.valid && (!r.winner || c.points > r.of(r.winner)->points))
                r.winner = c.id;
        break;
    case Mode::duel:
        settle_duel(r);
        break;
    case Mode::king:
        settle_king(r);
        break;
    case Mode::last:
        settle_last(r);
        break;
    case Mode::battle:
        settle_battle(r);
        break;
    case Mode::save_show:
    case Mode::harmony:
    case Mode::relay:
        r.winner = 0;
        break;
    }
}
void Session::settle_duel(Round &r)
{
    auto &a = members[0], &b = members[1];
    const int x = r.side_points(0), y = r.side_points(1);
    if (tied_points(x, y))
    {
        r.draw = true;
        ++undecided;
        if (Tie(rules.tie) == Tie::share)
        {
            ++a.wins;
            ++b.wins;
        }
        else if (Tie(rules.tie) == Tie::keep || undecided >= kMostDeciders)
        {
            ++a.draws;
            ++b.draws;
        }
        return;
    }
    undecided = 0;
    auto &won = x > y ? a : b;
    ++won.wins;
    ++(x > y ? b : a).losses;
    r.winner = won.id;
}
void Session::settle_king(Round &r)
{
    if (r.cast.size() < 2)
        return;
    auto *a = member(r.cast[0].id), *b = member(r.cast[1].id);
    const bool crowned = champion != 0;
    if (crowned)
        ++a->met;
    const int x = r.side_points(0), y = r.side_points(1);
    const auto back = [&](Member *m) { enqueue(m->id); };
    if (tied_points(x, y))
    {
        r.draw = true;
        ++undecided;
        if ((Tie(rules.tie) == Tie::decide || !crowned) && undecided < kMostDeciders)
        {
            // The same two again, ahead of everybody who waits.
            previous = 0;
            enqueue(b->id, true);
            if (!crowned)
                enqueue(a->id, true);
            return;
        }
        undecided = 0;
        ++a->draws;
        ++b->draws;
        if (Tie(rules.tie) == Tie::share || !crowned)
        {
            a->streak = 0;
            champion = previous = 0;
            back(a);
        }
        else
            previous = b->id;
        back(b);
        return;
    }
    undecided = 0;
    auto *won = x > y ? a : b, *beaten = x > y ? b : a;
    ++won->wins;
    won->record = std::max(won->record, ++won->streak);
    ++beaten->losses;
    beaten->streak = 0;
    r.winner = won->id;
    champion = won->in() ? won->id : 0; // a winner who has gone home leaves the stage empty
    previous = beaten->id;
    back(beaten);
    if (rules.limit && won->streak >= rules.limit)
    {
        r.retired = true;
        won->streak = 0;
        champion = previous = 0;
        back(won);
    }
}
void Session::settle_last(Round &r)
{
    vector<const Cast *> order;
    for (auto &c : r.cast)
        if (c.valid)
            order.push_back(&c);
    std::stable_sort(order.begin(), order.end(),
                     [](auto *a, auto *b) { return a->points < b->points; });
    const int n = int(order.size());
    if (n < 2)
        return;
    r.winner = order.back()->id;
    int k = 1;
    if (rules.format == 2 && r.kind == Challenge::all)
        k = std::max(1, n * rules.percent / 100);
    k = std::min(k, std::max(1, in() - 2));
    // Whoever is level with the first one that is safe is safe as well.
    const int safe = order[std::size_t(std::min(k, n - 1))]->points;
    vector<Id> losers;
    for (int i = 0; i < k; ++i)
        if (!tied_points(order[std::size_t(i)]->points, safe))
            losers.push_back(order[std::size_t(i)]->id);
    tied.clear();
    if (losers.empty())
    {
        r.draw = true;
        ++undecided;
        if (undecided >= kMostDeciders)
            shared = true;
        else if (Tie(rules.tie) == Tie::decide)
            for (auto *c : order)
                if (tied_points(c->points, order.front()->points))
                    tied.push_back(c->id);
        return;
    }
    undecided = 0;
    for (Id id : losers)
    {
        auto *m = member(id);
        r.lost.push_back(id);
        if (--m->lives <= 0)
        {
            m->out = r.number;
            r.left.push_back(id);
        }
    }
}
void Session::settle_battle(Round &r)
{
    const int x = r.side_points(0), y = r.side_points(1);
    r.draw = tied_points(x, y);
    if (x + y > 0)
    {
        const int half = r.prize / 2;
        // Half by accuracy, half to the winner. Both halves together are always the prize.
        const int part = (half * x + (x + y) / 2) / (x + y);
        r.award[0] = part + (r.draw ? half / 2 : x > y ? half : 0);
        r.award[1] = r.prize - r.award[0];
        if (r.draw)
            r.award = {half, half};
    }
    if (!r.draw)
    {
        r.winner = x > y ? 1 : 2;
        ++teams[x > y ? 0 : 1].wins;
    }
    // Only tiebreakers can go on without end.
    undecided = r.kind == Challenge::tiebreak ? undecided + 1 : 0;
    for (int i : {0, 1})
        teams[i].score += r.award[i];
}

bool Session::over() const
{
    if (in() < (mode == Mode::save_show ? 1 : 2))
        return true;
    switch (mode)
    {
    case Mode::pass:
        if (counted >= rules.songs + int(members.size()))
            return true; // charts that give somebody no notes must not go on for ever
        return counted >= rules.songs &&
               std::all_of(members.begin(), members.end(),
                           [](auto &m) { return !m.in() || m.tally.out >= kLeastSong; });
    case Mode::duel:
    {
        auto &a = members[0], &b = members[1];
        return std::max(a.wins, b.wins) >= wins_needed() ||
               a.wins + a.losses + a.draws >= rules.best_of ||
               (Tie(rules.tie) == Tie::decide && undecided >= kMostDeciders);
    }
    case Mode::king:
        return rules.ending == 0   ? counted >= rules.rounds && !undecided
               : rules.ending == 1 ? std::any_of(members.begin(), members.end(),
                                                 [&](auto &m) { return m.record >= rules.target; })
               : rules.ending == 2 ? elapsed >= rules.minutes * 60
                                   : false;
    case Mode::last:
        return shared;
    case Mode::battle:
        if (representatives(0, 1).empty() || representatives(1, 1).empty())
            return true;
        return plan.empty() && (teams[0].score != teams[1].score || Tie(rules.tie) != Tie::decide ||
                                undecided >= kMostDeciders);
    case Mode::save_show:
    {
        const int target = rules.format == 0   ? 1
                           : rules.format == 1 ? 3
                           : rules.format == 2 ? 5
                                               : 0;
        return shared || (target > 0 && counted >= target);
    }
    case Mode::harmony:
        return counted >= std::max(1, rules.songs);
    case Mode::relay:
        return rules.format != 3 && counted >= std::max(1, rules.songs);
    }
    return true;
}
bool Session::advance()
{
    if (stage != Stage::results)
        return false;
    if (over())
        return go(Stage::finished);
    if (mode == Mode::battle && plan.empty())
        ++planned;
    go(Stage::song);
    draw_up();
    return true;
}
bool Session::finish()
{
    if (stage == Stage::loading || stage == Stage::playing || stage == Stage::paused ||
        !go(Stage::finished))
        return false;
    trouble.clear();
    // A round that never took place is no part of the result.
    if (round() && !round()->settled)
    {
        rounds.pop_back();
        --number;
    }
    return true;
}
bool Session::cancel()
{
    return go(Stage::cancelled);
}
bool Session::extend()
{
    if (stage != Stage::finished || mode != Mode::king || in() < 2)
        return false;
    rules.rounds = std::max(rules.rounds, counted) + int(members.size());
    for (auto &m : members)
        rules.target = std::max(rules.target, m.record + 1);
    rules.minutes = std::max(rules.minutes, elapsed / 60) + 15;
    awarded = false;
    go(Stage::song);
    // An ended round may have left singers of nobody's line.
    for (auto &m : members)
        enqueue(m.id);
    draw_up();
    return true;
}

void Session::withdraw(Id id)
{
    auto *m = member(id);
    if (!m || m->away)
        return;
    m->away = true;
    std::erase(queue, id);
    std::erase(tied, id);
    if (!active())
        return;
    auto *r = round();
    const bool waiting =
        stage == Stage::song || stage == Stage::intro || stage == Stage::interrupted;
    // While a song is on it ends first; the next round is drawn up without them.
    if (!waiting)
    {
        if (champion == id)
            champion = 0;
        return;
    }
    const auto *mine = r->of(id);
    const bool sings = mine && !mine->done;
    if (champion == id)
        champion = 0;
    if (in() < 2 ||
        (mode == Mode::battle && (representatives(0, 1).empty() || representatives(1, 1).empty())))
    {
        finish();
        return;
    }
    if (!sings)
        return;
    if (mode == Mode::king)
    {
        // The opponent did nothing wrong and is first in the line again.
        for (auto &c : r->cast)
            enqueue(c.id, true);
        rounds.pop_back();
        --number;
        trouble.clear();
        stage = Stage::song;
        draw_up();
        return;
    }
    if (mode == Mode::battle && !r->relay)
    {
        const int side = mine->side;
        Id other = 0;
        for (Id x : representatives(side, kMostSingers))
            if (!other && !r->of(x))
                other = x;
        for (auto &c : r->cast)
            if (c.id == id && other)
                c.id = other;
    }
    std::erase_if(r->cast, [id](auto &c) { return c.id == id && !c.done; });
    // The last two meet in the final, and nobody sings off or passes the microphone alone.
    const bool fresh = std::none_of(r->cast.begin(), r->cast.end(), [](auto &c) { return c.done; });
    if (fresh && mode != Mode::battle &&
        (r->cast.size() < 2 || (mode == Mode::last && in() == 2 && r->kind != Challenge::final)))
    {
        rounds.pop_back();
        --number;
        trouble.clear();
        stage = Stage::song;
        draw_up();
        return;
    }
    if (stage != Stage::song)
    {
        deal({});
        if (r->act_index() < 0)
        {
            trouble.clear();
            stage = Stage::results;
            settle();
        }
    }
}
void Session::rejoin(Id id)
{
    auto *m = member(id);
    if (!m || !m->away)
        return;
    m->away = false;
    // On stage right now: the end of the song says where they go.
    auto *r = round();
    const bool sings = r && !r->settled && r->of(id);
    if (mode == Mode::king && !sings)
        enqueue(id);
}
void Session::recover()
{
    if (stage == Stage::loading || stage == Stage::playing || stage == Stage::paused)
    {
        stage = Stage::interrupted;
        trouble = "GoldenNote was closed during this song";
    }
}

vector<Standing> Session::standings() const
{
    vector<const Member *> list;
    for (auto &m : members)
        list.push_back(&m);
    const auto value = [&](const Member &m) -> std::array<int, 3>
    {
        switch (mode)
        {
        case Mode::pass:
            return {m.tally.points(), 0, 0};
        case Mode::duel:
            return {m.wins, 0, 0};
        case Mode::battle:
            return {m.average(), m.turns, 0};
        case Mode::king:
            return {m.record, m.wins, -m.losses};
        case Mode::last:
            return {m.out ? m.out : 1000000, m.out ? 0 : m.lives, 0};
        case Mode::save_show:
        case Mode::harmony:
        case Mode::relay:
            return {m.tally.points(), m.turns, 0};
        }
        return {};
    };
    const auto ranked = [&](const Member &m)
    {
        if (mode == Mode::pass)
            return m.tally.out >= kLeastSong;
        return mode != Mode::battle || m.turns > 0;
    };
    std::stable_sort(list.begin(), list.end(),
                     [&](auto *a, auto *b)
                     {
                         if (ranked(*a) != ranked(*b))
                             return ranked(*a);
                         return value(*a) > value(*b);
                     });
    vector<Standing> out;
    for (auto *m : list)
    {
        Standing s{m->id, int(out.size()) + 1, 0};
        s.value = mode == Mode::last ? m->lives : value(*m)[0];
        if (!ranked(*m))
            s.rank = 0;
        else if (!out.empty() && value(*m) == value(*member(out.back().id)))
            s.rank = out.back().rank;
        out.push_back(s);
    }
    return out;
}
vector<Id> Session::winners() const
{
    vector<Id> out;
    if (is_cooperative(mode))
    {
        for (auto &m : members)
            if (m.in())
                out.push_back(m.id);
        return out;
    }
    if (mode == Mode::battle)
    {
        for (int i : {0, 1})
            if (teams[i].score >= teams[1 - i].score)
                out.push_back(i + 1);
        return out;
    }
    if (mode == Mode::last)
    {
        for (auto &m : members)
            if (m.in())
                out.push_back(m.id);
        return out;
    }
    if (mode == Mode::king && rules.ending == 1)
        for (auto &m : members)
            if (m.record >= rules.target)
                out.push_back(m.id);
    if (out.empty())
        for (auto &s : standings())
            if (s.rank == 1 && (mode != Mode::king || s.value > 0))
                out.push_back(s.id);
    return out;
}
int Session::final_rounds() const
{
    switch (mode)
    {
    case Mode::pass:
        return std::max(rules.songs, number);
    case Mode::duel:
        return std::max(rules.best_of, number);
    case Mode::battle:
        return std::max(planned, number);
    case Mode::king:
        return rules.ending == 0 ? std::max(rules.rounds, number) : 0;
    case Mode::last:
        break;
    case Mode::save_show:
    {
        const int target = rules.format == 0   ? 1
                           : rules.format == 1 ? 3
                           : rules.format == 2 ? 5
                                               : 0;
        return target > 0 ? std::max(target, number) : 0;
    }
    case Mode::harmony:
        return std::max(rules.songs, number);
    case Mode::relay:
        return rules.format == 3 ? 0 : std::max(rules.songs, number);
    }
    return 0;
}
Id Session::mvp(int team) const
{
    const Member *best = nullptr;
    for (auto &m : members)
        if (m.team == team && m.turns &&
            (!best || m.average() > best->average() ||
             (m.average() == best->average() && m.turns > best->turns)))
            best = &m;
    return best ? best->id : 0;
}
Id Session::steadiest() const
{
    const Member *best = nullptr;
    for (auto &m : members)
        if (m.turns > 1 && m.average() >= 4000 &&
            (!best || m.high - m.low < best->high - best->low))
            best = &m;
    return best ? best->id : 0;
}
vector<Id> Session::upcoming(std::size_t most) const
{
    vector<Id> out;
    for (Id id : queue)
        if (out.size() < most)
            out.push_back(id);
    return out;
}

bool Session::valid() const
{
    if (int(mode) < 0 || int(mode) >= kModes || int(stage) < 0 ||
        int(stage) > int(Stage::cancelled))
        return false;
    if (stage == Stage::setup)
        return true;
    const auto &r = rules;
    const auto in_range = [](int v, int lo, int hi) { return v >= lo && v <= hi; };
    if (!in_range(r.level, 0, 3) || !in_range(r.source, 0, 3) || !in_range(r.length, 0, 4) ||
        !in_range(r.style, 0, 2) || !in_range(r.section_s, 5, 60) ||
        !in_range(r.warning_s, 1, 30) || !in_range(r.grace_ms, 0, 5000) ||
        !in_range(r.songs, 1, 20) || !in_range(r.best_of, 1, 9) || !in_range(r.tie, 0, 2) ||
        !in_range(r.ending, 0, 3) || !in_range(r.limit, 0, 100) || !in_range(r.format, 0, 3) ||
        !in_range(r.lives, 0, 9) || !in_range(r.percent, 1, 90) || !in_range(r.battle, 0, 3) ||
        !in_range(r.custom, 1, 20) || !in_range(r.rounds, 1, 1000000) || r.language.size() > 256)
        return false;
    const std::size_t min_members = mode == Mode::save_show ? 1u : 2u;
    if (members.size() < min_members || members.size() > std::size_t(kMostSingers) || serial < 0 ||
        rounds.size() > kKeptRounds || (mode == Mode::duel && members.size() != 2))
        return false;
    std::set<Id> ids;
    for (auto &m : members)
        if (m.id <= 0 || !ids.insert(m.id).second || m.team < 0 || m.team > 1 || m.slot < -1 ||
            m.slot > 3)
            return false;
    const auto known = [&](Id id) { return !id || ids.count(id); };
    if (!known(champion) || !known(previous) || !std::all_of(queue.begin(), queue.end(), known) ||
        !std::all_of(tied.begin(), tied.end(), known))
        return false;
    for (int c : plan)
        if (!in_range(c, 0, kChallenges - 1))
            return false;
    for (auto &t : teams)
        if (t.name.empty() || t.name.size() > 48 || !in_range(t.color, 0, 5))
            return false;
    for (auto &x : rounds)
    {
        if (!in_range(int(x.kind), 0, kChallenges - 1) || !in_range(x.level, 0, 2) ||
            x.cast.size() > std::size_t(kMostSingers) ||
            x.acts.size() > std::size_t(kMostSingers) || (!x.cast.empty() && !known(x.captain)))
            return false;
        for (auto &c : x.cast)
            if (!ids.count(c.id) || !in_range(c.side, 0, 1) || !in_range(c.slot, 0, 3) ||
                !in_range(c.act, 0, int(std::max<std::size_t>(1, x.acts.size())) - 1) ||
                !in_range(c.track, 0, 8) || !in_range(c.points, 0, 10000))
                return false;
        for (auto &a : x.acts)
            if (a.curve.size() > std::size_t(kCurve))
                return false;
    }
    return !active() || !rounds.empty();
}
} // namespace hui::app::game
