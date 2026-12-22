// GoldenNote - Phone Host: host tests for the server core without a network.
// Copyright (C) 2026 GoldenNote contributors
// SPDX-License-Identifier: GPL-3.0-or-later

#include "net/address.hpp"
#include "net/identity.hpp"
#include "yt/qr.hpp"
#include "net/parse.hpp"
#include "net/phones.hpp"
#include "net/rate_limit.hpp"
#include "net/snapshot.hpp"

#include <atomic>
#include <cmath>
#include <gtest/gtest.h>
#include <random>
#include <string>
#include <thread>
#include <vector>

using namespace hui::net;

namespace
{
constexpr std::int64_t kMs = 1'000'000;
constexpr std::int64_t kSecond = 1000 * kMs;

Parse head_of(const std::string &text, HttpHead &head)
{
    return parse_head(text, head);
}

bool accepts(const std::string &text)
{
    Message message;
    return parse_message(text, message);
}

Message batch_of(std::uint32_t seq, double offset_ms, std::vector<double> times)
{
    Message message;
    message.has_seq = message.has_offset = message.has_rtt = true;
    message.seq = seq;
    message.offset_ms = offset_ms;
    message.rtt_ms = 3;
    for (const double time : times)
        message.notes[message.note_count++] = {time, 440, -12};
    return message;
}

Interface interface_of(const char *name, std::uint32_t address, std::uint32_t mask)
{
    Interface interface;
    std::snprintf(interface.name, sizeof(interface.name), "%s", name);
    interface.address = address;
    interface.mask = mask;
    return interface;
}
} // namespace

TEST(Http, ReadsWhatBrowsersSend)
{
    const std::string text =
        "GET /wss HTTP/1.1\r\nHost: 172.16.10.2:8443\r\norigin:  https://x \r\n"
        "Connection: keep-alive, Upgrade\r\nUPGRADE: websocket\r\n"
        "Sec-WebSocket-Key: dGhlIHNhbXBsZSBub25jZQ==\r\nX-Other: \r\n\r\nrest";
    HttpHead head;
    ASSERT_EQ(head_of(text, head), Parse::ok);
    EXPECT_EQ(head.method, "GET");
    EXPECT_EQ(head.target, "/wss");
    EXPECT_EQ(head.host, "172.16.10.2:8443");
    EXPECT_EQ(head.origin, "https://x");
    EXPECT_EQ(text.substr(head.bytes), "rest");
    EXPECT_TRUE(list_has(head.connection, "upgrade"));
    EXPECT_FALSE(list_has(head.connection, "up"));
    EXPECT_TRUE(valid_websocket_key(head.websocket_key));
    // Every shorter piece is merely incomplete.
    for (std::size_t size = 0; size < head.bytes; ++size)
    {
        HttpHead partial;
        EXPECT_EQ(head_of(text.substr(0, size), partial), Parse::incomplete) << size;
    }
}

TEST(Http, RefusesEverythingOdd)
{
    const std::string host = "Host: a\r\n";
    for (const std::string &text : std::vector<std::string>{
             std::string{"\r\n\r\n"},
             "GET  / HTTP/1.1\r\n" + host + "\r\n",
             "GET / HTTP/1.0\r\n" + host + "\r\n",
             "GET / HTTP/1.1 \r\n" + host + "\r\n",
             "GET /\x01 HTTP/1.1\r\n\r\n",
             "GET /\x80 HTTP/1.1\r\n\r\n",
             "GET / HTTP/1.1\n" + host + "\n",
             "GET / HTTP/1.1\r\n" + host + host + "\r\n",
             "GET / HTTP/1.1\r\nHost : a\r\n\r\n",
             "GET / HTTP/1.1\r\nHost:\r\n\r\n",
             "GET / HTTP/1.1\r\n folded: a\r\n\r\n",
             "GET / HTTP/1.1\r\nX: a\rb\r\n\r\n",
             std::string{"GET / HTTP/1.1\r\nX: a\0b\r\n\r\n", 26},
             std::string{"POST / HTTP/1.1\r\nContent-Length: 1\r\nContent-Length: 1\r\n\r\n"},
             std::string{"POST / HTTP/1.1\r\nContent-Length: +1\r\n\r\n"},
             std::string{"POST / HTTP/1.1\r\nContent-Length: 9999999999\r\n\r\n"},
             "GET / HTTP/1.1\r\nX: " + std::string(kMaxHead, 'a') + "\r\n\r\n",
         })
    {
        HttpHead head;
        EXPECT_EQ(head_of(text, head), Parse::bad) << text.substr(0, 60);
    }
    std::string many = "GET / HTTP/1.1\r\n";
    for (std::size_t i = 0; i <= kMaxHeaders; ++i)
        many += "X: 1\r\n";
    HttpHead head;
    EXPECT_EQ(head_of(many + "\r\n", head), Parse::bad);
    EXPECT_FALSE(valid_websocket_key("dGhlIHNhbXBsZSBub25jZR=="));
    EXPECT_FALSE(valid_websocket_key("dGhlIHNhbXBsZSBub25jZQ="));
}

