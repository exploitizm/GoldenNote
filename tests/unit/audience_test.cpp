// GoldenNote - Phase 3E Audience Participation, Live Voting & Spectator Challenges Unit Tests.
// Copyright (C) 2026 GoldenNote contributors
// SPDX-License-Identifier: GPL-3.0-or-later

#include "app/audience.hpp"
#include "app/championship_host.hpp"
#include "app/party.hpp"
#include "app/party_controller.hpp"
#include "game_sim.hpp"
#include "karaoke/file_system.hpp"

#include <gtest/gtest.h>

#include <algorithm>
#include <map>
#include <string>
#include <vector>

namespace
{
using namespace hui::app;
using namespace hui::app::audience;

struct MemFS final : ::karaoke::FileSystem
{
    std::map<std::string, std::string> files;
    bool stat(const std::string &, ::karaoke::FileInfo &) override
    {
        return false;
    }
    bool list_directory(const std::string &, std::vector<::karaoke::DirEntry> &) override
    {
        return false;
    }
    bool read_file(const std::string &path, std::size_t, std::string &out) override
    {
        auto it = files.find(path);
        if (it == files.end())
            return false;
        out = it->second;
        return true;
    }
    bool write_file_atomic(const std::string &path, std::string_view data) override
    {
        files[path] = std::string(data);
        return true;
    }
    bool make_directory(const std::string &) override
    {
        return true;
    }
    bool remove_file(const std::string &path) override
    {
        return files.erase(path) > 0;
    }
};

// ---- 3.1 Spectator Mode & Default Off Behaviour ----

TEST(AudiencePhase3E, DefaultOffPreservesExistingPartyAndKeepsSpectatorsOutOfSchedules)
{
    party::State s;
    s.begin();
    EXPECT_FALSE(s.audience.settings.enabled);
    EXPECT_FALSE(s.audience.has_persisted_data());

    const auto a = s.create("Alice", false);
    const auto b = s.create("Bob", false);
    const auto sp = s.create("SpectatorSam", true);
    s.player(a)->here = true;
    s.player(b)->here = true;
    s.player(sp)->here = true;
    s.player(sp)->spectator = true;

    // Reactions & polls rejected while master toggle is off
    EXPECT_FALSE(s.audience.submit_reaction(sp, ReactionKind::applause, 3).empty());
    EXPECT_FALSE(s.audience.open_challenge_poll(s.session, game::Mode::duel, 0, false));

    // Championship suggestion excludes spectators
    champ::Host ch;
    ch.suggest(s);
    EXPECT_EQ(ch.draft.ids.size(), 2u);
    EXPECT_EQ(std::find(ch.draft.ids.begin(), ch.draft.ids.end(), sp), ch.draft.ids.end());
    (void)a;
    (void)b;
}

// ---- 3.2 Live Reactions & 3.6 Crowd Energy ----

TEST(AudiencePhase3E, LiveReactionsRateLimitCoalescingQuietModeAndCrowdEnergyNormalization)
{
    party::State s;
    s.begin();
    s.audience.settings.enabled = true;
    auto &aud = s.audience;

    // Single guest can send up to 4 reactions in a 5-second window, 5th is throttled
    for (int i = 0; i < 4; ++i)
        EXPECT_TRUE(aud.submit_reaction(10, ReactionKind::applause, 8).empty());
    EXPECT_FALSE(aud.submit_reaction(10, ReactionKind::applause, 8).empty());
    EXPECT_EQ(aud.total_accepted_reactions, 4);
    EXPECT_EQ(aud.dropped_reactions, 1);
    // Coalesced into 1 burst of count 4
    ASSERT_EQ(aud.bursts.size(), 1u);
    EXPECT_EQ(aud.bursts[0].count, 4);
    // Single guest cannot max out an 8-person room's crowd energy (capped <= 350 pm)
    EXPECT_LE(aud.crowd_energy_pm, 350);

    // Muted guest is blocked
    aud.set_muted(11, true);
    EXPECT_FALSE(aud.submit_reaction(11, ReactionKind::fire, 8).empty());
    aud.set_muted(11, false);
    EXPECT_TRUE(aud.submit_reaction(11, ReactionKind::fire, 8).empty());

    // Advance 6 seconds: bursts expire (TTL 3s), rate window resets, energy decays smoothly
    aud.tick(6000, 8);
    EXPECT_TRUE(aud.bursts.empty());
    EXPECT_LT(aud.crowd_energy_pm, 200);
    EXPECT_TRUE(aud.submit_reaction(10, ReactionKind::star, 8).empty());

    // Quiet mode hides/resets crowd energy and stops creating TV bursts
    aud.settings.quiet_mode = true;
    aud.tick(100, 8);
    EXPECT_EQ(aud.crowd_energy_pm, 0);
    const std::size_t before = aud.bursts.size();
    EXPECT_TRUE(aud.submit_reaction(10, ReactionKind::heart, 8).empty());
    EXPECT_EQ(aud.bursts.size(), before);
}

namespace
{
// Every guest reacts once per `every_ms`, evenly spread, at 60 fps. Returns the lowest energy
// seen after the first `settle_ms`.
int crowd(audience::State &aud, int guests, int room, int every_ms, int total_ms, int settle_ms)
{
    int lowest = 1000;
    std::vector<int> next(std::size_t(guests), 0);
    for (int g = 0; g < guests; ++g)
        next[std::size_t(g)] = every_ms * g / guests;
    for (int now = 0; now < total_ms; now += 16)
    {
        for (int g = 0; g < guests; ++g)
            if (now >= next[std::size_t(g)])
            {
                EXPECT_TRUE(aud.submit_reaction(10 + g, ReactionKind::fire, room).empty());
                next[std::size_t(g)] += every_ms;
            }
        aud.tick(16, room);
        if (now >= settle_ms)
            lowest = std::min(lowest, aud.crowd_energy_pm);
    }
    return lowest;
}
} // namespace

TEST(AudiencePhase3E, AudienceBuzzFillsForABusyRoomAndHoldsBetweenTaps)
{
    // Seven of eight guests tapping every 2.3 seconds, as in the recorded party.
    {
        party::State s;
        s.begin();
        s.audience.settings.enabled = true;
        EXPECT_GE(crowd(s.audience, 7, 8, 2300, 14000, 8000), 600);
        // The room goes quiet: down smoothly, and hidden once the 12 s window is over.
        const int peak = s.audience.crowd_energy_pm;
        s.audience.tick(1000, 8);
        EXPECT_EQ(s.audience.crowd_energy_pm, peak - 80);
        for (int i = 0; i < 1000; ++i)
            s.audience.tick(16, 8);
        EXPECT_EQ(s.audience.crowd_energy_pm, 0);
    }
    // One guest in a full room: never hidden between taps, never above the cap.
    {
        party::State s;
        s.begin();
        s.audience.settings.enabled = true;
        EXPECT_GT(crowd(s.audience, 1, 8, 4000, 30000, 0), 0);
        EXPECT_LE(s.audience.crowd_energy_pm, 350);
    }
    // The same decay at 60 and 240 frames per second.
    for (const int dt : {4, 16})
    {
        party::State s;
        s.begin();
        s.audience.settings.enabled = true;
        for (int g = 0; g < 4; ++g)
            EXPECT_TRUE(s.audience.submit_reaction(10 + g, ReactionKind::star, 4).empty());
        const int before = s.audience.crowd_energy_pm;
        for (int now = 0; now < 2000; now += dt)
            s.audience.tick(dt, 4);
        EXPECT_NEAR(s.audience.crowd_energy_pm, before - 160, 1);
    }
}

// ---- 3.3 Audience Voting: Privacy, Self-Vote, Change-Before-Close, Ties, Late Ballots ----

TEST(AudiencePhase3E, AudienceVotingEnforcesSelfVoteChangeBeforeCloseTiesAndPrivacy)
{
    party::State s;
    s.begin();
    const auto p1 = s.create("Alice", false);
    const auto p2 = s.create("Bob", false);
    const auto g1 = s.create("Guest1", true);
    const auto g2 = s.create("Guest2", true);
    s.audience.settings.enabled = true;

    vector<PollOption> opts;
    PollOption o1;
    o1.label = "Alice";
    o1.subject_id = p1;
    o1.blocked_voters = {p1};
    PollOption o2;
    o2.label = "Bob";
    o2.subject_id = p2;
    o2.blocked_voters = {p2};
    opts.push_back(o1);
    opts.push_back(o2);

    ASSERT_TRUE(s.audience.open_favourite_poll(s.session, PollKind::favourite_singer,
                                               "Favourite singer?", std::move(opts), 20));
    const int pid = s.audience.active_poll.poll_id;

    // Self-vote rejected
    EXPECT_FALSE(s.audience.submit_vote(p1, pid, 1).empty());
    // Stale poll ID rejected
    EXPECT_FALSE(s.audience.submit_vote(g1, pid + 99, 1).empty());
    // Invalid option rejected
    EXPECT_FALSE(s.audience.submit_vote(g1, pid, 99).empty());

    // Valid vote + change before close (one ballot per identity)
    EXPECT_TRUE(s.audience.submit_vote(g1, pid, 1).empty());
    EXPECT_EQ(s.audience.active_poll.options[0].votes, 1);
    EXPECT_TRUE(s.audience.submit_vote(g1, pid, 2).empty());
    EXPECT_EQ(s.audience.active_poll.options[0].votes, 0);
    EXPECT_EQ(s.audience.active_poll.options[1].votes, 1);
    EXPECT_EQ(s.audience.active_poll.total_votes(), 1);

    // Privacy check: phone JSON for g2 must NOT contain g1's ballot!
    const std::string pj_g2 = s.audience.phone_json(s, g2, false);
    EXPECT_NE(pj_g2.find("\"myVote\":0"), std::string::npos);
    const std::string pj_g1 = s.audience.phone_json(s, g1, false);
    EXPECT_NE(pj_g1.find("\"myVote\":2"), std::string::npos);

    // Tie: g2 votes for option 1 -> 1-1 tie -> shared tie on close
    EXPECT_TRUE(s.audience.submit_vote(g2, pid, 1).empty());
    ASSERT_TRUE(s.audience.tick(21000, 4)); // Auto-closes at 20s boundary
    EXPECT_EQ(s.audience.active_poll.state, PollState::settled);
    EXPECT_EQ(s.audience.active_poll.tied_option_ids.size(), 2u);
    EXPECT_EQ(s.audience.active_poll.winner_option_id, 0);

    // Late ballot after close rejected
    EXPECT_FALSE(s.audience.submit_vote(p2, pid, 1).empty());
}

// ---- 3.4 Audience Song Choice & 3.5 Audience Challenges ----

TEST(AudiencePhase3E, SongChoiceRespectsMysteryAndChallengesApplyOnceWithRevalidation)
{
    game::Evening env;
    for (int i = 0; i < 4; ++i)
    {
        game::Tune t;
        t.lines = 6;
        t.notes = 4;
        env.song("aud_song_" + std::to_string(i), t);
    }
    env.scan();
    auto ids = env.people(4);
    auto &s = env.state();
    s.audience.settings.enabled = true;
    s.audience.settings.song_choice = true;
    s.audience.settings.challenges = true;

    // Song choice MUST be blocked while Mystery Song is active!
    EXPECT_FALSE(s.audience.open_song_choice_poll(s.session, s, *env.library, {}, 2, true, 15));

    // Normal song choice opens with 4 candidates, settles, and consumes once
    ASSERT_TRUE(s.audience.open_song_choice_poll(s.session, s, *env.library, {}, 2, false, 15));
    const int spid = s.audience.active_poll.poll_id;
    ASSERT_EQ(s.audience.active_poll.options.size(), 4u);
    const std::string expected_song = s.audience.active_poll.options[1].song_id;
    EXPECT_TRUE(s.audience.submit_vote(ids[0], spid, 2).empty());
    ASSERT_TRUE(s.audience.close_and_settle_poll(env.library.get()));

    std::string chosen;
    EXPECT_TRUE(s.audience.consume_pending_song(*env.library, chosen));
    EXPECT_EQ(chosen, expected_song);
    // Consumed once only!
    EXPECT_FALSE(s.audience.consume_pending_song(*env.library, chosen));

    // Challenge poll always includes Normal Play as option 1, respects locked events, and applies
    // once
    EXPECT_FALSE(s.audience.open_challenge_poll(s.session, game::Mode::duel, 0, true, 15));
    ASSERT_TRUE(s.audience.open_challenge_poll(s.session, game::Mode::duel, 0, false, 15));
    EXPECT_EQ(s.audience.active_poll.options[0].modifier_mask, 0u);
    const int cpid = s.audience.active_poll.poll_id;
    EXPECT_TRUE(s.audience.submit_vote(ids[1], cpid, 2).empty());
    ASSERT_TRUE(s.audience.close_and_settle_poll(env.library.get()));

    std::uint32_t mask = 0;
    std::string label;
    EXPECT_TRUE(s.audience.consume_pending_challenge(game::Mode::duel, 0, mask, label));
    EXPECT_NE(mask, 0u);
    EXPECT_FALSE(s.audience.consume_pending_challenge(game::Mode::duel, 0, mask, label));
}

// ---- 3.7 Predictions, 3.8 Awards, 3.9 Highlights & Restart Recovery ----

TEST(AudiencePhase3E, PredictionsLockSettleOnceVoidOnCancelAndPersistSafely)
{
    MemFS fs;
    party::State s;
    s.begin();
    const auto a = s.create("Alice", false);
    const auto b = s.create("Bob", false);
    const auto sp1 = s.create("Spec1", true);
    const auto sp2 = s.create("Spec2", true);
    s.player(sp1)->spectator = true;
    s.player(sp2)->spectator = true;
    s.audience.settings.enabled = true;

    ASSERT_TRUE(s.audience.open_prediction(42, "Alice vs Bob",
                                           {{1, "Alice", a, -1, 0}, {2, "Bob", b, -1, 0}}));
    const int pred_id = s.audience.active_prediction.prediction_id;
    EXPECT_TRUE(s.audience.submit_prediction(sp1, pred_id, 1).empty());
    EXPECT_TRUE(s.audience.submit_prediction(sp2, pred_id, 2).empty());

    // Lock before performance starts: late edits rejected!
    ASSERT_TRUE(s.audience.lock_prediction());
    EXPECT_FALSE(s.audience.submit_prediction(sp2, pred_id, 1).empty());

    // Settle once; duplicate settlement rejected!
    ASSERT_TRUE(s.audience.settle_prediction(42, {1}, false));
    EXPECT_FALSE(s.audience.settle_prediction(42, {1}, false));

    // Spec1 has 1 point, Spec2 has 0
    int pts1 = -1, pts2 = -1;
    for (const auto &sc : s.audience.spectator_scores)
    {
        if (sc.voter == sp1)
            pts1 = sc.points;
        if (sc.voter == sp2)
            pts2 = sc.points;
    }
    EXPECT_EQ(pts1, 1);
    EXPECT_EQ(pts2, 0);

    // Open a poll, add reactions, save to party.dat v7, and reload:
    // Open poll must safely cancel on restart, transient bursts drop, settled points persist!
    ASSERT_TRUE(s.audience.open_favourite_poll(
        s.session, PollKind::favourite_singer, "Best?",
        {{1, "Alice", "", "", 0, a, -1, 0, {a}}, {2, "Bob", "", "", 0, b, -1, 0, {b}}}, 30));
    s.audience.begin_performance(501);
    EXPECT_TRUE(s.audience.submit_reaction(sp1, ReactionKind::fire, 4).empty());
    s.audience.record_completed_performance(501, "s1", "Neon Nights", "Artist", true, {a, b});
    ASSERT_TRUE(s.save(fs, "/party.dat"));

    party::State reloaded;
    ASSERT_TRUE(reloaded.load(fs, "/party.dat"));
    EXPECT_EQ(reloaded.audience.active_poll.state, PollState::cancelled);
    EXPECT_FALSE(reloaded.audience.recovery_note.empty());
    EXPECT_TRUE(reloaded.audience.bursts.empty());
    EXPECT_EQ(reloaded.audience.crowd_energy_pm, 0);
    // Settled prediction points survived restart!
    EXPECT_FALSE(reloaded.audience.spectator_scores.empty());
    // Awards & Highlights populated cleanly
    const auto awards = reloaded.audience.compute_awards(reloaded);
    EXPECT_FALSE(awards.empty());
    const auto hl = reloaded.audience.build_highlights(reloaded, false);
    EXPECT_GE(hl.total_reactions, 1);
    EXPECT_FALSE(hl.prediction_leaders.empty());
}

// ---- Section 5.1 Item 2: Strict Score Isolation Proof ----

TEST(AudiencePhase3E, HighAudienceActivityProducesIdenticalSingingScoresAndWinners)
{
    auto run_seeded = [](bool high_audience) -> std::pair<std::vector<int>, std::vector<Id>>
    {
        game::Evening env;
        env.mics = 2;
        env.step = 0.05;
        for (int i = 0; i < 4; ++i)
        {
            game::Tune t;
            t.lines = 6;
            t.notes = 4;
            env.song("iso_song_" + std::to_string(i), t);
        }
        env.scan();
        auto ids = env.people(4);
        auto sp1 = env.state().create("Spec1", true);
        auto sp2 = env.state().create("Spec2", true);
        env.state().player(sp1)->spectator = true;
        env.state().player(sp2)->spectator = true;

        auto &s = env.state();
        s.audience.settings.enabled = high_audience;

        auto &ch = env.host.championships;
        ch.draft.config = {};
        ch.draft.config.format = champ::Format::league;
        ch.draft.config.round_count = 2;
        ch.draft.ids = ids;
        EXPECT_TRUE(ch.begin(s, 2, 0x3E1501A7ULL));

        auto voice = [&](Id id) -> game::Voice
        { return game::partly(0.45 + 0.15 * double((id - 1) % 4)); };

        for (int r = 0; r < 2; ++r)
        {
            if (s.championship.stage == champ::Stage::round_results)
                s.championship.advance_stage();
            if (s.championship.stage == champ::Stage::standings)
                s.championship.advance_stage();
            EXPECT_TRUE(ch.launch_active_round(s, env.games(), 2));
            EXPECT_TRUE(env.games()
                            .choose(s, *env.library, "iso_song_" + std::to_string(r), env.read())
                            .empty());
            if (high_audience)
            {
                for (int k = 0; k < 4; ++k)
                {
                    s.audience.submit_reaction(sp1, ReactionKind::fire, 6);
                    s.audience.submit_reaction(sp2, ReactionKind::star, 6);
                }
                s.audience.tick(500, 6);
            }
            while (s.game.stage == game::Stage::intro)
            {
                EXPECT_TRUE(env.sing(voice));
                ch.on_song_finished(s, env.games(), false, true, false, 90);
            }
        }
        std::vector<int> pts;
        for (const auto &m : s.championship.members)
            pts.push_back(m.points_x10);
        return {pts, s.championship.winners};
    };

    const auto off_res = run_seeded(false);
    const auto high_res = run_seeded(true);
    EXPECT_EQ(off_res.first, high_res.first);
    EXPECT_EQ(off_res.second, high_res.second);
}

// ---- Section 5.1 Item 5: Bounded High-Traffic Audience Stress ----

TEST(AudiencePhase3E, BoundedTrafficStressKeepsMemoryAndPayloadBounded)
{
    party::State s;
    s.begin();
    s.audience.settings.enabled = true;
    std::vector<Id> guests;
    for (int i = 0; i < 16; ++i)
    {
        auto id = s.create("Guest" + std::to_string(i + 1), true);
        s.player(id)->spectator = true;
        guests.push_back(id);
    }

    std::size_t max_payload = 0;
    for (int sec = 0; sec < 120; ++sec)
    {
        s.audience.tick(1000, 16);
        for (Id g : guests)
            s.audience.submit_reaction(g, ReactionKind((sec + g) % kMaxReactions), 16);
        EXPECT_LE(s.audience.bursts.size(), std::size_t(kMaxBursts));
        EXPECT_LE(s.audience.guest_rates.size(), 128u);
        EXPECT_LE(s.audience.spectator_scores.size(), std::size_t(kMaxSpectatorScores));
        const auto pj = s.audience.phone_json(s, guests[0], false);
        max_payload = std::max(max_payload, pj.size());
    }
    EXPECT_GT(s.audience.total_accepted_reactions, 100);
    EXPECT_GT(s.audience.dropped_reactions, 0);
    EXPECT_LT(max_payload, 4096u);
}

// ---- Phase 3E.1 Regression Tests for A1–A8 ----

TEST(AudiencePhase3E1, A1_AutoPollsRespectToggleOpportunityManualOverrideAndVeto)
{
    game::Evening env;
    for (int i = 0; i < 3; ++i)
    {
        game::Tune t;
        t.lines = 6;
        t.notes = 4;
        env.song("a1_song_" + std::to_string(i), t);
    }
    env.scan();
    auto ids = env.people(3);
    auto sp = env.state().create("Spec1", true);
    env.state().player(sp)->here = true;
    env.state().player(sp)->spectator = true;

    auto &s = env.state();
    s.audience.settings.enabled = true;
    s.audience.settings.song_choice = true;
    s.audience.settings.voting = true;
    s.audience.settings.auto_polls = false;

    // Auto off: marking opportunity does NOT open a poll
    s.audience.mark_auto_poll_opportunity();
    EXPECT_FALSE(s.audience.maybe_open_auto_poll(s, env.library.get(), nullptr, 2, false, false));

    // Auto on, performing: skipped without blocking
    s.audience.settings.auto_polls = true;
    EXPECT_FALSE(s.audience.maybe_open_auto_poll(s, env.library.get(), nullptr, 2, true, false));

    // Auto on, eligible window: opens at most once per opportunity
    ASSERT_TRUE(s.audience.maybe_open_auto_poll(s, env.library.get(), nullptr, 2, false, false));
    ASSERT_TRUE(s.audience.active_poll.active());
    const int first_poll_id = s.audience.active_poll.poll_id;

    // Repeated frames or veto must NOT reopen for the same opportunity
    EXPECT_TRUE(s.audience.cancel_poll("Host veto"));
    EXPECT_FALSE(s.audience.maybe_open_auto_poll(s, env.library.get(), nullptr, 2, false, false));

    // Next opportunity opens a fresh poll
    s.audience.mark_auto_poll_opportunity();
    ASSERT_TRUE(s.audience.maybe_open_auto_poll(s, env.library.get(), nullptr, 2, false, false));
    EXPECT_NE(s.audience.active_poll.poll_id, first_poll_id);
    (void)ids;
}

TEST(AudiencePhase3E1, A2_ScopedPredictionIdentitiesDoNotCollideAcrossCupsOrRematch)
{
    MemFS fs;
    party::State s;
    s.begin();
    const auto a = s.create("Alice", false);
    const auto b = s.create("Bob", false);
    const auto sp = s.create("Spec1", true);
    s.player(sp)->spectator = true;
    s.audience.settings.enabled = true;
    s.audience.settings.predictions = true;

    // Cup #1 match 1 (seed 101)
    ASSERT_TRUE(s.audience.open_scoped_prediction(1, 1, 101ULL, "Cup 1 Match 1",
                                                  {{1, "Alice", a, -1, 0}, {2, "Bob", b, -1, 0}}));
    const int p1 = s.audience.active_prediction.prediction_id;
    const int k1 = s.audience.active_prediction.contest_key;
    EXPECT_TRUE(s.audience.submit_prediction(sp, p1, 1).empty());
    ASSERT_TRUE(s.audience.lock_prediction());
    // Duplicate / stale callback from wrong seed rejected
    EXPECT_FALSE(s.audience.settle_scoped_prediction(1, 1, 999ULL, {1}, false));
    ASSERT_TRUE(s.audience.settle_scoped_prediction(1, 1, 101ULL, {1}, false));
    EXPECT_FALSE(s.audience.settle_scoped_prediction(1, 1, 101ULL, {1}, false));

    // Cup #2 match 1 (same local match.id = 1, different seed 202) MUST accept predictions!
    ASSERT_TRUE(s.audience.open_scoped_prediction(1, 1, 202ULL, "Cup 2 Match 1",
                                                  {{1, "Alice", a, -1, 0}, {2, "Bob", b, -1, 0}}));
    const int p2 = s.audience.active_prediction.prediction_id;
    const int k2 = s.audience.active_prediction.contest_key;
    EXPECT_NE(k1, k2);
    EXPECT_TRUE(s.audience.submit_prediction(sp, p2, 2).empty());
    ASSERT_TRUE(s.audience.lock_prediction());
    // Late callback from Cup #1 (seed 101) must NOT settle Cup #2 (seed 202)!
    EXPECT_FALSE(s.audience.settle_scoped_prediction(1, 1, 101ULL, {1}, false));
    ASSERT_TRUE(s.audience.settle_scoped_prediction(1, 1, 202ULL, {2}, false));

    // Save/reload party.dat v8 and verify rematch (seed 303) STILL accepts predictions & scores
    // survive!
    ASSERT_TRUE(s.save(fs, "/party.dat"));
    party::State reloaded;
    ASSERT_TRUE(reloaded.load(fs, "/party.dat"));
    ASSERT_TRUE(reloaded.audience.open_scoped_prediction(
        1, 1, 303ULL, "Rematch Match 1", {{1, "Alice", a, -1, 0}, {2, "Bob", b, -1, 0}}));
    EXPECT_NE(reloaded.audience.active_prediction.contest_key, k1);
    EXPECT_NE(reloaded.audience.active_prediction.contest_key, k2);
    EXPECT_TRUE(reloaded.audience
                    .submit_prediction(sp, reloaded.audience.active_prediction.prediction_id, 1)
                    .empty());
    ASSERT_TRUE(reloaded.audience.settle_scoped_prediction(1, 1, 303ULL, {1}, false));

    int pts = 0;
    for (const auto &sc : reloaded.audience.spectator_scores)
        if (sc.voter == sp)
            pts = sc.points;
    EXPECT_EQ(pts, 3);
}

TEST(AudiencePhase3E1, A4_FavouriteTeamPollUsesRealTeamsAndBlocksOwnTeamVotes)
{
    party::State s;
    s.begin();
    s.audience.settings.enabled = true;
    const auto a = s.create("Alice", false);
    const auto b = s.create("Bob", false);
    const auto sp = s.create("Spec", true);
    s.player(a)->here = true;
    s.player(b)->here = true;
    s.player(sp)->here = true;
    s.player(sp)->spectator = true;

    // Without an active team event, team poll reports disabled reason cleanly
    vector<PollOption> opts;
    string reason;
    EXPECT_FALSE(State::build_team_poll_options(s, opts, reason));
    EXPECT_FALSE(reason.empty());

    // Start a Battle of the Bands team event
    s.game.mode = game::Mode::battle;
    s.game.stage = game::Stage::song;
    game::Member ma, mb;
    ma.id = a;
    ma.team = 0;
    ma.away = false;
    mb.id = b;
    mb.team = 1;
    mb.away = false;
    s.game.members.push_back(ma);
    s.game.members.push_back(mb);

    ASSERT_TRUE(State::build_team_poll_options(s, opts, reason));
    ASSERT_EQ(opts.size(), 2u);
    ASSERT_TRUE(s.audience.open_favourite_poll(s.session, PollKind::favourite_team,
                                               "Favourite team?", std::move(opts), 20));
    const int pid = s.audience.active_poll.poll_id;
    // Own-team votes MUST be blocked on the host
    EXPECT_FALSE(s.audience.submit_vote(a, pid, 1, &s).empty());
    EXPECT_FALSE(s.audience.submit_vote(b, pid, 2, &s).empty());
    // Cross-team and spectator votes succeed
    EXPECT_TRUE(s.audience.submit_vote(a, pid, 2, &s).empty());
    EXPECT_TRUE(s.audience.submit_vote(sp, pid, 1, &s).empty());
}

TEST(AudiencePhase3E1, A5_A6_ReserveCommitAndReleaseDoNotLosePendingChoices)
{
    game::Evening env;
    for (int i = 0; i < 3; ++i)
    {
        game::Tune t;
        t.lines = 6;
        t.notes = 4;
        env.song("rc_song_" + std::to_string(i), t);
    }
    env.scan();
    auto ids = env.people(2);
    auto &s = env.state();
    s.audience.settings.enabled = true;
    s.audience.settings.song_choice = true;
    s.audience.settings.challenges = true;

    ASSERT_TRUE(s.audience.open_song_choice_poll(s.session, s, *env.library, {}, 2, false, 15));
    const std::string chosen = s.audience.active_poll.options[0].song_id;
    EXPECT_TRUE(s.audience.submit_vote(ids[0], s.audience.active_poll.poll_id, 1).empty());
    ASSERT_TRUE(s.audience.close_and_settle_poll(&s, env.library.get()));

    // Reserve -> release simulates failed launch: choice MUST remain available for retry!
    std::string sid, reason;
    ASSERT_TRUE(s.audience.reserve_pending_song(*env.library, sid, reason));
    EXPECT_EQ(sid, chosen);
    EXPECT_FALSE(
        s.audience.reserve_pending_song(*env.library, sid, reason)); // double reserve blocked
    s.audience.release_pending_song();
    ASSERT_TRUE(s.audience.reserve_pending_song(*env.library, sid, reason));
    s.audience.commit_pending_song(sid);
    EXPECT_FALSE(s.audience.reserve_pending_song(*env.library, sid, reason));

    // Same reserve/release/commit lifecycle for challenges
    ASSERT_TRUE(s.audience.open_challenge_poll_for_party(s, 0, 15));
    EXPECT_TRUE(s.audience.submit_vote(ids[1], s.audience.active_poll.poll_id, 2).empty());
    ASSERT_TRUE(s.audience.close_and_settle_poll(&s, env.library.get()));

    std::uint32_t mask = 0;
    std::string label;
    ASSERT_TRUE(s.audience.reserve_pending_challenge(game::Mode::duel, 0, mask, label, reason));
    s.audience.release_pending_challenge();
    ASSERT_TRUE(s.audience.reserve_pending_challenge(game::Mode::duel, 0, mask, label, reason));
    s.audience.commit_pending_challenge(mask);
    EXPECT_NE(s.audience.applied_challenge_mask, 0u);
    EXPECT_FALSE(s.audience.reserve_pending_challenge(game::Mode::duel, 0, mask, label, reason));
}

TEST(AudiencePhase3E1, A7_LockedEventValidationEnforcedAtOpenVoteAndSettle)
{
    party::State s;
    s.begin();
    s.audience.settings.enabled = true;
    s.audience.settings.challenges = true;
    const auto sp = s.create("Spec", true);
    s.player(sp)->here = true;
    s.player(sp)->spectator = true;

    // Unlocked initially: opens cleanly
    ASSERT_TRUE(s.audience.open_challenge_poll_for_party(s, 0, 20));
    const int pid = s.audience.active_poll.poll_id;

    // Transition to locked (song started performing): vote & settlement MUST reject/cancel!
    s.current.id = 99;
    EXPECT_FALSE(s.audience.submit_vote(sp, pid, 1, &s).empty());
    ASSERT_TRUE(s.audience.close_and_settle_poll(&s, nullptr));
    EXPECT_EQ(s.audience.active_poll.state, PollState::cancelled);
    EXPECT_EQ(s.audience.pending_challenge_poll_id, 0);
}

TEST(AudiencePhase3F, TimerRechecksLockAfterVote)
{
    party::State s;
    s.begin();
    auto &aud = s.audience;
    aud.settings.enabled = true;
    aud.settings.challenges = true;
    const auto guest = s.create("Guest", true);
    ASSERT_TRUE(aud.open_challenge_poll_for_party(s, 0, 15));
    ASSERT_TRUE(aud.submit_vote(guest, aud.active_poll.poll_id, 2, &s).empty());
    s.current.id = 42;
    EXPECT_FALSE(aud.tick(14999, 1, &s));
    EXPECT_TRUE(aud.tick(1, 1, &s));
    EXPECT_EQ(aud.active_poll.state, PollState::cancelled);
    EXPECT_EQ(aud.pending_challenge_poll_id, 0);
    EXPECT_FALSE(aud.tick(1, 1, &s));
}

TEST(AudiencePhase3E1, A8_ScopedPerformanceIdsDoNotMergeUnrelatedReactions)
{
    party::State s;
    s.begin();
    s.audience.settings.enabled = true;
    const auto a = s.create("Alice", false);
    const auto b = s.create("Bob", false);
    const auto sp = s.create("Spec", true);
    s.player(sp)->spectator = true;

    // Standalone game #1 round id=1 gets 1 reaction
    const int u1 = s.audience.begin_scoped_performance(2, 1);
    EXPECT_TRUE(s.audience.submit_reaction(sp, ReactionKind::applause, 3).empty());
    // Subsequent act of the SAME performance shares the SAME UID
    EXPECT_EQ(s.audience.begin_scoped_performance(2, 1), u1);
    EXPECT_TRUE(s.audience.submit_reaction(sp, ReactionKind::fire, 3).empty());
    s.audience.record_completed_scoped_performance(2, 1, "songA", "Song A", "Art A", false, {a});

    // Standalone game #2 round id=1 (same local id!) MUST get a distinct UID!
    const int u2 = s.audience.begin_scoped_performance(2, 1);
    EXPECT_NE(u1, u2);
    EXPECT_TRUE(s.audience.submit_reaction(sp, ReactionKind::star, 3).empty());
    s.audience.record_completed_scoped_performance(2, 1, "songB", "Song B", "Art B", false, {b});

    ASSERT_EQ(s.audience.celebrated.size(), 2u);
    EXPECT_EQ(s.audience.celebrated[0].title, "Song A");
    EXPECT_EQ(s.audience.celebrated[0].reaction_count, 2);
    EXPECT_EQ(s.audience.celebrated[1].title, "Song B");
    EXPECT_EQ(s.audience.celebrated[1].reaction_count, 1);
}

} // namespace
