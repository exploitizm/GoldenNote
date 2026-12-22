// GoldenNote - Unit tests for online protocol, names, clock sync, scoring version and client state.
// Copyright (C) 2026 GoldenNote contributors
// SPDX-License-Identifier: GPL-3.0-or-later

#include "core/version.hpp"
#include "karaoke/chart.hpp"
#include "karaoke/scoring.hpp"
#include "online/client.hpp"
#include "online/clock.hpp"
#include "online/names.hpp"
#include "online/protocol.hpp"
#include "online/returning.hpp"
#include "online/storage.hpp"

#include <gtest/gtest.h>

#include <atomic>
#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdlib>
#include <deque>
#include <filesystem>
#include <functional>
#include <iterator>
#include <map>
#include <thread>
#include <mutex>
#include <set>
#include <string>
#include <vector>

namespace
{

using namespace hui::online;

// Fake in-memory WebSocket for deterministic state machine tests (including every close code).
class FakeWs final : public WsConnection
{
  public:
    struct Shared
    {
        std::mutex mu;
        std::deque<WsEvent> rx;
        std::vector<std::string> tx;
        std::atomic<int> connects{0};
        WsOpenResult open_result{true, 101, "", 0, ""};
    };

    explicit FakeWs(std::shared_ptr<Shared> shared) : shared_(std::move(shared))
    {
    }

    WsOpenResult connect(const std::string &,
                         const std::vector<std::pair<std::string, std::string>> &,
                         const std::atomic<bool> &abort) override
    {
        shared_->connects.fetch_add(1);
        if (abort.load())
            return {false, 0, "", 0, "aborted"};
        std::lock_guard<std::mutex> lock(shared_->mu);
        return shared_->open_result;
    }

    bool send_text(const std::string &text, const std::atomic<bool> &) override
    {
        std::lock_guard<std::mutex> lock(shared_->mu);
        shared_->tx.push_back(text);
        return true;
    }

    WsEvent poll(int timeout_ms, const std::atomic<bool> &abort) override
    {
        const auto deadline =
            std::chrono::steady_clock::now() + std::chrono::milliseconds(timeout_ms);
        while (!abort.load())
        {
            {
                std::lock_guard<std::mutex> lock(shared_->mu);
                if (!shared_->rx.empty())
                {
                    WsEvent ev = std::move(shared_->rx.front());
                    shared_->rx.pop_front();
                    return ev;
                }
            }
            if (std::chrono::steady_clock::now() >= deadline)
                break;
            std::this_thread::sleep_for(std::chrono::milliseconds(2));
        }
        return {};
    }

    void close() override
    {
    }

  private:
    std::shared_ptr<Shared> shared_;
};

TEST(OnlineScoringVersion, FixedSingingMatchesScoringVersion)
{
    // If this score ever changes, bump karaoke::kScoringVersion in src/karaoke/scoring.hpp
    // and update the expected score below.
    static constexpr const char *kChart = "#TITLE:Version Guard\n"
                                          "#ARTIST:Test\n"
                                          "#BPM:120\n"
                                          "#GAP:0\n"
                                          ": 0 8 9 La\n"
                                          "* 10 8 12 Sol\n"
                                          "- 20\n"
                                          ": 22 8 9 La\n"
                                          "E\n";
    const auto parsed = karaoke::parse_chart(kChart);
    ASSERT_FALSE(parsed.has_fatal());
    const auto song = karaoke::prepare_song(parsed, 0, karaoke::Difficulty::Normal);
    ASSERT_TRUE(song.scorable);

    // Synthesize exact pitch frames every 5 ms: 60+9=69 (A4=440Hz), 60+12=72 (C5=523.251Hz).
    std::vector<karaoke::PitchFrame> frames;
    for (int i = 0; i < 800; ++i)
    {
        const double t = i * 0.005;
        double hz = 440.0;
        if (t >= 1.2 && t < 2.4)
            hz = 523.2511306011972;
        karaoke::PitchFrame f;
        f.t_s = t;
        f.hz = static_cast<float>(hz);
        f.confidence = 0.95f;
        f.rms_db = -12.0f;
        f.voiced = true;
        frames.push_back(f);
    }
    const karaoke::ScoreResult res = karaoke::score_all(song, frames, 0.0);
    EXPECT_EQ(karaoke::kScoringVersion, 1);
    EXPECT_EQ(res.score, 10000);
}

TEST(OnlineNames, WordListsAreCleanAndUnique)
{
    EXPECT_GE(first_word_count(), 128u);
    EXPECT_GE(second_word_count(), 128u);
    EXPECT_LE(first_word_count(), static_cast<std::size_t>(kMaxWordIndex + 1));
    EXPECT_LE(second_word_count(), static_cast<std::size_t>(kMaxWordIndex + 1));

    std::set<std::string_view> seen1;
    for (std::size_t i = 0; i < first_word_count(); ++i)
    {
        const auto w = first_word(static_cast<int>(i));
        EXPECT_FALSE(w.empty());
        EXPECT_TRUE(seen1.insert(w).second) << "duplicate first word: " << w;
    }
    std::set<std::string_view> seen2;
    for (std::size_t i = 0; i < second_word_count(); ++i)
    {
        const auto w = second_word(static_cast<int>(i));
        EXPECT_FALSE(w.empty());
        EXPECT_TRUE(seen2.insert(w).second) << "duplicate second word: " << w;
    }

    EXPECT_EQ(format_name({0, 0, 27}, 1), "Amber Acorn 27");
    // Unknown word index from a future version falls back to "Singer N".
    EXPECT_EQ(format_name({999, 0, 1}, 2), "Singer 2");
    EXPECT_EQ(format_name({0, 999, 1}, 3), "Singer 3");
    EXPECT_EQ(format_name({-1, 0, 1}, 4), "Singer 4");

    std::uint64_t rng = 42;
    const SingerName a = make_random_name(&rng);
    const SingerName b = make_random_name(&rng, &a);
    EXPECT_NE(a, b);
}

TEST(OnlineProtocol, EncodersAndExactPing)
{
    EXPECT_EQ(encode_ping(), "{\"t\":\"ping\"}");
    EXPECT_EQ(encode_ping().size(), 12u);

    const std::string hello = encode_hello("1.2.0", 1, {{1, {12, 7, 42}}, {2, {3, 88, 5}}},
                                           BackSeat{2, "0f3a5c7e9b1d2f4a6c8e0b1d3f5a7c9e"});
    EXPECT_FALSE(hello.empty());
    EXPECT_LE(hello.size(), kMaxClientMessageBytes);

    EXPECT_FALSE(encode_song("0123456789abcdef0123456789abcdef").empty());
    EXPECT_TRUE(encode_song("NOT_A_FINGERPRINT").empty());
    EXPECT_FALSE(encode_have(3, true).empty());
    EXPECT_FALSE(encode_ready(3, {{1, 2, 0}, {2, 1, 2}}).empty());
    EXPECT_FALSE(encode_start(3).empty());
    EXPECT_FALSE(encode_cancel(3).empty());
    EXPECT_FALSE(encode_live(3, 57, 28450, LivePlaybackState::playing,
                             {{1, 2210, {{8, 93}}, {43, std::nullopt, 70}}})
                     .empty());
    EXPECT_FALSE(encode_done(3, {{1, 8731}}).empty());
    EXPECT_FALSE(encode_give_up(3).empty());
    EXPECT_EQ(encode_leave(), "{\"t\":\"leave\"}");
}

TEST(OnlineProtocol, ServerUrlAndRoomCodeValidation)
{
    EXPECT_TRUE(is_valid_room_code("BCDFG"));
    EXPECT_FALSE(is_valid_room_code("AEIOU"));
    EXPECT_FALSE(is_valid_room_code("bcdfg"));
    EXPECT_FALSE(is_valid_room_code("BCDF"));
    EXPECT_FALSE(is_valid_room_code("BCDFGH"));

    auto wss = parse_server_url("wss://rooms.example.com/path/");
    ASSERT_TRUE(wss.has_value());
    EXPECT_TRUE(wss->secure);
    EXPECT_EQ(wss->ws_base, "wss://rooms.example.com/path");

    auto https = parse_server_url("https://rooms.example.com");
    ASSERT_TRUE(https.has_value());
    EXPECT_EQ(https->ws_base, "wss://rooms.example.com");

    auto local = parse_server_url("ws://127.0.0.1:8787", true);
    ASSERT_TRUE(local.has_value());
    EXPECT_FALSE(local->secure);
    EXPECT_EQ(local->ws_base, "ws://127.0.0.1:8787");

    auto lan = parse_server_url("http://172.16.1.10:8787", true);
    ASSERT_TRUE(lan.has_value());
    EXPECT_EQ(lan->ws_base, "ws://172.16.1.10:8787");

    // Plain ws:// to public host is always refused.
    EXPECT_FALSE(parse_server_url("ws://rooms.example.com", true).has_value());
    // Plain ws:// refused when insecure private disallowed.
    EXPECT_FALSE(parse_server_url("ws://127.0.0.1:8787", false).has_value());
    // Query/fragment/control chars refused.
    EXPECT_FALSE(parse_server_url("wss://rooms.example.com/?a=1").has_value());
}

TEST(OnlineProtocol, ParsesAllServerMessagesAndIgnoresUnknowns)
{
    auto w = parse_server_message(
        R"({"t":"welcome","protocol":1,"code":"BCDFG","seat":2,"secret":"0f3a5c7e9b1d2f4a6c8e0b1d3f5a7c9e","n":0,"future":123})");
    ASSERT_TRUE(w.has_value());
    EXPECT_EQ(w->kind, ServerMsgKind::welcome);
    EXPECT_EQ(w->welcome.code, "BCDFG");
    EXPECT_EQ(w->welcome.seat, 2);

    auto r = parse_server_message(
        R"({"t":"room","phase":"singing","host":1,"consoles":[
            {"seat":1,"online":true,"game":"1.2.0","state":"singing","singers":[{"place":1,"name":[12,7,42]}]},
            {"seat":2,"online":false,"game":"1.2.0","state":"future_state","singers":[{"place":1,"name":[3,88,5]}]}
        ],"round":{"round":3,"song":"0123456789abcdef0123456789abcdef","at":1797127345678,"singers":[
            {"seat":1,"place":1,"part":1,"difficulty":1},{"seat":2,"place":1,"part":2,"difficulty":0}
        ]}})");
    ASSERT_TRUE(r.has_value());
    EXPECT_EQ(r->kind, ServerMsgKind::room);
    EXPECT_EQ(r->room.phase, RoomPhase::singing);
    ASSERT_EQ(r->room.consoles.size(), 2u);
    EXPECT_EQ(r->room.consoles[1].state, ConsoleState::idle); // unknown state -> idle
    ASSERT_TRUE(r->room.round.has_value());
    EXPECT_EQ(*r->room.round->at, 1797127345678LL);

    auto unknown_kind = parse_server_message(R"({"t":"future_event","x":1})");
    ASSERT_TRUE(unknown_kind.has_value());
    EXPECT_EQ(unknown_kind->kind, ServerMsgKind::ignored);

    // Out-of-range fields rejected.
    EXPECT_FALSE(
        parse_server_message(R"({"t":"live","seat":5,"pos":0,"state":"playing","singers":[]})")
            .has_value());
    EXPECT_FALSE(
        parse_server_message(
            R"({"t":"live","seat":1,"pos":0,"state":"playing","singers":[{"place":1,"score":10001}]})")
            .has_value());
}

