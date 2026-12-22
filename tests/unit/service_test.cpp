// youtube-tv - The background service: the frame-side bookkeeping (the video
// watchdog budget, request resets, the offline injection helpers and the
// login cancel path) and the token restore and rejection paths. Nothing here
// opens a socket: every request the worker makes is answered by the canned
// transport in http_stub.hpp.
// Copyright (C) 2026 BlackBearReloaded
// SPDX-License-Identifier: GPL-3.0-or-later

#include "http_stub.hpp"
#include "yt/service.hpp"
#include "yt/types.hpp"

#include "core/save_file.hpp"

#include <gtest/gtest.h>

#include <atomic>
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <functional>
#include <iterator>
#include <memory>
#include <string>
#include <thread>
#include <utility>
#include <vector>

namespace
{

using yt::Codec;
using yt::CodecChoice;
using yt::Format;
using yt::Load;
using yt::LoginView;
using yt::Service;
using yt::VideoView;

std::string token_path()
{
    return ::testing::TempDir() + "yt_service_test_token.json";
}

// Waits (bounded) for the worker to answer; the transport is the canned
// stub, so this is only the thread hop.
bool settle(const std::function<bool()> &done, double seconds = 10.0)
{
    const int steps = static_cast<int>(seconds * 100.0);
    for (int step = 0; step < steps; ++step)
    {
        if (done())
            return true;
        std::this_thread::sleep_for(std::chrono::milliseconds(10));
    }
    return done();
}

std::string fixture(const char *name)
{
    std::string data;
    const std::string path = std::string(HUI_SOURCE_DIR) + "/tests/fixtures/" + name;
    EXPECT_TRUE(hui::save::read_file(path, &data)) << path;
    return data;
}

// The canned answers of a working account: the token exchange succeeds and
// every browse answers with one Home page. Everything else (the identity
// probe) is left unanswered so the auth falls back to its known pair.
void answer_working_account(const std::string &home_body)
{
    hui::testing::HttpStub::instance().set_handler(
        [home_body](const yt::http::Request &request) -> yt::http::Response
        {
            yt::http::Response response;
            if (request.url.find("/token") != std::string::npos)
            {
                response.status = 200;
                response.body = R"({"access_token":"access-77","token_type":"Bearer"})";
            }
            else if (request.url.find("/browse") != std::string::npos)
            {
                response.status = 200;
                response.body = home_body;
            }
            return response;
        });
}

// How many requests went to this InnerTube endpoint ("/browse", "/player").
int requests_to(const char *endpoint)
{
    int count = 0;
    for (const hui::testing::HttpExchange &exchange :
         hui::testing::HttpStub::instance().exchanges())
        count += exchange.request.url.find(endpoint) != std::string::npos ? 1 : 0;
    return count;
}

std::string header_of(const yt::http::Request &request, const char *name)
{
    for (const yt::http::Header &header : request.headers)
    {
        if (header.name == name)
            return header.value;
    }
    return {};
}

TEST(Service, VideoRequestStartsLoadingAndTheWatchdogTimesOut)
{
    const std::string path = token_path();
    Service service(path, "", nullptr);

    const std::uint64_t before = service.video_revision();
    service.request_video("FIXTUREVID1", CodecChoice{});

    const VideoView loading = service.video();
    EXPECT_EQ(loading.state, Load::loading);
    EXPECT_EQ(loading.stage, "Getting ready"); // players read it: plain English
    EXPECT_GT(service.video_revision(), before);

    service.video_watchdog(5.0f);
    const VideoView waiting = service.video();
    EXPECT_EQ(waiting.state, Load::loading);
    EXPECT_FLOAT_EQ(waiting.waiting_s, 5.0f);

    service.video_watchdog(16.0f);
    const VideoView timed_out = service.video();
    EXPECT_EQ(timed_out.state, Load::failed);
    EXPECT_EQ(timed_out.error, "timeout");

    const std::uint64_t after_timeout = service.video_revision();
    service.video_watchdog(30.0f);
    EXPECT_EQ(service.video_revision(), after_timeout);

    std::remove(path.c_str());
}

TEST(Service, ANewVideoRequestResetsTheWatchdogAfterATimeout)
{
    const std::string path = token_path();
    Service service(path, "", nullptr);

    service.request_video("FIXTUREVID1", CodecChoice{});
    service.video_watchdog(21.0f);
    ASSERT_EQ(service.video().state, Load::failed);

    const std::uint64_t before = service.video_revision();
    service.request_video("other", CodecChoice{});

    const VideoView fresh = service.video();
    EXPECT_EQ(fresh.state, Load::loading);
    EXPECT_FLOAT_EQ(fresh.waiting_s, 0.0f);
    EXPECT_TRUE(fresh.error.empty());
    EXPECT_GT(service.video_revision(), before);

    std::remove(path.c_str());
}

TEST(Service, DuplicateLoginCannotHoldThePlaybackWorkerAfterSuccess)
{
    auto &stub = hui::testing::HttpStub::instance();
    stub.set_handler(
        [](const yt::http::Request &request) -> yt::http::Response
        {
            if (request.url.find("/device/code") != std::string::npos)
                return {200, R"({"device_code":"fake","user_code":"A","interval":1})", {}};
            if (request.url.find("/token") != std::string::npos)
                return {200, R"({"access_token":"test-only"})", {}};
            return {200, "{}", {}};
        });
    const auto path = ::testing::TempDir() + "login_worker_test.json";
    Service service(path, "", nullptr);
    service.start();
    service.request_sign_in();
    // Force the second request to arrive after dispatch, not in the same queued job.
    EXPECT_TRUE(settle([&] { return service.login().state == Load::loading; }, 2));
    service.request_sign_in();
    EXPECT_TRUE(settle([&] { return service.signed_in(); }, 3));
    service.request_video("test", {});
    EXPECT_TRUE(settle([] { return requests_to("/player") > 0; }, 2));
    service.stop();
    EXPECT_EQ(requests_to("/device/code"), 1);
    EXPECT_EQ(requests_to("/token"), 1);
    stub.clear();
    std::remove(path.c_str());
}

TEST(Service, NewCodeReplacesTheActiveWaitAndCancelReleasesPlayback)
{
    auto &stub = hui::testing::HttpStub::instance();
    stub.set_handler(
        [](const yt::http::Request &request) -> yt::http::Response
        {
            if (request.url.find("/device/code") != std::string::npos)
                return {200, R"({"device_code":"fake","user_code":"A","interval":60})", {}};
            return {200, "{}", {}};
        });
    Service service("", "", nullptr);
    service.start();
    service.request_sign_in();
    EXPECT_TRUE(settle([&] { return service.login().state == Load::loading; }, 2));
    service.cancel_sign_in();
    service.request_sign_in();
    EXPECT_TRUE(settle(
        [&] { return requests_to("/device/code") == 2 && !service.login().user_code.empty(); }, 2));
    service.cancel_sign_in();
    service.request_video("test", {});
    EXPECT_TRUE(settle([] { return requests_to("/player") > 0; }, 2));
    service.stop();
    EXPECT_EQ(requests_to("/token"), 0);
    stub.clear();
}

TEST(Service, CancelBeforeDispatchDropsTheQueuedLogin)
{
    answer_working_account("{}");
    Service service("", "", nullptr);
    service.request_sign_in();
    service.cancel_sign_in();
    service.start();
    service.request_video("test", {});
    EXPECT_TRUE(settle([] { return requests_to("/player") > 0; }, 2));
    service.stop();
    EXPECT_EQ(requests_to("/device/code"), 0);
    hui::testing::HttpStub::instance().clear();
}

TEST(Service, CancelSignInWithNothingInFlightAnswersImmediately)
{
    const std::string path = token_path();
    Service service(path, "", nullptr);

    const std::uint64_t before = service.login_revision();
    service.inject_login(
        LoginView{Load::loading, "ABCD-EFGH", "https://www.google.com/device", {}, 0});
    ASSERT_EQ(service.login().state, Load::loading);

    service.cancel_sign_in();
    const LoginView cancelled = service.login();
    EXPECT_EQ(cancelled.state, Load::idle);
    EXPECT_GT(service.login_revision(), before);

    const std::uint64_t after_cancel = service.login_revision();
    service.cancel_sign_in();
    EXPECT_EQ(service.login_revision(), after_cancel);

    service.request_sign_in();
    service.cancel_sign_in();
    const LoginView idle = service.login();
    EXPECT_EQ(idle.state, Load::idle);
    EXPECT_TRUE(idle.error.empty());

    std::remove(path.c_str());
}

TEST(Service, TheFrameViewDropsFormatsButKeepsTheTitle)
{
    const std::string path = token_path();
    Service service(path, "", nullptr);

    Format format;
    format.itag = 137;
    format.url = "https://example.invalid/stream";
    format.codec = Codec::avc;
    format.width = 1920;
    format.height = 1080;

    VideoView view;
    view.state = Load::ready;
    view.info.video_id = "FIXTUREVID1";
    view.info.title = "The Paper Lantern";
    view.info.formats = {format};

    service.inject_video(std::move(view), nullptr);

    const VideoView frame = service.video();
    EXPECT_EQ(frame.state, Load::ready);
    EXPECT_EQ(frame.info.title, "The Paper Lantern");
    EXPECT_TRUE(frame.info.formats.empty());

    std::remove(path.c_str());
}

TEST(Service, SigningOutRemovesEveryCopyAndBlocksTheRestore)
{
    const std::string root = ::testing::TempDir() + "yt_service_signout";
    ASSERT_TRUE(hui::save::ensure_directory(root));
    const std::string sandbox = root + "/auth.json";
    const std::string bundled = root + "/yt-token.json";
    const std::string token = R"({"v":1,"refresh_token":"kept-refresh"})";
    ASSERT_EQ(hui::save::write_atomic(sandbox, token), "");
    ASSERT_EQ(hui::save::write_atomic(sandbox + ".backup", token), "");
    ASSERT_EQ(hui::save::write_atomic(bundled, token), "");
    std::remove((sandbox + ".signedout").c_str());

    {
        Service service(sandbox, root, nullptr);
        service.start();
        service.sign_out();
        ASSERT_TRUE(settle(
            [&]
            {
                std::string data;
                return !hui::save::read_file(sandbox, &data);
            }));
    }
    std::string data;
    EXPECT_FALSE(hui::save::read_file(sandbox, &data));
    EXPECT_FALSE(hui::save::read_file(sandbox + ".backup", &data));
    EXPECT_FALSE(hui::save::read_file(bundled, &data));

    // A copy that could not be removed (a read-only install folder) must
    // not sign the player back in on the next start.
    ASSERT_EQ(hui::save::write_atomic(bundled, token), "");
    hui::testing::HttpStub::instance().set_handler(
        [](const yt::http::Request &) -> yt::http::Response
        {
            yt::http::Response response;
            response.status = 200;
            response.body = R"({"access_token":"x","token_type":"Bearer"})";
            return response;
        });
    {
        Service service(sandbox, root, nullptr);
        service.start();
        service.import_token_file();
        std::this_thread::sleep_for(std::chrono::milliseconds(300));
        EXPECT_FALSE(service.signed_in());
        EXPECT_FALSE(service.has_saved_account());
    }
    hui::testing::HttpStub::instance().clear();
    std::remove(bundled.c_str());
    std::remove((sandbox + ".signedout").c_str());
}

TEST(Service, ASavedAccountIsKnownBeforeTheFirstRefresh)
{
    // The app decides at start whether to open on the sign-in screen; that
    // must not wait for the network.
    const std::string root = ::testing::TempDir() + "yt_service_saved";
    ASSERT_TRUE(hui::save::ensure_directory(root));
    const std::string sandbox = root + "/auth.json";
    std::remove(sandbox.c_str());
    {
        Service service(sandbox, root, nullptr);
        EXPECT_FALSE(service.has_saved_account());
        EXPECT_FALSE(service.signed_in());
    }
    ASSERT_EQ(hui::save::write_atomic(sandbox, R"({"v":1,"refresh_token":"saved-refresh"})"), "");
    {
        Service service(sandbox, root, nullptr); // not started: no request has run
        EXPECT_TRUE(service.has_saved_account());
        EXPECT_FALSE(service.signed_in());
    }
    std::remove(sandbox.c_str());
}

TEST(Service, ARestoredTokenSignsInAndVisitsYouTubeWithIt)
{
    const std::string root = ::testing::TempDir() + "yt_service_restore";
    ASSERT_TRUE(hui::save::ensure_directory(root));
    const std::string file = root + "/yt-token.json";
    ASSERT_EQ(hui::save::write_atomic(file, R"({"v":1,"refresh_token":"restored-refresh"})"), "");
    const std::string sandbox = root + "/auth.json";
    std::remove(sandbox.c_str());

    answer_working_account(fixture("feed_home.json"));

    Service service(sandbox, root, nullptr);
    service.start();
    // Only the restore fires: it must visit YouTube's Home page, with the
    // token the backup carried.
    service.import_token_file();

    ASSERT_TRUE(settle([] { return requests_to("/browse") == 1; }))
        << "the restore never visited the Home page";
    EXPECT_TRUE(service.signed_in());

    bool with_token = false;
    for (const hui::testing::HttpExchange &exchange :
         hui::testing::HttpStub::instance().exchanges())
    {
        if (exchange.request.url.find("/browse") == std::string::npos)
            continue;
        for (const yt::http::Header &header : exchange.request.headers)
        {
            if (header.name == "Authorization" && header.value == "Bearer access-77")
                with_token = true;
        }
    }
    EXPECT_TRUE(with_token) << "the visit must carry the restored token";

    // The restore message runs off this, and only once per restore.
    EXPECT_TRUE(service.take_token_restored());
    EXPECT_FALSE(service.take_token_restored());

    hui::testing::HttpStub::instance().clear();
    std::remove(file.c_str());
    std::remove(sandbox.c_str());
}

TEST(Service, ARejectedTokenEndsSignedOutWithAnHonestState)
{
    const std::string root = ::testing::TempDir() + "yt_service_reject";
    ASSERT_TRUE(hui::save::ensure_directory(root));
    const std::string file = root + "/yt-token.json";
    ASSERT_EQ(hui::save::write_atomic(file, R"({"v":1,"refresh_token":"dead-refresh"})"), "");
    const std::string sandbox = root + "/auth.json";
    std::remove(sandbox.c_str());

    hui::testing::HttpStub::instance().set_handler(
        [](const yt::http::Request &request) -> yt::http::Response
        {
            yt::http::Response response;
            if (request.url.find("/token") != std::string::npos)
            {
                response.status = 400;
                response.body = R"({"error":"invalid_grant",)"
                                R"("error_description":"Token has been expired or revoked."})";
            }
            return response;
        });

    Service service(sandbox, root, nullptr);
    service.start();
    service.import_token_file();

    ASSERT_TRUE(settle([&] { return !service.last_error().empty(); }))
        << "the rejected token was never reported";

    // The signed-out state and the honest reason: the screens key their
    // "Sign in" text off signed_in().
    EXPECT_FALSE(service.signed_in());
    EXPECT_NE(service.last_error().find("expired or revoked"), std::string::npos)
        << service.last_error();
    EXPECT_FALSE(service.take_token_restored()) << "a rejected token is not a restore";

    // The dead token is never used: no Home page request went out at all.
    for (const hui::testing::HttpExchange &exchange :
         hui::testing::HttpStub::instance().exchanges())
        EXPECT_EQ(exchange.request.url.find("/browse"), std::string::npos)
            << "nothing may be requested with a rejected token";

    hui::testing::HttpStub::instance().clear();
    std::remove(file.c_str());
    std::remove(sandbox.c_str());
}

TEST(Service, ATransportFailedRefreshKeepsTheSession)
{
    const std::string path = token_path();
    std::remove(path.c_str());
    ASSERT_EQ(hui::save::write_atomic(path, R"({"v":1,"refresh_token":"living-refresh"})"), "");

    answer_working_account(fixture("feed_home.json"));
    Service service(path, "", nullptr);
    service.start();
    service.refresh_token(); // the startup exchange
    ASSERT_TRUE(settle([&] { return service.signed_in(); })) << "the startup exchange failed";

    // The access token is stale and the refresh cannot reach the network at
    // all.
    auto browse_calls = std::make_shared<std::atomic<int>>(0);
    hui::testing::HttpStub::instance().set_handler(
        [browse_calls](const yt::http::Request &request) -> yt::http::Response
        {
            yt::http::Response response;
            if (request.url.find("/token") != std::string::npos)
            {
                response.error = "connection reset by peer";
                return response;
            }
            if (request.url.find("/browse") != std::string::npos)
            {
                (*browse_calls)++;
                response.status = 401;
                response.body = R"({"error":{"code":401,"message":"Unauthorized"}})";
            }
            return response;
        });

    service.set_content("DE", false); // another region asks for a fresh visit
    ASSERT_TRUE(settle([&] { return !service.last_error().empty(); }))
        << "the failed refresh was never reported";

    // The session stands and the error names the network problem: no retry
    // ever ran, so the 401 says nothing about the token and the player may
    // not be pushed into the sign-in state over a network hiccup.
    EXPECT_TRUE(service.signed_in());
    EXPECT_NE(service.last_error().find("connection reset"), std::string::npos)
        << service.last_error();
    EXPECT_EQ(browse_calls->load(), 1) << "no retry ran, so no sign-out may follow";

    hui::testing::HttpStub::instance().clear();
    std::remove(path.c_str());
}

TEST(Service, AVisitThatFailsAfterAGrantRejectionKeepsTheNamedCause)
{
    const std::string path = token_path();
    std::remove(path.c_str());
    ASSERT_EQ(hui::save::write_atomic(path, R"({"v":1,"refresh_token":"dead-refresh"})"), "");

    answer_working_account(fixture("feed_home.json"));
    Service service(path, "", nullptr);
    service.start();
    service.refresh_token(); // the startup exchange
    ASSERT_TRUE(settle([&] { return service.signed_in(); })) << "the startup exchange failed";

    // The grant dies during the visit: refresh_token_locked()
    // signs out and names the cause, and the failed visit may not sign out
    // again over it or overwrite the reason with its own raw HTTP refusal.
    hui::testing::HttpStub::instance().set_handler(
        [](const yt::http::Request &request) -> yt::http::Response
        {
            yt::http::Response response;
            if (request.url.find("/token") != std::string::npos)
            {
                response.status = 400;
                response.body = R"({"error":"invalid_grant",)"
                                R"("error_description":"Token has been expired or revoked."})";
                return response;
            }
            if (request.url.find("/browse") != std::string::npos)
            {
                response.status = 401;
                response.body = R"({"error":{"code":401,"message":"Unauthorized"}})";
            }
            return response;
        });

    service.set_content("DE", false); // another region asks for a fresh visit
    ASSERT_TRUE(settle([&] { return !service.last_error().empty(); }))
        << "the failed refresh was never reported";

    EXPECT_FALSE(service.signed_in()) << "the rejected grant ends the session";
    EXPECT_NE(service.last_error().find("expired or revoked"), std::string::npos)
        << service.last_error();
    EXPECT_EQ(service.last_error().find("401"), std::string::npos)
        << "the grant's own reason, not the raw refusal: " << service.last_error();

    hui::testing::HttpStub::instance().clear();
    std::remove(path.c_str());
}

TEST(Service, TheRestoreFlagIsVisibleBeforeTheSignInFlipAndSurvivesIt)
{
    const std::string root = ::testing::TempDir() + "yt_service_restore_flag";
    ASSERT_TRUE(hui::save::ensure_directory(root));
    const std::string file = root + "/yt-token.json";
    ASSERT_EQ(hui::save::write_atomic(file, R"({"v":1,"refresh_token":"restored-refresh"})"), "");
    const std::string sandbox = root + "/auth.json";
    std::remove(sandbox.c_str());
    // A sign-out in an earlier run leaves its marker in this folder; it
    // would (rightly) keep the same account from being restored.
    std::remove((sandbox + ".signedout").c_str());

    Service service(sandbox, root, nullptr);

    // What a frame would see at the worst possible moment, read while the
    // token exchange is still in flight: strictly before signed_in() flips.
    std::atomic<bool> signed_in_during_exchange{true};
    std::atomic<bool> flag_before_flip{false};
    const std::string home_body = fixture("feed_home.json");
    auto token_calls = std::make_shared<std::atomic<int>>(0);
    hui::testing::HttpStub::instance().set_handler(
        [&](const yt::http::Request &request) -> yt::http::Response
        {
            yt::http::Response response;
            if (request.url.find("/token") != std::string::npos)
            {
                if ((*token_calls)++ == 0)
                {
                    // The restore's exchange is running: signed_in() has not
                    // flipped yet, but the one-shot flag must already be
                    // published - the frame reads it the moment the flip is
                    // visible, and a flag that arrives after it is a lost
                    // "Account stored" toast.
                    signed_in_during_exchange = service.signed_in();
                    flag_before_flip = service.take_token_restored();
                }
                response.status = 200;
                response.body = R"({"access_token":"access-77","token_type":"Bearer"})";
                return response;
            }
            if (request.url.find("/browse") != std::string::npos)
            {
                response.status = 200;
                response.body = home_body;
            }
            return response;
        });

    service.start();
    service.import_token_file();
    ASSERT_TRUE(settle([] { return requests_to("/browse") == 1; }))
        << "the restore never visited the Home page";

    EXPECT_FALSE(signed_in_during_exchange.load());
    EXPECT_TRUE(flag_before_flip.load()) << "the restore flag must be published before the flip";
    EXPECT_TRUE(service.signed_in());
    // The instrumented read above consumed the one-shot flag, exactly once.
    EXPECT_FALSE(service.take_token_restored());

    // The same restore through the frame's own timing: the read happens the
    // moment the flip is visible and must find the toast.
    service.sign_out();
    ASSERT_TRUE(settle([&] { return !service.signed_in(); })) << "the sign-out never landed";
    // The sign-out removed the copy; another account's file restores again.
    ASSERT_EQ(hui::save::write_atomic(file, R"({"v":1,"refresh_token":"another-refresh"})"), "");
    service.import_token_file();
    ASSERT_TRUE(settle([&] { return service.signed_in() && requests_to("/browse") == 2; }))
        << "the second restore never landed";
    EXPECT_TRUE(service.take_token_restored()) << "the toast cannot be lost to the one-shot read";
    EXPECT_FALSE(service.take_token_restored());

    hui::testing::HttpStub::instance().clear();
    std::remove(file.c_str());
    std::remove(sandbox.c_str());
    std::remove((sandbox + ".signedout").c_str());
}

// ---- the video requests: what reaches YouTube, and in which order ----

// A player answer with the visitor identity YouTube puts into every answer.
std::string with_visitor(std::string body, const std::string &visitor)
{
    const std::size_t open = body.find('{');
    EXPECT_NE(open, std::string::npos);
    return body.insert(open + 1, R"("responseContext":{"visitorData":")" + visitor + "\"},");
}