TEST(WebSocket, Frames)
{
    WsFrame frame;
    const std::uint8_t hello[] = {0x81,    0x85,    1,       2,       3,      4,
                                  'h' ^ 1, 'e' ^ 2, 'l' ^ 3, 'l' ^ 4, 'o' ^ 1};
    ASSERT_EQ(parse_ws_frame(hello, sizeof(hello), frame), Parse::ok);
    EXPECT_EQ(frame.header_bytes, 6U);
    EXPECT_EQ(frame.payload_bytes, 5U);
    for (std::size_t size = 0; size < sizeof(hello); ++size)
        EXPECT_EQ(parse_ws_frame(hello, size, frame), Parse::incomplete);

    const auto bad = [&](std::initializer_list<int> bytes)
    {
        const std::vector<std::uint8_t> data(bytes.begin(), bytes.end());
        return parse_ws_frame(data.data(), data.size(), frame) == Parse::bad;
    };
    EXPECT_TRUE(bad({0x01}));                    // first piece of several
    EXPECT_TRUE(bad({0x80}));                    // continuation
    EXPECT_TRUE(bad({0x82}));                    // binary
    EXPECT_TRUE(bad({0xc1}));                    // extension bit
    EXPECT_TRUE(bad({0x81, 0x05}));              // not masked
    EXPECT_TRUE(bad({0x81, 0xff}));              // 64-bit length
    EXPECT_TRUE(bad({0x89, 0xfe}));              // long ping
    EXPECT_TRUE(bad({0x81, 0xfe, 0x00, 0x7d}));  // length in the wrong form
    EXPECT_TRUE(bad({0x81, 0xfe, 0x20, 0x01}));  // 8193 bytes
    EXPECT_FALSE(bad({0x81, 0xfe, 0x20, 0x00})); // 8192 bytes, still to come
}

TEST(Messages, JoinAndBatch)
{
    Message m;
    ASSERT_TRUE(parse_message(R"({"code":"ABCDEFGH","id":"0123456789abcdef","seq":7})", m));
    EXPECT_TRUE(m.is_join());
    EXPECT_FALSE(m.is_batch());
    EXPECT_STREQ(m.code, "ABCDEFGH");
    EXPECT_EQ(m.id, UINT64_C(0x0123456789abcdef));
    ASSERT_TRUE(parse_message(
        R"( { "seq" : 3, "offset":-12.345, "rtt":4, "notes":[[1234.56,440.25,-12.5],[1244,0,-80]] } )",
        m));
    EXPECT_TRUE(m.is_batch());
    EXPECT_FALSE(m.is_join());
    EXPECT_DOUBLE_EQ(m.offset_ms, -12.345);
    ASSERT_EQ(m.note_count, 2U);
    EXPECT_DOUBLE_EQ(m.notes[0].time_ms, 1234.56);
    EXPECT_FLOAT_EQ(m.notes[0].hz, 440.25F);
}