TEST(OnlineProtocol, FuzzRandomBytesNeverCrashes)
{
    std::uint64_t rng = 0xfeedfacecafebeefull;
    for (int i = 0; i < 500; ++i)
    {
        rng = rng * 6364136223846793005ull + 1442695040888963407ull;
        const std::size_t len = static_cast<std::size_t>(rng % 300);
        std::string junk(len, '\0');
        for (std::size_t j = 0; j < len; ++j)
        {
            rng = rng * 6364136223846793005ull + 1;
            junk[j] = static_cast<char>((rng >> 32) & 0xff);
        }
        (void)parse_server_message(junk);
    }
    // Oversized message rejected cleanly.
    std::string huge(kMaxServerMessageBytes + 10, 'a');
    EXPECT_FALSE(parse_server_message(huge).has_value());
}

TEST(OnlineProtocol, EveryCloseCodeAndErrorHasPlayerWords)
{
    for (int code = 4000; code <= 4014; ++code)
    {
        const ErrorGuidance g = describe_close_code(code, std::nullopt, 1);
        EXPECT_FALSE(g.message.empty()) << "close code " << code;
    }
    // Replaced must NEVER reconnect.
    const ErrorGuidance replaced = describe_close_code(4009, std::nullopt, 1);
    EXPECT_FALSE(replaced.should_reconnect);
    EXPECT_TRUE(replaced.clear_saved_room);

    // `back` retries without back.
    const ErrorGuidance back = describe_close_code(4008, std::nullopt, 1);
    EXPECT_TRUE(back.retry_without_back);

    // HTTP failures.
    EXPECT_FALSE(describe_http_failure(404, "no_room", 0, "").message.empty());
    EXPECT_FALSE(describe_http_failure(429, "wait", 60, "").message.empty());
    EXPECT_FALSE(describe_http_failure(409, "busy", 0, "").message.empty());
    EXPECT_FALSE(describe_http_failure(503, "limit", 3600, "").message.empty());
    EXPECT_FALSE(describe_http_failure(503, "broken", 0, "").message.empty());
    EXPECT_FALSE(describe_http_failure(429, "", 0, "").message.empty());
}

TEST(OnlineClock, PicksShortestRttOfSevenSamples)
{
    ClockSync clk;
    clk.begin(1000);
    // True offset = +50000 ms. Sample 3 has shortest RTT (10 ms).
    const int rtts[7] = {80, 50, 10, 40, 60, 30, 70};
    std::int64_t now = 1000;
    for (int i = 0; i < 7; ++i)
    {
        auto c = clk.poll_send(now);
        ASSERT_TRUE(c.has_value());
        const std::int64_t reply_t = now + rtts[i];
        const std::int64_t server_s = now + rtts[i] / 2 + 50000 + (i == 2 ? 0 : 15);
        clk.on_reply(*c, server_s, reply_t);
        now = reply_t + 5;
    }
    EXPECT_TRUE(clk.done());
    EXPECT_TRUE(clk.has_offset());
    EXPECT_EQ(clk.best_rtt_ms(), 10);
    EXPECT_EQ(clk.offset_ms(), 50000);
    EXPECT_EQ(clk.local_time_for_server(55000), 5000);
}

TEST(OnlineStorage, SavesLoadsAndDeletesCleanly)
{
    const auto dir = std::filesystem::temp_directory_path() / "goldennote_online_storage_test";
    std::filesystem::remove_all(dir);
    std::filesystem::create_directories(dir);

    OnlineData d;
    std::uint64_t rng = 12345;
    EXPECT_TRUE(ensure_names(d, &rng));
    d.room = SavedRoom{"BCDFG", 2, "0f3a5c7e9b1d2f4a6c8e0b1d3f5a7c9e"};
    EXPECT_TRUE(save_online_data(dir.string(), d));

    const OnlineData loaded = load_online_data(dir.string());
    EXPECT_TRUE(loaded.has_names);
    EXPECT_EQ(loaded.names, d.names);
    ASSERT_TRUE(loaded.room.has_value());
    EXPECT_EQ(loaded.room->code, "BCDFG");
    EXPECT_EQ(loaded.room->seat, 2);
    EXPECT_EQ(loaded.room->secret, "0f3a5c7e9b1d2f4a6c8e0b1d3f5a7c9e");

    delete_online_data(dir.string());
    const OnlineData gone = load_online_data(dir.string());
    EXPECT_FALSE(gone.has_names);
    EXPECT_FALSE(gone.room.has_value());
    std::filesystem::remove_all(dir);
}

TEST(OnlineClient, ReplacedNeverReconnectsAndLeaveIsFast)
{
    auto shared = std::make_shared<FakeWs::Shared>();
    OnlineClient client([shared]() { return std::make_unique<FakeWs>(shared); });
    ASSERT_TRUE(client.create_room("ws://127.0.0.1:8787", {{1, {1, 2, 3}}}));

    {
        std::lock_guard<std::mutex> lock(shared->mu);
        shared->rx.push_back(
            {WsPollKind::message,
             R"({"t":"welcome","protocol":1,"code":"BCDFG","seat":1,"secret":"0f3a5c7e9b1d2f4a6c8e0b1d3f5a7c9e","n":0})",
             0, ""});
        shared->rx.push_back(
            {WsPollKind::message, R"({"t":"error","code":"replaced","final":true})", 0, ""});
        shared->rx.push_back({WsPollKind::closed, "", 4009, ""});
    }

    const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(2);
    while (client.state() != ConnectionState::failed && std::chrono::steady_clock::now() < deadline)
    {
        client.poll();
        std::this_thread::sleep_for(std::chrono::milliseconds(10));
    }
    EXPECT_EQ(client.state(), ConnectionState::failed);
    EXPECT_TRUE(client.was_replaced());
    EXPECT_EQ(client.last_close_code(), 4009);
    // Must not reconnect automatically.
    std::this_thread::sleep_for(std::chrono::milliseconds(100));
    EXPECT_EQ(shared->connects.load(), 1);

    const auto t0 = std::chrono::steady_clock::now();
    client.leave();
    const auto elapsed_ms =
        std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - t0)
            .count();
    EXPECT_LT(elapsed_ms, 500);
}

TEST(OnlineClient, ScoreHistoryComparesAtSamePosition)
{
    LocalScoreHistory hist;
    hist.record(1000, 1000);
    hist.record(2000, 2000);
    hist.record(3000, 3000);
    EXPECT_EQ(hist.score_at(1500, 9999), 1500);
    EXPECT_EQ(hist.score_at(2000, 9999), 2000);
    EXPECT_EQ(hist.score_at(500, 9999), 1000);
}