// The /player requests so far, in order.
std::vector<yt::http::Request> player_requests()
{
    std::vector<yt::http::Request> out;
    for (const hui::testing::HttpExchange &exchange :
         hui::testing::HttpStub::instance().exchanges())
    {
        if (exchange.request.url.find("/v1/player?") != std::string::npos)
            out.push_back(exchange.request);
    }
    return out;
}

TEST(Service, SoftwareReportsFourKOnlyAnswersBeforeOpeningThePlayer)
{
    hui::testing::HttpStub::instance().set_handler(
        [](const yt::http::Request &) -> yt::http::Response
        {
            yt::http::Response response;
            response.status = 200;
            response.body = R"({"playabilityStatus":{"status":"OK"},
                "streamingData":{"adaptiveFormats":[{"itag":313,"width":3840,"height":2160,
                "url":"https://example.invalid/4k","mimeType":"video/webm; codecs=\"vp9\""}]}})";
            return response;
        });
    Service service(token_path(), "", nullptr);
    service.start();
    CodecChoice choice;
    choice.max_height = 2160;
    choice.decode = yt::DecodeMode::software;
    for (bool highest : {false, true})
    {
        choice.prefer_highest_resolution = highest;
        service.request_video("only4k00000", choice);
        ASSERT_TRUE(settle([&] { return service.video().state == Load::failed; }));
        EXPECT_NE(service.video().error.find("1080p"), std::string::npos) << service.video().error;
    }
    choice.decode = yt::DecodeMode::hardware;
    service.request_video("only4k00000", choice);
    ASSERT_TRUE(settle([&] { return service.video().state == Load::failed; }));
    EXPECT_EQ(service.video().error, "video requires the console build");
}

