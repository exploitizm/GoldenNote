// GoldenNote - Phone routing, timing and probe measurements.
// Copyright (C) 2026 GoldenNote contributors
// SPDX-License-Identifier: GPL-3.0-or-later

#include "app/sing_session.hpp"
#include "audio/round_trip.hpp"
#include "../../host/fake_room.hpp"
#include "core/settings.hpp"
#include <atomic>
#include <chrono>
#include <cmath>
#include <gtest/gtest.h>
#include <thread>
namespace
{
using namespace hui;
using namespace hui::app;
using audio::VoiceInput;
TEST(PhoneInput, Assignment)
{
    VoiceInput v;
    EXPECT_EQ(v.source(0), VoiceInput::controller);
    EXPECT_EQ(v.source(1), VoiceInput::none);
    net::ServerStatus status;
    auto &p = status.phones[0];
    p.used = p.connected = true;
    p.generation = 1;
    p.saved_ms = 315;
    v.sync(status);
    EXPECT_EQ(v.source(0), 0);
    EXPECT_EQ(v.source(1), VoiceInput::none);
    EXPECT_EQ(v.delay(0, 280), 315);
    p.connected = false;
    v.sync(status);
    EXPECT_EQ(v.state(0), audio::VoiceState::none);
    EXPECT_EQ(v.source(0), 0);
    p.connected = true;
    status.phones[1] = p;
    v.sync(status);
    EXPECT_EQ(v.state(0), audio::VoiceState::connected);
    EXPECT_EQ(v.source(1), 1);
    v.cycle(1);
    EXPECT_EQ(v.source(1), VoiceInput::none);
    v.cycle(1);
    EXPECT_EQ(v.source(1), VoiceInput::controller);
    v.save(0, 500);
    v.sync(status);
    EXPECT_EQ(v.delay(0, 280), 500);
    ++p.generation;
    p.saved_ms = -1;
    v.sync(status);
    EXPECT_EQ(v.delay(0, 290), 290);
    v.stop_phones();
    // The controller was given to Singer 2 above, and that stays while the game runs (D-039).
    EXPECT_EQ(v.source(0), VoiceInput::none);
    EXPECT_EQ(v.source(1), VoiceInput::controller);
}
TEST(PhoneInput, DelayLimits)
{
    net::Message m;
    for (auto x : {"-1", "801", "1.5", "null", "1e3"})
        EXPECT_FALSE(net::parse_message(std::string("{\"delay\":") + x + "}", m));
    for (int x : {0, 280, 800})
    {
        EXPECT_TRUE(net::parse_message("{\"delay\":" + std::to_string(x) + "}", m));
        EXPECT_EQ(m.saved_ms, x);
    }
}
TEST(PhoneInput, QuietSinger)
{
    audio::BleedGate gate;
    audio::BleedStats stats;
    for (int i = 0; i < 600; ++i)
        EXPECT_TRUE(gate.accept(i * 10000, -38, -18, stats, true));
}
constexpr std::int64_t kMs = 1000000;
net::PhoneStats joined(unsigned generation = 1, int saved = -1)
{
    net::PhoneStats p;
    p.used = p.connected = true;
    p.generation = generation;
    p.saved_ms = saved;
    return p;
}
TEST(PhoneInput, OneNoteIsTwoFrames)
{
    VoiceInput v;
    net::ServerStatus status;
    status.phones[0] = joined(4);
    v.sync(status);
    v.take_note({0, 1000 * kMs, 440, -20, 4});
    EXPECT_TRUE(v.frames(0).empty()); // nobody listens
    v.set_listening(true);
    v.take_note({0, 1000 * kMs, 440, -20, 4});
    v.take_note({0, 1010 * kMs, 0, -70, 4});
    v.take_note({0, 1014 * kMs, 440, -20, 4}); // the phone's clock was moved a little
    v.take_note({0, 1014 * kMs, 440, -20, 4}); // twice
    v.take_note({0, 1044 * kMs, 440, -20, 4}); // two notes lost: still a gap
    v.take_note({0, 1054 * kMs, 440, -20, 3}); // the one who had the place before
    v.take_note({7, 1054 * kMs, 440, -20, 4});
    std::vector<std::int64_t> times;
    for (auto &f : v.frames(0))
    {
        times.push_back(f.time_us);
        EXPECT_EQ(f.voiced, f.hz > 0);
    }
    EXPECT_EQ(times, (std::vector<std::int64_t>{997500, 1002500, 1007500, 1012500, 1016500, 1041500,
                                                1046500}));
    EXPECT_FALSE(v.frames(0)[2].voiced);
    v.poll();
    EXPECT_TRUE(v.frames(0).empty());
    // A whole ring of one phone's notes after a stall.
    for (int i = 0; i < 1024; ++i)
        v.take_note({0, (2000 + i * 10) * kMs, 440, -20, 4});
    EXPECT_EQ(v.frames(0).size(), 2048u);
}
// One who sings the chart right: what a controller hears every 5 ms and a phone every 10 ms.
struct Duo
{
    ::karaoke::Chart song =
        ::karaoke::parse_chart("#BPM:120\n#GAP:500\n#END:1500\n: 0 4 9 Red\n: 4 4 12  sky\nE\n");
    SingSession session{song, {Part{true}, Part{true}}};
    VoiceInput v;
    net::ServerStatus status;
    Duo()
    {
        status.phones[0] = joined();
        v.set_listening(true);
        v.sync(status);
    }
    // Phone on the first place; the controller is the second singer, `t` in ms.
    void step(int t, int phone_delay, int local_delay, bool phone_sings = true)
    {
        const auto hz = [](int ms) { return float(::karaoke::midi_to_hz(ms < 1000 ? 69 : 72)); };
        v.poll();
        const int sung = t - 245;
        if (phone_sings && t % 10 == 0)
            v.take_note({0, sung * kMs, hz(sung - phone_delay), -38, 1});
        const int heard = t - 20;
        audio::VoiceFrame local{heard * 1000, hz(heard - local_delay), 1, -38, true};
        std::array<VoiceBatch, kMaxSingers> voices{};
        voices[0] = {v.state(0), v.frames(0), v.source(0), 1, phone_delay};
        voices[1] = {audio::VoiceState::connected, {&local, 1}, -1, 0, local_delay};
        session.update(t * 1000, t * .001, true, false, voices);
    }
    int score(int i)
    {
        return session.singers[i].scorer->result().score;
    }
};
TEST(PhoneInput, Timing)
{
    for (auto [phone, local] : {std::pair{800, 130}, {130, 800}, {280, 280}})
    {
        Duo duo;
        for (int t = 0; t <= 2700; t += 5)
        {
            duo.step(t, phone, local);
            if (t == 1500 + std::max(phone + 250, local + 50))
                EXPECT_FALSE(duo.session.finished);
        }
        ASSERT_TRUE(duo.session.finished);
        EXPECT_GT(duo.score(1), 9800);
        EXPECT_NEAR(duo.score(0), duo.score(1), duo.score(1) * .01);
        EXPECT_EQ(duo.session.singers[0].round_trip_us, phone * 1000);
        EXPECT_EQ(duo.session.singers[1].round_trip_us, local * 1000);
        EXPECT_EQ(duo.session.singers[0].late, 0u);
    }
}
TEST(PhoneInput, LateNotesAreCounted)
{
    SingSession session(Duo{}.song, {Part{true}});
    std::array<VoiceBatch, kMaxSingers> voices{};
    const auto update = [&](int t, std::span<const audio::VoiceFrame> frames)
    {
        voices[0] = {audio::VoiceState::connected, frames, 0, 1, 100};
        session.update(t * 1000, t * .001, true, false, voices);
    };
    for (int t = 0; t <= 1400; t += 5)
        update(t, {});
    // Scoring waits 300 ms for a phone beyond its round trip.
    audio::VoiceFrame in_time{1110000, 440, 1, -20, true}, late{1080000, 440, 1, -20, true};
    update(1405, {&in_time, 1});
    update(1410, {&late, 1});
    EXPECT_EQ(session.singers[0].used, 1u);
    EXPECT_EQ(session.singers[0].late, 1u);
}
TEST(PhoneInput, AwayDuringASongAndBack)
{
    Duo duo;
    duo.v.hold_places(true);
    for (int t = 0; t <= 2700; t += 5)
    {
        const bool away = t >= 1200 && t < 1450;
        if (t == 1200 || t == 1450)
        {
            duo.status.phones[0].connected = !away;
            duo.v.sync(duo.status);
            EXPECT_EQ(duo.v.state(0),
                      away ? audio::VoiceState::none : audio::VoiceState::connected);
        }
        duo.step(t, 280, 280, !away);
        EXPECT_EQ(duo.v.source(0), 0);
    }
    ASSERT_TRUE(duo.session.finished);
    EXPECT_GT(duo.score(1), 9800);
    // A quarter of the second of notes is missing, the rest counts.
    EXPECT_GT(duo.score(0), 6500);
    EXPECT_LT(duo.score(0), 8500);
}
TEST(PhoneInput, NobodyLosesAPlaceDuringASong)
{
    VoiceInput v;
    net::ServerStatus status;
    v.hold_places(true);
    status.phones[0] = joined();
    status.phones[1] = joined();
    v.sync(status);
    EXPECT_EQ(v.source(0), VoiceInput::controller);
    EXPECT_EQ(v.source(1), VoiceInput::none);
    v.cycle(0);
    EXPECT_EQ(v.source(0), VoiceInput::controller);
    v.hold_places(false);
    EXPECT_EQ(v.source(0), 0);
    EXPECT_EQ(v.source(1), 1);

    // The server gives no place away either, but the owner gets in at once.
    net::NoteRing ring;
    net::Phones phones(ring);
    constexpr std::int64_t second = 1000 * kMs;
    for (std::uint64_t id = 1; id <= 4; ++id)
        ASSERT_EQ(phones.join(id, 0, 1, false, second), int(id) - 1);
    phones.disconnected(2, second);
    EXPECT_EQ(phones.join(5, 0, 1, false, 100 * second, -1, true), -1);
    EXPECT_EQ(phones.join(3, 8, 1, false, 100 * second, -1, true), 2);
    phones.disconnected(2, 100 * second);
    EXPECT_EQ(phones.join(5, 0, 1, false, 200 * second), 2);
}
TEST(PhoneInput, AnotherPhoneOnThePlace)
{
    VoiceInput v;
    v.set_listening(true);
    net::ServerStatus status;
    status.phones[0] = joined(1, 315);
    status.phones[1] = joined(1, 200);
    v.sync(status);
    v.take_note({1, 1000 * kMs, 440, -20, 1});
    EXPECT_EQ(v.frames(1).size(), 2u);
    status.phones[1] = joined(2, 410);
    v.sync(status);
    EXPECT_TRUE(v.frames(1).empty()); // not the other one's notes
    EXPECT_EQ(v.source(0), 0);
    EXPECT_EQ(v.source(1), 1);
    EXPECT_EQ(v.delay(1, 280), 410);
    EXPECT_EQ(v.delay(0, 280), 315);
    v.take_note({1, 1010 * kMs, 440, -20, 1});
    EXPECT_TRUE(v.frames(1).empty());
    v.take_note({1, 1020 * kMs, 440, -20, 2});
    EXPECT_EQ(v.frames(1).size(), 2u);
}
TEST(PhoneInput, ControllerOnPurpose)
{
    VoiceInput v;
    net::ServerStatus status;
    status.phones[0] = joined();
    v.sync(status);
    v.cycle(0); // the only phone: none is next
    EXPECT_EQ(v.source(0), VoiceInput::none);
    v.cycle(0);
    EXPECT_EQ(v.source(0), VoiceInput::controller);
    // It stays: the next phone takes the free place, not this one.
    status.phones[1] = joined();
    v.sync(status);
    EXPECT_EQ(v.source(0), VoiceInput::controller);
    EXPECT_EQ(v.source(1), 1);
    // Two can't have the same one: they swap.
    v.cycle(1);
    v.cycle(1);
    EXPECT_EQ(v.source(1), VoiceInput::controller);
    EXPECT_EQ(v.source(0), VoiceInput::none);
}
TEST(PhoneInput, AwayWithoutAController)
{
    VoiceInput v; // no microphone, so no clock of its own
    net::ServerStatus status;
    status.phones[0] = joined();
    status.phones[0].frames = 1;
    status.phones[0].last_seen_ns = net::monotonic_ns();
    v.sync(status);
    EXPECT_EQ(v.state(0), audio::VoiceState::connected);
    status.phones[0].last_seen_ns -= 2000 * kMs; // asleep: the connection still looks fine
    v.sync(status);
    EXPECT_EQ(v.state(0), audio::VoiceState::none);
}
TEST(PhoneInput, OldSettingsGiveTheDelay)
{
    Settings before, after;
    before.round_trip_ms = 345;
    VoiceInput v;
    net::ServerStatus status;
    status.phones[0] = joined();
    status.phones[1] = joined(1, 0);
    v.sync(status);
    auto bytes = encode_settings(before);
    ASSERT_TRUE(decode_settings(bytes, &after));
    EXPECT_EQ(v.delay(0, after.round_trip_ms), 345);
    EXPECT_EQ(v.delay(1, after.round_trip_ms), 0); // its own, also when it is nothing
    bytes.resize(bytes.size() - 14);
    bytes[0] = 7; // before there was a measured delay
    ASSERT_TRUE(decode_settings(bytes, &after));
    EXPECT_EQ(v.delay(0, after.round_trip_ms), Settings::kDefaultDelay);
}
// Nobody sings and the TV plays the very melody of the chart: what a phone lying in front of
// it scores, by how loud it hears the TV. Reports today's gate; T-037 decides about it.
TEST(PhoneInput, TheTvThroughAPhone)
{
    std::string notes = "#BPM:120\n#GAP:500\n#END:20500\n";
    for (int beat = 0; beat < 160; beat += 4)
        notes += ": " + std::to_string(beat) + " 4 9 la\n" +
                 (beat % 32 == 28 ? "- " + std::to_string(beat + 4) + "\n" : "");
    const auto chart = ::karaoke::parse_chart(notes + "E\n");
    for (auto [level, most, least] :
         {std::tuple{-45, 100, 0}, {-35, 10000, 9000}, {-25, 10000, 9000}})
    {
        SingSession session(chart, {Part{true}});
        BleedInputs bleed;
        audio::LevelRing ring;
        VoiceInput v;
        v.set_listening(true);
        net::ServerStatus status;
        status.phones[0] = joined();
        v.sync(status);
        for (int t = 0; t < 22000 && !session.finished; t += 5)
        {
            // Music: 3 dB up and down, twice a second.
            const auto swing = [](int ms) { return 3 * std::sin(ms * .0126f); };
            ring.push_with([&](audio::OutputLevel &o) { o = {t * 1000, -18 + swing(t)}; });
            bleed.output.poll(ring);
            v.poll();
            const int heard = t - 100;
            if (t % 10 == 0)
                v.take_note({0, heard * kMs, 440, float(level) + swing(heard - 280), 1});
            std::array<VoiceBatch, kMaxSingers> voices{};
            voices[0] = {v.state(0), v.frames(0), 0, 1, 280};
            session.update(t * 1000, t * .001, true, false, voices, &bleed);
        }
        ASSERT_TRUE(session.finished);
        const int score = session.singers[0].scorer->result().score;
        std::printf("a phone that hears the TV at %d dBFS: %d points\n", level, score);
        EXPECT_LE(score, most);
        EXPECT_GE(score, least);
    }
}
TEST(PhoneInput, StoppingNeverWaits)
{
    using namespace std::chrono_literals;
    static std::atomic<int> searches, inside, at_once;
    searches = inside = at_once = 0;
    net::ServerConfig config;
    config.find_address = []() // no network, so no socket; and slow
    {
        if (++inside > 1)
            at_once = 1;
        ++searches;
        std::this_thread::sleep_for(400ms);
        --inside;
        return net::AddressSearch{};
    };
    VoiceInput v;
    const auto wait = [&](auto until)
    {
        for (int i = 0; i < 1000 && !until(); ++i)
        {
            std::this_thread::sleep_for(5ms);
            v.poll();
        }
        EXPECT_TRUE(until());
    };
    const auto quick = [](auto what)
    {
        const auto start = std::chrono::steady_clock::now();
        what();
        EXPECT_LT(std::chrono::steady_clock::now() - start, 200ms);
    };
    v.start_phones(config);
    wait([&] { return searches == 1; });
    quick([&] { v.stop_phones(); });
    EXPECT_EQ(v.phones().state, net::ServerState::stopped);
    // On, off and on again while the first one is still closing.
    quick(
        [&]
        {
            v.start_phones(config);
            v.poll();
            EXPECT_EQ(v.phones().state, net::ServerState::starting);
            v.stop_phones();
            v.poll();
            EXPECT_EQ(v.phones().state, net::ServerState::stopped);
            v.start_phones(config);
        });
    wait([&] { return v.phones().state == net::ServerState::no_network; });
    EXPECT_GE(searches, 2);
    EXPECT_EQ(at_once, 0);
    // Off, and it stays off.
    v.stop_phones();
    for (int i = 0; i < 200; ++i)
    {
        std::this_thread::sleep_for(5ms);
        v.poll();
    }
    EXPECT_EQ(v.phones().state, net::ServerState::stopped);
    EXPECT_EQ(inside, 0);
    // Quitting waits for the thread.
    const int before = searches;
    v.start_phones(config);
    wait([&] { return searches > before; });
    v.stop_phones(true);
    EXPECT_EQ(inside, 0);
}
struct PhoneRoom
{
    host::FakeRoom room;
    VoiceInput v;
    net::ServerStatus status;
    audio::RoundTrip probe;
    std::int64_t click = 0;
    PhoneRoom()
    {
        v.set_source(&room);
        status.phones[0] = joined();
        v.sync(status);
    }
    void tick(bool noisy = false)
    {
        auto start = room.now_us() - 700;
        int n = room.clicks;
        room.advance();
        if (n != room.clicks)
            click = start;
        std::array<net::Reading, 16> readings{};
        for (int j = 0; j < 16; ++j)
        {
            auto us = start + j * 1000 - 200000;
            auto ms = (us - click) / 1000;
            bool tone = ms >= 353 && ms < 358;
            readings[j] = {0, 1, us, noisy ? .01f : tone ? .02f : .0001f, tone ? .95f : .1f};
        }
        probe.update(readings);
    }
};
TEST(PhoneInput, Calibration)
{
    using State = audio::RoundTrip::State;
    for (bool noisy : {false, true})
    {
        PhoneRoom r;
        r.probe.start(r.v, &r.room.mixer, 0);
        for (int i = 0; i < 1000 && r.probe.running(); ++i)
            r.tick(noisy);
        EXPECT_EQ(r.probe.results()[0].state, noisy ? State::noisy : State::success);
        if (!noisy)
            EXPECT_EQ(r.probe.results()[0].delay_ms, 353);
    }
}
TEST(PhoneInput, CalibrationWhenThePhoneGoes)
{
    using State = audio::RoundTrip::State;
    for (bool replaced : {false, true})
    {
        PhoneRoom r;
        r.probe.start(r.v, &r.room.mixer, 0);
        while (r.probe.completed() < 6 && r.probe.running())
            r.tick();
        ASSERT_EQ(r.probe.completed(), 6);
        auto &p = r.status.phones[0];
        if (replaced)
            p.generation = 2;
        else
            p.connected = false;
        r.v.sync(r.status);
        r.tick();
        EXPECT_EQ(r.probe.results()[0].state, State::missing);
        EXPECT_EQ(r.probe.results()[0].delay_ms, 0);
        // The TV is quiet again, and the same phone can be measured when it is back.
        const int clicks = r.room.clicks;
        for (int i = 0; i < 100; ++i)
            r.tick();
        EXPECT_LE(r.room.clicks, clicks + 1);
        p = joined();
        r.v.sync(r.status);
        r.probe.start(r.v, &r.room.mixer, 0);
        for (int i = 0; i < 1000 && r.probe.running(); ++i)
            r.tick();
        EXPECT_EQ(r.probe.results()[0].state, State::success);
        EXPECT_EQ(r.probe.results()[0].delay_ms, 353);
    }
}
net::ServerStatus phones(int count)
{
    net::ServerStatus status;
    for (int i = 0; i < count; ++i)
        status.phones[i] = joined();
    return status;
}
using Singers = std::vector<int>;
Singers who(const VoiceInput &v)
{
    Singers s;
    for (std::size_t i = 0; i < VoiceInput::kSingers; ++i)
        s.push_back(v.source(i));
    return s;
}
constexpr int pad = VoiceInput::controller, nobody = VoiceInput::none;
TEST(Microphones, GivingAndSwapping)
{
    VoiceInput v;
    EXPECT_FALSE(v.assign(0, 1)); // no such phone
    EXPECT_FALSE(v.assign(pad, 0));
    EXPECT_FALSE(v.assign(nobody, 0));
    v.sync(phones(3));
    EXPECT_EQ(who(v), (Singers{0, 1, 2, nobody}));
    EXPECT_FALSE(v.assign(0, 4));
    EXPECT_FALSE(v.assign(0, -2));
    EXPECT_TRUE(v.assign(2, 0)); // taking a place swaps the two
    EXPECT_EQ(who(v), (Singers{2, 1, 0, nobody}));
    EXPECT_EQ(v.singer(0), 2);
    EXPECT_EQ(v.singer(pad), VoiceInput::not_singing);
    v.settle();
    EXPECT_TRUE(v.assign(pad, 1)); // it had no place to give in return
    EXPECT_EQ(who(v), (Singers{2, pad, 0, nobody}));
    EXPECT_EQ(v.singer(1), VoiceInput::not_singing);
    v.settle();
    EXPECT_TRUE(v.assign(2, VoiceInput::not_singing));
    EXPECT_EQ(who(v), (Singers{nobody, pad, 0, nobody}));
    EXPECT_FALSE(v.assign(2, VoiceInput::not_singing));
}
TEST(Microphones, PassingASingerByLeavesThemAlone)
{
    VoiceInput v;
    v.sync(phones(4));
    for (int to : {1, 2, 3})
        EXPECT_TRUE(v.assign(0, to));
    EXPECT_EQ(who(v), (Singers{3, 1, 2, 0}));
    EXPECT_TRUE(v.assign(0, VoiceInput::not_singing));
    EXPECT_EQ(who(v), (Singers{nobody, 1, 2, 3}));
    EXPECT_TRUE(v.assign(0, 0));
    EXPECT_EQ(who(v), (Singers{0, 1, 2, 3}));
    // Somebody else's move begins from what is there now.
    EXPECT_TRUE(v.assign(0, 1));
    EXPECT_TRUE(v.assign(3, 2));
    EXPECT_EQ(who(v), (Singers{1, 0, 3, 2}));
    EXPECT_TRUE(v.assign(0, 0));
    EXPECT_EQ(who(v), (Singers{0, 1, 3, 2}));
}
TEST(Microphones, ChoicesOutliveSongsAndAbsence)
{
    VoiceInput v;
    auto status = phones(2);
    v.sync(status);
    EXPECT_TRUE(v.assign(1, 0));
    EXPECT_TRUE(v.assign(pad, 2));
    const Singers chosen{1, 0, pad, nobody};
    for (int song = 0; song < 3; ++song)
    {
        v.hold_places(true);
        EXPECT_FALSE(v.assign(0, 0)); // nothing changes while somebody sings
        v.cycle(0);
        status.phones[1].connected = song == 1;
        status.phones[2] = joined(); // a latecomer, from the first song on
        v.sync(status);
        if (song == 0)
            EXPECT_EQ(who(v), chosen);
        v.hold_places(false);
        v.sync(status);
        EXPECT_EQ(who(v), (Singers{1, 0, pad, 2}));
    }
    EXPECT_EQ(v.state(0), audio::VoiceState::none); // away, and the place is still its own
}
TEST(Microphones, AnotherPhoneDoesNotInheritAChoice)
{
    VoiceInput v;
    auto status = phones(2);
    v.sync(status);
    EXPECT_TRUE(v.assign(0, VoiceInput::not_singing));
    v.set_offered(0);
    v.sync(status);
    EXPECT_EQ(who(v), (Singers{nobody, 1, nobody, nobody}));
    status.phones[0] = joined(2);
    v.sync(status);
    EXPECT_EQ(who(v), (Singers{0, 1, nobody, nobody})); // placed like any that joins
    EXPECT_FALSE(v.chosen(0));
    EXPECT_FALSE(v.offered(0));
    // One whose place was chosen leaves the place to the next one.
    EXPECT_TRUE(v.assign(1, 3));
    status.phones[1] = joined(2);
    v.sync(status);
    EXPECT_EQ(who(v), (Singers{0, nobody, nobody, 1}));
}
TEST(Microphones, TheControllerWithoutPhones)
{
    VoiceInput v;
    v.sync(phones(1));
    EXPECT_EQ(who(v), (Singers{0, nobody, nobody, nobody})); // D-035
    v.stop_phones();
    EXPECT_EQ(who(v), (Singers{pad, nobody, nobody, nobody}));
    // Pushed out by a phone is not the same as told not to sing.
    v.assign(pad, 1);
    v.sync(phones(1));
    EXPECT_EQ(who(v), (Singers{0, pad, nobody, nobody}));
    v.sync(phones(2));
    EXPECT_EQ(who(v), (Singers{0, pad, 1, nobody}));
    v.assign(0, VoiceInput::not_singing);
    v.assign(0, 1);
    EXPECT_EQ(who(v), (Singers{pad, 0, 1, nobody}));
    v.settle();
    v.assign(0, VoiceInput::not_singing);
    v.settle();
    v.assign(0, 0);
    EXPECT_EQ(v.singer(pad), VoiceInput::not_singing);
    v.stop_phones();
    EXPECT_EQ(who(v), (Singers{pad, nobody, nobody, nobody}));
    // A choice for the controller outlives the phones.
    v.assign(pad, 1);
    v.stop_phones();
    EXPECT_EQ(who(v), (Singers{nobody, pad, nobody, nobody}));
}
TEST(Microphones, KeepingADelay)
{
    VoiceInput v;
    v.sync(phones(1));
    EXPECT_FALSE(v.calibrated(0));
    for (int ms : {-1, 0, 29, 801})
        v.save(0, ms);
    EXPECT_FALSE(v.calibrated(0));
    for (int ms : {30, 800, 291})
    {
        v.save(0, ms);
        EXPECT_EQ(v.delay(0, 280), ms);
    }
    v.forget(0);
    EXPECT_FALSE(v.calibrated(0));
    EXPECT_EQ(v.delay(0, 280), 280);
}
// The TV in a room with the controller and three phones, each with its own delay.
struct Party
{
    using State = audio::RoundTrip::State;
    static constexpr int kDelay[] = {353, 180, 412};
    host::FakeRoom room;
    VoiceInput v;
    net::ServerStatus status = phones(3);
    audio::RoundTrip test;
    std::int64_t click = -10000000;
    unsigned rng = 7;
    std::array<bool, 3> noisy{}, deaf{}, off{};
    Party()
    {
        v.set_source(&room);
        v.sync(status);
    }
    float noise()
    {
        rng = rng * 1664525u + 1013904223u;
        return .00005f + .0001f * (float(rng >> 16) / 65536);
    }
    void tick()
    {
        const auto start = room.now_us() - 700;
        const int before = room.clicks;
        room.advance();
        if (before != room.clicks)
            click = start;
        v.poll();
        std::vector<net::Reading> readings;
        for (int phone = 0; phone < 3; ++phone)
            for (int j = 0; j < 16 && !off[phone]; ++j)
            {
                // Half a millisecond off the game's grid, and they arrive 200 ms later.
                const auto us = start + j * 1000 - 200000 + phone * 333;
                const auto since = (us - click) / 1000 - kDelay[phone];
                const bool direct = since >= 0 && since < 5, echo = since >= 37 && since < 42;
                float power = noise() + (direct ? .02f : echo ? .013f : 0);
                if (deaf[phone])
                    power = noise();
                if (noisy[phone])
                    power += .01f;
                readings.push_back(
                    {phone, 1, us, power, direct && !deaf[phone] && !noisy[phone] ? .96f : .15f});
            }
        test.update(readings);
    }
    void run(std::initializer_list<int> sources, auto during)
    {
        tick();
        room.clicks = 0;
        test.start(v, &room.mixer, {sources.begin(), sources.size()});
        for (int i = 0; i < 1200 && test.running(); ++i)
        {
            during();
            tick();
        }
        EXPECT_FALSE(test.running());
        EXPECT_FALSE(v.has_listener());
    }
    void run(std::initializer_list<int> sources)
    {
        run(sources, [] {});
    }
    int ms(int source) const
    {
        const auto *r = test.result(source);
        return r && r->state == State::success ? r->delay_ms : -1;
    }
    State state(int source) const
    {
        return test.result(source)->state;
    }
};
TEST(CalibrateAll, AsGoodAsOneByOne)
{
    Party party;
    std::array<int, 4> alone{};
    for (int source = pad; source < 3; ++source)
    {
        party.run({source});
        alone[source + 1] = party.ms(source);
        EXPECT_EQ(party.room.clicks, 12);
    }
    EXPECT_NEAR(alone[0], party.room.delay, 3);
    for (int i = 0; i < 3; ++i)
        EXPECT_NEAR(alone[i + 1], Party::kDelay[i], 2);
    party.run({pad, 0, 1, 2, 1});
    EXPECT_EQ(party.room.clicks, 12); // one series for all
    EXPECT_EQ(party.test.results().size(), 4u);
    for (int source = pad; source < 3; ++source)
    {
        EXPECT_NEAR(party.ms(source), alone[source + 1], 2);
        EXPECT_EQ(party.test.result(source)->good, 11);
    }
}
TEST(CalibrateAll, TheBadOnesFailAlone)
{
    using State = Party::State;
    Party party;
    party.noisy[0] = party.deaf[2] = true;
    party.run({pad, 0, 1, 2},
              [&]
              {
                  if (party.test.completed() == 6)
                  {
                      party.status.phones[1].connected = false;
                      party.v.sync(party.status);
                  }
              });
    EXPECT_NEAR(party.ms(pad), 287, 3);
    EXPECT_EQ(party.state(0), State::noisy);
    EXPECT_EQ(party.state(1), State::missing);
    EXPECT_EQ(party.state(2), State::silent);
    EXPECT_EQ(party.room.clicks, 12);
    // Back and quiet, and only that one again.
    party.status.phones[1].connected = true;
    party.v.sync(party.status);
    party.noisy[0] = false;
    party.run({1});
    EXPECT_NEAR(party.ms(1), Party::kDelay[1], 2);
    EXPECT_EQ(party.test.results().size(), 1u);
    party.run({0});
    EXPECT_NEAR(party.ms(0), Party::kDelay[0], 2);
}
TEST(CalibrateAll, MutedControllerAndAMicThatWasNeverStarted)
{
    using State = Party::State;
    Party party;
    party.off[0] = true;
    party.run({pad, 0, 1}, [&] { party.room.silent = party.test.completed() >= 3 ? 4 : 0; });
    EXPECT_EQ(party.state(pad), State::muted);
    EXPECT_EQ(party.state(0), State::unheard);
    EXPECT_NEAR(party.ms(1), Party::kDelay[1], 2);
    // Nobody left to listen: no more clicks.
    party.run({pad});
    EXPECT_EQ(party.state(pad), State::muted);
    EXPECT_EQ(party.room.clicks, 0);
}
TEST(CalibrateAll, AnotherPhoneInTheMiddleIsNotMeasured)
{
    Party party;
    party.run({0, 1},
              [&]
              {
                  if (party.test.completed() == 4)
                  {
                      party.status.phones[0].generation = 2;
                      party.v.sync(party.status);
                  }
              });
    EXPECT_EQ(party.state(0), Party::State::missing);
    EXPECT_NEAR(party.ms(1), Party::kDelay[1], 2);
}
TEST(CalibrateAll, WhatDoesNotFitTheOthers)
{
    const auto far = [](std::initializer_list<int> ms)
    {
        const auto result = audio::far_off({ms.begin(), ms.size()});
        std::string text;
        for (std::size_t i = 0; i < ms.size(); ++i)
            text += result[i] ? 'x' : '.';
        return text;
    };
    EXPECT_EQ(far({}), "");
    EXPECT_EQ(far({287}), ".");
    EXPECT_EQ(far({45}), "x");
    EXPECT_EQ(far({640}), "x");
    EXPECT_EQ(far({287, 353}), "..");
    EXPECT_EQ(far({150, 380}), "xx"); // either may be the wrong one
    EXPECT_EQ(far({287, 353, 590}), "..x");
    EXPECT_EQ(far({180, 287, 353, 412}), "....");
    EXPECT_EQ(far({180, 190, 420, 200}), "..x.");
}
} // namespace