TEST(OnlineClient, Fault2_QueueCoalescesLiveAndNeverDropsDone)
{
    auto shared = std::make_shared<FakeWs::Shared>();
    OnlineClient client([shared]() { return std::make_unique<FakeWs>(shared); });
    ASSERT_TRUE(client.create_room("ws://127.0.0.1:8787", {{1, {1, 2, 3}}}));

    {
        std::lock_guard<std::mutex> lock(shared->mu);
        shared->rx.push_back(
            {WsPollKind::message,
             R"({"t":"welcome","protocol":1,"code":"BCDFG","seat":1,"secret":"0f3a5c7e9b1d2f4a6c8e0b1d3f5a7c9e","n":0})",
             0, ""});
        shared->rx.push_back(
            {WsPollKind::message,
             R"({"t":"room","phase":"singing","host":1,"consoles":[{"seat":1,"online":true,"game":"0.1.0","state":"singing","singers":[{"place":1,"name":[1,2,3]}]}],"round":{"round":1,"song":"0123456789abcdef0123456789abcdef","singers":[{"seat":1,"place":1,"part":1,"difficulty":1}]}})",
             0, ""});
    }
    const auto wait_connected = std::chrono::steady_clock::now() + std::chrono::seconds(2);
    while (!client.has_room() && std::chrono::steady_clock::now() < wait_connected)
    {
        client.poll();
        std::this_thread::sleep_for(std::chrono::milliseconds(5));
    }
    ASSERT_TRUE(client.has_room());

    // Simulate an outage: enqueue 60 live updates + done while connection is dropped.
    {
        std::lock_guard<std::mutex> lock(shared->mu);
        shared->rx.push_back({WsPollKind::error, "", 0, "disconnect"});
    }
    std::this_thread::sleep_for(std::chrono::milliseconds(50));
    client.poll();

    for (int i = 1; i <= 60; ++i)
    {
        LiveSingerOut ls;
        ls.place = 1;
        ls.score = i * 100;
        client.send_live(1, i * 500, LivePlaybackState::playing, {ls});
    }
    client.send_done(1, {{1, 6000}});

    // Let reconnect succeed with welcome + room still showing state="singing".
    {
        std::lock_guard<std::mutex> lock(shared->mu);
        shared->tx.clear();
        shared->rx.push_back(
            {WsPollKind::message,
             R"({"t":"welcome","protocol":1,"code":"BCDFG","seat":1,"secret":"0f3a5c7e9b1d2f4a6c8e0b1d3f5a7c9e","n":0})",
             0, ""});
        shared->rx.push_back(
            {WsPollKind::message,
             R"({"t":"room","phase":"singing","host":1,"consoles":[{"seat":1,"online":true,"game":"0.1.0","state":"singing","singers":[{"place":1,"name":[1,2,3]}]}],"round":{"round":1,"song":"0123456789abcdef0123456789abcdef","singers":[{"seat":1,"place":1,"part":1,"difficulty":1}]}})",
             0, ""});
    }
    const auto wait_flush = std::chrono::steady_clock::now() + std::chrono::seconds(3);
    int done_count = 0;
    int live_count = 0;
    while (std::chrono::steady_clock::now() < wait_flush)
    {
        client.poll();
        {
            std::lock_guard<std::mutex> lock(shared->mu);
            done_count = 0;
            live_count = 0;
            for (const std::string &m : shared->tx)
            {
                if (m.find(R"("t":"done")") != std::string::npos)
                    ++done_count;
                if (m.find(R"("t":"live")") != std::string::npos)
                    ++live_count;
            }
        }
        if (done_count > 0)
            break;
        std::this_thread::sleep_for(std::chrono::milliseconds(15));
    }
    EXPECT_GE(done_count, 1);
    EXPECT_LE(live_count, 2); // Must NOT flood 60 stale live messages!
    client.leave();
}

TEST(OnlineClient, Fault9_LeaveDoesNotBlockFrameThreadOnSlowDisconnect)
{
    struct SlowWs final : WsConnection
    {
        WsOpenResult connect(const std::string &,
                             const std::vector<std::pair<std::string, std::string>> &,
                             const std::atomic<bool> &) override
        {
            std::this_thread::sleep_for(std::chrono::milliseconds(200));
            WsOpenResult r;
            r.ok = false;
            r.transport_err = "timeout";
            return r;
        }
        bool send_text(const std::string &, const std::atomic<bool> &) override
        {
            return false;
        }
        WsEvent poll(int, const std::atomic<bool> &) override
        {
            return {};
        }
        void close() override
        {
        }
    };
    OnlineClient client([]() { return std::make_unique<SlowWs>(); });
    ASSERT_TRUE(client.create_room("ws://127.0.0.1:8787", {{1, {1, 2, 3}}}));
    std::this_thread::sleep_for(std::chrono::milliseconds(20));

    const auto t0 = std::chrono::steady_clock::now();
    client.leave();
    const auto elapsed_ms =
        std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - t0)
            .count();
    // Frame thread must not stall for 200 ms waiting on a dead network.
    EXPECT_LT(elapsed_ms, 50);
}

TEST(OnlineClient, Fault1_ReadyRejectedRevisionAndUpdateSingers)
{
    auto shared = std::make_shared<FakeWs::Shared>();
    OnlineClient client([shared]() { return std::make_unique<FakeWs>(shared); });
    ASSERT_TRUE(client.create_room("ws://127.0.0.1:8787", {{1, {1, 2, 3}}}));

    {
        std::lock_guard<std::mutex> lock(shared->mu);
        shared->rx.push_back(
            {WsPollKind::message,
             R"({"t":"welcome","protocol":1,"code":"BCDFG","seat":1,"secret":"0f3a5c7e9b1d2f4a6c8e0b1d3f5a7c9e","n":0})",
             0, ""});
        shared->rx.push_back(
            {WsPollKind::message,
             R"({"t":"room","phase":"choosing","host":1,"consoles":[{"seat":1,"online":true,"game":"0.1.0","state":"idle","singers":[{"place":1,"name":[1,2,3]}]}]})",
             0, ""});
        shared->rx.push_back(
            {WsPollKind::message, R"({"t":"error","code":"singers","final":false})", 0, ""});
    }
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(2);
    while (client.ready_rejected_revision() == 0 && std::chrono::steady_clock::now() < deadline)
    {
        client.poll();
        std::this_thread::sleep_for(std::chrono::milliseconds(5));
    }
    EXPECT_EQ(client.ready_rejected_revision(), 1u);
    ASSERT_TRUE(client.has_room());

    // Updating singers in choosing reconnects with `back` and the new singer roster.
    ASSERT_TRUE(client.update_singers({{1, {1, 2, 3}}, {2, {4, 5, 6}}}));
    const auto wait_conn = std::chrono::steady_clock::now() + std::chrono::seconds(2);
    bool saw_back_with_two = false;
    while (std::chrono::steady_clock::now() < wait_conn)
    {
        client.poll();
        {
            std::lock_guard<std::mutex> lock(shared->mu);
            for (const std::string &m : shared->tx)
            {
                if (m.find(R"("back")") != std::string::npos &&
                    m.find(R"("place":2)") != std::string::npos)
                    saw_back_with_two = true;
            }
        }
        if (saw_back_with_two)
            break;
        std::this_thread::sleep_for(std::chrono::milliseconds(10));
    }
    EXPECT_TRUE(saw_back_with_two);
    client.leave();
}

TEST(OnlineClient, Fault7_SingleOwnerOfSavedRoomAndNames)
{
    const auto dir = std::filesystem::temp_directory_path() / "goldennote_online_fault7_test";
    std::filesystem::remove_all(dir);
    std::filesystem::create_directories(dir);

    auto shared = std::make_shared<FakeWs::Shared>();
    OnlineClient client([shared]() { return std::make_unique<FakeWs>(shared); });
    client.set_data_root(dir.string());
    std::uint64_t rng = 777;
    client.ensure_singer_names(&rng);
    ASSERT_TRUE(client.create_room("ws://127.0.0.1:8787", {{1, client.online_data().names[0]}}));
    {
        std::lock_guard<std::mutex> lock(shared->mu);
        shared->rx.push_back(
            {WsPollKind::message,
             R"({"t":"welcome","protocol":1,"code":"KPMZQ","seat":1,"secret":"0f3a5c7e9b1d2f4a6c8e0b1d3f5a7c9e","n":0})",
             0, ""});
    }
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(2);
    while (!client.saved_room().has_value() && std::chrono::steady_clock::now() < deadline)
    {
        client.poll();
        std::this_thread::sleep_for(std::chrono::milliseconds(5));
    }
    ASSERT_TRUE(client.saved_room().has_value());
    EXPECT_EQ(client.saved_room()->code, "KPMZQ");

    // Rerolling names preserves saved_room in memory AND on disk.
    client.reroll_names(&rng);
    ASSERT_TRUE(client.saved_room().has_value());
    EXPECT_EQ(load_online_data(dir.string()).room->code, "KPMZQ");

    // Leaving clears saved_room both in memory and on disk; rerolling afterwards does not restore
    // it.
    client.leave();
    EXPECT_FALSE(client.saved_room().has_value());
    EXPECT_FALSE(load_online_data(dir.string()).room.has_value());
    client.reroll_names(&rng);
    EXPECT_FALSE(client.saved_room().has_value());
    EXPECT_FALSE(load_online_data(dir.string()).room.has_value());
    std::filesystem::remove_all(dir);
}

TEST(OnlineClient, Fault8_HostCanStartEarlyMatchesServerRule)
{
    RoomSnapshot r;
    r.phase = RoomPhase::preparing;
    r.host = 1;
    r.round =
        RoundInfo{1, "0123456789abcdef0123456789abcdef", std::nullopt, 50000, std::nullopt, {}};
    r.consoles = {
        {1, true, "0.1.0", ConsoleState::have, {{1, {0, 0, 1}}}},
        {2, true, "0.1.0", ConsoleState::missing, {{1, {1, 1, 2}}}},
    };
    // Host itself is NOT ready yet -> must be false even if seat 2 is missing!
    EXPECT_FALSE(host_can_start_early(r, 1, true, 0, 60000));

    // Host becomes ready, seat 2 is missing (nobody online is asked/have) -> true immediately!
    r.consoles[0].state = ConsoleState::ready;
    EXPECT_TRUE(host_can_start_early(r, 1, true, 0, 10000));
    // Non-host -> false.
    EXPECT_FALSE(host_can_start_early(r, 2, true, 0, 10000));

    // Online console still `have` -> false before `early` (50000), true at/after `early`.
    r.consoles[1].state = ConsoleState::have;
    EXPECT_FALSE(host_can_start_early(r, 1, true, 0, 49999));
    EXPECT_TRUE(host_can_start_early(r, 1, true, 0, 50000));
}