TEST(Service, AVideoAsksEveryClientAndTriesTheirStreams)
{
    const std::string path = token_path();
    std::remove(path.c_str());
    const std::string answer = with_visitor(fixture("player_ok.json"), "VISITOR-1");
    hui::testing::HttpStub::instance().set_handler(
        [answer](const yt::http::Request &request) -> yt::http::Response
        {
            yt::http::Response response;
            if (request.url.find("/v1/player?") != std::string::npos)
            {
                response.status = 200;
                response.body = answer;
            }
            return response;
        });
    Service service(path, "", nullptr);
    service.set_content("US", false); // the default: no visit of the Home page
    service.start();
    service.request_video("FIXTUREVID1", CodecChoice{});
    ASSERT_TRUE(settle([&] { return service.video().state == Load::failed; }));

    // The host player opens nothing, so every client's streams were tried and the
    // first refusal is what the karaoke screen gets.
    EXPECT_EQ(service.video().error, "video requires the console build");
    EXPECT_EQ(service.video().info.title, "The Paper Lantern");
    EXPECT_EQ(service.take_player(), nullptr);

    const std::vector<yt::http::Request> sent = player_requests();
    const char *const clients[] = {"101", "7", "7", "92", "1"};
    ASSERT_EQ(sent.size(), std::size(clients));
    for (std::size_t i = 0; i < sent.size(); ++i)
    {
        EXPECT_EQ(header_of(sent[i], "X-YouTube-Client-Name"), clients[i]) << i;
        EXPECT_EQ(header_of(sent[i], "X-Goog-Visitor-Id"), i == 0 ? "" : "VISITOR-1") << i;
        EXPECT_NE(sent[i].body.find(R"("videoId":"FIXTUREVID1")"), std::string::npos) << i;
        EXPECT_NE(sent[i].body.find(R"("gl":"US")"), std::string::npos) << i;
        EXPECT_EQ(sent[i].timeout_s, 12) << i;
    }
    EXPECT_EQ(requests_to("/browse"), 0);
    // Nothing of the video app is left: no watch page, comments or SponsorBlock.
    EXPECT_EQ(requests_to("/next"), 0);
    EXPECT_EQ(requests_to("sponsor"), 0);

    hui::testing::HttpStub::instance().clear();
}

