// GoldenNote - Deterministic player chain, setup handoff and startup measurements.
// Copyright (C) 2026 GoldenNote contributors
// SPDX-License-Identifier: GPL-3.0-or-later

#include "http_stub.hpp"
#include "core/save_file.hpp"
#include "yt/innertube.hpp"
#include "yt/log.hpp"
#include "yt/service.hpp"

#include <gtest/gtest.h>
#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstdio>
#include <semaphore>
#include <thread>

namespace yt
{
extern std::function<std::string(const std::string &, AudioSink *)> test_open;
extern std::function<void(double)> test_seek;
extern std::function<void()> test_destroy;
} // namespace yt

namespace
{
using namespace std::chrono_literals;
using hui::testing::HttpStub;
using yt::http::Request;
using yt::http::Response;

std::string client(const Request &request)
{
    for (const auto &h : request.headers)
        if (h.name == "X-YouTube-Client-Name")
            return h.value;
    return {};
}

struct Starts : testing::Test
{
    struct Sink : yt::AudioSink
    {
        std::size_t queued = 0;
        std::size_t write(const float *, std::size_t frames) override
        {
            queued += frames;
            return frames;
        }
        void drain() override
        {
            queued = 0;
        }
        std::size_t buffered() const override
        {
            return queued;
        }
    } audio;
    yt::Service service{"", "", &audio};
    std::atomic<int> calls{0}, opens{0};
    std::atomic<bool> all{false}, expired{false}, refuse{false}, block{false};
    std::binary_semaphore entered{0}, resume{0};
    std::atomic<bool> offline{false};
    std::string selected;
    yt::VideoTiming timing;

    void SetUp() override
    {
        yt::test_open = [&](const std::string &url, yt::AudioSink *sink)
        {
            sink->drain();
            float samples[4]{};
            sink->write(samples, 2);
            ++opens;
            selected = url;
            return std::string(refuse.exchange(false) ? "403 Forbidden" : "");
        };
        HttpStub::instance().set_handler(
            [&](const Request &request) -> Response
            {
                if (request.url.find("/v1/player?") == std::string::npos)
                    return {200, "{}", {}};
                if (block.exchange(false))
                {
                    entered.release();
                    EXPECT_TRUE(resume.try_acquire_for(5s));
                }
                // Charge a fixed 10 ms per call. Assert the modeled network wait,
                // independent of how often the host schedules the worker.
                std::this_thread::sleep_for(10ms);
                ++calls;
                if (offline)
                    return {0, {}, "Could not resolve host"};
                if (!all && client(request) != "92")
                    return {
                        200, R"({"playabilityStatus":{"status":"ERROR","reason":"refused"}})", {}};
                const std::string until = expired ? "1" : "4102444800";
                return {200,
                        R"({"playabilityStatus":{"status":"OK"},"streamingData":{"adaptiveFormats":[
                {"itag":137,"mimeType":"video/mp4; codecs=\"avc1.640028\"","height":1080,
                 "url":"https://example.invalid/high?expire=4102444800"},
                {"itag":247,"mimeType":"video/webm; codecs=\"vp9\"","height":720,
                 "url":"https://example.invalid/medium?expire=4102444800"},
                {"itag":134,"mimeType":"video/mp4; codecs=\"avc1.640028\"","height":360,
                 "url":"https://example.invalid/low?itag=134&expire=)" +
                            until + R"("}]}})",
                        {}};
            });
        service.start();
    }

    void TearDown() override
    {
        service.stop();
        yt::test_open = {};
        yt::test_seek = {};
        yt::test_destroy = {};
        HttpStub::instance().clear();
    }

    template <class F> bool wait(F done)
    {
        for (int i = 0; i < 5000; ++i)
        {
            if (done())
                return true;
            std::this_thread::sleep_for(1ms);
        }
        return false;
    }

    void play(const std::string &id, bool preview = false)
    {
        service.request_video(id, {}, preview);
        ASSERT_TRUE(wait([&] { return service.video().state != yt::Load::loading; }));
        ASSERT_NE(service.take_player(&timing), nullptr) << service.video().error;
        EXPECT_NE(selected.find(preview ? "/low" : "/high"), std::string::npos);
        EXPECT_GE(timing.selected, timing.requests * 10);
        EXPECT_GE(timing.opened, timing.selected);
        EXPECT_GE(timing.positioned, timing.opened);
        EXPECT_FALSE(service.audio_started());
        --audio.queued;
        EXPECT_TRUE(service.audio_started());
        service.request_close_video();
    }
};