TEST(Messages, RefusesEverythingElse)
{
    const std::string note = "[1,440,-12]";
    std::string thirteen = note;
    for (int i = 0; i < 12; ++i)
        thirteen += "," + note;
    for (const std::string &text : std::vector<std::string>{
             std::string{},
             std::string{"{"},
             std::string{"{}"},
             std::string{"[]"},
             std::string{R"({"seq":1)"},
             std::string{R"({"seq":1}x)"},
             std::string{R"({"seq":1,})"},
             std::string{R"({"seq":1,"seq":2})"},
             std::string{R"({"seq":-1})"},
             std::string{R"({"seq":1.5})"},
             std::string{R"({"seq":1e3})"},
             std::string{R"({"seq":01})"},
             std::string{R"({"seq":3000000000})"},
             std::string{R"({"seq":"1"})"},
             std::string{R"({"seq":true})"},
             std::string{R"({"rtt":-1})"},
             std::string{R"({"offset":NaN})"},
             std::string{R"({"offset":1234567890123})"},
             std::string{R"({"offset":1.1234567})"},
             std::string{R"({"offset":.5})"},
             std::string{R"({"offset":5.})"},
             std::string{R"({"code":"ABCDEFG"})"},
             std::string{R"({"code":"ABCDEFGHI"})"},
             std::string{R"({"code":"ABC"})"},
             std::string{"{\"code\":\"ABCDEFG\x80\"}"},
             std::string{R"({"id":"0123456789ABCDEF"})"},
             std::string{R"({"id":"0123"})"},
             std::string{R"({"other":1})"},
             std::string{R"({"notes":[]})"},
             std::string{R"({"notes":[[1,440]]})"},
             std::string{R"({"notes":[[1,440,-12,1]]})"},
             std::string{R"({"notes":[[1,49,-12]]})"},
             std::string{R"({"notes":[[1,1201,-12]]})"},
             std::string{R"({"notes":[[1,440,31]]})"},
             std::string{R"({"notes":[[1,440,-121]]})"},
             R"({"notes":[)" + thirteen + "]}",
             std::string(5000, '['),
             std::string(kMaxMessage + 1, ' '),
         })
        EXPECT_FALSE(accepts(text)) << text.substr(0, 60);
}

// Any bytes at all, and good messages with a few bytes changed: no crash, no bad read (the
// sanitizers watch), and whatever is accepted keeps its limits.
TEST(Messages, RandomBytes)
{
    std::mt19937 random{38};
    const std::string seeds[] = {
        R"({"code":"ABCDEFGH","id":"0123456789abcdef","seq":7})",
        R"({"seq":3,"offset":-12.345,"rtt":4,"notes":[[1234.56,440.25,-12.5],[1244,0,-80]]})",
        "GET / HTTP/1.1\r\nHost: a\r\nContent-Length: 5\r\n\r\nhello",
        std::string{"\x81\x85\x01\x02\x03\x04hello", 11},
    };
    for (int round = 0; round < 60000; ++round)
    {
        std::string text;
        if (round % 4 == 0)
        {
            text.resize(random() % 300);
            for (char &c : text)
                c = static_cast<char>(random());
        }
        else
        {
            text = seeds[random() % 4];
            for (std::uint32_t i = random() % 4; i > 0; --i)
                text[random() % text.size()] = static_cast<char>(random());
            text.resize(random() % (text.size() + 1));
        }
        // An exactly sized heap copy, so that one byte too far is noticed.
        const std::vector<char> copy(text.begin(), text.end());
        Message message;
        if (parse_message({copy.data(), copy.size()}, message))
        {
            EXPECT_LE(message.note_count, kMaxNotes);
            for (std::size_t i = 0; i < message.note_count; ++i)
                EXPECT_TRUE(message.notes[i].hz == 0 || message.notes[i].hz >= 50);
        }
        HttpHead head;
        if (parse_head({copy.data(), copy.size()}, head) == Parse::ok)
            EXPECT_LE(head.bytes, copy.size());
        WsFrame frame;
        if (parse_ws_frame(reinterpret_cast<const std::uint8_t *>(copy.data()), copy.size(),
                           frame) == Parse::ok)
            EXPECT_LE(frame.header_bytes + frame.payload_bytes, copy.size());
    }
}