TEST(OnlineClient, Fault11_LiveOmitsPitchWhenEmpty)
{
    LiveSingerOut ls;
    ls.place = 1;
    ls.score = 1234;
    const std::string json = encode_live(1, 1, 5000, LivePlaybackState::playing, {ls});
    EXPECT_EQ(json.find("pitch"), std::string::npos);
}

// ---- Returning to a seat (T-058) ----

constexpr const char *kWelcome =
    R"({"t":"welcome","protocol":1,"code":"BCDFG","seat":1,"secret":"0f3a5c7e9b1d2f4a6c8e0b1d3f5a7c9e","n":0})";
constexpr const char *kChoosing =
    R"({"t":"room","phase":"choosing","host":1,"consoles":[{"seat":1,"online":true,"game":"0.1.0","state":"idle","singers":[{"place":1,"name":[1,2,3]}]}]})";
constexpr const char *kSingingRoom =
    R"({"t":"room","phase":"singing","host":1,"consoles":[{"seat":1,"online":true,"game":"0.1.0","state":"singing","singers":[{"place":1,"name":[1,2,3]}]}],"round":{"round":1,"song":"0123456789abcdef0123456789abcdef","singers":[{"seat":1,"place":1,"part":1,"difficulty":1}]}})";
constexpr const char *kPreparing =
    R"({"t":"room","phase":"preparing","host":1,"consoles":[{"seat":1,"online":true,"game":"0.1.0","state":"have","singers":[{"place":1,"name":[1,2,3]}]}],"round":{"round":1,"song":"0123456789abcdef0123456789abcdef","singers":[]}})";

// One connection after the other, each with its own answer. Waiting takes no time but is noted.
struct Script
{
    struct Connection
    {
        WsOpenResult open{true, 101, "", 0, ""};
        std::vector<std::string> messages; // after the first thing the client says
        int close_code = 0;                // after the messages; 0: stays open
    };
    std::mutex mu;
    std::vector<Connection> connections; // the last one answers all further tries
    std::size_t tries = 0;
    std::vector<std::string> hellos;
    std::vector<std::vector<std::string>> sent;
    std::vector<std::int64_t> waits;
    std::int64_t now_ms = 1'000'000;

    static Connection refused(long status, std::string error, int retry_after = 0)
    {
        return {{false, status, std::move(error), retry_after, ""}, {}, 0};
    }
    static Connection closes(int code, std::vector<std::string> messages = {})
    {
        return {{true, 101, "", 0, ""}, std::move(messages), code};
    }
    static Connection stays(std::vector<std::string> messages = {kWelcome, kChoosing})
    {
        return {{true, 101, "", 0, ""}, std::move(messages), 0};
    }
    ReturnTimer timer()
    {
        return {[this]
                {
                    std::lock_guard<std::mutex> lock(mu);
                    return now_ms;
                },
                [this](std::int64_t ms, const std::atomic<bool> &)
                {
                    std::lock_guard<std::mutex> lock(mu);
                    waits.push_back(ms);
                    now_ms += ms;
                }};
    }
    template <typename Get> auto locked(Get get)
    {
        std::lock_guard<std::mutex> lock(mu);
        return get();
    }
};

class ScriptedWs final : public WsConnection
{
  public:
    explicit ScriptedWs(std::shared_ptr<Script> script) : script_(std::move(script))
    {
    }
    WsOpenResult connect(const std::string &,
                         const std::vector<std::pair<std::string, std::string>> &,
                         const std::atomic<bool> &) override
    {
        std::lock_guard<std::mutex> lock(script_->mu);
        mine_ = script_->connections[std::min(script_->tries, script_->connections.size() - 1)];
        ++script_->tries;
        index_ = script_->sent.size();
        script_->sent.emplace_back();
        return mine_.open;
    }
    bool send_text(const std::string &text, const std::atomic<bool> &) override
    {
        std::lock_guard<std::mutex> lock(script_->mu);
        script_->sent[index_].push_back(text);
        if (text.find(R"("t":"hello")") != std::string::npos)
            script_->hellos.push_back(text);
        if (text.find(R"("t":"clock")") != std::string::npos)
            replies_.push_back(R"({"t":"clock","c":)" + std::to_string(++clock_) + R"(,"s":5000})");
        return true;
    }
    WsEvent poll(int, const std::atomic<bool> &) override
    {
        if (next_ < mine_.messages.size())
            return {WsPollKind::message, mine_.messages[next_++], 0, ""};
        if (!replies_.empty() && ++answer_age_ > 3) // a server is never there at once
        {
            answer_age_ = 0;
            WsEvent ev{WsPollKind::message, replies_.front(), 0, ""};
            replies_.pop_front();
            return ev;
        }
        if (mine_.close_code != 0)
            return {WsPollKind::closed, "", mine_.close_code, ""};
        std::this_thread::sleep_for(std::chrono::milliseconds(2));
        return {};
    }
    void close() override
    {
    }

  private:
    std::shared_ptr<Script> script_;
    Script::Connection mine_;
    std::size_t index_ = 0;
    std::size_t next_ = 0;
    int clock_ = 0;
    int answer_age_ = 0;
    std::deque<std::string> replies_;
};

struct ScriptedClient
{
    std::shared_ptr<Script> script = std::make_shared<Script>();
    OnlineClient client{[s = script] { return std::make_unique<ScriptedWs>(s); }};

    explicit ScriptedClient(std::vector<Script::Connection> connections)
    {
        script->connections = std::move(connections);
        client.set_return_timer(script->timer());
    }
    template <typename Done> bool until(Done done)
    {
        const auto end = std::chrono::steady_clock::now() + std::chrono::seconds(10);
        while (std::chrono::steady_clock::now() < end)
        {
            client.poll();
            if (done())
                return true;
            std::this_thread::sleep_for(std::chrono::milliseconds(2));
        }
        return false;
    }
    std::size_t tries()
    {
        return script->locked([&] { return script->tries; });
    }
    bool ended()
    {
        return client.state() == ConnectionState::failed;
    }
};

const std::vector<SingerIdentity> kOne = {{1, {1, 2, 3}}};
const std::vector<SingerIdentity> kTwo = {{1, {1, 2, 3}}, {2, {4, 5, 6}}};

struct AnswerCase
{
    const char *name;
    Script::Connection answer;
    bool goes_on;
    int at_least_s; // before the next try
};

std::vector<AnswerCase> all_answers()
{
    using S = Script;
    S::Connection unreachable{{false, 0, "", 0, "connect"}, {}, 0};
    S::Connection tls{{false, 0, "", 0, "tls"}, {}, 0};
    return {
        {"unreachable", unreachable, true, 1},
        {"tls", tls, true, 1},
        {"404 no_room", S::refused(404, "no_room"), false, 0},
        {"429 wait", S::refused(429, "wait", 60), true, 60},
        {"429 wait 20", S::refused(429, "wait", 20), true, 20},
        {"409 busy", S::refused(409, "busy"), true, 10},
        {"503 limit, over in 30 s", S::refused(503, "limit", 30), true, 30},
        {"503 limit, for hours", S::refused(503, "limit", 7200), false, 0},
        {"503 broken", S::refused(503, "broken"), true, 1},
        {"403 not_allowed", S::refused(403, "not_allowed"), true, 60},
        {"404 not_found", S::refused(404, "not_found"), true, 60},
        {"426 websocket", S::refused(426, "websocket"), true, 60},
        // Without X-Room-Error the provider answered.
        {"404", S::refused(404, ""), true, 60},
        {"409", S::refused(409, ""), true, 60},
        {"429", S::refused(429, ""), true, 60},
        {"429, 100 s", S::refused(429, "", 100), true, 100},
        {"502", S::refused(502, ""), true, 60},
        {"200", S::refused(200, ""), true, 60},
        {"503 something new", S::refused(503, "something_new"), true, 60},
        {"4000 malformed", S::closes(4000), true, 1},
        {"4001 too_big", S::closes(4001), true, 1},
        {"4002 too_fast", S::closes(4002), true, 1},
        {"4003 hello", S::closes(4003), true, 1},
        {"4004 protocol", S::closes(4004), false, 0},
        {"4005 game", S::closes(4005), false, 0},
        {"4006 scoring", S::closes(4006), false, 0},
        {"4008 back", S::closes(4008), true, 1},
        {"4009 replaced", S::closes(4009), false, 0},
        {"4010 silent", S::closes(4010), true, 1},
        {"4011 idle", S::closes(4011), false, 0},
        {"4012 limit", S::closes(4012), true, 60},
        {"4013 broken", S::closes(4013), true, 1},
        {"4014", S::closes(4014), false, 0},
        {"1006", S::closes(1006), true, 1},
        {"error something_new",
         S::closes(4099, {R"({"t":"error","code":"something_new","final":true})"}), true, 1},
    };
}