TEST(Service, AnotherRegionVisitsYouTubeBeforeTheFirstVideo)
{
    // The visitor identity of that visit belongs into the first /player request.
    const std::string path = token_path();
    std::remove(path.c_str());
    const std::string home = with_visitor(fixture("feed_home.json"), "VISITOR-HOME");
    const std::string answer = fixture("player_ok.json");
    hui::testing::HttpStub::instance().set_handler(
        [home, answer](const yt::http::Request &request) -> yt::http::Response
        {
            yt::http::Response response;
            if (request.url.find("/browse") != std::string::npos)
                response.body = home;
            else if (request.url.find("/v1/player?") != std::string::npos)
                response.body = answer;
            response.status = response.body.empty() ? 0 : 200;
            return response;
        });
    Service service(path, "", nullptr);
    service.set_content("DE", true);
    service.start();
    service.request_video("FIXTUREVID1", CodecChoice{});
    ASSERT_TRUE(settle([&] { return service.video().state == Load::failed; }));

    EXPECT_EQ(requests_to("/browse"), 1);
    const std::vector<yt::http::Request> sent = player_requests();
    ASSERT_FALSE(sent.empty());
    for (const yt::http::Request &request : sent)
    {
        EXPECT_EQ(header_of(request, "X-Goog-Visitor-Id"), "VISITOR-HOME");
        EXPECT_NE(request.body.find(R"("gl":"DE")"), std::string::npos);
        EXPECT_NE(request.body.find(R"("enableSafetyMode":true)"), std::string::npos);
    }

    hui::testing::HttpStub::instance().clear();
}