// The phone's clock began at another moment and runs 100 ppm fast; every ten seconds its
// page measures the offset, up to 0.5 ms wrong. (How well it measures: test_timing.js.)
TEST(Notes, TimesFollowAnOffsetAndDrift)
{
    static NoteRing ring;
    Phones phones{ring};
    std::mt19937 random{7};
    const auto to_phone = [](double console_ms) { return (console_ms - 987654.0) * 1.0001; };
    double now_ms = 5e6;
    ASSERT_EQ(phones.join(1, 0, 23, false, static_cast<std::int64_t>(now_ms * 1e6)), 0);
    double offset = 0;
    double worst = 0;
    std::int64_t last = 0;
    std::uint32_t expected = 0;
    for (std::uint32_t seq = 0; seq < 20 * 180; ++seq)
    {
        if (seq % 200 == 0)
            offset = now_ms - to_phone(now_ms) + (static_cast<double>(random() % 1001) / 1000 - .5);
        std::vector<double> sung;
        for (int i = 0; i < 5; ++i)
            sung.push_back(now_ms + i * 10);
        std::vector<double> times;
        for (const double time : sung)
            times.push_back(std::round(to_phone(time) * 100) / 100);
        now_ms += 50;
        ASSERT_EQ(phones.batch(0, batch_of(seq, offset, times),
                               static_cast<std::int64_t>((now_ms + 20) * 1e6)),
                  BatchResult::ok);
        for (const double time : sung)
        {
            NoteFrame note;
            ASSERT_TRUE(ring.pop(note));
            ASSERT_GT(note.time_ns, last);
            last = note.time_ns;
            worst = std::max(worst, std::fabs(static_cast<double>(note.time_ns) / 1e6 - time));
            ++expected;
        }
    }
    EXPECT_LT(worst, 2.0);
    const PhoneStats stats = phones.stats(0);
    EXPECT_EQ(stats.frames, expected);
    EXPECT_EQ(stats.lost + stats.late + stats.backwards + stats.wrong_time + stats.gaps, 0U);
    EXPECT_EQ(stats.syncs, 18U);
    EXPECT_EQ(stats.clock_jumps, 0U);
    EXPECT_LT(stats.clock_spread_us, 25000U); // 180 s of 100 ppm, and the errors
    EXPECT_NEAR(stats.delay50_ms, 50, 2);     // the middle one of 30, 40, 50, 60, 70
}

TEST(Notes, CountsWhatIsMissing)
{
    static NoteRing ring;
    Phones phones{ring};
    const std::int64_t now = 100 * kSecond;
    ASSERT_EQ(phones.join(9, 0, 1, false, now), 0);
    EXPECT_EQ(phones.batch(0, batch_of(0, 0, {99900}), now), BatchResult::ok);
    EXPECT_EQ(phones.batch(0, batch_of(3, 0, {99950}), now), BatchResult::ok); // 1 and 2 missing
    EXPECT_EQ(phones.batch(0, batch_of(3, 0, {99950}), now), BatchResult::late);
    EXPECT_EQ(phones.batch(0, batch_of(1, 0, {99960}), now), BatchResult::late);
    EXPECT_EQ(phones.batch(0, batch_of(4, 0, {99940, 99960}), now), BatchResult::ok);
    // A clock an hour off, the future, and numbers that don't fit: all of the batch goes.
    EXPECT_EQ(phones.batch(0, batch_of(5, -3600e3, {99970}), now), BatchResult::wrong_time);
    EXPECT_EQ(phones.batch(0, batch_of(6, 0, {99970, 101000}), now), BatchResult::wrong_time);
    EXPECT_EQ(phones.batch(0, batch_of(7, 9e11, {9e11}), now), BatchResult::wrong_time);
    const PhoneStats stats = phones.stats(0);
    EXPECT_EQ(stats.lost, 2U);
    EXPECT_EQ(stats.late, 2U);
    EXPECT_EQ(stats.backwards, 1U);
    EXPECT_EQ(stats.wrong_time, 3U);
    EXPECT_EQ(stats.frames, 3U);
    EXPECT_EQ(stats.gaps, 1U);
    EXPECT_EQ(stats.max_gap_ms, 50U);
    NoteFrame note;
    for (const std::int64_t time : {99900, 99950, 99960})
    {
        ASSERT_TRUE(ring.pop(note));
        EXPECT_EQ(note.time_ns, time * kMs);
    }
    EXPECT_FALSE(ring.pop(note));
}