TEST_F(Starts, PreviewThenSetupOnlyPaysForWeb)
{
    // Reference chain with identical request bytes, including both TV slots.
    yt::InnerTube tube;
    tube.set_timeout(12);
    std::vector<yt::VideoInfo> variants;
    std::string error;
    ASSERT_TRUE(tube.player_variants("same", &variants, &error));
    ASSERT_EQ(calls * 10, 50);
    play("same", true);
    EXPECT_EQ(timing.requests * 10, 40);
    service.prepare_video("same");
    ASSERT_TRUE(wait([&] { return calls == 10; }));
    EXPECT_EQ(opens, 1);
    play("same");
    EXPECT_EQ(timing.requests * 10, 10);
    auto exchanges = HttpStub::instance().exchanges();
    ASSERT_EQ(exchanges.size(), 10u);
    for (int i = 0; i < 5; ++i)
    {
        auto &a = exchanges[i].request;
        auto &b = exchanges[i + 5].request;
        EXPECT_EQ(a.method, b.method);
        EXPECT_EQ(a.url, b.url);
        EXPECT_EQ(a.body, b.body);
        EXPECT_EQ(a.timeout_s, b.timeout_s);
        EXPECT_EQ(a.max_bytes, b.max_bytes);
        ASSERT_EQ(a.headers.size(), b.headers.size());
        for (size_t j = 0; j < a.headers.size(); ++j)
        {
            EXPECT_EQ(a.headers[j].name, b.headers[j].name);
            EXPECT_EQ(a.headers[j].value, b.headers[j].value);
        }
    }
    play("same");
    EXPECT_EQ(timing.requests, 0);
    play("next", true);
    EXPECT_EQ(timing.requests, 1);
    EXPECT_EQ(client(HttpStub::instance().exchanges().back().request), "92");
}

TEST_F(Starts, SetupHidesAllFiveDelaysAndImmediateStartJoinsInFlight)
{
    service.prepare_video("one");
    ASSERT_TRUE(wait([&] { return calls == 5; }));
    EXPECT_EQ(opens, 0);
    int before = calls;
    play("one");
    EXPECT_EQ((calls - before) * 10, 0);
    block = true;
    service.prepare_video("two");
    ASSERT_TRUE(entered.try_acquire_for(5s));
    before = calls;
    service.request_video("two", {});
    resume.release();
    ASSERT_TRUE(wait([&] { return service.video().state == yt::Load::ready; }));
    EXPECT_EQ((calls - before) * 10, 50);
    ASSERT_NE(service.take_player(&timing), nullptr);
    EXPECT_EQ(timing.requests, 5);
    EXPECT_EQ(opens, 2);
}

TEST_F(Starts, RetryAfterFailedSetupRequestsFreshAnswers)
{
    offline = true;
    service.prepare_video("one");
    ASSERT_TRUE(wait([&] { return !service.prepare_error().empty(); }));
    ASSERT_EQ(calls, 5);
    offline = false;
    play("one");
    EXPECT_EQ(calls, 10);
    EXPECT_EQ(opens, 1);
    EXPECT_TRUE(service.prepare_error().empty());
}

TEST_F(Starts, LeaveWhileBlockedNeverOpensOrPublishes)
{
    block = true;
    service.prepare_video("old");
    ASSERT_TRUE(entered.try_acquire_for(5s));
    service.cancel_prepare();
    resume.release();
    play("new");
    EXPECT_EQ(calls, 6);
    EXPECT_EQ(opens, 1);
    block = true;
    service.request_video("late", {}, true);
    ASSERT_TRUE(entered.try_acquire_for(5s));
    service.request_close_video();
    resume.release();
    play("new");
    EXPECT_EQ(calls, 7);
    EXPECT_EQ(opens, 2);
}

TEST_F(Starts, InitialPositioningCanBeAbandoned)
{
    yt::test_seek = [&](double position)
    {
        EXPECT_EQ(position, 42);
        entered.release();
        EXPECT_TRUE(resume.try_acquire_for(5s));
    };
    service.request_video("old", {}, true, 42);
    ASSERT_TRUE(entered.try_acquire_for(5s));
    service.request_close_video();
    resume.release();
    service.stop();
    EXPECT_EQ(service.video().state, yt::Load::idle);
    EXPECT_EQ(service.take_player(), nullptr);
}

// A real player joins two threads and may delete a decoder: up to 400 ms.
TEST_F(Starts, ClosingCostsTheFrameNothingAndTheNextPlayerWaits)
{
    std::atomic<int> alive{0}, most{0};
    std::atomic<bool> on_frame{false};
    const auto frame = std::this_thread::get_id();
    auto open = yt::test_open;
    yt::test_open = [&](const std::string &url, yt::AudioSink *sink)
    {
        most = std::max(most.load(), ++alive);
        return open(url, sink);
    };
    yt::test_destroy = [&]
    {
        on_frame = on_frame || std::this_thread::get_id() == frame;
        std::this_thread::sleep_for(60ms);
        --alive;
    };
    all = true;
    for (int i = 0; i < 4; ++i)
    {
        service.request_video("close" + std::to_string(i), {}, true);
        ASSERT_TRUE(wait([&] { return service.video().state == yt::Load::ready; }));
        // The last one is closed before the frame took it.
        auto player = i < 3 ? service.take_player(&timing) : nullptr;
        const auto begin = std::chrono::steady_clock::now();
        service.request_close_video(std::move(player));
        EXPECT_LT(std::chrono::steady_clock::now() - begin, 2ms);
        EXPECT_EQ(player, nullptr);
    }
    ASSERT_TRUE(wait([&] { return alive == 0; }));
    EXPECT_EQ(most, 1);
    EXPECT_FALSE(on_frame);
}