TEST(Service, OnlyAnAccountRequestCanTriggerVideoTokenRefresh)
{
    const auto path = token_path();
    for (const auto account_status : {401, 403})
    {
        ASSERT_EQ(hui::save::write_atomic(path, R"({"v":1,"refresh_token":"test-only"})"), "");
        std::atomic<int> tokens{0};
        auto &stub = hui::testing::HttpStub::instance();
        stub.set_handler(
            [&](const yt::http::Request &request) -> yt::http::Response
            {
                if (request.url.find("/token") != std::string::npos)
                {
                    ++tokens;
                    return {200, R"({"access_token":"fixture-only"})", {}};
                }
                if (request.url.find("/v1/player?") != std::string::npos)
                {
                    const bool account = !header_of(request, "Authorization").empty();
                    return {
                        account ? account_status : (account_status == 401 ? 403 : 401), "{}", {}};
                }
                return {};
            });
        Service service(path, "", nullptr);
        service.start();
        service.refresh_token();
        EXPECT_TRUE(settle([&] { return service.signed_in(); }));
        service.request_video("FIXTUREVID1", {});
        EXPECT_TRUE(settle([&] { return service.video().state == Load::failed; }));
        service.stop();
        EXPECT_EQ(tokens.load(), account_status == 401 ? 2 : 1) << account_status;
        stub.clear();
        std::remove(path.c_str());
    }
}

