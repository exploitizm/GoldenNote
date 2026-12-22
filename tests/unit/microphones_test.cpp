// GoldenNote - A computer's microphones: choosing, plugging, singing and calibrating (T-032).
// Copyright (C) 2026 GoldenNote contributors
// SPDX-License-Identifier: GPL-3.0-or-later

#include "../../host/fake_mics.hpp"
#include "../../host/fake_room.hpp"
#include "app/sing_session.hpp"
#include "audio/round_trip.hpp"
#include "core/settings.hpp"
#include <gtest/gtest.h>

namespace
{
using namespace hui;
using audio::MicUse;
using audio::VoiceInput;
using host::FakeMics;
using Channel = MicChoice::Channel;
using Singers = std::vector<int>;
constexpr int nobody = VoiceInput::none;
constexpr int mic1 = VoiceInput::local(0), mic2 = VoiceInput::local(1), mic3 = VoiceInput::local(2),
              mic4 = VoiceInput::local(3);

constexpr double kPi = 3.14159265358979;
double hz(double midi)
{
    return 440 * std::pow(2, (midi - 69) / 12);
}
// Somebody who holds one tone.
FakeMics::Sound tone(double midi, double gain = .25)
{
    return [=](int, double t) { return gain * std::sin(2 * kPi * hz(midi) * t); };
}

struct Desk : testing::Test
{
    FakeMics mics;
    Settings settings;
    VoiceInput voice;
    bool backwards = false;