TEST(OnlineReturning, EveryAnswerToAConsoleWithASeat)
{
    for (const AnswerCase &c : all_answers())
    {
        SCOPED_TRACE(c.name);
        ScriptedClient t({Script::closes(1006, {kWelcome, kChoosing}), c.answer, Script::stays()});
        ASSERT_TRUE(t.client.create_room("ws://127.0.0.1:8787", kOne));
        ASSERT_TRUE(t.until(
            [&] {
                return t.ended() ||
                       (t.tries() >= 3 && t.client.state() == ConnectionState::connected);
            }));
        EXPECT_EQ(!t.ended(), c.goes_on) << t.client.status_message();
        EXPECT_EQ(t.tries(), c.goes_on ? 3u : 2u);
        if (c.goes_on)
        {
            const auto waits = t.script->locked([&] { return t.script->waits; });
            ASSERT_EQ(waits.size(), 2u);
            EXPECT_GE(waits[1], c.at_least_s * 1000);
            EXPECT_TRUE(t.client.saved_room().has_value());
        }
        else
        {
            EXPECT_FALSE(t.client.status_message().empty());
        }
    }
}

TEST(OnlineReturning, WhoIsNotInARoomYetIsToldAtOnce)
{
    for (const AnswerCase &c : all_answers())
    {
        SCOPED_TRACE(c.name);
        ScriptedClient t({c.answer, Script::stays()});
        ASSERT_TRUE(t.client.join_room("ws://127.0.0.1:8787", "BCDFG", kOne));
        ASSERT_TRUE(t.until([&] { return t.ended(); }));
        EXPECT_EQ(t.tries(), 1u);
        EXPECT_FALSE(t.client.status_message().empty());
    }
}

TEST(OnlineReturning, ReturningFromTheMenuGoesOnLikeAnyOther)
{
    ScriptedClient t({Script::refused(429, "wait", 60), Script::refused(502, ""), Script::stays()});
    ASSERT_TRUE(t.client.join_room("ws://127.0.0.1:8787", "BCDFG", kOne,
                                   BackSeat{1, "0f3a5c7e9b1d2f4a6c8e0b1d3f5a7c9e"}));
    EXPECT_TRUE(t.until([&] { return t.client.state() == ConnectionState::connected; }));
    const auto hellos = t.script->locked([&] { return t.script->hellos; });
    ASSERT_EQ(hellos.size(), 1u);
    EXPECT_NE(hellos[0].find(R"("back")"), std::string::npos);
}

TEST(OnlineReturning, AnExpiredSeatIsGivenUpAndTheRoomJoinedAnew)
{
    ScriptedClient t({Script::closes(1006, {kWelcome, kChoosing}), Script::closes(4008),
                      Script::refused(429, "wait", 60), Script::stays()});
    ASSERT_TRUE(t.client.create_room("ws://127.0.0.1:8787", kOne));
    ASSERT_TRUE(
        t.until([&] { return t.tries() == 4 && t.client.state() == ConnectionState::connected; }));
    const auto hellos = t.script->locked([&] { return t.script->hellos; });
    ASSERT_EQ(hellos.size(), 3u);
    EXPECT_NE(hellos[1].find(R"("back")"), std::string::npos);
    EXPECT_EQ(hellos[2].find(R"("back")"), std::string::npos);

    // Then the room can really be full, and that is the end.
    ScriptedClient full(
        {Script::closes(1006, {kWelcome, kChoosing}), Script::closes(4008), Script::closes(4007)});
    ASSERT_TRUE(full.client.create_room("ws://127.0.0.1:8787", kOne));
    ASSERT_TRUE(full.until([&] { return full.ended(); }));
    EXPECT_EQ(full.tries(), 3u);
    EXPECT_FALSE(full.client.saved_room().has_value());
}

TEST(OnlineReturning, ASingerTooManyDoesNotCostTheSeat)
{
    ScriptedClient t({Script::stays(), Script::closes(4007), Script::stays()});
    ASSERT_TRUE(t.client.create_room("ws://127.0.0.1:8787", kOne));
    ASSERT_TRUE(t.until([&] { return t.client.has_room(); }));
    ASSERT_TRUE(t.client.update_singers(kTwo));
    ASSERT_TRUE(
        t.until([&] { return t.tries() == 3 && t.client.state() == ConnectionState::connected; }))
        << t.client.status_message();
    const auto hellos = t.script->locked([&] { return t.script->hellos; });
    ASSERT_EQ(hellos.size(), 3u);
    EXPECT_NE(hellos[1].find(R"("place":2)"), std::string::npos);
    EXPECT_EQ(hellos[2].find(R"("place":2)"), std::string::npos);
    EXPECT_NE(hellos[2].find(R"("back")"), std::string::npos);
    EXPECT_NE(t.client.take_notice().find("No room for another singer"), std::string::npos);
}