TEST(Notes, AFullRingIsCounted)
{
    static NoteRing ring;
    Phones phones{ring};
    ASSERT_EQ(phones.join(9, 0, 1, false, kSecond), 0);
    for (std::uint32_t i = 0; i < 1100; ++i)
    {
        const double ms = 1000 + i * 10;
        ASSERT_EQ(phones.batch(0, batch_of(i, 0, {ms}), static_cast<std::int64_t>(ms) * kMs),
                  BatchResult::ok);
    }
    EXPECT_EQ(ring.dropped(), 1100U - 1024U);
    NoteFrame note;
    int held = 0;
    while (ring.pop(note))
        ++held;
    EXPECT_EQ(held, 1024);
}

TEST(Notes, Names)
{
    for (int note = 24; note < 90; ++note)
    {
        for (const double cents : {-49.0, 0.0, 49.0})
        {
            const double hz = 440 * std::pow(2, (note - 69 + cents / 100) / 12);
            EXPECT_EQ(midi_note(static_cast<float>(hz)), note) << cents;
        }
    }
    EXPECT_EQ(midi_note(0), -1);
    EXPECT_EQ(midi_note(-1), -1);
    EXPECT_EQ(midi_note(NAN), -1);
}

TEST(Places, FourAndAWaitingFifth)
{
    static NoteRing ring;
    Phones phones{ring};
    for (std::uint64_t id = 1; id <= 4; ++id)
        EXPECT_EQ(phones.join(id, 0, 1, false, kSecond), static_cast<int>(id - 1));
    EXPECT_EQ(phones.join(5, 0, 1, false, 1000 * kSecond), -1);
    phones.disconnected(2, 1000 * kSecond);
    EXPECT_EQ(phones.join(5, 0, 1, false, 1059 * kSecond), -1); // may come back within a minute
    EXPECT_EQ(phones.join(3, 12, 1, false, 1059 * kSecond), 2); // and does
    EXPECT_EQ(phones.stats(2).joins, 2U);
    phones.disconnected(2, 1100 * kSecond);
    EXPECT_EQ(phones.join(5, 0, 1, false, 1160 * kSecond), 2);
    EXPECT_EQ(phones.stats(2).joins, 1U);
    EXPECT_EQ(phones.find(3), -1);
}

TEST(Limits, BucketsAndCodes)
{
    TokenBucket bucket{10, 30};
    const std::int64_t start = 50 * kSecond;
    int taken = 0;
    for (int i = 0; i < 100; ++i)
        taken += bucket.take(start) ? 1 : 0;
    EXPECT_EQ(taken, 30);
    for (int i = 1; i <= 1000; ++i)
        taken += bucket.take(start + i * 10 * kMs) ? 1 : 0;
    EXPECT_EQ(taken, 130);

    Guests guests;
    for (int i = 0; i < 5; ++i)
    {
        EXPECT_TRUE(guests.get(7, start).may_try_code(start));
        guests.get(7, start).wrong_code(start);
    }
    EXPECT_FALSE(guests.get(7, start).may_try_code(start + 59 * kSecond));
    EXPECT_TRUE(guests.get(8, start).may_try_code(start));
    EXPECT_TRUE(guests.get(7, start).may_try_code(start + 60 * kSecond));
}

