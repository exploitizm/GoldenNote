// GoldenNote - Song setup.
// Copyright (C) 2026 GoldenNote contributors
// SPDX-License-Identifier: GPL-3.0-or-later

#include "app/song_setup_model.hpp"
#include <gtest/gtest.h>

namespace
{
using namespace hui::app;
using hui::ui::MicState;
using karaoke::Difficulty;
constexpr auto live = MicState::connected, muted = MicState::muted, none = MicState::none;
const MicStatus one{{live, none}}, two{{live, live}};
class Setup : public testing::Test
{
  protected:
    SongSetupModel model;
    karaoke::SongInfo song;
    void check(bool first, bool second, size_t a = 0, size_t b = 0,
               Difficulty difficulty = Difficulty::Normal)
    {
        const auto &parts = model.parts();
        EXPECT_EQ(parts[0].on, first);
        EXPECT_EQ(parts[1].on, second);
        EXPECT_EQ(parts[0].track, a);
        EXPECT_EQ(parts[1].track, b);
        for (size_t i = 0; i < parts.size(); ++i)
        {
            if (i >= 2)
                EXPECT_FALSE(parts[i].on);
            EXPECT_EQ(parts[i].difficulty, difficulty);
        }
    }
};

TEST_F(Setup, MicChangesPreserveChoices)
{
    model.begin(song, Difficulty::Normal, one);
    check(true, false);
    EXPECT_FALSE(model.toggle(0));
    EXPECT_FALSE(model.toggle(1));
    model.sync(two);
    check(true, true);
    model.sync(one);
    check(true, false);
    model.sync({{live, muted}});
    check(true, true);
    EXPECT_TRUE(model.toggle(1));
    model.sync(one);
    model.sync(two);
    check(true, false);
    model.sync({{none, live}});
    check(true, false);
    EXPECT_TRUE(model.sing_along());
    model.begin(song, Difficulty::Normal, two);
    check(true, false);
    EXPECT_TRUE(model.toggle(1));
    EXPECT_TRUE(model.toggle(0));
    EXPECT_FALSE(model.toggle(1));
    model.sync(one);
    check(true, false);
    model.sync(two);
    check(false, true);
}
TEST_F(Setup, NoMicAndMuted)
{
    model.begin(song, Difficulty::Normal, {});
    EXPECT_TRUE(model.sing_along());
    EXPECT_FALSE(model.toggle(0));
    EXPECT_FALSE(model.toggle(1));
    check(true, false);
    model.sync({{none, muted}});
    EXPECT_FALSE(model.sing_along());
    check(false, true);
    model.sync({});
    check(true, false);
}
TEST_F(Setup, DuetAndExtraTracks)
{
    song.duet = true;
    song.singers = {"Sky", "", "Sea"};
    model.begin(song, Difficulty::Normal, one);
    check(true, false, 0, 1);
    EXPECT_EQ(model.name(0), "Sky");
    EXPECT_TRUE(model.change_part(0));
    EXPECT_EQ(model.name(0), "Part 2");
    check(true, false, 1, 1);
    EXPECT_FALSE(model.change_part(1)); // not there
    model.sync(two);
    check(true, true, 1, 0); // the second one takes the part nobody sings
    EXPECT_TRUE(model.change_part(1));
    check(true, true, 1, 1); // and may sing the same
    model.sync(one);
    model.sync(two);
    check(true, true, 1, 1); // also after being away
    EXPECT_TRUE(model.change_part(1));
    check(true, true, 1, 0);
    EXPECT_TRUE(model.adjust(1));
    EXPECT_FALSE(model.adjust(1));
    check(true, true, 1, 0, Difficulty::Hard);
    model.begin(song, Difficulty::Hard, two);
    check(true, true, 0, 1, Difficulty::Hard);
    model.begin({}, Difficulty::Easy, two);
    EXPECT_FALSE(model.adjust(-1));
    EXPECT_FALSE(model.change_part(0));
    check(true, true, 0, 0, Difficulty::Easy);
}
MicStatus mics(unsigned set)
{
    MicStatus status;
    for (size_t i = 0; i < kMaxSingers; ++i)
        status.singer[i] = set >> i & 1 ? live : none;
    return status;
}
unsigned singing(const SongSetupModel &model)
{
    unsigned set = 0;
    for (size_t i = 0; i < kMaxSingers; ++i)
        set |= unsigned(model.parts()[i].on) << i;
    return set;
}
TEST_F(Setup, EverySetOfInputsSingsAndLeaves)
{
    for (bool duet : {false, true})
        for (unsigned from = 0; from < 16; ++from)
            for (unsigned to = 0; to < 16; ++to)
            {
                song.duet = duet;
                model.begin(song, Difficulty::Normal, mics(from));
                EXPECT_EQ(singing(model), from ? from : 1u);
                EXPECT_EQ(model.sing_along(), from == 0);
                const auto before = model.parts();
                model.sync(mics(to));
                EXPECT_EQ(singing(model), to ? to : 1u);
                EXPECT_EQ(model.sing_along(), to == 0);
                // Nobody's part changes because somebody else comes or goes.
                for (size_t i = 0; i < kMaxSingers; ++i)
                    if (from >> i & 1)
                        EXPECT_EQ(model.parts()[i].track, before[i].track);
                model.sync(mics(from));
                for (size_t i = 0; i < kMaxSingers; ++i)
                    if (from >> i & 1)
                        EXPECT_EQ(model.parts()[i].track, before[i].track);
                // A solo has one part; two or more share out the parts of a duet.
                unsigned tracks = 0;
                for (const auto &p : before)
                    if (p.on)
                        tracks |= 1u << p.track;
                if (!duet)
                    EXPECT_EQ(tracks, 1u);
                else if (from & (from - 1))
                    EXPECT_EQ(tracks, 3u);
            }
}
TEST_F(Setup, DuetDefaultsAndAllSixteenChoices)
{
    song.duet = true;
    for (unsigned wanted = 0; wanted < 16; ++wanted)
    {
        model.begin(song, Difficulty::Normal, mics(15));
        for (size_t i = 0; i < kMaxSingers; ++i)
            EXPECT_EQ(model.parts()[i].track, i % 2);
        for (size_t i = 0; i < kMaxSingers; ++i)
            if (model.parts()[i].track != (wanted >> i & 1))
                EXPECT_TRUE(model.change_part(i));
        // Phones drop out and come back, one after another and all together.
        for (unsigned left : {14u, 12u, 8u, 0u, 5u, 15u})
            model.sync(mics(left));
        for (size_t i = 0; i < kMaxSingers; ++i)
        {
            EXPECT_TRUE(model.parts()[i].on);
            EXPECT_EQ(model.parts()[i].track, wanted >> i & 1);
        }
    }
}
TEST_F(Setup, AnyOfFourMayStaySilentButNotAll)
{
    for (unsigned wanted = 1; wanted < 16; ++wanted)
    {
        model = {};
        model.begin(song, Difficulty::Normal, mics(15));
        for (size_t i = 0; i < kMaxSingers; ++i)
            if (!(wanted >> i & 1))
                EXPECT_TRUE(model.toggle(i));
        EXPECT_EQ(singing(model), wanted);
        for (size_t i = 0; i < kMaxSingers; ++i)
            EXPECT_EQ(model.can_toggle(i), wanted != 1u << i);
        model.begin(song, Difficulty::Normal, mics(15));
        EXPECT_EQ(singing(model), wanted); // kept for the next song
        for (size_t i = 0; i < kMaxSingers; ++i)
            model.enable(i);
        model.sync(mics(15));
        EXPECT_EQ(singing(model), 15u);
    }
    model.begin(song, Difficulty::Normal, mics(6));
    EXPECT_FALSE(model.toggle(0)); // no input
    EXPECT_FALSE(model.toggle(4));
    EXPECT_FALSE(model.change_part(1)); // a solo
}
TEST_F(Setup, InARoomThePlaceCountsAndNotTheMicrophone)
{
    // Three have a place in the room; the fourth phone came while the song was prepared.
    model.set_roster(SongSetupModel::Roster{true, true, true, false});
    model.begin(song, Difficulty::Normal, mics(15));
    EXPECT_EQ(singing(model), 7u);
    EXPECT_FALSE(model.can_toggle(3));
    EXPECT_TRUE(model.toggle(1));
    EXPECT_EQ(singing(model), 5u);
    // Phones go and come: nobody is turned off or on by that.
    for (unsigned left : {1u, 0u, 8u, 15u})
    {
        model.sync(mics(left));
        EXPECT_EQ(singing(model), 5u);
    }
    // Whose phone is gone can be turned off, but one stays on, and the fourth doesn't count.
    model.sync(mics(8));
    EXPECT_TRUE(model.toggle(0));
    EXPECT_EQ(singing(model), 4u);
    EXPECT_FALSE(model.toggle(2));
    EXPECT_TRUE(model.toggle(1));
    EXPECT_EQ(singing(model), 6u);
    // A room in which only the second place is ours.
    model.set_roster(SongSetupModel::Roster{false, true, false, false});
    model.sync(mics(0));
    EXPECT_EQ(singing(model), 2u);
    EXPECT_FALSE(model.toggle(1));
    // At home it's the microphone again.
    model.set_roster(std::nullopt);
    model.sync(mics(2));
    EXPECT_EQ(singing(model), 2u);
    model.sync(mics(0));
    EXPECT_TRUE(model.sing_along());
}
} // namespace