TEST(OnlineReturning, EndsWhenTheSeatCannotExistAnyMoreButNotDuringASong)
{
    const Script::Connection away{{false, 0, "", 0, "connect"}, {}, 0};
    ScriptedClient between({Script::closes(1006, {kWelcome, kChoosing}), away});
    ASSERT_TRUE(between.client.create_room("ws://127.0.0.1:8787", kOne));
    ASSERT_TRUE(between.until([&] { return between.ended(); }));
    const auto took = between.script->locked([&] { return between.script->now_ms; }) - 1'000'000;
    EXPECT_GE(took, 90'000);
    EXPECT_LE(took, 90'000 + 15'000);

    ScriptedClient singing({Script::closes(1006, {kWelcome, kSingingRoom}), away});
    ASSERT_TRUE(singing.client.create_room("ws://127.0.0.1:8787", kOne));
    ASSERT_TRUE(singing.until([&] { return singing.ended(); }));
    const auto song = singing.script->locked([&] { return singing.script->now_ms; }) - 1'000'000;
    EXPECT_GE(song, 21 * 60'000);
    EXPECT_LE(song, 21 * 60'000 + 15'000);
}

TEST(OnlineReturning, PausesAreNeverShorterThanAllowedAndDifferBetweenConsoles)
{
    constexpr std::int64_t kAllowed[] = {1000, 2000, 4000, 8000, 10000, 10000, 10000};
    std::set<std::int64_t> first;
    for (std::uint64_t console = 1; console <= 100; ++console)
    {
        ReturnPlan plan(console);
        plan.connected(0);
        std::int64_t now = 100'000;
        plan.lost(now);
        for (std::size_t i = 0; i < std::size(kAllowed); ++i)
        {
            const auto wait = plan.next_wait_ms(now, 0);
            ASSERT_TRUE(wait.has_value());
            EXPECT_GE(*wait, kAllowed[i]);
            EXPECT_LE(*wait, kAllowed[i] + std::max<std::int64_t>(1000, kAllowed[i] / 2));
            if (i == 0)
                first.insert(*wait / 100);
            plan.lost(now); // the next failure is the same absence
            now += 1;
        }
    }
    EXPECT_GE(first.size(), 9u); // spread over the whole second
    std::set<std::int64_t> asked;
    for (std::uint64_t console = 1; console <= 100; ++console)
    {
        ReturnPlan plan(console);
        plan.lost(0);
        const auto wait = plan.next_wait_ms(0, 60);
        ASSERT_TRUE(wait.has_value());
        EXPECT_GE(*wait, 60'000);
        asked.insert(*wait / 1000);
    }
    EXPECT_GE(asked.size(), 10u);
}

TEST(OnlineReturning, ARoomThatBreaksAtOnceIsNotAskedEverySecond)
{
    ReturnPlan plan(7);
    std::int64_t now = 100'000;
    int tries_in_a_minute = 0;
    while (now < 160'000)
    {
        plan.connected(now);
        now += 50;
        plan.lost(now);
        now += *plan.next_wait_ms(now, 0);
        ++tries_in_a_minute;
    }
    // 20 a minute are allowed, for all consoles of a home together.
    EXPECT_LE(tries_in_a_minute, 9);

    // After a connection that held, the first try comes quickly again.
    plan.connected(now);
    now += ReturnPlan::kStableMs;
    plan.lost(now);
    EXPECT_LE(*plan.next_wait_ms(now, 0), 2000);
}

TEST(OnlineReturning, LeavingDoesNotWaitForTheServersMinute)
{
    ScriptedClient t(
        {Script::closes(1006, {kWelcome, kChoosing}), Script::refused(429, "wait", 60)});
    t.client.set_return_timer(ReturnTimer::real());
    ASSERT_TRUE(t.client.create_room("ws://127.0.0.1:8787", kOne));
    ASSERT_TRUE(t.until([&] { return t.tries() == 2 && t.client.in_room(); }));
    ASSERT_TRUE(
        t.until([&] { return t.client.status_message().find("Too many") != std::string::npos; }));
    EXPECT_EQ(t.client.last_answer(), "http 429 wait");
    const std::string text = t.client.reconnect_text(steady_now_ms());
    EXPECT_NE(text.find("Trying again in "), std::string::npos) << text;
    const auto begin = std::chrono::steady_clock::now();
    t.client.leave();
    t.client.stop_keep_seat(); // also waits for the thread
    EXPECT_LT(std::chrono::steady_clock::now() - begin, std::chrono::seconds(5));
    EXPECT_EQ(t.tries(), 2u);
}

TEST(OnlineReturning, LiveAndDoneSungMeanwhileAreTakenByTheServer)
{
    ScriptedClient t({Script::closes(1006, {kWelcome, kSingingRoom}),
                      Script::refused(429, "wait", 60), Script::stays({kWelcome, kSingingRoom})});
    // Away until the song has been sung.
    std::atomic<bool> sung{false};
    ReturnTimer timer = t.script->timer();
    timer.wait = [&, note = timer.wait](std::int64_t ms, const std::atomic<bool> &stop)
    {
        note(ms, stop);
        while (!sung && !stop && ms >= 60'000)
            std::this_thread::sleep_for(std::chrono::milliseconds(1));
    };
    t.client.set_return_timer(timer);
    ASSERT_TRUE(t.client.create_room("ws://127.0.0.1:8787", kOne));
    ASSERT_TRUE(t.until([&] { return t.tries() == 2; }));
    for (int i = 1; i <= 40; ++i)
        t.client.send_live(1, i * 500, LivePlaybackState::playing, {{1, i * 100, {}, {}}});
    sung = true;
    ASSERT_TRUE(
        t.until([&] { return t.tries() == 3 && t.client.state() == ConnectionState::connected; }));
    t.client.send_live(1, 20'500, LivePlaybackState::playing, {{1, 4100, {}, {}}});
    t.client.send_done(1, {{1, 4200}});
    const auto numbers = [&]
    {
        std::vector<int> out;
        std::lock_guard<std::mutex> lock(t.script->mu);
        for (const std::string &m : t.script->sent.back())
        {
            if (const auto at = m.find(R"("n":)");
                at != std::string::npos && m.find(R"("t":"live")") != std::string::npos)
                out.push_back(std::atoi(m.c_str() + at + 4));
        }
        return out;
    };
    const auto said_done = [&]
    {
        std::lock_guard<std::mutex> lock(t.script->mu);
        return std::any_of(t.script->sent.back().begin(), t.script->sent.back().end(),
                           [](const std::string &m)
                           { return m.find(R"("t":"done")") != std::string::npos; });
    };
    // The worker sends decisive commands before pending live updates. Observing "done"
    // and the replayed 80 is not a barrier for the final live update (82).
    ASSERT_TRUE(t.until(
        [&]
        {
            const auto live = numbers();
            return said_done() && !live.empty() && live.back() == 82;
        }));
    // The server drops every number that isn't higher than the one before.
    const std::vector<int> sent = numbers();
    EXPECT_EQ(std::adjacent_find(sent.begin(), sent.end(), std::greater_equal<>()), sent.end());
    EXPECT_EQ(sent.back(), 82); // two numbers each: one stays free to catch up on pitch
}

TEST(OnlineReturning, ReadyWaitsUntilTheClockIsSet)
{
    ScriptedClient t({Script::stays({kWelcome, kPreparing})});
    ASSERT_TRUE(t.client.create_room("ws://127.0.0.1:8787", kOne));
    ASSERT_TRUE(t.until([&] { return t.client.has_room(); }));
    t.client.send_ready(1, {{1, 1, 1}});
    const auto clocks_before_ready = [&]() -> int
    {
        std::lock_guard<std::mutex> lock(t.script->mu);
        int clocks = 0;
        for (const std::string &m : t.script->sent.back())
        {
            if (m.find(R"("t":"ready")") != std::string::npos)
                return clocks;
            clocks += m.find(R"("t":"clock")") != std::string::npos ? 1 : 0;
        }
        return -1;
    };
    ASSERT_TRUE(t.until([&] { return clocks_before_ready() >= 0; }));
    EXPECT_GE(clocks_before_ready(), ClockSync::kTargetSamples);
}

// A console that is ready with both of its singers, or only the second.
std::string ready_room(bool both)
{
    return std::string(
               R"({"t":"room","phase":"preparing","host":1,"consoles":[{"seat":1,"online":true,"game":"0.1.0","state":"ready","singers":[{"place":1,"name":[1,2,3]},{"place":2,"name":[4,5,6]}]}],"round":{"round":1,"song":"0123456789abcdef0123456789abcdef","singers":[)") +
           (both ? R"({"seat":1,"place":1,"part":1,"difficulty":1},)" : "") +
           R"({"seat":1,"place":2,"part":1,"difficulty":1}]}})";
}

TEST(OnlineReturning, WhoSitsOutIsToldAgainIfItGotLost)
{
    auto shared = std::make_shared<FakeWs::Shared>();
    OnlineClient client([shared]() { return std::make_unique<FakeWs>(shared); });
    client.set_return_timer(
        {[] { return steady_now_ms(); }, [](std::int64_t, const std::atomic<bool> &) {}});
    const auto hear = [&](WsPollKind kind, std::string text)
    {
        std::lock_guard<std::mutex> lock(shared->mu);
        shared->rx.push_back({kind, std::move(text), 0, ""});
    };
    const auto said = [&](const std::string &what)
    {
        std::lock_guard<std::mutex> lock(shared->mu);
        return std::count(shared->tx.begin(), shared->tx.end(), what);
    };
    std::size_t seen = 0;
    const auto until = [&](auto done)
    {
        const auto end = std::chrono::steady_clock::now() + std::chrono::seconds(10);
        while (!done() && std::chrono::steady_clock::now() < end)
        {
            client.poll();
            // `ready` waits for the clock.
            std::lock_guard<std::mutex> lock(shared->mu);
            for (; seen < shared->tx.size(); ++seen)
                if (const auto at = shared->tx[seen].find(R"("t":"clock","c":)");
                    at != std::string::npos)
                    shared->rx.push_back({WsPollKind::message,
                                          R"({"s":5000,)" + shared->tx[seen].substr(at), 0, ""});
            std::this_thread::sleep_for(std::chrono::milliseconds(2));
        }
        return done();
    };
    ASSERT_TRUE(client.create_room("ws://127.0.0.1:8787", kTwo));
    hear(WsPollKind::message, kWelcome);
    hear(WsPollKind::message, ready_room(true));
    ASSERT_TRUE(until([&] { return client.has_room(); }));
    EXPECT_FALSE(sits_out(client.room(), *client.my_console(), 1));

    // The first one sits out. An older answer doesn't make us say it twice.
    const std::string change = encode_ready(1, {{2, 1, 1}});
    client.send_ready(1, {{2, 1, 1}});
    ASSERT_TRUE(until([&] { return said(change) == 1; }));
    hear(WsPollKind::message, ready_room(true));
    for (int i = 0; i < 50; ++i)
    {
        client.poll();
        std::this_thread::sleep_for(std::chrono::milliseconds(2));
    }
    EXPECT_EQ(said(change), 1);

    // But the line broke before the server had it.
    hear(WsPollKind::closed, "");
    ASSERT_TRUE(until([&] { return client.state() == ConnectionState::reconnecting; }));
    hear(WsPollKind::message, kWelcome);
    hear(WsPollKind::message, ready_room(true));
    ASSERT_TRUE(until([&] { return said(change) == 2; }));
    hear(WsPollKind::message, ready_room(false));
    ASSERT_TRUE(until([&] { return sits_out(client.room(), *client.my_console(), 1); }));
    EXPECT_FALSE(sits_out(client.room(), *client.my_console(), 2));
    client.leave();
}

TEST(OnlineProtocol, WhoSitsOutIsKnownOnlyOnceTheConsoleHasChosen)
{
    RoomSnapshot room;
    const RoomConsole two{2, true, "0.1.0", ConsoleState::have, kTwo};
    EXPECT_FALSE(sits_out(room, two, 1)); // no song
    room.round.emplace();
    room.round->singers = {{1, 2, 1, 1}};
    EXPECT_FALSE(sits_out(room, two, 1)); // another console has chosen
    room.round->singers.push_back({2, 2, 1, 1});
    EXPECT_TRUE(sits_out(room, two, 1));
    EXPECT_FALSE(sits_out(room, two, 2));
}

TEST(OnlineProtocol, DefaultServerUrlAndGameVersion)
{
    EXPECT_EQ(default_server_url(), "wss://ps5karoke-rooms.ps5karoke.workers.dev");
    const std::string raw =
        hui::read_content_version(std::string(HUI_SOURCE_DIR) + "/sce_sys/param.json");
    ASSERT_FALSE(raw.empty());
    const std::string normalized = normalize_game_version(raw);
    EXPECT_TRUE(is_valid_game_version(normalized)) << normalized;
    EXPECT_EQ(normalize_game_version("01.002.030"), "1.2.30");
}

// ---- The others' pitch (T-070) ----

// What the server makes of a client's `live`: `seat` instead of `round` and `n`.
std::optional<LiveInMsg> as_received(const std::string &sent, int seat = 2)
{
    const auto from = sent.find(R"("round":)");
    const auto to = sent.find(R"("pos":)");
    if (from == std::string::npos || to == std::string::npos || to < from)
        return std::nullopt;
    std::string text =
        sent.substr(0, from) + R"("seat":)" + std::to_string(seat) + "," + sent.substr(to);
    const auto parsed = parse_server_message(text);
    if (!parsed || parsed->kind != ServerMsgKind::live)
        return std::nullopt;
    return parsed->live;
}

int number_of(const std::string &sent)
{
    const auto at = sent.find(R"("n":)");
    return at == std::string::npos ? -1 : std::atoi(sent.c_str() + at + 4);
}

// What a singer sang at slot `s` (50 ms each): a melody with breaths.
std::optional<int> sung(std::int64_t s)
{
    if (s % 23 >= 19)
        return std::nullopt;
    return int((s * 7) % 240) - 120;
}

// The last `kept` values up to slot `end`, as the karaoke screen hands them over.
LiveSingerOut singer_at(int place, int score, std::int64_t end, std::size_t kept = 32,
                        int offset = 0)
{
    LiveSingerOut out;
    out.place = place;
    out.score = score;
    for (std::int64_t s = end - std::int64_t(kept) + 1; s <= end; ++s)
    {
        const auto v = sung(s);
        out.pitch.push_back(v ? std::optional<int>(*v + offset) : std::nullopt);
    }
    return out;
}

// Every slot each message carries, per place, as the receiver reads them.
struct Carried
{
    std::map<int, std::map<std::int64_t, int>> times; // place -> slot -> how often
    std::map<int, std::map<std::int64_t, std::optional<int>>> values;
    void add(const LiveInMsg &live)
    {
        for (const auto &singer : live.singers)
            for (std::size_t i = 0; i < singer.pitch.size(); ++i)
            {
                const std::int64_t t =
                    live.pos - std::int64_t(singer.pitch.size() - 1 - i) * RemotePitch::kStepMs;
                const std::int64_t slot = t / RemotePitch::kStepMs;
                ++times[singer.place][slot];
                values[singer.place][slot] = singer.pitch[i];
            }
    }
};

TEST(OthersPitch, PiecesFitTogetherWithoutGapOrRepeat)
{
    LivePitchSender out;
    Carried carried;
    int n = 0;
    std::int64_t first = 0;
    for (int m = 1; m <= 120; ++m) // a minute, twice a second
    {
        const std::int64_t end = 40 + m * 10;
        n += 2;
        const auto plan = out.plan({3,
                                    n,
                                    int(end * 50),
                                    LivePlaybackState::playing,
                                    {singer_at(1, m * 10, end), singer_at(2, m * 5, end, 32, 7)}});
        ASSERT_EQ(plan.size(), 1u) << m;
        EXPECT_LT(plan[0].text.size(), kMaxClientMessageBytes);
        const auto live = as_received(plan[0].text);
        ASSERT_TRUE(live.has_value()) << plan[0].text;
        if (m == 1)
            first = end - 15;
        carried.add(*live);
        out.sent(plan[0]);
    }
    for (int place : {1, 2})
    {
        const auto &times = carried.times[place];
        ASSERT_EQ(times.begin()->first, first);
        ASSERT_EQ(times.rbegin()->first, 40 + 120 * 10);
        EXPECT_EQ(times.size(), std::size_t(40 + 120 * 10 - first + 1)) << "no gap";
        for (const auto &[slot, count] : times)
        {
            ASSERT_EQ(count, 1) << "slot " << slot << " sent " << count << " times";
            const auto want = sung(slot);
            const auto &got = carried.values[place][slot];
            ASSERT_EQ(got.has_value(), want.has_value()) << slot;
            if (want)
                EXPECT_EQ(*got, *want + (place == 2 ? 7 : 0)) << slot;
        }
    }
}

TEST(OthersPitch, AMessageThatNeverLeftIsMadeUpByTheNext)
{
    LivePitchSender out;
    Carried carried;
    const auto send = [&](int n, std::int64_t end, int score, bool leaves)
    {
        const auto plan =
            out.plan({1, n, int(end * 50), LivePlaybackState::playing, {singer_at(1, score, end)}});
        for (const auto &message : plan)
            if (leaves)
            {
                carried.add(*as_received(message.text));
                out.sent(message);
            }
        return plan;
    };
    send(2, 100, 50, true);
    send(4, 110, 60, false); // replaced by a newer one, or lost with the connection
    const auto plan = send(6, 120, 70, true);
    ASSERT_EQ(plan.size(), 2u) << "20 missing: one catches up, then the message itself";
    EXPECT_EQ(number_of(plan[0].text), 5);
    EXPECT_EQ(number_of(plan[1].text), 6);
    const auto early = *as_received(plan[0].text);
    // The score already sent: never lower than before, and not before its time.
    EXPECT_EQ(early.singers[0].score, 50);
    EXPECT_TRUE(early.singers[0].phrases.empty());
    EXPECT_EQ(early.pos, 104 * 50);
    EXPECT_GE(early.pos, 100 * 50 - 2000) << "the server allows 2 s back";
    EXPECT_EQ(as_received(plan[1].text)->singers[0].score, 70);
    const auto &times = carried.times[1];
    EXPECT_EQ(times.size(), std::size_t(120 - 85 + 1));
    for (const auto &[slot, count] : times)
        EXPECT_EQ(count, 1) << slot;
}

TEST(OthersPitch, AfterALongOutageTheNewestGoOnWithoutRepeating)
{
    LivePitchSender out;
    Carried carried;
    const auto send = [&](int n, std::int64_t end)
    {
        for (const auto &message :
             out.plan({1, n, int(end * 50), LivePlaybackState::playing, {singer_at(1, 0, end)}}))
        {
            carried.add(*as_received(message.text));
            out.sent(message);
        }
    };
    send(2, 100);
    send(4, 300); // ten seconds away: only what is still kept, 32 slots
    send(6, 310);
    const auto &times = carried.times[1];
    for (const auto &[slot, count] : times)
        EXPECT_EQ(count, 1) << slot;
    EXPECT_EQ(times.count(268), 0u);
    EXPECT_EQ(times.count(269), 1u);
    EXPECT_EQ(times.rbegin()->first, 310);
}

TEST(OthersPitch, AStallSendsNoPitchTwice)
{
    LivePitchSender out;
    Carried carried;
    int n = 0;
    for (std::int64_t end : {100, 110, 110, 110, 108, 120}) // paused, then a little back
    {
        n += 2;
        for (const auto &message :
             out.plan({1, n, int(end * 50), LivePlaybackState::stalled, {singer_at(1, 0, end)}}))
        {
            carried.add(*as_received(message.text));
            out.sent(message);
        }
    }
    for (const auto &[slot, count] : carried.times[1])
        EXPECT_EQ(count, 1) << slot;
    EXPECT_EQ(carried.times[1].size(), std::size_t(120 - 85 + 1));
}

TEST(OthersPitch, ANewRoundStartsAnew)
{
    LivePitchSender out;
    auto plan = out.plan({1, 2, 5000, LivePlaybackState::playing, {singer_at(1, 900, 100)}});
    out.sent(plan.back());
    plan = out.plan({2, 2, 5000, LivePlaybackState::playing, {singer_at(1, 0, 100)}});
    ASSERT_EQ(plan.size(), 1u);
    EXPECT_EQ(as_received(plan[0].text)->singers[0].pitch.size(), 16u);
}

TEST(OthersPitch, TheLargestMessageFits)
{
    LivePitchSender out;
    std::vector<LiveSingerOut> four;
    for (int place = 1; place <= 4; ++place)
    {
        LiveSingerOut s;
        s.place = place;
        s.score = 10000;
        s.phrases.assign(4, {9999, 100});
        s.pitch.assign(32, -2000);
        four.push_back(s);
    }
    // A message lost before: the catch-up and the message itself, both full.
    out.sent({"", 1, -1260, true, {{1, 10000}, {2, 10000}, {3, 10000}, {4, 10000}}});
    const auto plan =
        out.plan({1, 999'999, -60'000 + 31 * 50 + 50 * 0, LivePlaybackState::stalled, four});
    ASSERT_EQ(plan.size(), 2u);
    for (const auto &message : plan)
    {
        EXPECT_LT(message.text.size(), kMaxClientMessageBytes) << message.text.size();
        EXPECT_GT(message.text.size(), 600u);
        ASSERT_TRUE(as_received(message.text).has_value());
    }
    EXPECT_EQ(as_received(plan[1].text)->singers[3].pitch.size(), 16u);
}

TEST(OthersPitch, TheReceiverKeepsItBySongTime)
{
    RemotePitch pitch;
    EXPECT_FALSE(pitch.any());
    const std::vector<std::optional<int>> a = {10, 20, std::nullopt, 40};
    const std::vector<std::optional<int>> b = {50, 60};
    pitch.add(1150, b); // 1100, 1150: comes first although later
    pitch.add(1000, a); // 850 .. 1000: late
    pitch.add(1000, a); // twice
    EXPECT_TRUE(pitch.any());
    EXPECT_EQ(pitch.newest_ms(), 1150);
    std::vector<std::pair<int, std::optional<int>>> seen;
    pitch.each(0, 2000, [&](int t, std::optional<int> v) { seen.emplace_back(t, v); });
    const std::vector<std::pair<int, std::optional<int>>> want = {
        {850, 10}, {900, 20}, {950, std::nullopt}, {1000, 40}, {1100, 50}, {1150, 60}};
    EXPECT_EQ(seen, want) << "1050 never came: nothing is guessed for it";
    // Up to a moment only.
    seen.clear();
    pitch.each(900, 1000, [&](int t, std::optional<int> v) { seen.emplace_back(t, v); });
    EXPECT_EQ(seen.size(), 3u);
    // Three seconds later the old ones are gone, and a piece from before then changes nothing.
    pitch.add(4400, b);
    pitch.add(1150, std::vector<std::optional<int>>{77, 77});
    seen.clear();
    pitch.each(0, 5000, [&](int t, std::optional<int> v) { seen.emplace_back(t, v); });
    ASSERT_EQ(seen.size(), 2u);
    EXPECT_EQ(seen.front().first, 4350);
    EXPECT_EQ(pitch.newest_ms(), 4400);
    // Asked for far more than is kept: the newest ones are what there is.
    seen.clear();
    pitch.each(0, 2'000'000, [&](int t, std::optional<int> v) { seen.emplace_back(t, v); });
    ASSERT_EQ(seen.size(), 2u);
    EXPECT_EQ(seen.back().first, 4400);
    pitch.clear();
    EXPECT_FALSE(pitch.any());
}

TEST(OthersPitch, WrongPitchIsRefusedAndAnOlderVersionSendsNone)
{
    const std::string head = R"({"t":"live","seat":2,"pos":5000,"state":"playing","singers":[)";
    EXPECT_FALSE(parse_server_message(head + R"({"place":1,"score":5,"pitch":[2001]}]})"));
    EXPECT_FALSE(parse_server_message(head + R"({"place":1,"score":5,"pitch":[1.5]}]})"));
    EXPECT_FALSE(parse_server_message(
        head + R"({"place":1,"score":5,"pitch":[1,2,3,4,5,6,7,8,9,10,11,12,13,14,15,16,17]}]})"));
    for (const char *older :
         {R"({"place":1,"score":5,"phrases":[],"pitch":[]}]})", R"({"place":1,"score":5}]})"})
    {
        const auto parsed = parse_server_message(head + older);
        ASSERT_TRUE(parsed.has_value()) << older;
        RemotePitch pitch;
        pitch.add(parsed->live.pos, parsed->live.singers[0].pitch);
        EXPECT_FALSE(pitch.any()) << "only in the ranking";
    }
}

TEST(OthersPitch, TheDelayChangesOnlySlowly)
{
    LineDelay delay;
    EXPECT_DOUBLE_EQ(delay.seconds(), LineDelay::kStart);
    // Pieces every half second, each taking 0.25 s: the newest is 0.25 to 0.75 s old.
    double last = delay.seconds();
    for (int frame = 0; frame < 60 * 20; ++frame)
    {
        const double lag = .25 + (frame % 30) / 60.;
        delay.update(1. / 60, lag);
        EXPECT_LE(std::abs(delay.seconds() - last), LineDelay::kSlew / 60 + 1e-9);
        last = delay.seconds();
    }
    EXPECT_NEAR(delay.seconds(), .25 + 29 / 60. + LineDelay::kMargin, .02);
    // Quiet: the console stalled. Its silence says nothing about the way.
    for (int frame = 0; frame < 600; ++frame)
        delay.update(1. / 60, std::nullopt);
    EXPECT_NEAR(delay.seconds(), .25 + 29 / 60. + LineDelay::kMargin, .3);
    // A very bad line is followed up to two seconds, not further.
    for (int frame = 0; frame < 60 * 30; ++frame)
        delay.update(1. / 60, 5.);
    EXPECT_DOUBLE_EQ(delay.seconds(), LineDelay::kMost);
}

// The client: what leaves the console over the network thread, with an outage in the middle.
struct PitchRoom
{
    std::shared_ptr<FakeWs::Shared> shared = std::make_shared<FakeWs::Shared>();
    OnlineClient client{[s = shared]() { return std::make_unique<FakeWs>(s); }};
    static constexpr const char *kRoom =
        R"({"t":"room","phase":"singing","host":1,"consoles":[{"seat":1,"online":true,"game":"0.1.0","state":"singing","singers":[{"place":1,"name":[1,2,3]}]},{"seat":2,"online":true,"game":"0.1.0","state":"singing","singers":[{"place":1,"name":[4,5,6]},{"place":2,"name":[4,5,7]},{"place":3,"name":[4,5,8]},{"place":4,"name":[4,5,9]}]}],"round":{"round":1,"song":"0123456789abcdef0123456789abcdef","singers":[{"seat":1,"place":1,"part":1,"difficulty":1},{"seat":2,"place":1,"part":1,"difficulty":1},{"seat":2,"place":2,"part":1,"difficulty":1},{"seat":2,"place":3,"part":1,"difficulty":1},{"seat":2,"place":4,"part":1,"difficulty":1}]}})";
    void hear(std::string text)
    {
        std::lock_guard<std::mutex> lock(shared->mu);
        shared->rx.push_back({WsPollKind::message, std::move(text), 0, ""});
    }
    void welcome()
    {
        hear(
            R"({"t":"welcome","protocol":1,"code":"BCDFG","seat":1,"secret":"0f3a5c7e9b1d2f4a6c8e0b1d3f5a7c9e","n":0})");
        hear(kRoom);
    }
    template <typename Done> bool until(Done done, int seconds = 5)
    {
        const auto end = std::chrono::steady_clock::now() + std::chrono::seconds(seconds);
        while (std::chrono::steady_clock::now() < end)
        {
            client.poll();
            if (done())
                return true;
            std::this_thread::sleep_for(std::chrono::milliseconds(2));
        }
        return false;
    }
    std::vector<std::string> lives()
    {
        std::lock_guard<std::mutex> lock(shared->mu);
        std::vector<std::string> out;
        for (const auto &m : shared->tx)
            if (m.find(R"("t":"live")") != std::string::npos)
                out.push_back(m);
        return out;
    }
    bool left(int pos)
    {
        for (const auto &m : lives())
            if (m.find(R"("pos":)" + std::to_string(pos) + ",") != std::string::npos)
                return true;
        return false;
    }
};

TEST(OthersPitch, OutageInTheMiddleLosesNothingAndRepeatsNothing)
{
    PitchRoom room;
    ASSERT_TRUE(room.client.create_room("ws://127.0.0.1:8787", kOne));
    room.welcome();
    ASSERT_TRUE(room.until([&] { return room.client.has_room(); }));
    const auto live = [&](std::int64_t end)
    {
        room.client.send_live(1, int(end * 50), LivePlaybackState::playing,
                              {singer_at(1, int(end), end)});
    };
    for (std::int64_t end = 40; end <= 200; end += 10)
    {
        live(end);
        ASSERT_TRUE(room.until([&] { return room.left(int(end * 50)); })) << end;
    }
    // The connection breaks; two messages are made meanwhile, the first replaced by the second.
    {
        std::lock_guard<std::mutex> lock(room.shared->mu);
        room.shared->rx.push_back({WsPollKind::error, "", 0, "disconnect"});
    }
    ASSERT_TRUE(room.until([&] { return room.client.state() == ConnectionState::reconnecting; }));
    live(210);
    live(220);
    room.welcome();
    ASSERT_TRUE(room.until([&] { return room.left(220 * 50); }));
    for (std::int64_t end = 230; end <= 300; end += 10)
    {
        live(end);
        ASSERT_TRUE(room.until([&] { return room.left(int(end * 50)); })) << end;
    }
    Carried carried;
    int last_n = 0;
    for (const auto &m : room.lives())
    {
        EXPECT_GT(number_of(m), last_n) << "the server drops numbers that don't grow";
        last_n = number_of(m);
        const auto received = as_received(m);
        ASSERT_TRUE(received.has_value()) << m;
        carried.add(*received);
    }
    const auto &times = carried.times[1];
    EXPECT_EQ(times.begin()->first, 25);
    EXPECT_EQ(times.rbegin()->first, 300);
    EXPECT_EQ(times.size(), std::size_t(300 - 25 + 1)) << "no gap";
    for (const auto &[slot, count] : times)
        EXPECT_EQ(count, 1) << slot;
}

TEST(OthersPitch, TwiceASecondNothingIsHeldBack)
{
    PitchRoom room;
    ASSERT_TRUE(room.client.create_room("ws://127.0.0.1:8787", kOne));
    room.welcome();
    ASSERT_TRUE(room.until([&] { return room.client.has_room(); }));
    const auto begin = std::chrono::steady_clock::now();
    for (std::int64_t end = 100; end <= 160; end += 10)
    {
        std::this_thread::sleep_until(begin + std::chrono::milliseconds((end - 100) * 50));
        room.client.send_live(1, int(end * 50), LivePlaybackState::playing, {singer_at(1, 0, end)});
        room.client.poll();
    }
    ASSERT_TRUE(room.until([&] { return room.left(160 * 50); }));
    const auto sent = room.lives();
    EXPECT_EQ(sent.size(), 7u) << "one each, none to catch up";
    for (const auto &m : sent)
        EXPECT_EQ(as_received(m)->singers[0].pitch.size(), m == sent.front() ? 16u : 10u);
}

TEST(OthersPitch, FourOthersAtOnce)
{
    PitchRoom room;
    ASSERT_TRUE(room.client.create_room("ws://127.0.0.1:8787", kOne));
    room.welcome();
    ASSERT_TRUE(room.until([&] { return room.client.has_room(); }));
    std::string text = R"({"t":"live","seat":2,"pos":9000,"state":"playing","singers":[)";
    for (int place = 1; place <= 4; ++place)
    {
        text += (place > 1 ? "," : "") + std::string(R"({"place":)") + std::to_string(place) +
                R"(,"score":1,"phrases":[],"pitch":[)";
        for (int i = 0; i < 10; ++i)
            text += (i ? "," : "") + std::to_string(place * 100 + i);
        text += "]}";
    }
    room.hear(text + "]}");
    room.hear(
        R"({"t":"live","seat":2,"pos":9000,"state":"playing","singers":[{"place":1,"score":2,"phrases":[],"pitch":[]}]})");
    ASSERT_TRUE(room.until([&] { return room.client.remote_singers().size() == 4; }));
    for (const auto &remote : room.client.remote_singers())
    {
        std::vector<int> values;
        remote.pitch.each(0, 10'000, [&](int, std::optional<int> v) { values.push_back(*v); });
        ASSERT_EQ(values.size(), 10u) << remote.place;
        EXPECT_EQ(values.front(), remote.place * 100);
        EXPECT_EQ(values.back(), remote.place * 100 + 9);
    }
}

} // namespace