    void SetUp() override
    {
        voice.set_source(&mics);
    }
    void tick(double seconds = .016)
    {
        mics.update(settings.mics);
        mics.advance(seconds, backwards);
        voice.poll();
    }
    void wait(double seconds)
    {
        for (auto frames = std::lround(seconds / .016); frames > 0; --frames)
            tick();
    }
    const audio::MicDevice &known(const FakeMics::Device &device)
    {
        for (const auto &d : mics.table.devices())
            if (d.id == device.info.id)
                return d;
        static const audio::MicDevice gone{};
        ADD_FAILURE() << "not in the list";
        return gone;
    }
    bool choose(const FakeMics::Device &device, MicUse use = MicUse::one)
    {
        const bool done = audio::choose_mic(settings, mics.table.devices(), known(device), use);
        tick();
        return done;
    }
    Singers who() const
    {
        Singers s;
        for (std::size_t i = 0; i < VoiceInput::kSingers; ++i)
            s.push_back(voice.source(i));
        return s;
    }
    static net::ServerStatus phones(int count)
    {
        net::ServerStatus status;
        for (int i = 0; i < count; ++i)
        {
            status.phones[i].used = status.phones[i].connected = true;
            status.phones[i].generation = 1;
            status.phones[i].saved_ms = -1;
        }
        return status;
    }
};

TEST(MicSources, Numbers)
{
    EXPECT_EQ(mic1, VoiceInput::controller);
    std::vector<bool> seen(VoiceInput::kInputs);
    for (int source : {mic1, mic2, mic3, mic4, 0, 1, 2, 3})
    {
        EXPECT_NE(source, nobody);
        EXPECT_EQ(VoiceInput::is_local(source), source < 0);
        ASSERT_LT(VoiceInput::index(source), VoiceInput::kInputs);
        EXPECT_FALSE(seen[VoiceInput::index(source)]);
        seen[VoiceInput::index(source)] = true;
    }
    EXPECT_FALSE(VoiceInput::is_local(nobody));
    EXPECT_FALSE(VoiceInput::is_local(-6));
    // The log says what it is and never its name.
    EXPECT_STREQ(VoiceInput::kind(mic1), "controller");
    EXPECT_STREQ(VoiceInput::kind(mic2), "microphone 2");
    EXPECT_STREQ(VoiceInput::kind(mic4), "microphone 4");
    EXPECT_STREQ(VoiceInput::kind(3), "phone");
}

TEST_F(Desk, AtFirstItFollowsTheStandardOne)
{
    auto &headset = mics.add("Headset", 1, tone(60));
    auto &usb = mics.add("USB", 1, tone(64));
    wait(.2);
    EXPECT_EQ(who(), (Singers{mic1, nobody, nobody, nobody}));
    EXPECT_EQ(voice.label(mic1), "Microphone");
    EXPECT_FALSE(voice.named(mic1));
    EXPECT_EQ(voice.state(0), audio::VoiceState::connected);
    EXPECT_GT(voice.level(0), .3f);
    EXPECT_FALSE(usb.ever_opened);
    // The system has another standard now.
    headset.info.standard = false;
    usb.info.standard = true;
    wait(.2);
    EXPECT_TRUE(usb.opened && !headset.opened);
    EXPECT_EQ(who(), (Singers{mic1, nobody, nobody, nobody}));
    EXPECT_TRUE(settings.mics.empty());
}

TEST_F(Desk, AnotherSourceTakesOver)
{
    // Before anybody looked at the devices, the first place is there already.
    EXPECT_EQ(who(), (Singers{mic1, nobody, nobody, nobody}));
    mics.add("A", 1, tone(60));
    auto &b = mics.add("B", 1, tone(60));
    auto &c = mics.add("C", 1, tone(60));
    tick();
    ASSERT_TRUE(choose(b) && choose(c));
    ASSERT_TRUE(choose(*mics.devices[0]));
    EXPECT_EQ(who(), (Singers{nobody, mic2, mic3, nobody}));
    host::FakeRoom room;
    voice.set_source(&room);
    EXPECT_EQ(who(), (Singers{mic1, nobody, nobody, nobody}));
    EXPECT_EQ(voice.local_count(), 1u);
    EXPECT_EQ(voice.label(mic1), "Controller");
    room.advance();
    voice.poll();
    EXPECT_EQ(voice.state(0), audio::VoiceState::connected);
    voice.set_source(&mics);
    EXPECT_EQ(who(), (Singers{mic2, mic3, nobody, nobody}));
}

TEST_F(Desk, NoMicrophoneAtAll)
{
    wait(.2);
    EXPECT_EQ(who(), (Singers{mic1, nobody, nobody, nobody}));
    EXPECT_EQ(voice.state(0), audio::VoiceState::none);
    EXPECT_FALSE(voice.unplugged(mic1));
    auto &late = mics.add("USB", 1, tone(60));
    wait(.2);
    EXPECT_TRUE(late.opened);
    EXPECT_EQ(voice.state(0), audio::VoiceState::connected);
}

TEST_F(Desk, AddingAndTakingAway)
{
    settings.measured = true;
    settings.round_trip_ms = 240;
    auto &headset = mics.add("Microphone (Headset)", 1, tone(60));
    auto &usb = mics.add("Microphone (USB Audio Device)", 1, tone(64));
    auto &webcam = mics.add("Webcam", 1);
    tick();
    const auto before = voice.generation(mic1);
    EXPECT_TRUE(choose(usb));
    // The one that was there stays, with its place and its delay.
    EXPECT_EQ(who(), (Singers{mic1, mic2, nobody, nobody}));
    EXPECT_EQ(voice.generation(mic1), before);
    EXPECT_EQ(voice.label(mic1), "Headset");
    EXPECT_EQ(voice.label(mic2), "USB Audio Device");
    EXPECT_EQ(voice.delay(mic1, 280), 240);
    EXPECT_EQ(voice.delay(mic2, 280), 280);
    EXPECT_TRUE(voice.calibrated(mic1) && !voice.calibrated(mic2));
    EXPECT_FALSE(webcam.ever_opened);
    EXPECT_TRUE(choose(webcam));
    EXPECT_EQ(who(), (Singers{mic1, mic2, mic3, nobody}));
    EXPECT_TRUE(choose(usb)); // again: away
    EXPECT_FALSE(usb.opened);
    EXPECT_EQ(who(), (Singers{mic1, nobody, mic3, nobody}));
    EXPECT_FALSE(voice.present(mic2));
    EXPECT_TRUE(choose(headset));
    // Alone now, so it is Singer 1, as nobody wanted something else.
    EXPECT_EQ(who(), (Singers{mic3, nobody, nobody, nobody}));
    EXPECT_TRUE(choose(webcam));
    EXPECT_FALSE(audio::mics_chosen(settings));
    EXPECT_EQ(who(), (Singers{mic1, nobody, nobody, nobody}));
    EXPECT_EQ(voice.label(mic1), "Microphone");
    EXPECT_EQ(voice.delay(mic1, 280), 280); // the settings' own general value is the caller's
    EXPECT_TRUE(choose(headset));
    EXPECT_EQ(voice.delay(mic1, 280), 240); // still known
}

TEST_F(Desk, FourAtMost)
{
    std::vector<FakeMics::Device *> all;
    for (const char *name : {"A", "B", "C", "D", "E"})
        all.push_back(&mics.add(name, 1, tone(60)));
    auto &dongle = mics.add("USBMIC", 2);
    tick();
    for (int i : {1, 2, 3}) // the standard one is the first
        EXPECT_TRUE(choose(*all[std::size_t(i)]));
    EXPECT_EQ(who(), (Singers{mic1, mic2, mic3, mic4}));
    EXPECT_FALSE(choose(*all[4]));
    EXPECT_FALSE(all[4]->ever_opened);
    EXPECT_TRUE(choose(*all[3]));
    EXPECT_FALSE(choose(dongle, MicUse::two)); // three and two
    EXPECT_TRUE(choose(dongle, MicUse::one));
    EXPECT_FALSE(choose(dongle, MicUse::two)); // it would be five of it and the others
    EXPECT_TRUE(choose(*all[2]));
    EXPECT_TRUE(choose(dongle, MicUse::two));
    EXPECT_EQ(audio::mics_used(settings), 4);
    EXPECT_TRUE(choose(dongle, MicUse::two));
    EXPECT_EQ(audio::mics_used(settings), 2);
}

TEST_F(Desk, RemembersMoreThanItUsesButNotForever)
{
    std::vector<FakeMics::Device *> all;
    for (int i = 0; i < 30; ++i)
        all.push_back(&mics.add("Mic " + std::to_string(i), 1));
    tick();
    ASSERT_TRUE(choose(*all[1]));
    for (int i = 2; i < 30; ++i)
    {
        ASSERT_TRUE(choose(*all[std::size_t(i)]));
        ASSERT_TRUE(choose(*all[std::size_t(i)]));
        ASSERT_LE(settings.mics.size(), MicChoice::kMost);
    }
    EXPECT_EQ(audio::mics_used(settings), 2);
    EXPECT_EQ(who(), (Singers{mic1, mic2, nobody, nobody}));
}

TEST_F(Desk, PhonesAndMicrophones)
{
    mics.add("Headset", 1, tone(60));
    auto &usb = mics.add("USB", 1, tone(62));
    tick();
    // D-035: the standard one makes room for a phone.
    voice.sync(phones(1));
    EXPECT_EQ(who(), (Singers{0, nobody, nobody, nobody}));
    voice.stop_phones();
    EXPECT_EQ(who(), (Singers{mic1, nobody, nobody, nobody}));
    // Those that the player added do not.
    EXPECT_TRUE(choose(usb));
    voice.sync(phones(3));
    EXPECT_EQ(who(), (Singers{mic1, mic2, 0, 1}));
    EXPECT_EQ(voice.singer(2), VoiceInput::not_singing); // six inputs, four singers
    // Round the whole circle for Singer 4, and nobody else loses a place for long.
    EXPECT_TRUE(voice.assign(2, 0));
    EXPECT_EQ(who(), (Singers{2, mic2, 0, 1}));
    EXPECT_EQ(voice.singer(mic1), VoiceInput::not_singing);
    voice.settle();
    voice.stop_phones();
    EXPECT_EQ(who(), (Singers{mic1, mic2, nobody, nobody}));
    voice.sync(phones(2));
    Singers seen;
    for (int i = 0; i < 5; ++i)
    {
        voice.cycle(3);
        seen.push_back(voice.source(3));
    }
    for (int source : {mic1, mic2, 0, 1, nobody})
        EXPECT_NE(std::find(seen.begin(), seen.end(), source), seen.end()) << source;
}

TEST_F(Desk, NothingMovesWhileSomebodySings)
{
    auto &a = mics.add("A", 1, tone(60));
    auto &b = mics.add("B", 1, tone(64));
    auto &c = mics.add("C", 1, tone(67));
    tick();
    ASSERT_TRUE(choose(b));
    wait(.3);
    voice.set_listening(true);
    voice.hold_places(true);
    const Singers singing{mic1, mic2, nobody, nobody};
    ASSERT_TRUE(choose(c));
    mics.plug(a, false);
    wait(1);
    EXPECT_EQ(who(), singing);
    EXPECT_FALSE(voice.present(mic3));
    EXPECT_EQ(voice.state(0), audio::VoiceState::none);
    EXPECT_TRUE(voice.unplugged(mic1));
    EXPECT_EQ(voice.state(1), audio::VoiceState::connected);
    mics.plug(a, true);
    wait(.3);
    EXPECT_EQ(voice.state(0), audio::VoiceState::connected);
    EXPECT_FALSE(voice.unplugged(mic1));
    EXPECT_EQ(voice.restarts(), 1u);
    voice.hold_places(false);
    tick();
    EXPECT_EQ(who(), (Singers{mic1, mic2, mic3, nobody}));
}

// ---- names ----

TEST_F(Desk, TwoOfTheSameName)
{
    auto &a = mics.add("USB", 1, tone(60));
    auto &b = mics.add("USB", 1, tone(72));
    tick();
    EXPECT_EQ(known(a).twin, 0);
    EXPECT_EQ(known(b).twin, 1);
    ASSERT_TRUE(choose(b));
    EXPECT_EQ(voice.label(mic1), "USB");
    EXPECT_EQ(voice.label(mic2), "USB 2");
    voice.set_listening(true);
    const auto heard = [&](std::size_t singer)
    {
        wait(.3);
        const auto frames = voice.frames(singer);
        return frames.empty() ? 0.f : frames.back().hz;
    };
    EXPECT_NEAR(heard(0), hz(60), 3);
    EXPECT_NEAR(heard(1), hz(72), 5);
    // Out and in again in the other order: each is itself, as long as the game sees it happen.
    mics.plug(a, false);
    tick();
    EXPECT_TRUE(voice.unplugged(mic1) && !voice.unplugged(mic2));
    EXPECT_NEAR(heard(1), hz(72), 5);
    mics.plug(a, true);
    std::swap(mics.devices[0], mics.devices[1]);
    EXPECT_NEAR(heard(0), hz(60), 3);
    EXPECT_NEAR(heard(1), hz(72), 5);
    // One is missing, and only the other was chosen: the free one is left alone.
    ASSERT_TRUE(choose(b));
    const auto &free = b;
    mics.plug(a, false);
    wait(.1);
    EXPECT_FALSE(free.opened);
    EXPECT_TRUE(voice.unplugged(mic1));
}

TEST_F(Desk, TwinsAfterANewStart)
{
    Settings chosen;
    chosen.mics = {{"USB", 1, Channel::both, 0, 312}};
    settings = chosen;
    auto &a = mics.add("USB", 1);
    auto &b = mics.add("USB", 1);
    tick();
    EXPECT_TRUE(b.opened && !a.opened);
    // Only one is there. The system can't say which, so it is taken for the chosen one.
    FakeMics alone;
    auto &one = alone.add("USB", 1);
    alone.update(chosen.mics);
    EXPECT_TRUE(one.opened);
}

TEST(MicNames, ShortAndUnmistakable)
{
    EXPECT_EQ(audio::short_mic_name("Microphone (USB Audio Device)"), "USB Audio Device");
    EXPECT_EQ(audio::short_mic_name("Mikrofon (2- Realtek(R) Audio)"), "2- Realtek(R) Audio");
    EXPECT_EQ(audio::short_mic_name("RDP Source"), "RDP Source");
    EXPECT_EQ(audio::short_mic_name("Odd ()"), "Odd ()");
    EXPECT_EQ(audio::short_mic_name(""), "");
    audio::MicTable table;
    table.update(
        {{"Microphone (X)", 0, Channel::both, 0, -1}, {"Line In (X)", 0, Channel::both, 1, -1}},
        {});
    EXPECT_EQ(table.slot(0).name, "Microphone (X)");
    EXPECT_EQ(table.slot(1).name, "Line In (X)");
    // Cut between two letters, and then found again.
    std::string cyrillic;
    for (int i = 0; i < 150; ++i)
        cyrillic += "Ж";
    EXPECT_EQ(audio::mic_key("x" + cyrillic).size(), 199u);
    FakeMics mics;
    auto &device = mics.add("x" + cyrillic, 1);
    Settings settings;
    mics.update({});
    ASSERT_TRUE(
        audio::choose_mic(settings, mics.table.devices(), mics.table.devices()[0], MicUse::one));
    Settings again;
    ASSERT_TRUE(decode_settings(encode_settings(settings), &again));
    EXPECT_EQ(again.mics, settings.mics);
    mics.update(again.mics);
    EXPECT_TRUE(device.opened && mics.table.slot(0).chosen);
}

TEST(MicNames, SingStar)
{
    const auto likely = [](const char *name, int channels)
    { return audio::two_mics_likely({1, name, channels, false, 0}); };
    EXPECT_TRUE(likely("Microphone (USBMIC Serial# 012345678)", 2));
    EXPECT_TRUE(likely("USBMIC Analog Stereo", 2));
    EXPECT_FALSE(likely("USBMIC", 1));
    EXPECT_FALSE(likely("USB Audio Device", 2));
}

// ---- singing ----

// Two parts that share no tone, not even an octave apart.
constexpr const char *kParts = "#BPM:120\n#GAP:500\n#END:6500\nP1\n: 0 20 0 La\n: 24 20 2 la\nP2\n"
                               ": 0 20 5 Lo\n: 24 20 9 lo\nE\n";
double wanted(int part, double song_s)
{
    const double beat = (song_s - .5) * 8;
    return 60 + (part == 0 ? (beat < 22 ? 0 : 2) : (beat < 22 ? 5 : 9));
}
// Sings a part of the song that begins at `start`, as late as the TV is heard.
double sing(int part, double start, int delay_ms, double t)
{
    const double song_s = t - start - delay_ms * .001;
    if (song_s < .5 || song_s > 6)
        return 0;
    return .25 * std::sin(2 * kPi * hz(wanted(part, song_s)) * t);
}

struct Stage : Desk
{
    // Returns the points of every singer.
    std::array<int, 4> perform(app::Parts parts, double start, auto during)
    {
        app::SingSession session(::karaoke::parse_chart(kParts), parts);
        voice.set_listening(true);
        voice.hold_places(true);
        for (int i = 0; i < 900 && !session.finished; ++i)
        {
            during(i);
            tick();
            const double at = mics.seconds() - start;
            std::array<app::VoiceBatch, 4> batches;
            for (std::size_t s = 0; s < 4; ++s)
            {
                const int src = voice.source(s);
                batches[s] = {voice.state(s), voice.frames(s), src, voice.generation(src),
                              voice.delay(src, settings.round_trip_ms)};
            }
            session.update(voice.now_us(), std::max(0., at), at > 0, false, batches);
        }
        EXPECT_TRUE(session.finished);
        voice.set_listening(false);
        voice.hold_places(false);
        std::array<int, 4> points{};
        for (std::size_t s = 0; s < 4; ++s)
            if (session.singers[s].scorer)
                points[s] = session.singers[s].scorer->result().score;
        return points;
    }
    std::array<int, 4> perform(app::Parts parts, double start)
    {
        return perform(parts, start, [](int) {});
    }
    static app::Part part(std::size_t track)
    {
        return {true, track};
    }
};

// A second room within one test.
struct Another final : Stage
{
    void TestBody() override
    {
    }
};

TEST_F(Stage, LeftNeverReachesRight)
{
    constexpr double start = 1.5;
    bool one = true, two = true;
    auto &dongle = mics.add("Microphone (USBMIC Serial# 1)", 2);
    dongle.sound = [&](int channel, double t)
    { return (channel == 0 ? one : two) ? sing(channel, start, 280, t) : 0; };
    tick();
    ASSERT_TRUE(choose(dongle, MicUse::two));
    EXPECT_EQ(who(), (Singers{mic1, mic2, nobody, nobody}));
    EXPECT_EQ(voice.label(mic1), "USBMIC Serial# 1 left");
    EXPECT_EQ(voice.label(mic2), "USBMIC Serial# 1 right");
    const auto both = perform({part(0), part(1)}, start);
    EXPECT_GT(both[0], 8000);
    EXPECT_GT(both[1], 8000);
    // The same two again, each judged by the other's part: not a single point.
    Another crossed;
    auto &other = crossed.mics.add("USBMIC", 2);
    other.sound = [](int channel, double t) { return sing(channel, start, 280, t); };
    crossed.SetUp();
    crossed.tick();
    ASSERT_TRUE(crossed.choose(other, MicUse::two));
    const auto wrong = crossed.perform({part(1), part(0)}, start);
    EXPECT_EQ(wrong[0], 0);
    EXPECT_EQ(wrong[1], 0);
    // Only the left one sings.
    Another alone;
    auto &third = alone.mics.add("USBMIC", 2);
    third.sound = [](int channel, double t) { return channel ? 0 : sing(0, start, 280, t); };
    alone.SetUp();
    alone.tick();
    ASSERT_TRUE(alone.choose(third, MicUse::two));
    const auto left = alone.perform({part(0), part(0)}, start);
    EXPECT_EQ(left[0], both[0]);
    EXPECT_EQ(left[1], 0);
}

TEST_F(Stage, FourSingersWithTheirOwnDelaysInAnyOrder)
{
    constexpr double start = 1.5;
    constexpr int blocks[] = {480, 1024, 160, 441}, delays[] = {280, 350, 200, 410};
    const auto score = [&](bool backwards)
    {
        Another stage;
        stage.backwards = backwards;
        stage.SetUp();
        for (int i = 0; i < 4; ++i)
        {
            auto &device = stage.mics.add("Mic " + std::to_string(i), 1, [=](int, double t)
                                          { return sing(i % 2, start, delays[i], t); });
            device.block = blocks[i];
            device.ppm = 100 * (i - 1);
            stage.settings.mics.push_back(
                {"Mic " + std::to_string(i), 0, Channel::both, i, delays[i]});
        }
        stage.tick();
        return stage.perform({part(0), part(1), part(0), part(1)}, start);
    };
    const auto points = score(false);
    for (int p : points)
        EXPECT_GT(p, 8000);
    EXPECT_EQ(score(true), points);
}

TEST_F(Stage, UnpluggedDuringTheSong)
{
    constexpr double start = 1.5;
    const auto score = [&](bool trouble)
    {
        Another stage;
        stage.SetUp();
        auto &a = stage.mics.add("A", 1, [](int, double t) { return sing(0, start, 280, t); });
        auto &b = stage.mics.add("B", 1, [](int, double t) { return sing(1, start, 280, t); });
        stage.tick();
        EXPECT_TRUE(stage.choose(b));
        const auto points = stage.perform({part(0), part(1)}, start,
                                          [&](int frame)
                                          {
                                              if (trouble && (frame == 200 || frame == 260))
                                                  stage.mics.plug(a, frame == 260);
                                          });
        EXPECT_EQ(stage.who(), (Singers{mic1, mic2, nobody, nobody}));
        return points;
    };
    const auto whole = score(false), broken = score(true);
    EXPECT_EQ(broken[1], whole[1]); // the other one noticed nothing
    EXPECT_LT(broken[0], whole[0]);
    EXPECT_GT(broken[0], whole[0] / 2); // and it counted again after that
}

// A microphone through the table gives the same frames, and so the same points, as a console's.
TEST_F(Stage, OneMicrophoneScoresAsBefore)
{
    constexpr double start = 1.5;
    const auto sound = [](int, double t)
    { return sing(0, start, 280, t) + .01 * std::sin(700 * t * t); };
    mics.add("Standard", 1, sound);
    tick();
    const auto through = perform({part(0)}, start);
    // The same grains, one source, no table.
    struct Plain final : audio::MicSource
    {
        explicit Plain(FakeMics &from) : mics(from)
        {
        }
        bool read(audio::MicGrain &out) override
        {
            return mics.table.slot(0).source->read(out);
        }
        std::int64_t now_us() const override
        {
            return mics.now_us();
        }
        FakeMics &mics;
    };
    Another old;
    old.mics.add("Standard", 1, sound);
    Plain plain(old.mics);
    old.voice.set_source(&plain);
    old.tick();
    EXPECT_EQ(old.voice.label(VoiceInput::controller), "Controller");
    EXPECT_EQ(old.perform({part(0)}, start), through);
    EXPECT_GT(through[0], 8000);
}

// Two clocks 100 ppm apart are 30 ms apart after five minutes. The times must not be.
TEST_F(Desk, FiveMinutesOfDrift)
{
    constexpr double every = 2; // the tone changes each two seconds, at once for both
    const auto steps = [](int, double t)
    {
        const bool high = std::fmod(t, 2 * every) >= every;
        return .25 * std::sin(2 * kPi * (high ? 440 : 220) * t);
    };
    auto &a = mics.add("A", 1, steps);
    auto &b = mics.add("B", 1, steps);
    a.ppm = 50;
    b.ppm = -50;
    a.block = 480;
    b.block = 1024;
    tick();
    ASSERT_TRUE(choose(b));
    voice.set_listening(true);
    std::array<std::vector<double>, 2> changes;
    std::array<bool, 2> high{};
    std::array<std::int64_t, 2> last{};
    for (int i = 0; i < 300 * 60; ++i)
    {
        tick(1. / 60);
        for (std::size_t s = 0; s < 2; ++s)
            for (const auto &frame : voice.frames(s))
            {
                ASSERT_GE(frame.time_us, last[s]);
                last[s] = frame.time_us;
                if (frame.voiced && (frame.hz > 330) != high[s])
                {
                    high[s] = !high[s];
                    const double t = frame.time_us * 1e-6 - FakeMics::kStart;
                    changes[s].push_back(t - every * std::round(t / every));
                }
            }
    }
    EXPECT_EQ(voice.restarts(), 0u);
    for (const auto &list : changes)
    {
        ASSERT_GT(list.size(), 140u);
        const auto [low, top] = std::minmax_element(list.begin() + 2, list.end());
        EXPECT_LT(*top - *low, .012) << "from " << *low << " to " << *top;
        EXPECT_LT(std::abs(*top), .02);
    }
    for (std::size_t i = 2; i < std::min(changes[0].size(), changes[1].size()); ++i)
        EXPECT_NEAR(changes[0][i], changes[1][i], .012) << i;
}

// ---- calibration ----

TEST_F(Desk, OneSeriesOfClicksForAll)
{
    audio::Mixer mixer;
    constexpr int delays[] = {287, 190, 352};
    constexpr std::size_t kRoom = 1 << 17;
    std::array<std::vector<double>, 3> air;
    for (auto &a : air)
        a.assign(kRoom, 0);
    const auto hears = [&](int who)
    {
        return [&, who](int, double t)
        { return air[std::size_t(who)][std::size_t(std::llround(t * 48000)) % kRoom]; };
    };
    auto &dongle =
        mics.add("USBMIC", 2, [&](int channel, double t) { return hears(channel)(0, t); });
    auto &deaf = mics.add("Deaf", 1);
    auto &usb = mics.add("USB", 1, hears(2));
    tick();
    ASSERT_TRUE(choose(dongle, MicUse::two));
    ASSERT_TRUE(choose(deaf));
    ASSERT_TRUE(choose(usb));
    std::int64_t played = 0;
    audio::RoundTrip test;
    const auto step = [&]
    {
        for (; played < std::llround(mics.seconds() * 48000) + 768; played += 256)
        {
            std::int16_t out[512];
            mixer.render(out, 256);
            mixer.submitted(std::llround((FakeMics::kStart + played / 48000.) * 1e6));
            for (int i = 0; i < 256; ++i)
                for (std::size_t w = 0; w < 3; ++w)
                {
                    const auto at = std::size_t(played + i + delays[w] * 48);
                    air[w][at % kRoom] = out[2 * i] / 32768. * .2;
                }
        }
        tick();
        test.update();
    };
    for (int i = 0; i < 40; ++i)
        step();
    const int all[] = {mic1, mic2, mic3, mic4};
    test.start(voice, &mixer, all);
    for (int i = 0; i < 1200 && test.running(); ++i)
        step();
    ASSERT_FALSE(test.running());
    EXPECT_FALSE(voice.has_listener());
    for (auto [source, ms] : {std::pair{mic1, 287}, {mic2, 190}, {mic4, 352}})
    {
        ASSERT_NE(test.result(source), nullptr);
        EXPECT_EQ(test.result(source)->state, audio::RoundTrip::State::success) << source;
        EXPECT_NEAR(test.result(source)->delay_ms, ms, 3) << source;
    }
    EXPECT_EQ(test.result(mic3)->state, audio::RoundTrip::State::silent);
    // One alone, and one that is pulled out meanwhile.
    test.start(voice, &mixer, mic2);
    for (int i = 0; i < 100; ++i)
        step();
    mics.plug(dongle, false);
    for (int i = 0; i < 100; ++i)
        step();
    EXPECT_FALSE(test.running());
    EXPECT_EQ(test.result(mic2)->state, audio::RoundTrip::State::missing);
}

// ---- what is kept ----

TEST_F(Desk, KeepsChannelsAndDelaysWhileUnplugged)
{
    auto &dongle = mics.add("USBMIC", 2, tone(60));
    tick();
    ASSERT_TRUE(choose(dongle, MicUse::two));
    settings.mics[0].delay_ms = 251;
    settings.mics[1].delay_ms = 263;
    Settings again;
    ASSERT_TRUE(decode_settings(encode_settings(settings), &again));
    EXPECT_EQ(again.mics, settings.mics);
    // The next start, without it.
    FakeMics later;
    VoiceInput v;
    v.set_source(&later);
    later.update(again.mics);
    v.poll();
    EXPECT_TRUE(v.unplugged(mic1) && v.unplugged(mic2));
    EXPECT_EQ(v.source(0), mic1);
    EXPECT_EQ(v.source(1), mic2);
    EXPECT_EQ(v.delay(mic1, 280), 251);
    EXPECT_EQ(v.delay(mic2, 280), 263);
    auto &back = later.add("USBMIC", 2, tone(60));
    for (int i = 0; i < 20; ++i)
    {
        later.update(again.mics);
        later.advance(.016);
        v.poll();
    }
    EXPECT_TRUE(back.opened);
    EXPECT_EQ(v.status(mic1), audio::VoiceState::connected);
    // As one instead of two: the same cable, so the same delay until it is measured.
    ASSERT_TRUE(
        audio::choose_mic(again, later.table.devices(), later.table.devices()[0], MicUse::one));
    EXPECT_EQ(audio::mics_used(again), 1);
    EXPECT_EQ(again.mics.back().delay_ms, 251);
}

TEST(MicSettings, OldAndDamagedFiles)
{
    Settings before;
    before.measured = true;
    before.round_trip_ms = 231;
    before.ui_volume = 3;
    auto bytes = encode_settings(before);
    EXPECT_EQ(bytes[0], 16);
    bytes.resize(bytes.size() - 6); // strip v12 through v16, including the empty mic count
    Settings after;
    EXPECT_FALSE(decode_settings(bytes, &after));
    bytes[0] = 11;
    ASSERT_TRUE(decode_settings(bytes, &after));
    EXPECT_EQ(after.round_trip_ms, 231);
    EXPECT_TRUE(after.measured && after.mics.empty());
    EXPECT_EQ(after.ui_volume, 3);

    before.mics = {{"A", 0, Channel::left, 1, 300},
                   {"B", 2, Channel::both, 1, 5},
                   {"", 0, Channel::right, 9, -1}};
    bytes = encode_settings(before);
    ASSERT_TRUE(decode_settings(bytes, &after));
    ASSERT_EQ(after.mics.size(), 3u);
    EXPECT_EQ(after.mics[0], before.mics[0]);
    EXPECT_EQ(after.mics[1].slot, -1); // two can't have one place
    EXPECT_EQ(after.mics[1].twin, 2);
    EXPECT_EQ(after.mics[1].delay_ms, -1);
    EXPECT_EQ(after.mics[2].slot, -1);
    for (std::size_t size = 0; size < bytes.size(); ++size)
        EXPECT_FALSE(decode_settings(std::string_view(bytes).substr(0, size), &after)) << size;
}
} // namespace