TEST(Address, ChoosesTheHomeNetwork)
{
    constexpr std::uint32_t kCable = 0xac100114; // 172.16.1.20
    constexpr std::uint32_t kWifi = 0x0a000005;  // 10.0.0.5
    AddressSearch search;
    choose_interface(search);
    EXPECT_FALSE(search.found);
    search.count = 2;
    search.interfaces[0] = interface_of("wlan0", kWifi, 0xff000000);
    search.interfaces[1] = interface_of("eth0", kCable, 0xffffff00);
    choose_interface(search); // no way to the internet
    EXPECT_TRUE(search.found);
    EXPECT_EQ(search.chosen.address, kWifi);
    search.route_address = kCable;
    choose_interface(search);
    EXPECT_EQ(search.chosen.address, kCable);
    EXPECT_FALSE(search.mask_guessed);
    EXPECT_TRUE(same_subnet(search.chosen, 0xac1001fe));
    EXPECT_FALSE(same_subnet(search.chosen, 0xac100201));

    search = {};
    search.route_address = kCable; // the list was refused
    choose_interface(search);
    EXPECT_TRUE(search.found && search.mask_guessed);
    EXPECT_EQ(search.chosen.mask, 0xffffff00U);

    search = {};
    search.route_address = 0x08080808; // a public address is no home network
    choose_interface(search);
    EXPECT_FALSE(search.found);

    for (const std::uint32_t mask : {0U, 0xfe000000U, 0xff00ff00U, 0xff000000U})
    {
        search = {};
        search.count = 1;
        search.interfaces[0] = interface_of("eth0", kCable, mask);
        choose_interface(search);
        EXPECT_EQ(search.chosen.mask, 0xffffff00U) << std::hex << mask;
        EXPECT_TRUE(search.mask_guessed);
    }
    char text[16];
    format_address(text, kCable);
    EXPECT_STREQ(text, "172.16.1.20");
}

TEST(Identity, CodesAndKeysDiffer)
{
    const RandomCheck random = prepare_random();
    EXPECT_TRUE(random.ok);
    EXPECT_TRUE(random.kernel_ok);
    EXPECT_EQ(random.openssl_status, 1);
    char a[kCodeLength + 1];
    char b[kCodeLength + 1];
    ASSERT_TRUE(make_code(a) && make_code(b));
    EXPECT_FALSE(same_code(a, b));
    EXPECT_TRUE(same_code(a, a));
    EXPECT_EQ(std::string{a}.find_first_not_of(kCodeLetters), std::string::npos);

    Identity one;
    Identity two;
    EXPECT_FALSE(one.make_certificate(0x7f000001, 1765000000)); // no key yet
    ASSERT_TRUE(one.make_key() && two.make_key());
    ASSERT_TRUE(one.make_certificate(0x7f000001, 1765000000));
    ASSERT_TRUE(two.make_certificate(0x7f000001, 1765000000));
    EXPECT_NE(one.context(), nullptr);
    EXPECT_NE(one.fingerprint(), two.fingerprint());
}

TEST(LinkCode, FitsTheLongestLink)
{
    yt::QrImage qr;
    ASSERT_TRUE(yt::make_qr("https://100.100.100.200:38443/?c=ABCDEFGH", 1, &qr));
    EXPECT_LE(qr.width, 41);
    for (const auto &corner : {std::pair{4, 4}, {qr.width - 11, 4}, {4, qr.height - 11}})
    {
        const int x = corner.first;
        const int y = corner.second;
        auto dark = [&](int dx, int dy)
        { return qr.rgba[4 * ((y + dy) * qr.width + x + dx)] == 0; };
        EXPECT_TRUE(dark(0, 0) && dark(6, 6) && dark(3, 3));
        EXPECT_FALSE(dark(1, 1));
    }
}

TEST(Snapshot, NeverTornNeverOld)
{
    struct Pair
    {
        std::uint64_t a = 0;
        std::uint64_t b = 0;
    };
    static Snapshot<Pair> shared;
    constexpr std::uint64_t kLast = 200000;
    std::thread writer{[]
                       {
                           for (std::uint64_t i = 1; i <= kLast; ++i)
                           {
                               shared.back() = {i, ~i};
                               shared.publish();
                           }
                       }};
    std::uint64_t last = 0;
    while (last < kLast)
    {
        const Pair pair = shared.read();
        if (pair.a == 0)
            continue;
        ASSERT_EQ(pair.b, ~pair.a);
        ASSERT_GE(pair.a, last);
        last = pair.a;
    }
    writer.join();
}
