// GoldenNote - Party games: turns within a song, and what the referee makes of the singing.
// Copyright (C) 2026 GoldenNote contributors
// SPDX-License-Identifier: GPL-3.0-or-later
#include "game_sim.hpp"
#include <gtest/gtest.h>
#include <map>
#include <set>

namespace hui::app::game
{
namespace
{
namespace k = ::karaoke;
struct Cutting
{
    k::Chart chart;
    k::PreparedSong song;
    vector<Phrase> lines;
    explicit Cutting(const Tune &t, std::size_t track = 0)
        : chart(k::parse_chart(chart_text("cut", t))),
          song(k::prepare_song(chart, track, k::Difficulty::Normal)),
          lines(phrases(chart, track, song))
    {
    }
};
void expect_sound(const Cutting &c, const vector<Section> &parts, int singers)
{
    ASSERT_FALSE(parts.empty());
    EXPECT_EQ(parts.size() % std::size_t(singers), 0u); // as many turns for everybody
    EXPECT_EQ(parts.front().first, 0u);
    EXPECT_EQ(parts.back().last, c.lines.size());
    double low = 1e9, high = 0;
    for (std::size_t i = 0; i < parts.size(); ++i)
    {
        auto &s = parts[i];
        EXPECT_LT(s.first, s.last); // never an empty turn
        double weight = 0;
        for (std::size_t l = s.first; l < s.last; ++l)
            weight += c.lines[l].weight;
        low = std::min(low, weight);
        high = std::max(high, weight);
        EXPECT_GT(weight, 0);
        if (!i)
            continue;
        EXPECT_EQ(parts[i - 1].last, s.first);
        EXPECT_FALSE(c.lines[s.first].joined);
        // No note sounds across a change.
        for (auto &n : c.song.notes)
            EXPECT_FALSE(n.start_s < s.from - 1e-6 && n.end_s > s.from + 1e-6);
    }
    EXPECT_LE(high, low * 4);
}

TEST(Turns, TwoToSixteenSingers)
{
    const Cutting c({.lines = 64});
    for (int style : {0, 1, 2})
        for (int n = 2; n <= 16; ++n)
        {
            Rules r;
            r.style = style;
            const auto parts = turns_for(c.lines, n, section_rules(r));
            expect_sound(c, parts, n);
            if (style == 1)
                for (auto &s : parts)
                    EXPECT_LE(s.last - s.first, 6u);
        }
}
TEST(Turns, ChangesGoIntoTheBreaks)
{
    // Twelve lines with a ten second break after the fifth: not in the middle, and still the
    // place to change.
    const Cutting c({.lines = 12, .gap_after = 5, .gap = 80});
    const auto parts = cut(c.lines, 2, {22, false, .8});
    ASSERT_EQ(parts.size(), 2u);
    EXPECT_EQ(parts[1].first, 5u);
    EXPECT_EQ(parts[1].open, parts[1].from); // time enough: nothing is taken off
    // Without a break the turns are equal, and the grace takes the first moments off.
    const Cutting even({.lines = 12});
    const auto halves = cut(even.lines, 2, {22, false, .8});
    EXPECT_EQ(halves[1].first, 6u);
    EXPECT_NEAR(halves[1].open - halves[0].to, .8, 1e-9);
}
TEST(Turns, ShortSongsSayHowManyFit)
{
    const Cutting c({.lines = 4, .notes = 6}); // about 14 s
    const auto rules = section_rules({});
    const int room = room_for(c.lines, 16, rules);
    EXPECT_GE(room, 2);
    EXPECT_LT(room, 5);
    EXPECT_TRUE(turns_for(c.lines, room + 1, rules).empty());
    EXPECT_FALSE(turns_for(c.lines, room, rules).empty());
    const Cutting tiny({.lines = 1, .notes = 2});
    EXPECT_LT(room_for(tiny.lines, 16, rules), 2);
    EXPECT_EQ(room_for({}, 16, rules), 0);
}
TEST(Turns, TempoChangesAndDuets)
{
    const Cutting tempo({.lines = 40, .tempo = true});
    ASSERT_EQ(tempo.chart.tempos.size() > 0, true);
    expect_sound(tempo, turns_for(tempo.lines, 4, section_rules({})), 4);
    // The second half is twice as fast; the turns are equal in seconds, not in lines.
    const auto parts = cut(tempo.lines, 2, {22, false, .8});
    EXPECT_LT(parts[0].last, 18u);
    const Cutting duet({.lines = 20, .duet = true}, 1);
    expect_sound(duet, turns_for(duet.lines, 3, section_rules({})), 3);
}
TEST(Turns, WordsAndHeldNotesStayWhole)
{
    string text = "#TITLE:a\n#ARTIST:b\n#BPM:120\n#VIDEO:v=PKfake10000\n";
    for (int l = 0; l < 8; ++l)
    {
        const int b = l * 60;
        // Every second line goes on with the syllable of the line before.
        text += ": " + std::to_string(b) + " 20 5 " + (l % 2 ? "~" : "la") +
                "\n: " + std::to_string(b + 22) + " 10 6 li\n: " + std::to_string(b + 34) +
                " 18 6 lo\n- " + std::to_string(b + 54) + "\n";
    }
    const auto chart = k::parse_chart(text + "E\n");
    const auto song = k::prepare_song(chart, 0, k::Difficulty::Normal);
    const auto lines = phrases(chart, 0, song);
    for (int n : {2, 4})
        for (auto &s : cut(lines, n, {22, false, .5}))
            EXPECT_EQ(s.first % 2, 0u);
    EXPECT_TRUE(cut(lines, 8, {22, false, .5}).empty()); // would cut four words in half
}
TEST(Turns, NobodyTwiceInARow)
{
    for (int n = 2; n <= 16; ++n)
    {
        Session dice;
        dice.seed = std::uint64_t(n);
        vector<Cast> cast(static_cast<std::size_t>(n));
        const auto order = turn_order(cast, std::size_t(n) * 6, true, dice);
        std::map<int, int> count;
        for (std::size_t i = 0; i < order.size(); ++i)
        {
            ++count[order[i]];
            if (i)
                EXPECT_NE(order[i], order[i - 1]);
        }
        for (auto &[who, times] : count)
            EXPECT_EQ(times, 6);
    }
    // Teams alternate, and the bigger one sends everybody.
    vector<Cast> cast(7);
    cast[5].side = cast[6].side = 1;
    Session dice;
    const auto order = turn_order(cast, 10, false, dice);
    std::set<int> seen(order.begin(), order.end());
    EXPECT_EQ(seen.size(), 7u);
    for (std::size_t i = 0; i < order.size(); ++i)
        EXPECT_EQ(cast[std::size_t(order[i])].side, int(i % 2));
}

struct Duel : testing::Test
{
    Evening e;
    vector<Id> ids;
    void SetUp() override
    {
        e.song("plain", {.lines = 10});
        e.song("gold", {.lines = 10, .golden = 5});
        e.song("broken", {.lines = 10, .gap_after = 5, .gap = 160});
        e.scan();
        ids = e.people(2);
    }
    void start(const string &song, int best_of = 1)
    {
        Rules r;
        r.best_of = best_of;
        ASSERT_TRUE(e.begin(Mode::duel, ids, r));
        ASSERT_TRUE(e.pick(song));
    }
};
TEST_F(Duel, EqualSingersStayInTheMiddle)
{
    start("plain");
    int furthest = 0;
    e.watch = [&](double)
    { furthest = std::max(furthest, std::abs(e.games().referee->advantage())); };
    ASSERT_TRUE(e.sing([](Id) { return partly(.7); }));
    EXPECT_LE(furthest, kTieMargin);
    EXPECT_TRUE(e.game().round()->draw);
    EXPECT_EQ(e.game().round()->acts[0].leads, 0);
}
TEST_F(Duel, PerfectAgainstSilence)
{
    start("plain");
    float last = 0;
    e.watch = [&](double)
    {
        const float m = e.games().referee->meter();
        EXPECT_GE(m, last); // it never moves towards silence
        EXPECT_LE(m, 1.f);
        last = m;
    };
    ASSERT_TRUE(e.sing([&](Id id) { return id == ids[0] ? good() : silent(); }));
    EXPECT_EQ(last, 1.f);
    auto &r = *e.game().round();
    EXPECT_EQ(r.winner, ids[0]);
    EXPECT_GE(r.side_points(0), 9990);
    EXPECT_EQ(r.side_points(1), 0);
    EXPECT_EQ(r.acts[0].curve.size(), std::size_t(kCurve));
    EXPECT_TRUE(std::is_sorted(r.acts[0].curve.begin(), r.acts[0].curve.end()));
    EXPECT_NEAR(r.acts[0].curve.back(), 10000, 10);
    // The ordinary score of a whole song, as karaoke would have given it.
    ASSERT_EQ(e.records.size(), 1u);
    EXPECT_EQ(e.records[0].id, ids[0]);
    EXPECT_GE(e.records[0].score, 9990);
    EXPECT_EQ(e.state().player(ids[0])->best.size(), 1u);
    EXPECT_TRUE(e.state().player(ids[1])->best.empty());
}
TEST_F(Duel, TheLeadChangesHands)
{
    start("plain");
    vector<int> leads;
    e.watch = [&](double)
    {
        for (auto &n : e.games().referee->news())
            if (n.event == Referee::Event::lead)
                leads.push_back(n.cast);
    };
    // The first sings the first 10 s, the second the rest, which is longer.
    ASSERT_TRUE(e.sing(
        [&](Id id) -> Voice
        {
            const bool first = id == ids[0];
            return [first](double t) -> std::optional<double>
            { return (t < 10) == first ? std::optional(0.) : std::nullopt; };
        }));
    EXPECT_EQ(e.game().round()->winner, ids[1]);
    EXPECT_EQ(e.game().round()->acts[0].leads, 1);
    EXPECT_EQ(leads, vector<int>{1});
}
TEST_F(Duel, GoldenNotesWeighTwiceAndOnlyOnce)
{
    start("gold");
    ASSERT_TRUE(e.sing([&](Id id) { return id == ids[0] ? good() : partly(.5); }));
    auto &c = e.game().round()->cast[0];
    // 60 notes of half a second, 12 of them golden: 24 s plain and 6 s double.
    EXPECT_EQ(c.tally.out, 36000000);
    EXPECT_EQ(c.tally.gold_out, 12000000);
    EXPECT_EQ(c.notes, 60);
    EXPECT_NEAR(double(c.tally.got), 36e6, 2e5);
    EXPECT_LE(c.points, 10000);
    // Somebody who gets just the golden ones has exactly their weight: a third.
    Evening other;
    other.song("gold", {.lines = 10, .golden = 5});
    other.scan();
    const auto two = other.people(2);
    ASSERT_TRUE(other.begin(Mode::duel, two));
    ASSERT_TRUE(other.pick("gold"));
    ASSERT_TRUE(other.sing(
        [&](Id id) -> Voice
        {
            if (id != two[0])
                return silent();
            return [&other](double t) -> std::optional<double>
            {
                string bytes;
                static const auto song = [&]
                {
                    other.read()("gold", bytes);
                    return k::prepare_song(k::parse_chart(bytes), 0, k::Difficulty::Normal);
                }();
                auto *n = k::note_at(song.notes, t);
                return n && n->type == k::NoteType::Golden ? std::optional(0.) : std::nullopt;
            };
        }));
    EXPECT_NEAR(other.game().round()->cast[0].points, 3333, 60);
}
TEST_F(Duel, BreaksMoveNothing)
{
    start("broken");
    std::optional<int> in_break;
    bool checked = false;
    e.watch = [&](double t)
    {
        // Line five ends at 1 + 5 * 3.5 - .5 = 18 s; the next starts 20 s later.
        if (t > 23 && t < 37)
        {
            const int now = e.games().referee->advantage();
            EXPECT_EQ(now, in_break.value_or(now));
            in_break = now;
            checked = true;
        }
    };
    // Both hum on through the break.
    ASSERT_TRUE(e.sing([&](Id id) { return id == ids[0] ? good() : partly(.8); }));
    EXPECT_TRUE(checked);
}
TEST_F(Duel, NoiseIsNoAdvantage)
{
    start("plain");
    // Seven semitones off most of the time, right now and then by chance.
    ASSERT_TRUE(e.sing(
        [&](Id id) -> Voice
        {
            if (id == ids[0])
                return silent();
            return
                [](double t) -> std::optional<double> { return std::fmod(t, .5) < .07 ? 0. : 5.5; };
        }));
    EXPECT_EQ(e.game().round()->side_points(1), 0);
    EXPECT_TRUE(e.game().round()->draw);
}
TEST_F(Duel, FrameRateAndDelaysDecideNothing)
{
    vector<std::array<int, 2>> got;
    struct Case
    {
        double step;
        std::array<int, 4> delay, late;
    };
    for (auto &c : {Case{.016, {280, 280, 280, 280}, {0, 0, 0, 0}},
                    Case{.033, {280, 280, 280, 280}, {0, 0, 0, 0}},
                    Case{.007, {120, 450, 280, 280}, {0, 0, 0, 0}},
                    Case{.016, {300, 90, 280, 280}, {40, 180, 0, 0}}})
    {
        e.step = c.step;
        e.delay_ms = c.delay;
        e.late_ms = c.late;
        start("plain");
        ASSERT_TRUE(e.sing([&](Id id) { return partly(id == ids[0] ? .8 : .6); }));
        got.push_back({e.game().round()->side_points(0), e.game().round()->side_points(1)});
        e.game().advance();
    }
    for (auto &g : got)
    {
        EXPECT_NEAR(g[0], got[0][0], 60);
        EXPECT_NEAR(g[1], got[0][1], 60);
        EXPECT_GT(g[0], g[1] + 1000);
    }
}
TEST_F(Duel, ALostMicrophoneCostsNobody)
{
    start("plain");
    int lost = 0, back = 0;
    e.watch = [&](double)
    {
        for (auto &n : e.games().referee->news())
        {
            lost += n.event == Referee::Event::lost;
            back += n.event == Referee::Event::back;
        }
    };
    e.trouble = [](double t, auto &mics)
    {
        // Frames stop two seconds before the game notices, as a phone does.
        mics[1] = t > 12 && t < 20 ? audio::VoiceState::none : audio::VoiceState::connected;
    };
    ASSERT_TRUE(e.sing([](Id) { return good(); }));
    EXPECT_EQ(lost, 1);
    EXPECT_EQ(back, 1);
    auto &r = *e.game().round();
    EXPECT_TRUE(r.draw); // eight seconds less for both
    EXPECT_GE(r.side_points(1), 9990);
    EXPECT_EQ(r.cast[0].tally.out, r.cast[1].tally.out);
    EXPECT_LT(r.cast[0].tally.out, 24000000);
    // Not an ordinary performance for whoever was cut off.
    ASSERT_EQ(e.records.size(), 1u);
    EXPECT_EQ(e.records[0].id, ids[0]);
}
TEST_F(Duel, GoneForMostOfTheSongIsNoResult)
{
    start("plain");
    e.trouble = [](double t, auto &mics)
    { mics[1] = t > 5 ? audio::VoiceState::none : audio::VoiceState::connected; };
    EXPECT_FALSE(e.sing([](Id) { return good(); }));
    EXPECT_EQ(e.game().stage, Stage::interrupted);
    EXPECT_EQ(e.game().counted, 0);
    EXPECT_TRUE(e.records.empty());
    EXPECT_TRUE(e.state().player(ids[0])->best.empty());
    e.trouble = {};
    ASSERT_TRUE(e.game().retry());
    ASSERT_TRUE(e.sing([&](Id id) { return id == ids[0] ? good() : partly(.5); }));
    EXPECT_EQ(e.game().member(ids[0])->wins, 1);
}
TEST_F(Duel, MutedIsSilence)
{
    start("plain");
    e.trouble = [](double t, auto &mics)
    { mics[1] = t > 8 ? audio::VoiceState::muted : audio::VoiceState::connected; };
    ASSERT_TRUE(e.sing([](Id) { return good(); }));
    EXPECT_EQ(e.game().round()->winner, ids[0]);
}
TEST_F(Duel, ARestartStartsFromNothing)
{
    start("plain");
    ASSERT_TRUE(e.sing([&](Id id) { return partly(id == ids[0] ? .9 : .6); }, 1e9, 15));
    auto &r = *e.game().round();
    EXPECT_EQ(r.cast[0].notes, 60);
    EXPECT_EQ(r.cast[0].tally.out, 30000000);
    EXPECT_EQ(e.state().player(ids[0])->count, 1);
}

struct Pass : testing::Test
{
    Evening e;
    vector<Id> ids;
    void prepare(int n, Rules r = {}, Tune tune = {.lines = 36})
    {
        e.song("long", tune);
        e.scan();
        ids = e.people(n);
        ASSERT_TRUE(e.begin(Mode::pass, ids, r));
        ASSERT_TRUE(e.pick("long"));
    }
};
TEST_F(Pass, OnlyTheOwnPartCounts)
{
    prepare(4);
    // Everybody sings all the time on one microphone, but only the third one well.
    ASSERT_TRUE(e.sing([&](Id id) { return id == ids[2] ? good() : partly(.5); }));
    auto &r = *e.game().round();
    std::int64_t all = 0;
    for (auto &c : r.cast)
    {
        EXPECT_GT(c.sections, 0);
        EXPECT_GT(c.tally.out, kLeastSong);
        all += c.tally.out;
        // Half of every note, less the attack's grace: 190 of 440 ms.
        EXPECT_NEAR(c.points, c.id == ids[2] ? 10000 : 4318, 100);
        EXPECT_EQ(c.standard, -1);
    }
    EXPECT_LT(all, 108000000); // the grace took some off
    EXPECT_GT(all, 90000000);
    e.game().advance();
    EXPECT_EQ(e.game().winners(), vector<Id>{ids[2]});
    // Parts of a song are no ordinary performance.
    EXPECT_TRUE(e.records.empty());
    for (Id id : ids)
        EXPECT_EQ(e.state().player(id)->count, 0);
}
TEST_F(Pass, OwnMicrophonesAndOutsidersAreNotHeard)
{
    Rules r;
    r.own_mics = 1;
    e.mics = 4;
    prepare(4, r);
    // Here the others' microphones are open while somebody has their turn.
    std::set<int> slots;
    e.watch = [&](double t)
    {
        int on = 0;
        for (int s = 0; s < 4; ++s)
            if (const int c = e.games().referee->singer_of(s, t); c >= 0)
            {
                ++on;
                slots.insert(s);
            }
        EXPECT_EQ(on, 1);
    };
    ASSERT_TRUE(e.sing([&](Id id) { return id == ids[0] ? silent() : good(); }));
    EXPECT_EQ(slots.size(), 4u);
    EXPECT_EQ(e.game().round()->of(ids[0])->points, 0);
    EXPECT_GE(e.game().round()->of(ids[1])->points, 9900);
}
TEST_F(Pass, LongerPartsAreNoAdvantage)
{
    // Lines of very different weight, the same singing.
    Tune t{.lines = 40, .notes = 6, .gap_after = 9, .gap = 100};
    prepare(5, {}, t);
    ASSERT_TRUE(e.sing([](Id) { return partly(.6); }));
    int low = 10000, high = 0;
    for (auto &c : e.game().round()->cast)
    {
        low = std::min(low, c.points);
        high = std::max(high, c.points);
    }
    EXPECT_LT(high - low, 700);
}
TEST_F(Pass, LateSamplesStayWithWhoSangThem)
{
    e.delay_ms[0] = 450;
    e.late_ms[0] = 180;
    prepare(3);
    ASSERT_TRUE(e.sing([&](Id id) { return id == ids[1] ? silent() : good(); }));
    EXPECT_EQ(e.game().round()->of(ids[1])->points, 0);
    EXPECT_GE(e.game().round()->of(ids[0])->points, 9950);
    EXPECT_GE(e.game().round()->of(ids[2])->points, 9950);
}
TEST_F(Pass, TheChangeIsAnnouncedInTime)
{
    Rules r;
    r.warning_s = 5;
    r.style = 2;
    prepare(4, r);
    vector<std::pair<int, double>> seen; // who, and how early
    int steps = 0;
    double before = 0;
    e.watch = [&](double t)
    {
        auto &ref = *e.games().referee;
        auto h = ref.handover(t);
        if (!h)
        {
            before = 0;
            return;
        }
        EXPECT_LE(h->in, 5.);
        EXPECT_GT(h->in, 0.);
        if (before > 0 && h->in < before)
            ++steps;
        if (before == 0)
            seen.emplace_back(h->cast, h->in);
        before = h->in;
    };
    ASSERT_TRUE(e.sing([](Id) { return good(); }));
    // The first singer is announced by the introduction, the others by the countdown.
    EXPECT_GE(seen.size(), 4u);
    seen.erase(seen.begin());
    for (auto &[who, in] : seen)
        EXPECT_GT(in, 4.9) << who;
    EXPECT_GT(steps, 500);
}
TEST_F(Pass, GraceIsTakenOffBothSides)
{
    for (int grace : {0, 1500})
    {
        Evening x;
        x.song("long", {.lines = 36});
        x.scan();
        const auto people = x.people(2);
        Rules r;
        r.grace_ms = grace;
        ASSERT_TRUE(x.begin(Mode::pass, people, r));
        ASSERT_TRUE(x.pick("long"));
        // The incoming singer misses the first second after every change.
        double since = 0;
        int turn = -1;
        x.watch = [&](double t)
        {
            const int now = x.games().referee->section_at(t);
            if (now != turn)
            {
                turn = now;
                since = t;
            }
        };
        ASSERT_TRUE(x.sing(
            [&](Id) -> Voice
            {
                return [&](double t) -> std::optional<double> {
                    return turn > 0 && t >= since && t < since + 1 ? std::nullopt
                                                                   : std::optional(0.);
                };
            }));
        const auto &c = x.game().round()->cast[1];
        if (grace)
            EXPECT_GE(c.points, 9950);
        else
            EXPECT_LT(c.points, 9900);
    }
}
TEST_F(Pass, SongsThatDoNotFitAreRefusedWithAReason)
{
    prepare(6);
    Evening x;
    x.song("tiny", {.lines = 1, .notes = 5});
    x.song("short", {.lines = 5});
    x.scan();
    const auto people = x.people(6);
    ASSERT_TRUE(x.begin(Mode::pass, people));
    const auto why = x.games().choose(x.state(), *x.library, "tiny", x.read());
    EXPECT_NE(why.find("too short"), string::npos) << why;
    EXPECT_EQ(x.game().stage, Stage::song);
    EXPECT_FALSE(x.games().choose(x.state(), *x.library, "nowhere", x.read()).empty());
    // Fewer sing in a short song; the others come with the next one.
    ASSERT_TRUE(x.pick("short"));
    EXPECT_LT(x.game().round()->cast.size(), 6u);
    EXPECT_GE(x.game().round()->cast.size(), 2u);
}
TEST_F(Pass, DuetsUseThePartWithMoreToSing)
{
    prepare(3, {}, {.lines = 30, .duet = true});
    ASSERT_TRUE(e.sing([](Id) { return good(); }));
    for (auto &c : e.game().round()->cast)
        EXPECT_EQ(c.track, e.game().round()->cast[0].track);
}
} // namespace
} // namespace hui::app::game