TEST_F(Starts, AClosedPlayerStaysSilentWhileTheWorkerIsBusy)
{
    yt::AudioSink *sink = nullptr;
    auto open = yt::test_open;
    yt::test_open = [&](const std::string &url, yt::AudioSink *out)
    {
        sink = out;
        return open(url, out);
    };
    all = true;
    service.request_video("one", {}, true);
    ASSERT_TRUE(wait([&] { return service.video().state == yt::Load::ready; }));
    auto player = service.take_player(&timing);
    ASSERT_NE(player, nullptr);
    float samples[4]{};
    EXPECT_EQ(sink->write(samples, 2), 2u);
    EXPECT_EQ(audio.queued, 4u);
    service.request_close_video(std::move(player));
    EXPECT_EQ(sink->write(samples, 2), 2u) << "swallowed, so the player does not wait";
    ASSERT_TRUE(wait([&] { return sink->buffered() == 0; })) << "what it left is dropped";
    service.stop();
}

TEST_F(Starts, CacheBoundExpiryAndContentChanges)
{
    for (auto id : {"a", "b", "c", "a", "d", "b"})
        play(id);
    EXPECT_EQ(calls, 25);
    expired = true;
    play("expired");
    play("expired");
    EXPECT_EQ(calls, 35);
    expired = false;
    service.set_content("DE", false);
    play("b");
    EXPECT_EQ(calls, 40);
    service.set_content("DE", true);
    play("b");
    EXPECT_EQ(calls, 45);
    service.inject_signed_in(true);
    play("b");
    EXPECT_EQ(calls, 50);
    service.sign_out();
    play("b");
    EXPECT_EQ(calls, 55);
}

TEST_F(Starts, Cached403RefreshesOnceAndPreviewOpenFailureContinues)
{
    play("one");
    refuse = true;
    play("one");
    EXPECT_EQ(calls, 10);
    EXPECT_EQ(opens, 3);
    play("two", true);
    all = true;
    refuse = true;
    play("three", true);
    EXPECT_EQ(timing.requests, 2);
    EXPECT_EQ(service.video().info.client, "VISIONOS");
    play("four", true);
    EXPECT_EQ(timing.requests, 1);
    EXPECT_EQ(client(HttpStub::instance().exchanges().back().request), "101");
}

TEST_F(Starts, FreshSetupRefusalDoesNotRepeatLookupsOrCycleCodecs)
{
    service.stop();
    yt::test_open = [&](const std::string &, yt::AudioSink *)
    {
        ++opens;
        return "http: status 403";
    };
    yt::Service again{"", "", &audio};
    again.start();
    again.prepare_video("fresh");
    ASSERT_TRUE(wait([&] { return calls == 5; }));
    again.request_video("fresh", {});
    ASSERT_TRUE(wait([&] { return again.video().state == yt::Load::failed; }));
    EXPECT_EQ(again.video().error, "http: status 403");
    EXPECT_EQ(calls, 5);
    EXPECT_EQ(opens, 1);
}

TEST_F(Starts, CachedRefusalHasOnlyOneRefresh)
{
    service.stop();
    yt::test_open = [&](const std::string &, yt::AudioSink *)
    { return ++opens == 1 ? "" : "HTTP 403"; };
    yt::Service again{"", "", &audio};
    again.start();
    again.request_video("cached", {});
    ASSERT_TRUE(wait([&] { return again.video().state == yt::Load::ready; }));
    again.prepare_video("cached");
    again.request_video("cached", {});
    ASSERT_TRUE(wait([&] { return again.video().state == yt::Load::failed; }));
    EXPECT_EQ(calls, 10);
    EXPECT_EQ(opens, 3);
    EXPECT_EQ(again.video().error, "HTTP 403");
}

TEST(VideoLog, ElapsedMillisecondsAndRedaction)
{
    auto path = testing::TempDir() + "t036.log";
    std::remove(path.c_str());
    yt::log::open(path.c_str());
    auto start = yt::log::milliseconds();
    yt::log::line("ffmpeg: open video url=https://example.invalid/private?signature=secret");
    std::this_thread::sleep_for(12ms);
    yt::log::line("bad\nBearer secret");
    auto end = yt::log::milliseconds();
    yt::log::close();
    std::string data;
    ASSERT_TRUE(hui::save::read_file(path, &data));
    std::remove(path.c_str());
    EXPECT_EQ(data.find("secret"), std::string::npos);
    EXPECT_EQ(data.find("example.invalid"), std::string::npos);
    EXPECT_EQ(std::count(data.begin(), data.end(), '\n'), 2);
    auto first = std::stoll(data);
    auto second = std::stoll(data.substr(data.find('\n') + 1));
    EXPECT_GE(first, start);
    EXPECT_GE(second - first, 12);
    EXPECT_LE(second, end);
}
} // namespace