TEST(Service, AVideoRecoversAfterAStaleTokenRefresh)
{
    const std::string path = token_path();
    std::remove(path.c_str());
    ASSERT_EQ(hui::save::write_atomic(path, R"({"v":1,"refresh_token":"stale-refresh"})"), "");

    // The first /token is the startup exchange, the second the refresh that
    // recovers; the first run through the clients meets the stale access token.
    const std::string answer = fixture("player_ok.json");
    auto token_calls = std::make_shared<std::atomic<int>>(0);
    hui::testing::HttpStub::instance().set_handler(
        [answer, token_calls](const yt::http::Request &request) -> yt::http::Response
        {
            yt::http::Response response;
            if (request.url.find("/token") != std::string::npos)
            {
                response.status = 200;
                response.body = (*token_calls)++ == 0
                                    ? R"({"access_token":"stale-77","token_type":"Bearer"})"
                                    : R"({"access_token":"fresh-88","token_type":"Bearer"})";
            }
            else if (request.url.find("/v1/player?") != std::string::npos)
            {
                response.status = token_calls->load() < 2 ? 401 : 200;
                response.body = response.status == 200 ? answer : "{}";
            }
            return response;
        });

    Service service(path, "", nullptr);
    service.start();
    service.refresh_token(); // the startup exchange
    ASSERT_TRUE(settle([&] { return service.signed_in(); })) << "the startup exchange failed";
    service.request_video("FIXTUREVID1", CodecChoice{});
    ASSERT_TRUE(settle([&] { return service.video().state == Load::failed; }));

    // It came as far as opening streams, not to the raw 401.
    EXPECT_EQ(service.video().error, "video requires the console build");
    EXPECT_TRUE(service.signed_in());
    EXPECT_EQ(token_calls->load(), 2) << "one refresh, not one per request";
    const std::vector<yt::http::Request> sent = player_requests();
    ASSERT_EQ(sent.size(), 10u) << "the refused run through the five clients and its retry";
    // Only the TV clients take the account's token.
    EXPECT_EQ(header_of(sent[0], "Authorization"), "");
    EXPECT_EQ(header_of(sent[1], "Authorization"), "Bearer stale-77");
    EXPECT_EQ(header_of(sent[6], "Authorization"), "Bearer fresh-88");
    EXPECT_EQ(header_of(sent[7], "Authorization"), "Bearer fresh-88");

    hui::testing::HttpStub::instance().clear();
    std::remove(path.c_str());
}

} // namespace
