// GoldenNote - Video failure classification, preview tracking and single-line failure logging.
// Copyright (C) 2026 GoldenNote contributors
// SPDX-License-Identifier: GPL-3.0-or-later

#include "app/song_preview.hpp"
#include "app/song_video.hpp"
#include "http_stub.hpp"
#include "karaoke/library.hpp"
#include "yt/log.hpp"
#include "yt/service.hpp"

#include <gtest/gtest.h>

#include <chrono>
#include <cstdio>
#include <string>
#include <thread>
#include <vector>

namespace
{

using hui::PreviewMode;
using hui::app::classify_video_failure;
using hui::app::Playback;
using hui::app::SongPreview;
using hui::app::SongVideo;
using hui::app::video_failure_text;
using hui::app::VideoFailure;

struct StubVideo final : SongVideo
{
    int opens = 0;
    void open(const std::string &, double start, int) override
    {
        ++opens;
        clock_s = start;
        state = Playback::loading;
        detail.clear();
    }
    void update() override
    {
    }
    void pause(bool) override
    {
    }
    void seek(double t) override
    {
        clock_s = t;
    }
    void close() override
    {
    }
};

TEST(VideoFailure, ClassifiesFailuresWithSharedWording)
{
    EXPECT_EQ(classify_video_failure(""), VideoFailure::none);
    EXPECT_STREQ(video_failure_text(VideoFailure::none), "");

    for (const char *detail :
         {"login_required", "Sign in to confirm you're not a bot", "LOGIN_REQUIRED"})
    {
        EXPECT_EQ(classify_video_failure(detail), VideoFailure::login_required);
    }
    EXPECT_STREQ(video_failure_text(VideoFailure::login_required), "YouTube wants you to sign in");

    for (const char *detail : {"network error", "connect timeout", "Could not resolve host",
                               "offline", "operation timed out", "Connection refused"})
    {
        EXPECT_EQ(classify_video_failure(detail), VideoFailure::offline);
    }
    EXPECT_STREQ(video_failure_text(VideoFailure::offline),
                 "Can't reach YouTube. Check your network");

    for (const char *detail : {"http: status 403", "HTTP 403", "403 Forbidden", "http 403"})
    {
        EXPECT_EQ(classify_video_failure(detail, true), VideoFailure::forbidden);
        EXPECT_EQ(classify_video_failure(detail, false), VideoFailure::forbidden);
    }
    EXPECT_EQ(classify_video_failure("incomplete_player"), VideoFailure::incomplete_player);
    EXPECT_EQ(classify_video_failure("http: status 4030"), VideoFailure::unavailable);
    for (const char *detail : {"unavailable", "Video unavailable"})
    {
        EXPECT_EQ(classify_video_failure(detail), VideoFailure::unavailable);
    }
    EXPECT_STREQ(video_failure_text(VideoFailure::unavailable), "This video is unavailable");

    // Signed in, a sign-in request means YouTube refuses this video for this account.
    EXPECT_EQ(classify_video_failure("login_required", false), VideoFailure::login_required);
    EXPECT_EQ(classify_video_failure("login_required", true), VideoFailure::account_refused);
    EXPECT_EQ(classify_video_failure("Sign in to confirm your age", true),
              VideoFailure::account_refused);
    EXPECT_EQ(classify_video_failure("Could not resolve host", true), VideoFailure::offline);
    EXPECT_EQ(classify_video_failure("unavailable", true), VideoFailure::unavailable);
    EXPECT_STREQ(video_failure_text(VideoFailure::account_refused),
                 "YouTube doesn't play this video for this account");
}

TEST(VideoFailure, PreviewRecordsEachReasonAndClearsWhenVideoPlays)
{
    karaoke::SongInfo song;
    song.id = "song-1";
    song.video_id = "PKfail00001";
    song.duration_s = 120.0;

    for (const auto &[detail, expected] :
         {std::pair{"login_required", VideoFailure::login_required},
          std::pair{"Could not resolve host", VideoFailure::offline},
          std::pair{"unavailable", VideoFailure::unavailable}})
    {
        SongPreview preview;
        StubVideo video;
        preview.update(video, &song, PreviewMode::on);
        preview.advance(0.7);
        preview.update(video, &song, PreviewMode::on);
        ASSERT_EQ(video.opens, 1);

        video.state = Playback::failed;
        video.detail = detail;
        preview.update(video, &song, PreviewMode::on);
        EXPECT_EQ(preview.take_failure(), expected);
        EXPECT_EQ(preview.take_failure(), VideoFailure::none); // reported once
        EXPECT_FALSE(preview.take_played());
    }

    // Playing a preview clears the previous failure and reports take_played() once.
    SongPreview preview;
    StubVideo video;
    preview.update(video, &song, PreviewMode::on);
    preview.advance(0.7);
    preview.update(video, &song, PreviewMode::on);
    video.state = Playback::failed;
    video.detail = "login_required";
    preview.update(video, &song, PreviewMode::on);
    // Resting after the refusal, the preview does not report it again frame after frame.
    for (int i = 0; i < 30; ++i)
    {
        preview.advance(0.5);
        preview.update(video, &song, PreviewMode::on);
    }
    EXPECT_EQ(preview.take_failure(), VideoFailure::login_required);
    EXPECT_EQ(preview.take_failure(), VideoFailure::none);

    preview.advance(601.0);
    song.id = "song-2";
    preview.update(video, &song, PreviewMode::on);
    preview.advance(0.7);
    preview.update(video, &song, PreviewMode::on);
    ASSERT_EQ(video.opens, 2);
    video.state = Playback::ready;
    preview.update(video, &song, PreviewMode::on);
    EXPECT_EQ(preview.take_failure(), VideoFailure::none);
    EXPECT_TRUE(preview.take_played());
    EXPECT_FALSE(preview.take_played());
}

TEST(VideoFailure, LookupDiagnosticsSeparateHttpAndPlayabilityWithoutPrivateText)
{
    auto &stub = hui::testing::HttpStub::instance();
    stub.clear();
    int n = 0;
    stub.set_handler(
        [&n](const yt::http::Request &request) -> yt::http::Response
        {
            if (request.url.find("/player") == std::string::npos)
                return {200, "{}", {}};
            switch (n++)
            {
            case 0:
                return {0, {}, "Could not resolve PRIVATE_SAMPLE"};
            case 1:
                return {403, "PRIVATE_SAMPLE", {}, "IPv6"};
            case 2:
                return {
                    200,
                    R"({"playabilityStatus":{"status":"LOGIN_REQUIRED","reason":"Sign in to confirm you're not a bot PRIVATE_SAMPLE"}})",
                    {}};
            case 3:
                return {200, "PRIVATE_SAMPLE", {}};
            default:
                return {
                    200,
                    R"({"playabilityStatus":{"status":"PRIVATE_SAMPLE","reason":"PRIVATE_SAMPLE"}})",
                    {}};
            }
        });
    yt::Service service("", "", nullptr);
    service.start();
    yt::log::line("lookup-test-begin");
    service.prepare_video("PRIVATE_SAMPLE");
    for (int i = 0; i < 400 && service.prepare_error().empty(); ++i)
        std::this_thread::sleep_for(std::chrono::milliseconds(10));
    service.stop();
    stub.clear();
    EXPECT_EQ(service.prepare_error(), "login_required");
    std::string lines[16];
    const auto count = yt::log::recent(lines, 16);
    std::vector<std::string> lookups;
    bool seen = false;
    for (std::size_t i = 0; i < count; ++i)
    {
        if (lines[i].find("lookup-test-begin") != std::string::npos)
            seen = true;
        if (!seen)
            continue;
        EXPECT_EQ(lines[i].find("PRIVATE_SAMPLE"), std::string::npos);
        if (lines[i].find("playback lookup request=") != std::string::npos)
            lookups.push_back(lines[i]);
    }
    ASSERT_EQ(lookups.size(), 5u);
    EXPECT_NE(lookups[1].find("ip=IPv6 session=signed_out account_request=0"), std::string::npos);
    const char *expected[] = {
        "http=0 status=none result=dns", "http=403 status=none result=http_error",
        "http=200 status=LOGIN_REQUIRED result=verification_required",
        "http=200 status=none result=invalid_json", "http=200 status=OTHER result=unavailable"};
    for (std::size_t i = 0; i < lookups.size(); ++i)
    {
        EXPECT_NE(lookups[i].find(expected[i]), std::string::npos) << lookups[i];
        EXPECT_NE(lookups[i].find("mode=setup attempt=" + std::to_string(i + 1) +
                                  " slot=" + std::to_string(i)),
                  std::string::npos);
    }
}

TEST(VideoFailure, ServiceLogsFailureOncePerSongAndExposesPrepareError)
{
    const std::string tok = ::testing::TempDir() + "t069_video_failure_token.json";
    std::remove(tok.c_str());

    hui::testing::HttpStub::instance().clear();
    hui::testing::HttpStub::instance().set_handler(
        [](const yt::http::Request &request) -> yt::http::Response
        {
            yt::http::Response resp;
            if (request.url.find("/player") != std::string::npos)
            {
                resp.status = 200;
                resp.body = R"({"playabilityStatus":{"status":"LOGIN_REQUIRED",)"
                            R"("reason":"Sign in to confirm you're not a bot"}})";
            }
            return resp;
        });

    yt::Service service(tok, "", nullptr);
    service.start();

    // 1. Offline setup prepare_video() exposes prepare_error() == "login_required" and logs once.
    yt::log::line("t069-mark-prepare");
    service.prepare_video("PKbot000001");
    for (int i = 0; i < 400 && service.prepare_error().empty(); ++i)
        std::this_thread::sleep_for(std::chrono::milliseconds(10));
    EXPECT_EQ(service.prepare_error(), "login_required");

    std::string lines[64];
    std::size_t n = yt::log::recent(lines, 64);
    int per_try = 0;
    int summary = 0;
    bool after_mark = false;
    for (std::size_t i = 0; i < n; ++i)
    {
        if (lines[i].find("t069-mark-prepare") != std::string::npos)
        {
            after_mark = true;
            continue;
        }
        if (!after_mark)
            continue;
        if (lines[i].find("player:") != std::string::npos)
            ++per_try;
        if (lines[i].find("setup answers failed (login_required)") != std::string::npos)
            ++summary;
    }
    EXPECT_EQ(per_try, 0);
    EXPECT_EQ(summary, 1);

    service.cancel_prepare();
    EXPECT_TRUE(service.prepare_error().empty());

    // 2. Song request_video() fails with "login_required" and logs the failure once, not 10x.
    yt::log::line("t069-mark-song");
    service.request_video("PKbot000002", yt::CodecChoice{});
    for (int i = 0; i < 400 && service.video().state != yt::Load::failed; ++i)
        std::this_thread::sleep_for(std::chrono::milliseconds(10));
    EXPECT_EQ(service.video().state, yt::Load::failed);
    EXPECT_EQ(service.video().error, "login_required");

    n = yt::log::recent(lines, 64);
    per_try = 0;
    summary = 0;
    after_mark = false;
    for (std::size_t i = 0; i < n; ++i)
    {
        if (lines[i].find("t069-mark-song") != std::string::npos)
        {
            after_mark = true;
            continue;
        }
        if (!after_mark)
            continue;
        if (lines[i].find("player:") != std::string::npos)
            ++per_try;
        if (lines[i].find("video: failed (login_required)") != std::string::npos)
            ++summary;
    }
    EXPECT_EQ(per_try, 0);
    EXPECT_EQ(summary, 1);

    service.stop();
    hui::testing::HttpStub::instance().clear();
    std::remove(tok.c_str());
}

} // namespace
